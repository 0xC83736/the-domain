//! The gathering catalog: what a placed flora node or creature actually
//! is, once `nexus_worldgen::harvest`'s opaque `node_id`/`creature_id`
//! placements are resolved against real content — the same split
//! `crate::loot`/`crate::chest` already draw for `loot_table_id`/placed
//! chests, and the one `gathering-harvesting-system.md` §7 calls for:
//! `nexus_worldgen` only ever produces opaque ids (see that crate's
//! `harvest` module doc), and this crate is where they mean something.
//!
//! Both [`ResourceNodeTable`] and [`CreatureTable`] start empty, same
//! "content, not engineering" discipline as every other static table in
//! this crate (`loot::LootTable`, `chest::ChestTable`,
//! `nexus_combat::EnemyTable`, `nexus_claims::OreTable`): real gathering
//! content — which nodes/creatures exist, what each drops, how long it
//! takes to respawn — is content to author, not decided here. Install
//! them with `RealmState::with_resource_nodes`/`RealmState::with_creatures`.

use serde::Deserialize;
use std::collections::HashMap;

/// Day or night, a realm's light-cycle phase — `verdance-realm-system.md`
/// §5's one new temporal idea on top of this catalog. Derived from
/// `RealmState::now_epoch()` by `RealmState::light_phase()`, never
/// client-declared, same server-authority discipline as every other
/// gated check in this module.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Deserialize)]
pub enum LightPhase {
    Day,
    Night,
}

/// One flora catalog entry: what harvesting it drops, and how long
/// until it's harvestable again. `tool_tier` mirrors the mining system's
/// own deferred tool-tier escalation (`mining-building-system.md`'s own
/// gap, `gathering-harvesting-system.md` §8) — accepted here so a future
/// `EquipmentComponent` store has somewhere to plug in, but nothing
/// checks it yet (see `RealmState`'s `request_harvest` handler doc
/// comment). `active_phase` is `verdance-realm-system.md` §5's
/// time-gating: `None` (the default) means active regardless of time —
/// every non-Verdance node stays unaffected — `Some(phase)` means a
/// harvest attempt is refused outside that phase, the target itself
/// never destroyed or recreated.
#[derive(Clone, Debug, PartialEq, Deserialize)]
pub struct ResourceNodeDef {
    pub loot_table_id: String,
    pub respawn_epochs: u64,
    #[serde(default)]
    pub tool_tier: Option<u8>,
    #[serde(default)]
    pub active_phase: Option<LightPhase>,
}

/// One creature catalog entry — [`ResourceNodeDef`]'s fauna sibling.
/// Deliberately not `nexus_combat::EnemyDef` reused with a flag: that
/// type carries combat-resolve semantics (`resolve_damage_event`, armor
/// mitigation, death/XP payout) a passive, non-lethal harvest target
/// shouldn't inherit by accident (`gathering-harvesting-system.md` §2).
/// `active_phase`: see [`ResourceNodeDef::active_phase`].
#[derive(Clone, Debug, PartialEq, Deserialize)]
pub struct CreatureDef {
    pub loot_table_id: String,
    pub respawn_epochs: u64,
    #[serde(default)]
    pub active_phase: Option<LightPhase>,
}

#[derive(Debug, PartialEq, thiserror::Error)]
pub enum HarvestCatalogError {
    #[error("resource node {0:?} is listed twice in the same catalog")]
    DuplicateNode(String),
    #[error("creature {0:?} is listed twice in the same catalog")]
    DuplicateCreature(String),
}

/// A validated, static table of every flora node id a realm's gathering
/// content knows about — built once, never mutated per-instance, same
/// shape as `crate::loot::LootTable`/`crate::chest::ChestTable`.
#[derive(Debug, Default)]
pub struct ResourceNodeTable {
    nodes: HashMap<String, ResourceNodeDef>,
}

impl ResourceNodeTable {
    pub fn build(entries: Vec<(String, ResourceNodeDef)>) -> Result<Self, HarvestCatalogError> {
        let mut nodes = HashMap::with_capacity(entries.len());
        for (id, def) in entries {
            if nodes.contains_key(&id) {
                return Err(HarvestCatalogError::DuplicateNode(id));
            }
            nodes.insert(id, def);
        }
        Ok(Self { nodes })
    }

    pub fn get(&self, node_id: &str) -> Option<&ResourceNodeDef> {
        self.nodes.get(node_id)
    }

