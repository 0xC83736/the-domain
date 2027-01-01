//! NPC data: an `EnemyDef` table, not a bespoke class per monster — same
//! discipline as skill trees, quests and (eventually) weapons (design
//! doc §1/§2).

use crate::EnemyId;
use serde::Deserialize;
use std::collections::HashMap;

/// Gates loot/XP scale, not AI complexity (design doc §2).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Deserialize)]
pub enum EnemyArchetype {
    Grunt,
    Elite,
    MiniBoss,
    Boss,
}

impl EnemyArchetype {
    /// Spawn-density cap weight: a Boss counts heavier against a cell's
    /// shared density budget than a Grunt — "one more entity class
    /// against an existing budget, not a new cap to design" (design doc
    /// §4, "Spawn density"). This crate doesn't own that budget (it
    /// lives in the spatial-partition system `multiplayer-architecture.md`
    /// §5 already specifies); it only supplies the per-archetype weight
    /// that system's bookkeeping should charge.
    pub fn density_cap_weight(self) -> u32 {
        match self {
            EnemyArchetype::Grunt => 1,
            EnemyArchetype::Elite => 2,
            EnemyArchetype::MiniBoss => 4,
            EnemyArchetype::Boss => 8,
        }
    }
}

/// The four behavior tiers (design doc §3) — deliberately thin, not a
/// full utility-AI/behavior-tree design. `Flee-on-low-health` is
/// intentionally not a fifth tier here: it's `EnemyDef::flees_below_health`,
/// an orthogonal flag any tier can carry, per the doc's own framing
/// ("an optional flag ... not a separate tier").
#[derive(Clone, Copy, Debug, PartialEq, Eq, Deserialize)]
pub enum BehaviorTier {
    Idle,
    Patrol,
    Aggro,
}

/// The real damage-type enum, from `nexus_equipment` (ADR-022) — this
/// crate no longer defines its own. Re-exported from [`crate`] so
/// existing call sites spelling `nexus_combat::DamageType` keep working.
pub use nexus_equipment::DamageType;

/// One entry in the validated, static NPC table. `max_health` and `armor`
/// replace ADR-020's placeholder `EnemyStatBlock` — `armor` is the real
/// `nexus_equipment::ArmorStatBlock` (ADR-022): an NPC's defenses are
/// just armor, the same stat shape a player's equipped gear resolves to,
/// re-rolled or hand-authored per enemy rather than equipped piece by
/// piece. The old flat `mitigation: f32` layer is gone — `ArmorStatBlock`
/// has no single flat-mitigation field, only per-damage-type resists
/// (see [`crate::combat::resist_for`]).
#[derive(Clone, Debug, PartialEq, Deserialize)]
pub struct EnemyDef {
    pub enemy_id: EnemyId,
    pub archetype: EnemyArchetype,
    pub tier: u8,
    pub max_health: f32,
    pub armor: nexus_equipment::ArmorStatBlock,
    pub behavior: BehaviorTier,
    pub aggro_range_cm: f32,
    /// Health fraction (`0.0..=1.0`) below which this NPC flips to a
    /// flee path, regardless of `behavior` — `None` means it never
    /// flees (design doc §3).
    pub flees_below_health: Option<f32>,
    /// Points at `inventory-loot-bank-system.md`'s existing loot
    /// pipeline, which isn't a crate yet — this crate only carries the
    /// id through to [`crate::combat::KillReceipt`]; it doesn't roll
    /// the table itself (see ADR-020).
    pub loot_table_id: String,
    pub xp_award: u64,
    /// What a `KillCount` objective (`quest-experience-leveling-system.md`
    /// §3) matches against, via `nexus_quests::QuestStore::report_kill_progress`.
    pub quest_kill_tags: Vec<String>,
    /// A stable reference into the project's asset catalogue
    /// (`docs/assets/asset-catalogue.csv`) naming which catalogued model
    /// this enemy should render as — e.g. `"quaternius_easy_enemy_pack"`.
    /// Never sent over the wire (only `enemy_id` reaches a client, via
    /// `NpcSnapshot`, ADR-031); this is authoring metadata for whoever
    /// builds the UE5-side NPC actor/DataTable, the same role
    /// `loot_table_id`/`quest_kill_tags` already play for their own
    /// downstream systems. `None` means no asset has been selected yet
    /// (ADR-032).
    #[serde(default)]
    pub visual_asset: Option<String>,
    /// How this enemy moves and fights on its own (ADR-039). `None` (the
    /// default) keeps the older behaviour: it stands where it spawned and
    /// only aggroes when a player moves near it.
    #[serde(default)]
    pub ai: Option<EnemyAiDef>,
}

/// An enemy's chase-and-strike numbers (ADR-038's tuning, built in
/// ADR-039). The realm server runs them a few times a second: an idle
/// enemy that detects a player (its `aggro_range_cm`, line of sight
/// permitting) chases at `move_speed_cm_s`, strikes for `attack_damage`
/// every `attack_interval_s` while within `attack_range_cm`, and gives up
/// once it is `leash_cm` from where it spawned, walking back and healing
/// there. When it aggroes it calls the same kind of enemy within
/// `pack_alert_radius_cm` onto the same target.
#[derive(Clone, Debug, PartialEq, Deserialize)]
pub struct EnemyAiDef {
    pub move_speed_cm_s: f32,
    pub attack_range_cm: f32,
    pub attack_damage: f32,
    pub attack_interval_s: f32,
    pub leash_cm: f32,
    /// 0 (the default): a loner, never calls others.
    #[serde(default)]
    pub pack_alert_radius_cm: f32,
}

