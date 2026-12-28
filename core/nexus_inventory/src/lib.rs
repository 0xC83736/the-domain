//! `nexus_inventory` — the fifth chokepoint crate (ADR-023), after
//! `nexus_economy`, `nexus_progression`, `nexus_quests` and
//! `nexus_combat`. Implements the container/interaction layer of
//! `inventory-loot-bank-system.md`:
//!
//! - **Containers** ([`def`]) — one `Container` shape for a personal
//!   bag, a bank page, or a world-loot drop (design doc §1), plus the
//!   loot-window rule (§4.2).
//! - **The chokepoints** ([`store`]) — `request_move_item`,
//!   `request_transfer_item`, `request_expand_container`,
//!   `spawn_world_item`, `request_pickup_item`, `request_drop_item`,
//!   `request_take_item`/`request_give_item` (ADR-026 — the pair a
//!   caller that equips items, like `nexus_server`, uses to vacate and
//!   later restore a bag slot without a world-loot round trip).
//! - **Its own hash-chained audit trail** ([`ledger`]), separate from
//!   the economy, skill-point, quest and combat chains.
//!
//! Deliberately out of scope (see ADR-023): any itemization/`ItemDef`
//! catalog (an item is an opaque [`ItemInstanceId`] here — stackability
//! is a caller-supplied [`StackPolicy`], not something this crate looks
//! up), `request_split_stack` (needs real item-instance minting, which
//! nothing in the repo does yet), replication/AOI, and the Shard-sink
//! payment behind `request_expand_container`.
//!
//! **An `ItemStackRef` can carry a rolled result** ([`def::RolledItem`])
//! since this crate still owns no itemization system of its own — a
//! caller rolls a tier and mods via `nexus_equipment::itemization` and
//! hands the result to [`store::InventoryStore::spawn_rolled_world_item`],
//! the sibling of `spawn_world_item` that attaches it. `rolled` rides
//! along through pickup, transfer and re-drop like any other field on
//! the stack; this crate never reads or branches on it.

mod def;
mod ledger;
mod store;

pub use def::{
    Container, ContainerOwner, ContainerVisibility, DropSource, InventoryError, ItemRarityTier,
    ItemStackRef, LootWindow, RolledItem, StackPolicy,
};
pub use ledger::{InventoryChain, InventoryEvent, InventoryEventKind};
pub use store::InventoryStore;

pub type ContainerId = u64;
pub type ItemInstanceId = u64;
pub type PlayerId = u64;

#[cfg(test)]
mod tests {
    use super::*;

    fn store_with_bag() -> (InventoryStore, ContainerId) {
        let mut store = InventoryStore::new();
        let bag =
            store.create_container(ContainerOwner::Player(7), 30, ContainerVisibility::Private);
        (store, bag)
    }

    #[test]
    fn a_fresh_container_has_the_requested_capacity_and_is_all_empty() {
        let (store, bag) = store_with_bag();
        let container = store.container(bag).unwrap();
        assert_eq!(container.capacity(), 30);
        assert!(container.slots().iter().all(Option::is_none));
    }

    #[test]
    fn moving_an_item_into_an_empty_slot_succeeds() {
        let (mut store, bag) = store_with_bag();
        // Seed slot 0 via a spawn + pickup round trip, since this crate
        // has no raw "insert" call other than pickup/spawn.
        let world = store.spawn_world_item(555, 1, DropSource::ChestOpen, None);
        store.request_pickup_item(world, 7, bag, 0, 0).unwrap();

        store.request_move_item(bag, 0, 5).unwrap();
        assert!(store.container(bag).unwrap().slot(0).unwrap().is_none());
        assert_eq!(
            store
                .container(bag)
                .unwrap()
                .slot(5)
                .unwrap()
                .as_ref()
                .unwrap()
                .item_instance_id,
            555
        );
    }