    pub fn len(&self) -> usize {
        self.nodes.len()
    }

    pub fn is_empty(&self) -> bool {
        self.nodes.is_empty()
    }
}

/// [`ResourceNodeTable`]'s fauna sibling.
#[derive(Debug, Default)]
pub struct CreatureTable {
    creatures: HashMap<String, CreatureDef>,
}

impl CreatureTable {
    pub fn build(entries: Vec<(String, CreatureDef)>) -> Result<Self, HarvestCatalogError> {
        let mut creatures = HashMap::with_capacity(entries.len());
        for (id, def) in entries {
            if creatures.contains_key(&id) {
                return Err(HarvestCatalogError::DuplicateCreature(id));
            }
            creatures.insert(id, def);
        }
        Ok(Self { creatures })
    }

    pub fn get(&self, creature_id: &str) -> Option<&CreatureDef> {
        self.creatures.get(creature_id)
    }

    pub fn len(&self) -> usize {
        self.creatures.len()
    }

    pub fn is_empty(&self) -> bool {
        self.creatures.is_empty()
    }
}

/// Which catalog a placed [`HarvestInstance`] resolves against —
/// [`RealmState::request_harvest`] needs this to know whether to look the
/// instance's `catalog_id` up in [`ResourceNodeTable`] or [`CreatureTable`].
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum HarvestKind {
    Node,
    Creature,
}

/// One placed, harvestable instance in the world — a flora node or a
/// creature, from [`crate::RealmState::populate_harvest_nodes`]/
/// [`crate::RealmState::populate_harvest_creatures`]. `available_at_epoch`
/// is this instance's own respawn clock (`gathering-harvesting-system.md`
/// §5): a harvest attempt before `now_epoch` reaches it is refused, same
/// lazy "check on access, no background sweep" discipline
/// `nexus_claims::check_and_lapse` already set.
#[derive(Clone, Debug, PartialEq)]
pub struct HarvestInstance {
    pub kind: HarvestKind,
    pub catalog_id: String,
    pub pos: [f32; 3],
    pub available_at_epoch: u64,
}

#[cfg(test)]
mod tests {
    use super::*;

    fn node(loot_table_id: &str) -> ResourceNodeDef {
        ResourceNodeDef {
            loot_table_id: loot_table_id.to_string(),
            respawn_epochs: 10,
            tool_tier: None,
            active_phase: None,
        }
    }

    fn creature(loot_table_id: &str) -> CreatureDef {
        CreatureDef {
            loot_table_id: loot_table_id.to_string(),
            respawn_epochs: 20,
            active_phase: None,
        }
    }

    #[test]
    fn a_node_table_with_unique_ids_builds() {
        let table = ResourceNodeTable::build(vec![
            ("glowvine".to_string(), node("glowvine_common")),
            ("skyberry".to_string(), node("skyberry_common")),
        ])
        .unwrap();
        assert_eq!(table.len(), 2);
        assert!(table.get("glowvine").is_some());
        assert!(table.get("missing").is_none());
    }

    #[test]
    fn a_duplicate_node_id_is_rejected() {
        assert_eq!(
            ResourceNodeTable::build(vec![
                ("glowvine".to_string(), node("a")),
                ("glowvine".to_string(), node("b")),
            ])
            .unwrap_err(),
            HarvestCatalogError::DuplicateNode("glowvine".to_string())
        );
    }

    #[test]
    fn a_creature_table_with_unique_ids_builds() {
        let table = CreatureTable::build(vec![
            ("driftling".to_string(), creature("driftling_common")),
            ("skyfox".to_string(), creature("skyfox_common")),
        ])
        .unwrap();
        assert_eq!(table.len(), 2);
        assert!(table.get("driftling").is_some());
        assert!(table.get("missing").is_none());
    }

    #[test]
    fn a_duplicate_creature_id_is_rejected() {
        assert_eq!(
            CreatureTable::build(vec![
                ("driftling".to_string(), creature("a")),
                ("driftling".to_string(), creature("b")),
            ])
            .unwrap_err(),
            HarvestCatalogError::DuplicateCreature("driftling".to_string())
        );
    }

    #[test]
    fn empty_tables_are_empty() {
        assert!(ResourceNodeTable::default().is_empty());
        assert!(CreatureTable::default().is_empty());
    }
}
