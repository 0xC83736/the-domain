//! Container, item-stack and loot-window types (design doc §1–4).

use crate::{ContainerId, ItemInstanceId, PlayerId};
use serde::{Deserialize, Serialize};

/// Who owns a container — personal bag, bank, or a dropped-loot entity
/// on the ground (design doc §1). The doc's `Escrow` owner kind lives in
/// `economy-system.md`'s own `OwnerComponent`, which isn't a crate yet;
/// left out here rather than invented against nothing (same reasoning
/// `nexus_quests::RewardBundle` gives for omitting `standing`).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum ContainerOwner {
    Player(PlayerId),
    Bank(PlayerId),
    WorldLoot(ContainerId),
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum ContainerVisibility {
    Private,
    PartyShared,
    Public,
}

/// One occupied slot. `stack_count` is `1` for anything non-stackable
/// (design doc §2.1) — this crate takes the caller's word for what's
/// stackable (see [`StackPolicy`]) rather than owning an `ItemDef`
/// catalog of its own.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct ItemStackRef {
    pub item_instance_id: ItemInstanceId,
    pub stack_count: u32,
}

/// A caller-supplied answer to "is this item stackable, and to what
/// cap" (design doc §2.1's `ItemDef.stackable`/`max_stack_size`). This
/// crate has no `ItemDef` table of its own to look it up in — no
/// itemization crate exists yet (see ADR-023) — so every call that
/// needs the answer takes it as a parameter, the same way
/// `nexus_combat::resolve_damage_event` takes a caller-supplied
/// `WeaponHit` instead of owning a weapon table.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct StackPolicy {
    pub stackable: bool,
    pub max_stack_size: u32,
}

/// One container: a personal bag, a bank page, or a world-loot drop —
/// same shape, different `owner`/`visibility` (design doc §1).
#[derive(Clone, Debug, PartialEq)]
pub struct Container {
    pub container_id: ContainerId,
    pub owner: ContainerOwner,
    pub visibility: ContainerVisibility,
    pub(crate) slots: Vec<Option<ItemStackRef>>,
}

impl Container {
    pub fn capacity(&self) -> u32 {
        self.slots.len() as u32
    }

    pub fn slot(&self, index: u16) -> Option<&Option<ItemStackRef>> {
        self.slots.get(index as usize)
    }

    pub fn slots(&self) -> &[Option<ItemStackRef>] {
        &self.slots
    }
}

/// What this drop was spawned from (design doc §4.1) — metadata only,
/// never branched on by this crate's own logic. `NpcKill` takes a
/// single [`PlayerId`] standing in for a party id: no party/group crate
/// exists yet to resolve a real one from (same "simplest shape that
/// still names the concept" discipline as everywhere else this
/// session).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum DropSource {
    NpcKill(PlayerId),
    PlayerDeath,
    ChestOpen,
    PlayerDiscard,
    CraftingOverflow,
    /// A mining-system dig yield (mining-building-system.md §3/§11).
    Mined,
}

/// Who may pick up a fresh drop, and until when (design doc §4.2).
/// `expires_at_epoch` is an opaque caller-supplied clock value, the same
/// "epoch: u64" pattern `nexus_quests::QuestStore::request_accept_quest`
/// already uses for its own cooldown/reset timing, rather than this
/// crate owning a wall-clock.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct LootWindow {
    pub owner: PlayerId,
    pub expires_at_epoch: u64,
}

#[derive(Debug, PartialEq, Eq, thiserror::Error)]
pub enum InventoryError {
    #[error("container {0} doesn't exist")]
    ContainerNotFound(ContainerId),
    #[error("slot {0} is out of bounds for this container")]
    SlotOutOfBounds(u16),
    #[error("slot {0} is already occupied")]
    SlotOccupied(u16),
    #[error("slot {0} is empty")]
    SlotEmpty(u16),
    #[error("container {0} has no free slot")]
    ContainerFull(ContainerId),
    #[error("the item in the destination slot isn't the same stackable item")]
    StackNotCompatible,
    #[error("combining these stacks would exceed the item's max stack size")]
    StackSizeExceeded,
    #[error("the loot window on this drop doesn't admit player {requester}")]
    NotInLootWindow { requester: PlayerId },
}
