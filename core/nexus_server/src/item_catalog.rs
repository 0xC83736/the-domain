//! Which bag item is which equippable (ADR-026) — the one link missing
//! between `nexus_inventory` (an item is an opaque
//! [`nexus_inventory::ItemInstanceId`] there, by design — ADR-023) and
//! `nexus_equipment` (a `WeaponId`/`ArmorId` into its own installed
//! tables, with no notion of a bag item at all). Nothing elsewhere in
//! this codebase ties the two id spaces together — a loot table's own
//! `item_instance_id` is "which base item a kill drops," unconnected to
//! `nexus_equipment::WeaponTable`/`ArmorTable` content. Equipping
//! straight from a bag slot needs that link to exist somewhere, and
//! same "content, not engineering" discipline as [`crate::loot`]/
//! [`crate::chest`]: deciding *which* item ids are equippable, and as
//! what, is content to author, not an engineering decision this crate
//! should make unilaterally, so a realm starts with an empty catalog
//! (see [`crate::RealmState::with_item_catalog`]) and nothing is
//! equippable from a bag until one is installed.

use nexus_equipment::{ArmorId, WeaponId};
use nexus_inventory::ItemInstanceId;
use std::collections::HashMap;

/// What a catalog entry's item actually is, once equipped.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum EquippableKind {
    Weapon(WeaponId),
    Armor(ArmorId),
}

#[derive(Debug, PartialEq, Eq, thiserror::Error)]
pub enum ItemCatalogError {
    #[error("item {0} is listed twice in the same catalog")]
    DuplicateItem(ItemInstanceId),
}

/// A validated, static table of every bag item id this realm knows how
/// to equip — built once, never mutated per-instance, same shape as
/// [`crate::loot::LootTable`]/[`crate::chest::ChestTable`].
#[derive(Debug, Default)]
pub struct ItemCatalog {
    entries: HashMap<ItemInstanceId, EquippableKind>,
}

impl ItemCatalog {
    pub fn build(entries: Vec<(ItemInstanceId, EquippableKind)>) -> Result<Self, ItemCatalogError> {
        let mut table = HashMap::with_capacity(entries.len());
        for (id, kind) in entries {
            if table.contains_key(&id) {
                return Err(ItemCatalogError::DuplicateItem(id));
            }
            table.insert(id, kind);
        }
        Ok(Self { entries: table })
    }

    pub fn get(&self, item_instance_id: ItemInstanceId) -> Option<EquippableKind> {
        self.entries.get(&item_instance_id).copied()
    }

    pub fn len(&self) -> usize {
        self.entries.len()
    }

    pub fn is_empty(&self) -> bool {
        self.entries.is_empty()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_table_with_unique_ids_builds_and_looks_up_both_kinds() {
        let table = ItemCatalog::build(vec![
            (100, EquippableKind::Weapon(1)),
            (200, EquippableKind::Armor(1)),
        ])
        .unwrap();
        assert_eq!(table.len(), 2);
        assert_eq!(table.get(100), Some(EquippableKind::Weapon(1)));
        assert_eq!(table.get(200), Some(EquippableKind::Armor(1)));
        assert_eq!(table.get(999), None);
    }

    #[test]
    fn a_duplicate_item_id_is_rejected() {
        assert_eq!(
            ItemCatalog::build(vec![
                (100, EquippableKind::Weapon(1)),
                (100, EquippableKind::Weapon(2)),
            ])
            .unwrap_err(),
            ItemCatalogError::DuplicateItem(100)
        );
    }

    #[test]
    fn an_empty_catalog_is_empty() {
        let table = ItemCatalog::build(Vec::new()).unwrap();
        assert!(table.is_empty());
        assert_eq!(table.get(1), None);
    }
}
