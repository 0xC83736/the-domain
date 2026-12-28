//! `InventoryStore`: every container, and the chokepoints that are the
//! only way a slot ever changes (design doc §4.1's `spawn_world_item`,
//! §4.3's `request_pickup_item`, §4.4's `request_drop_item`, §5's
//! `request_transfer_item`, plus `request_move_item`/
//! `request_expand_container`).

use crate::def::{
    Container, ContainerOwner, ContainerVisibility, DropSource, InventoryError, ItemStackRef,
    LootWindow, RolledItem, StackPolicy,
};
use crate::ledger::{InventoryChain, InventoryEvent, InventoryEventKind};
use crate::{ContainerId, ItemInstanceId, PlayerId};
use std::collections::HashMap;

/// Every live container, and this crate's own hash-chained audit trail.
pub struct InventoryStore {
    containers: HashMap<ContainerId, Container>,
    /// Loot-window gating for world-loot containers only (design doc
    /// §4.2) — kept out of `Container` itself since it's a rule about
    /// *who may claim a drop*, not a property of the container shape
    /// every owner kind shares. `None` means no window was ever set
    /// (always public); an expired window is still present here but
    /// [`InventoryStore::request_pickup_item`] treats it as open to
    /// anyone once `now_epoch` passes `expires_at_epoch`.
    loot_windows: HashMap<ContainerId, Option<LootWindow>>,
    next_container_id: ContainerId,
    chain: InventoryChain,
}

impl InventoryStore {
    pub fn new() -> Self {
        Self {
            containers: HashMap::new(),
            loot_windows: HashMap::new(),
            next_container_id: 1,
            chain: InventoryChain::new(),
        }
    }

    pub fn container(&self, id: ContainerId) -> Option<&Container> {
        self.containers.get(&id)
    }

    pub fn container_count(&self) -> usize {
        self.containers.len()
    }

    pub fn history(&self) -> &[InventoryEvent] {
        self.chain.history()
    }

    pub fn verify_chain(&self) -> Result<(), u64> {
        self.chain.verify_chain()
    }

    /// Creates an empty container — a fresh bag, a new bank page, or
    /// (internally, via [`Self::spawn_world_item`]) a world-loot drop.
    /// Not a chokepoint on its own: nothing legality-sensitive happens
    /// here yet, the slot array just comes into being empty.
    pub fn create_container(
        &mut self,
        owner: ContainerOwner,
        capacity: u32,
        visibility: ContainerVisibility,
    ) -> ContainerId {
        let container_id = self.next_container_id;
        self.next_container_id += 1;
        self.containers.insert(
            container_id,
            Container {
                container_id,
                owner,
                visibility,
                slots: vec![None; capacity as usize],
            },
        );
        container_id
    }

    fn slot_mut(
        container: &mut Container,
        slot: u16,
    ) -> Result<&mut Option<ItemStackRef>, InventoryError> {
        container
            .slots
            .get_mut(slot as usize)
            .ok_or(InventoryError::SlotOutOfBounds(slot))
    }

    /// Chokepoint: intra-container reorder (design doc §3,
    /// `request_move_item`). Refuses if the destination slot is
    /// occupied — stack-merge-on-move and slot-swap are both left for
    /// later (see ADR-023); this crate's `request_move_item` only
    /// covers the unambiguous empty-destination case.
    pub fn request_move_item(
        &mut self,
        container_id: ContainerId,
        from_slot: u16,
        to_slot: u16,
    ) -> Result<(), InventoryError> {
        let container = self
            .containers
            .get_mut(&container_id)
            .ok_or(InventoryError::ContainerNotFound(container_id))?;

        let item = Self::slot_mut(container, from_slot)?
            .take()
            .ok_or(InventoryError::SlotEmpty(from_slot))?;

        let dest = Self::slot_mut(container, to_slot)?;
        if dest.is_some() {
            // Put it back before returning the error — a refused move
            // must never leave the source slot emptied.
            container.slots[from_slot as usize] = Some(item);
            return Err(InventoryError::SlotOccupied(to_slot));
        }
        *dest = Some(item);

        self.chain.append(InventoryEventKind::Moved {
            container: container_id,
            from_slot,
            to_slot,
        });
        Ok(())
    }

