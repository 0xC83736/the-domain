//! The loot-table roller: what `nexus_combat::EnemyDef::loot_table_id`
//! actually resolves to.
//!
//! That field has existed since ADR-020 and is carried unresolved all the
//! way through to `KillReceipt`/`KillOutcome` — `nexus_combat`'s own doc
//! comment on it is explicit that the crate "doesn't roll the table
//! itself." `nexus_equipment::itemization` (PR #71) built the rolling
//! (tier + mod selection), and `RealmState::spawn_rolled_weapon_item`/
//! `spawn_rolled_armor_item` (PR #73) built "roll and attach the result to
//! a spawned stack." What neither of those already-merged PRs decided —
//! deliberately, per both their own doc comments — is which
//! `loot_table_id` strings exist, what each one actually awards, at what
//! chance, and whether it rolls a weapon or an armor mod. That's this
//! module.
//!
//! A realm starts with an empty [`LootTable`], same discipline as
//! `RealmState::new`'s empty `EnemyTable`/`SkillTreeTable`/`QuestTable`/
//! `OreTable`: real loot-table content — which enemy drops what, at what
//! tier weights, over which mod catalog — is content to author, not an
//! engineering decision this crate should make unilaterally. Install it
//! with `RealmState::with_loot_tables`.

use nexus_equipment::itemization::TierWeights;
use nexus_equipment::{ArmorModDef, ModSlotType, WeaponModDef};
use serde::Deserialize;
use std::collections::HashMap;

/// Which of `nexus_equipment::itemization`'s two roll functions a
/// [`LootTableEntry`] uses, and the candidate pool that function needs.
/// `roll_weapon_mods`/`roll_armor_mods` take different mod-def types, so
/// this is a real branch, not a flag on one shared shape.
#[derive(Clone, Debug, PartialEq, Deserialize)]
pub enum LootItemKind {
    Weapon {
        slot_type: ModSlotType,
        candidates: Vec<WeaponModDef>,
    },
    Armor {
        slot_type: ModSlotType,
        candidates: Vec<ArmorModDef>,
    },
}

/// One entry in the loot table: what a given `loot_table_id` drops, and
/// how. `item_instance_id` is which base item this entry awards — *which*
/// item a kill drops is content (a wolf always drops a Wolf Fang Dagger
/// base item, say); only *how good* a rolled copy of it is is random.
/// That split keeps this crate from needing an item-selection algorithm
/// on top of `nexus_equipment::itemization`'s tier/affix one.
#[derive(Clone, Debug, PartialEq, Deserialize)]
pub struct LootTableEntry {
    /// `0.0..=1.0` — a kill resolving against this entry drops nothing at
    /// all below this coin flip. Checked by [`LootTable::build`].
    pub drop_chance: f32,
    pub item_instance_id: u64,
    pub weights: TierWeights,
    pub kind: LootItemKind,
}

#[derive(Debug, PartialEq, thiserror::Error)]
pub enum LootTableError {
    #[error("loot table {0:?} is listed twice in the same table")]
    DuplicateTable(String),
    #[error("loot table {0:?} has an out-of-range drop_chance {1} (must be 0.0..=1.0)")]
    BadDropChance(String, f32),
}

/// A validated, static table of every loot-table id the server knows
/// about — built once, never mutated per-instance, same shape as
/// `nexus_combat::EnemyTable`/`nexus_quests::QuestTable`/
/// `nexus_claims::OreTable`.
#[derive(Debug, Default)]
pub struct LootTable {
    tables: HashMap<String, LootTableEntry>,
}

impl LootTable {
    pub fn build(entries: Vec<(String, LootTableEntry)>) -> Result<Self, LootTableError> {
        let mut tables = HashMap::with_capacity(entries.len());
        for (id, entry) in entries {
            if !(0.0..=1.0).contains(&entry.drop_chance) {
                return Err(LootTableError::BadDropChance(id, entry.drop_chance));
            }
            if tables.contains_key(&id) {
                return Err(LootTableError::DuplicateTable(id));
            }
            tables.insert(id, entry);
        }
        Ok(Self { tables })
    }