    #[test]
    fn moving_into_an_occupied_slot_is_refused_and_leaves_the_source_untouched() {
        let (mut store, bag) = store_with_bag();
        let world1 = store.spawn_world_item(1, 1, DropSource::ChestOpen, None);
        let world2 = store.spawn_world_item(2, 1, DropSource::ChestOpen, None);
        store.request_pickup_item(world1, 7, bag, 0, 0).unwrap();
        store.request_pickup_item(world2, 7, bag, 1, 0).unwrap();

        let err = store.request_move_item(bag, 0, 1).unwrap_err();
        assert_eq!(err, InventoryError::SlotOccupied(1));
        assert_eq!(
            store
                .container(bag)
                .unwrap()
                .slot(0)
                .unwrap()
                .as_ref()
                .unwrap()
                .item_instance_id,
            1
        );
    }

    #[test]
    fn a_loot_window_refuses_pickup_by_anyone_but_the_owner_until_it_expires() {
        let (mut store, bag) = store_with_bag();
        let window = LootWindow {
            owner: 7,
            expires_at_epoch: 100,
        };
        let world = store.spawn_world_item(9, 1, DropSource::NpcKill(7), Some(window));

        let err = store
            .request_pickup_item(world, 42, bag, 0, 50)
            .unwrap_err();
        assert_eq!(err, InventoryError::NotInLootWindow { requester: 42 });

        // The owner can claim it within the window...
        store.request_pickup_item(world, 7, bag, 0, 50).unwrap();
    }

    #[test]
    fn after_the_loot_window_expires_anyone_can_pick_it_up() {
        let (mut store, bag) = store_with_bag();
        let window = LootWindow {
            owner: 7,
            expires_at_epoch: 100,
        };
        let world = store.spawn_world_item(9, 1, DropSource::NpcKill(7), Some(window));

        store.request_pickup_item(world, 42, bag, 0, 150).unwrap();
        assert_eq!(
            store
                .container(bag)
                .unwrap()
                .slot(0)
                .unwrap()
                .as_ref()
                .unwrap()
                .item_instance_id,
            9
        );
    }

    #[test]
    fn dropping_an_item_spawns_a_public_world_loot_container_and_vacates_the_bag_slot() {
        let (mut store, bag) = store_with_bag();
        let world = store.spawn_world_item(3, 1, DropSource::ChestOpen, None);
        store.request_pickup_item(world, 7, bag, 0, 0).unwrap();

        let dropped_at = store.request_drop_item(bag, 0).unwrap();
        assert!(store.container(bag).unwrap().slot(0).unwrap().is_none());
        let dropped = store.container(dropped_at).unwrap();
        assert_eq!(dropped.visibility, ContainerVisibility::Public);
        assert_eq!(
            dropped.slot(0).unwrap().as_ref().unwrap().item_instance_id,
            3
        );
    }

    #[test]
    fn taking_an_item_out_vacates_the_slot_and_returns_the_whole_stack() {
        let (mut store, bag) = store_with_bag();
        let world = store.spawn_rolled_world_item(
            3,
            1,
            DropSource::ChestOpen,
            None,
            Some(RolledItem {
                tier: ItemRarityTier::Rare,
                mod_ids: vec![1, 2],
            }),
        );
        store.request_pickup_item(world, 7, bag, 0, 0).unwrap();

        let taken = store.request_take_item(bag, 0).unwrap();
        assert!(store.container(bag).unwrap().slot(0).unwrap().is_none());
        assert_eq!(taken.item_instance_id, 3);
        assert_eq!(
            taken.rolled,
            Some(RolledItem {
                tier: ItemRarityTier::Rare,
                mod_ids: vec![1, 2],
            })
        );
    }

    #[test]
    fn taking_from_an_empty_slot_is_refused() {
        let (mut store, bag) = store_with_bag();
        assert_eq!(
            store.request_take_item(bag, 0),
            Err(InventoryError::SlotEmpty(0))
        );
    }

