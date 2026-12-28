//! Placed, real-world chests: what `nexus_inventory::DropSource::ChestOpen`
//! has been a tag for since that crate's own doc comment named it —
//! "metadata only, never branched on by this crate's own logic" — with
//! nothing anywhere actually placing a chest in a realm or letting a
//! client ask to open one.
//!
//! A chest here is a fixed world position plus which [`crate::loot`] table
//! it rolls — reusing `loot::LootTable`'s content and `RealmState`'s own
//! `roll_loot_drop` (PR #74) wholesale, rather than inventing a second
//! rolling path: a chest and a kill differ only in *what triggers* the
//! roll, not in how the roll itself works.
//!
//! [`ChestTable`] starts empty, same "content, not engineering" discipline
//! as `loot::LootTable`/`nexus_combat::EnemyTable`/`nexus_claims::OreTable`:
//! real chest placements (where, and what loot table each rolls) are
//! content to author, not decided here. Install them with
//! `RealmState::with_chests`.
//!
//! # What this doesn't do
//!
//! A chest opens once, ever — there is no respawn timer. Two players who
//! both reach an unopened chest in the same tick race for the one roll
//! (whichever `Request::OpenChest` the server processes first wins; the
//! loser is refused as already-opened). There is no per-chest visual
//! state sent on realm entry either: a client that joins after a chest
//! was opened only learns that from `Notice::ChestOpened` if it was
//! connected to receive it, or from trying to open it itself and being
//! refused — the same gap `Notice::ClaimReleased`'s own precedent
//! (claims revealed only "on approach") already accepts elsewhere. All
//! three are real content/polish gaps, left for whoever authors real
//! chest placements to revisit once they're felt.

use serde::Deserialize;
use std::collections::HashMap;

/// One placed chest: where it is, and which loot table it rolls.
#[derive(Clone, Debug, PartialEq, Deserialize)]
pub struct ChestDef {
    pub pos: [f32; 3],
    pub loot_table_id: String,
}

#[derive(Debug, PartialEq, thiserror::Error)]
pub enum ChestTableError {
    #[error("chest id {0:?} is listed twice in the same table")]
    DuplicateChest(String),
}

/// A validated, static table of every chest a realm knows about — built
/// once, never mutated per-instance, same shape as
/// `crate::loot::LootTable`/`nexus_combat::EnemyTable`.
#[derive(Debug, Default)]
pub struct ChestTable {
    chests: HashMap<String, ChestDef>,
}

impl ChestTable {
    pub fn build(entries: Vec<(String, ChestDef)>) -> Result<Self, ChestTableError> {
        let mut chests = HashMap::with_capacity(entries.len());
        for (id, def) in entries {
            if chests.contains_key(&id) {
                return Err(ChestTableError::DuplicateChest(id));
            }
            chests.insert(id, def);
        }
        Ok(Self { chests })
    }

    pub fn get(&self, chest_id: &str) -> Option<&ChestDef> {
        self.chests.get(chest_id)
    }

    pub fn len(&self) -> usize {
        self.chests.len()
    }

    pub fn is_empty(&self) -> bool {
        self.chests.is_empty()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn def(pos: [f32; 3]) -> ChestDef {
        ChestDef {
            pos,
            loot_table_id: "wolf_common".to_string(),
        }
    }

    #[test]
    fn a_table_with_unique_ids_builds() {
        let table = ChestTable::build(vec![
            ("chest_a".to_string(), def([0.0, 0.0, 0.0])),
            ("chest_b".to_string(), def([100.0, 0.0, 0.0])),
        ])
        .unwrap();
        assert_eq!(table.len(), 2);
        assert!(table.get("chest_a").is_some());
        assert!(table.get("missing").is_none());
    }

    #[test]
    fn a_duplicate_chest_id_is_rejected() {
        assert_eq!(
            ChestTable::build(vec![
                ("chest_a".to_string(), def([0.0, 0.0, 0.0])),
                ("chest_a".to_string(), def([1.0, 0.0, 0.0])),
            ])
            .unwrap_err(),
            ChestTableError::DuplicateChest("chest_a".to_string())
        );
    }

    #[test]
    fn an_empty_table_is_empty() {
        let table = ChestTable::default();
        assert!(table.is_empty());
        assert_eq!(table.len(), 0);
        assert!(table.get("anything").is_none());
    }
}