    /// Chokepoint: bag↔bank (and bag↔bag) moves across two different
    /// containers (design doc §5, `request_transfer_item`). If the
    /// destination slot already holds the same stackable item and the
    /// combined count fits under `policy.max_stack_size`, the stacks
    /// merge instead of refusing; otherwise an occupied destination is
    /// refused the same way [`Self::request_move_item`] refuses one.
    pub fn request_transfer_item(
        &mut self,
        from_container: ContainerId,
        from_slot: u16,
        to_container: ContainerId,
        to_slot: u16,
        policy: StackPolicy,
    ) -> Result<(), InventoryError> {
        if from_container == to_container {
            return self.request_move_item(from_container, from_slot, to_slot);
        }

        let item = {
            let src = self
                .containers
                .get_mut(&from_container)
                .ok_or(InventoryError::ContainerNotFound(from_container))?;
            Self::slot_mut(src, from_slot)?
                .take()
                .ok_or(InventoryError::SlotEmpty(from_slot))?
        };

        let dst = self
            .containers
            .get_mut(&to_container)
            .ok_or(InventoryError::ContainerNotFound(to_container))?;
        let dest_slot = match Self::slot_mut(dst, to_slot) {
            Ok(s) => s,
            Err(e) => {
                // Restore the source before surfacing the error.
                let src = self.containers.get_mut(&from_container).unwrap();
                src.slots[from_slot as usize] = Some(item);
                return Err(e);
            }
        };

        match dest_slot {
            None => {
                *dest_slot = Some(item);
            }
            Some(existing)
                if policy.stackable && existing.item_instance_id == item.item_instance_id =>
            {
                let combined = existing.stack_count + item.stack_count;
                if combined > policy.max_stack_size {
                    let src = self.containers.get_mut(&from_container).unwrap();
                    src.slots[from_slot as usize] = Some(item);
                    return Err(InventoryError::StackSizeExceeded);
                }
                existing.stack_count = combined;
            }
            Some(_) => {
                let src = self.containers.get_mut(&from_container).unwrap();
                src.slots[from_slot as usize] = Some(item);
                return Err(if policy.stackable {
                    InventoryError::StackNotCompatible
                } else {
                    InventoryError::SlotOccupied(to_slot)
                });
            }
        }

        self.chain.append(InventoryEventKind::Transferred {
            from_container,
            from_slot,
            to_container,
            to_slot,
        });
        Ok(())
    }

    /// Chokepoint: grows a container's slot count (design doc §2.2/§5,
    /// `request_expand_container`). The Shard-sink payment itself is
    /// deliberately out of scope here — the caller is expected to have
    /// already settled that through `nexus_economy::Ledger::apply`
    /// before calling this, the same "this crate isn't the one that
    /// decides the price" discipline `nexus_progression`'s unlock
    /// chokepoints hold toward their own Shard costs.
    pub fn request_expand_container(
        &mut self,
        container_id: ContainerId,
        additional_slots: u32,
    ) -> Result<(), InventoryError> {
        let container = self
            .containers
            .get_mut(&container_id)
            .ok_or(InventoryError::ContainerNotFound(container_id))?;
        container.slots.resize(
            (container.slots.len() + additional_slots as usize).max(container.slots.len()),
            None,
        );
        let new_capacity = container.capacity();

        self.chain.append(InventoryEventKind::Expanded {
            container: container_id,
            new_capacity,
        });
        Ok(())
    }

    /// Chokepoint: the single entry point for putting an item on the
    /// ground (design doc §4.1). Every dropper — combat's `resolve_kill`
    /// loot passthrough, a chest open, a player's own discard — is
    /// expected to call through here, never construct a `WorldLoot`
    /// container directly. Always a single-slot container: a multi-item
    /// drop pile (`capacity: N`) from the doc is left for a caller to
    /// build as several single-item piles, since nothing here needs to
    /// distinguish "one pile of three items" from "three piles."
    pub fn spawn_world_item(
        &mut self,
        item_instance_id: ItemInstanceId,
        stack_count: u32,
        _source: DropSource,
        loot_window: Option<LootWindow>,
    ) -> ContainerId {
        self.spawn_rolled_world_item(item_instance_id, stack_count, _source, loot_window, None)
    }

    /// [`Self::spawn_world_item`]'s sibling for an item a caller already
    /// rolled via `nexus_equipment::itemization` — same chokepoint,
    /// same rules, with a [`RolledItem`] result riding along on the
    /// stack instead of always being `None`. `spawn_world_item` itself
    /// is just this with `rolled: None`, so every existing caller (and
    /// every un-rolled drop — ore, quest items) is unaffected.
    pub fn spawn_rolled_world_item(
        &mut self,
        item_instance_id: ItemInstanceId,
        stack_count: u32,
        _source: DropSource,
        loot_window: Option<LootWindow>,
        rolled: Option<RolledItem>,
    ) -> ContainerId {
        let visibility = if loot_window.is_some() {
            ContainerVisibility::PartyShared
        } else {
            ContainerVisibility::Public
        };
        let container_id = self.create_container(
            ContainerOwner::WorldLoot(0), // patched to its own id below
            1,
            visibility,
        );
        if let Some(container) = self.containers.get_mut(&container_id) {
            container.owner = ContainerOwner::WorldLoot(container_id);
            container.slots[0] = Some(ItemStackRef {
                item_instance_id,
                stack_count,
                rolled,
            });
        }
        self.loot_windows.insert(container_id, loot_window);

        self.chain.append(InventoryEventKind::WorldItemSpawned {
            container: container_id,
            item_instance_id,
        });
        container_id
    }