    #[test]
    fn giving_an_item_into_an_empty_slot_succeeds_and_an_occupied_one_is_refused() {
        let (mut store, bag) = store_with_bag();
        let item = ItemStackRef {
            item_instance_id: 9,
            stack_count: 1,
            rolled: None,
        };
        store.request_give_item(bag, 0, item.clone()).unwrap();
        assert_eq!(
            store.container(bag).unwrap().slot(0).unwrap().as_ref(),
            Some(&item)
        );

        assert_eq!(
            store.request_give_item(bag, 0, item),
            Err(InventoryError::SlotOccupied(0))
        );
    }

    #[test]
    fn taking_then_giving_an_item_back_round_trips() {
        let (mut store, bag) = store_with_bag();
        let world = store.spawn_world_item(3, 1, DropSource::ChestOpen, None);
        store.request_pickup_item(world, 7, bag, 0, 0).unwrap();

        let taken = store.request_take_item(bag, 0).unwrap();
        store.request_give_item(bag, 0, taken).unwrap();
        assert_eq!(
            store
                .container(bag)
                .unwrap()
                .slot(0)
                .unwrap()
                .as_ref()
                .unwrap()
                .item_instance_id,
            3
        );
    }

    #[test]
    fn expanding_a_container_grows_its_capacity_without_disturbing_existing_slots() {
        let (mut store, bag) = store_with_bag();
        let world = store.spawn_world_item(3, 1, DropSource::ChestOpen, None);
        store.request_pickup_item(world, 7, bag, 0, 0).unwrap();

        store.request_expand_container(bag, 30).unwrap();
        let container = store.container(bag).unwrap();
        assert_eq!(container.capacity(), 60);
        assert_eq!(
            container
                .slot(0)
                .unwrap()
                .as_ref()
                .unwrap()
                .item_instance_id,
            3
        );
    }

    #[test]
    fn transferring_between_two_containers_moves_the_item_and_removes_it_from_the_source() {
        let mut store = InventoryStore::new();
        let bag =
            store.create_container(ContainerOwner::Player(7), 30, ContainerVisibility::Private);
        let bank =
            store.create_container(ContainerOwner::Bank(7), 30, ContainerVisibility::Private);
        let world = store.spawn_world_item(3, 1, DropSource::ChestOpen, None);
        store.request_pickup_item(world, 7, bag, 0, 0).unwrap();

        store
            .request_transfer_item(
                bag,
                0,
                bank,
                0,
                StackPolicy {
                    stackable: false,
                    max_stack_size: 1,
                },
            )
            .unwrap();

        assert!(store.container(bag).unwrap().slot(0).unwrap().is_none());
        assert_eq!(
            store
                .container(bank)
                .unwrap()
                .slot(0)
                .unwrap()
                .as_ref()
                .unwrap()
                .item_instance_id,
            3
        );
    }

    #[test]
    fn transferring_a_stackable_item_onto_a_matching_partial_stack_merges_counts() {
        let mut store = InventoryStore::new();
        let bag =
            store.create_container(ContainerOwner::Player(7), 30, ContainerVisibility::Private);
        let bank =
            store.create_container(ContainerOwner::Bank(7), 30, ContainerVisibility::Private);

        let world1 = store.spawn_world_item(77, 10, DropSource::ChestOpen, None);
        store.request_pickup_item(world1, 7, bag, 0, 0).unwrap();
        let world2 = store.spawn_world_item(77, 5, DropSource::ChestOpen, None);
        store.request_pickup_item(world2, 7, bank, 0, 0).unwrap();

        let policy = StackPolicy {
            stackable: true,
            max_stack_size: 99,
        };
        store
            .request_transfer_item(bag, 0, bank, 0, policy)
            .unwrap();

        assert!(store.container(bag).unwrap().slot(0).unwrap().is_none());
        assert_eq!(
            store
                .container(bank)
                .unwrap()
                .slot(0)
                .unwrap()
                .as_ref()
                .unwrap()
                .stack_count,
            15
        );
    }