    pub fn get(&self, loot_table_id: &str) -> Option<&LootTableEntry> {
        self.tables.get(loot_table_id)
    }

    pub fn len(&self) -> usize {
        self.tables.len()
    }

    pub fn is_empty(&self) -> bool {
        self.tables.is_empty()
    }
}

/// A small, dependency-free splitmix64-style hash — deterministic,
/// seed-based, same construction as `nexus_equipment::itemization`'s own
/// (reimplemented here rather than shared across the crate boundary: that
/// crate's hash is private, and the project's own precedent — see
/// `nexus_inventory::ItemRarityTier` mirroring `nexus_equipment`'s rather
/// than depending on it — is to reimplement a small shared shape at a
/// crate boundary rather than widen either crate's dependency surface for
/// it).
fn hash_u64(mut x: u64) -> u64 {
    x = (x ^ (x >> 30)).wrapping_mul(0xBF58_476D_1CE4_E5B9);
    x = (x ^ (x >> 27)).wrapping_mul(0x94D0_49BB_1331_11EB);
    x ^ (x >> 31)
}

/// `seed` folded into a `0.0..1.0` float — the drop-chance coin flip.
/// XORs in a fixed non-zero salt before hashing (same construction as
/// `itemization::roll_unit`'s own salt) so `seed == 0` — which every
/// realm's very first roll uses, since [`crate::RealmState`]'s counter
/// starts at 0 — doesn't degenerate to `hash_u64(0) == 0`, which this
/// hash's all-XOR-then-multiply construction would otherwise produce.
pub(crate) fn roll_unit(seed: u64) -> f32 {
    (hash_u64(seed ^ 0x9E37_79B9_7F4A_7C15) >> 11) as f32 / (1u64 << 53) as f32
}

#[cfg(test)]
mod tests {
    use super::*;
    use nexus_equipment::itemization::TierWeights;

    fn entry(drop_chance: f32) -> LootTableEntry {
        LootTableEntry {
            drop_chance,
            item_instance_id: 9001,
            weights: TierWeights::new(vec![(nexus_equipment::ItemRarityTier::Rare, 1.0)]).unwrap(),
            kind: LootItemKind::Weapon {
                slot_type: ModSlotType::Barrel,
                candidates: Vec::new(),
            },
        }
    }

    #[test]
    fn a_table_with_unique_ids_builds() {
        let table = LootTable::build(vec![
            ("a".to_string(), entry(1.0)),
            ("b".to_string(), entry(0.5)),
        ])
        .unwrap();
        assert_eq!(table.len(), 2);
        assert!(table.get("a").is_some());
        assert!(table.get("missing").is_none());
    }

    #[test]
    fn a_duplicate_table_id_is_rejected() {
        assert_eq!(
            LootTable::build(vec![
                ("a".to_string(), entry(1.0)),
                ("a".to_string(), entry(0.5))
            ])
            .unwrap_err(),
            LootTableError::DuplicateTable("a".to_string())
        );
    }

    #[test]
    fn an_out_of_range_drop_chance_is_rejected() {
        assert_eq!(
            LootTable::build(vec![("a".to_string(), entry(1.5))]).unwrap_err(),
            LootTableError::BadDropChance("a".to_string(), 1.5)
        );
        assert_eq!(
            LootTable::build(vec![("a".to_string(), entry(-0.1))]).unwrap_err(),
            LootTableError::BadDropChance("a".to_string(), -0.1)
        );
    }

    #[test]
    fn roll_unit_is_deterministic_and_stays_in_range() {
        for seed in 0..1000u64 {
            let v = roll_unit(seed);
            assert!((0.0..1.0).contains(&v), "seed {seed} produced {v}");
            assert_eq!(v, roll_unit(seed), "not deterministic for seed {seed}");
        }
    }

    #[test]
    fn seed_zero_does_not_degenerate_to_zero() {
        // A realm's loot-roll counter starts at 0, and a 0.0 drop_chance
        // entry must still reject that first roll — regression for the
        // hash's own `hash_u64(0) == 0` degeneracy.
        assert_ne!(roll_unit(0), 0.0);
    }
}
