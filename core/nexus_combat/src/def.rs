//! NPC data: an `EnemyDef` table, not a bespoke class per monster — same
//! discipline as skill trees, quests and (eventually) weapons (design
//! doc §1/§2).

use crate::EnemyId;
use std::collections::HashMap;

/// Gates loot/XP scale, not AI complexity (design doc §2).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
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
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum BehaviorTier {
    Idle,
    Patrol,
    Aggro,
}

/// A damage type an attack carries and a resistance entry can key
/// against. `Elemental` takes a free-form kind string rather than a
/// closed enum because the concrete element list (`weapon-system.md`
/// §1) isn't built as a crate yet — mirrors how `nexus_quests::RewardBundle`
/// left out `standing` rather than invent a shape for a system that
/// doesn't exist to check it against.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum DamageType {
    Physical,
    Elemental(String),
}

/// Stands in for `weapon-system.md`/`armor-equipment-system.md`'s real
/// `ArmorStatBlock`/`WeaponStatBlock` types, which aren't implemented as
/// a crate yet. `mitigation` and `resistances` play the armor doc's
/// mitigation role; `damage`/`range_cm` play the weapon doc's damage-output
/// role — same field *roles* so that swapping in the real types later is a
/// type substitution, not a redesign (see ADR-020).
#[derive(Clone, Debug, PartialEq)]
pub struct EnemyStatBlock {
    pub max_health: f32,
    /// Flat fraction in `0.0..=1.0`, applied before resistances.
    pub mitigation: f32,
    pub resistances: Vec<(DamageType, f32)>,
}

/// One entry in the validated, static NPC table.
#[derive(Clone, Debug, PartialEq)]
pub struct EnemyDef {
    pub enemy_id: EnemyId,
    pub archetype: EnemyArchetype,
    pub tier: u8,
    pub stat_block: EnemyStatBlock,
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
}

#[cfg(test)]
mod tests {
    use super::*;

    fn grunt(id: EnemyId) -> EnemyDef {
        EnemyDef {
            enemy_id: id,
            archetype: EnemyArchetype::Grunt,
            tier: 1,
            stat_block: EnemyStatBlock {
                max_health: 100.0,
                mitigation: 0.1,
                resistances: vec![],
            },
            behavior: BehaviorTier::Aggro,
            aggro_range_cm: 1500.0,
            flees_below_health: None,
            loot_table_id: "wolf_common".to_string(),
            xp_award: 25,
            quest_kill_tags: vec!["wolf".to_string()],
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
}