    #[test]
    fn transferring_a_stack_that_would_exceed_the_cap_is_refused() {
        let mut store = InventoryStore::new();
        let bag =
            store.create_container(ContainerOwner::Player(7), 30, ContainerVisibility::Private);
        let bank =
            store.create_container(ContainerOwner::Bank(7), 30, ContainerVisibility::Private);

        let world1 = store.spawn_world_item(77, 90, DropSource::ChestOpen, None);
        store.request_pickup_item(world1, 7, bag, 0, 0).unwrap();
        let world2 = store.spawn_world_item(77, 20, DropSource::ChestOpen, None);
        store.request_pickup_item(world2, 7, bank, 0, 0).unwrap();

        let policy = StackPolicy {
            stackable: true,
            max_stack_size: 99,
        };
        let err = store
            .request_transfer_item(bag, 0, bank, 0, policy)
            .unwrap_err();
        assert_eq!(err, InventoryError::StackSizeExceeded);
        // Refused transfer must leave the source stack untouched.
        assert_eq!(
            store
                .container(bag)
                .unwrap()
                .slot(0)
                .unwrap()
                .as_ref()
                .unwrap()
                .stack_count,
            90
        );
    }

    #[test]
    fn every_chokepoint_call_appends_to_one_verifiable_chain() {
        let mut store = InventoryStore::new();
        let bag =
            store.create_container(ContainerOwner::Player(7), 5, ContainerVisibility::Private);
        let world = store.spawn_world_item(1, 1, DropSource::ChestOpen, None);
        store.request_pickup_item(world, 7, bag, 0, 0).unwrap();
        store.request_move_item(bag, 0, 1).unwrap();
        store.request_expand_container(bag, 5).unwrap();
        store.request_drop_item(bag, 1).unwrap();

        // spawn, pickup, move, expand, drop's own internal re-spawn, drop
        assert_eq!(store.history().len(), 6);
        assert_eq!(store.verify_chain(), Ok(()));
    }

    #[test]
    fn an_item_spawned_without_a_roll_has_none_and_one_spawned_with_a_roll_carries_it() {
        let (mut store, _bag) = store_with_bag();
        let plain = store.spawn_world_item(1, 1, DropSource::ChestOpen, None);
        assert_eq!(
            store
                .container(plain)
                .unwrap()
                .slot(0)
                .unwrap()
                .as_ref()
                .unwrap()
                .rolled,
            None
        );

        let rolled = RolledItem {
            tier: ItemRarityTier::Epic,
            mod_ids: vec![11, 22, 33],
        };
        let world =
            store.spawn_rolled_world_item(2, 1, DropSource::ChestOpen, None, Some(rolled.clone()));
        assert_eq!(
            store
                .container(world)
                .unwrap()
                .slot(0)
                .unwrap()
                .as_ref()
                .unwrap()
                .rolled,
            Some(rolled)
        );
    }

    #[test]
    fn picking_up_and_re_dropping_a_rolled_item_carries_its_roll_through_both_hops() {
        let (mut store, bag) = store_with_bag();
        let rolled = RolledItem {
            tier: ItemRarityTier::Legendary,
            mod_ids: vec![7, 8, 9, 10],
        };
        let world =
            store.spawn_rolled_world_item(42, 1, DropSource::ChestOpen, None, Some(rolled.clone()));

        let picked = store.request_pickup_item(world, 7, bag, 0, 0).unwrap();
        assert_eq!(picked.rolled, Some(rolled.clone()));
        assert_eq!(
            store
                .container(bag)
                .unwrap()
                .slot(0)
                .unwrap()
                .as_ref()
                .unwrap()
                .rolled,
            Some(rolled.clone())
        );

        // Discarding it back onto the ground must not silently drop the
        // roll — a real bug this field's own existence would otherwise
        // introduce, since `request_drop_item` only had instance id and
        // count to work with before this pass.
        let dropped_at = store.request_drop_item(bag, 0).unwrap();
        assert_eq!(
            store
                .container(dropped_at)
                .unwrap()
                .slot(0)
                .unwrap()
                .as_ref()
                .unwrap()
                .rolled,
            Some(rolled)
        );
    }
}