    /// Chokepoint: claims a world-loot drop into a destination container
    /// (design doc §4.3). Enforces the loot window server-side — the
    /// one gameplay rule this crate itself owns, per the design doc.
    /// Despawns the world-loot container on success, same as the real
    /// system would replicate an entity-destroy.
    pub fn request_pickup_item(
        &mut self,
        world_container_id: ContainerId,
        requester: PlayerId,
        destination_container: ContainerId,
        destination_slot: u16,
        now_epoch: u64,
    ) -> Result<ItemStackRef, InventoryError> {
        {
            let world = self
                .containers
                .get(&world_container_id)
                .ok_or(InventoryError::ContainerNotFound(world_container_id))?;
            if !matches!(world.owner, ContainerOwner::WorldLoot(_)) {
                return Err(InventoryError::ContainerNotFound(world_container_id));
            }
            if let Some(Some(window)) = self.loot_windows.get(&world_container_id) {
                if now_epoch < window.expires_at_epoch && window.owner != requester {
                    return Err(InventoryError::NotInLootWindow { requester });
                }
            }
        }

        let item = {
            let world = self.containers.get_mut(&world_container_id).unwrap();
            world.slots[0].take().ok_or(InventoryError::SlotEmpty(0))?
        };

        let dest = self
            .containers
            .get_mut(&destination_container)
            .ok_or(InventoryError::ContainerNotFound(destination_container))?;
        let dest_slot = Self::slot_mut(dest, destination_slot)?;
        if dest_slot.is_some() {
            // Put the item back on the ground before refusing.
            let world = self.containers.get_mut(&world_container_id).unwrap();
            world.slots[0] = Some(item);
            return Err(InventoryError::SlotOccupied(destination_slot));
        }
        let item_instance_id = item.item_instance_id;
        let returned = item.clone();
        *dest_slot = Some(item);

        self.containers.remove(&world_container_id);
        self.loot_windows.remove(&world_container_id);

        self.chain.append(InventoryEventKind::PickedUp {
            container: destination_container,
            player: requester,
            item_instance_id,
        });
        Ok(returned)
    }

    /// Chokepoint: the mirror of pickup (design doc §4.4,
    /// `request_drop_item`) — vacates a bag slot and calls back through
    /// [`Self::spawn_world_item`] with `DropSource::PlayerDiscard` and
    /// no loot window, same as the design doc specifies. Account-bound
    /// item refusal (`ItemBindingComponent.tradeable: false`) isn't
    /// checked here — no `ItemBindingComponent` exists in this crate to
    /// check against (no itemization crate yet, see ADR-023); a caller
    /// is expected to refuse the drop itself before calling this for an
    /// item it already knows is bound.
    pub fn request_drop_item(
        &mut self,
        container_id: ContainerId,
        slot: u16,
    ) -> Result<ContainerId, InventoryError> {
        let item = {
            let container = self
                .containers
                .get_mut(&container_id)
                .ok_or(InventoryError::ContainerNotFound(container_id))?;
            Self::slot_mut(container, slot)?
                .take()
                .ok_or(InventoryError::SlotEmpty(slot))?
        };

        let world_container_id = self.spawn_rolled_world_item(
            item.item_instance_id,
            item.stack_count,
            DropSource::PlayerDiscard,
            None,
            item.rolled,
        );

        self.chain.append(InventoryEventKind::Dropped {
            container: container_id,
            item_instance_id: item.item_instance_id,
        });
        Ok(world_container_id)
    }

    /// Chokepoint: vacates one slot and hands the whole stack back to
    /// the caller, for a reason this crate doesn't track itself —
    /// equipping it (`nexus_server`, ADR-026) is the only caller today.
    /// Unlike [`Self::request_drop_item`], the item doesn't become a
    /// world-loot drop; the caller is responsible for what happens to
    /// it next (here, handing it to `nexus_equipment::EquipmentStore`).
    pub fn request_take_item(
        &mut self,
        container_id: ContainerId,
        slot: u16,
    ) -> Result<ItemStackRef, InventoryError> {
        let container = self
            .containers
            .get_mut(&container_id)
            .ok_or(InventoryError::ContainerNotFound(container_id))?;
        let item = Self::slot_mut(container, slot)?
            .take()
            .ok_or(InventoryError::SlotEmpty(slot))?;

        self.chain.append(InventoryEventKind::TakenOut {
            container: container_id,
            slot,
            item_instance_id: item.item_instance_id,
        });
        Ok(item)
    }

    /// The reverse of [`Self::request_take_item`]: places `item` into an
    /// empty slot a caller already holds it outside this crate for —
    /// unequipping (`nexus_server`, ADR-026) is the only caller today.
    /// Refused if the slot is occupied; no stack-merge, same as
    /// [`Self::request_move_item`]'s own destination-slot rule.
    pub fn request_give_item(
        &mut self,
        container_id: ContainerId,
        slot: u16,
        item: ItemStackRef,
    ) -> Result<(), InventoryError> {
        let container = self
            .containers
            .get_mut(&container_id)
            .ok_or(InventoryError::ContainerNotFound(container_id))?;
        let dest = Self::slot_mut(container, slot)?;
        if dest.is_some() {
            return Err(InventoryError::SlotOccupied(slot));
        }
        let item_instance_id = item.item_instance_id;
        *dest = Some(item);

        self.chain.append(InventoryEventKind::GivenIn {
            container: container_id,
            slot,
            item_instance_id,
        });
        Ok(())
    }
}

impl Default for InventoryStore {
    fn default() -> Self {
        Self::new()
    }
}