#[derive(Debug, PartialEq, Eq, thiserror::Error)]
pub enum NpcTableError {
    #[error("enemy {0} is listed twice in the same table")]
    DuplicateEnemy(EnemyId),
}

/// A validated, static table of every NPC definition the server knows
/// about — built once, never mutated per-instance (that's
/// [`crate::combat::NpcInstance`]'s job).
#[derive(Debug, Default)]
pub struct EnemyTable {
    enemies: HashMap<EnemyId, EnemyDef>,
}

impl EnemyTable {
    pub fn build(enemies: Vec<EnemyDef>) -> Result<Self, NpcTableError> {
        let mut table = HashMap::with_capacity(enemies.len());
        for def in enemies {
            if table.contains_key(&def.enemy_id) {
                return Err(NpcTableError::DuplicateEnemy(def.enemy_id));
            }
            table.insert(def.enemy_id, def);
        }
        Ok(Self { enemies: table })
    }

    pub fn get(&self, enemy: EnemyId) -> Option<&EnemyDef> {
        self.enemies.get(&enemy)
    }

    pub fn len(&self) -> usize {
        self.enemies.len()
    }

    pub fn is_empty(&self) -> bool {
        self.enemies.is_empty()
    }

    /// Every enemy id at exactly `tier` — the lookup a caller resolving
    /// a `nexus_worldgen::SpawnPlacement::tier` (an opaque `u8`, by that
    /// crate's own design) needs to turn it into a real `EnemyId` from
    /// this realm's table. Order is unspecified (iteration order of the
    /// backing map); a caller wanting a deterministic pick should sort
    /// or index into the result itself rather than relying on this
    /// order being stable.
    pub fn ids_at_tier(&self, tier: u8) -> Vec<EnemyId> {
        self.enemies
            .values()
            .filter(|def| def.tier == tier)
            .map(|def| def.enemy_id)
            .collect()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn unarmored() -> nexus_equipment::ArmorStatBlock {
        nexus_equipment::ArmorStatBlock {
            physical_resist_slash: 0.0,
            physical_resist_pierce: 0.0,
            physical_resist_blunt: 0.0,
            elemental_resist_fire: 0.0,
            elemental_resist_frost: 0.0,
            elemental_resist_shock: 0.0,
            elemental_resist_arcane: 0.0,
            elemental_resist_radiation: 0.0,
            env_protection_cold: 0.0,
            env_protection_heat: 0.0,
            env_protection_vacuum: 0.0,
            env_protection_toxin: 0.0,
            env_protection_radiation: 0.0,
            encumbrance: 0.0,
            mobility_mult: 1.0,
            stealth_mult: 1.0,
        }
    }

    fn grunt(id: EnemyId) -> EnemyDef {
        grunt_at_tier(id, 1)
    }

    fn grunt_at_tier(id: EnemyId, tier: u8) -> EnemyDef {
        EnemyDef {
            enemy_id: id,
            archetype: EnemyArchetype::Grunt,
            tier,
            max_health: 100.0,
            armor: nexus_equipment::ArmorStatBlock {
                physical_resist_slash: 0.1,
                ..unarmored()
            },
            behavior: BehaviorTier::Aggro,
            aggro_range_cm: 1500.0,
            flees_below_health: None,
            loot_table_id: "wolf_common".to_string(),
            xp_award: 25,
            quest_kill_tags: vec!["wolf".to_string()],
            visual_asset: None,
            ai: None,
        }
    }

    #[test]
    fn a_table_with_unique_ids_builds() {
        let table = EnemyTable::build(vec![grunt(1), grunt(2)]).unwrap();
        assert_eq!(table.len(), 2);
    }

    #[test]
    fn a_duplicate_enemy_id_is_rejected() {
        assert_eq!(
            EnemyTable::build(vec![grunt(1), grunt(1)]).unwrap_err(),
            NpcTableError::DuplicateEnemy(1)
        );
    }

    #[test]
    fn density_cap_weights_scale_with_archetype() {
        assert_eq!(EnemyArchetype::Grunt.density_cap_weight(), 1);
        assert_eq!(EnemyArchetype::Elite.density_cap_weight(), 2);
        assert_eq!(EnemyArchetype::MiniBoss.density_cap_weight(), 4);
        assert_eq!(EnemyArchetype::Boss.density_cap_weight(), 8);
    }

    #[test]
    fn ids_at_tier_returns_only_matching_enemies() {
        let table = EnemyTable::build(vec![
            grunt_at_tier(1, 1),
            grunt_at_tier(2, 1),
            grunt_at_tier(3, 2),
        ])
        .unwrap();
        let mut tier1 = table.ids_at_tier(1);
        tier1.sort();
        assert_eq!(tier1, vec![1, 2]);
        assert_eq!(table.ids_at_tier(2), vec![3]);
    }

    #[test]
    fn ids_at_tier_with_no_match_is_empty() {
        let table = EnemyTable::build(vec![grunt_at_tier(1, 1)]).unwrap();
        assert!(table.ids_at_tier(5).is_empty());
    }
}
