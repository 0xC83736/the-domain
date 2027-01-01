//! The damage-resolution and kill-resolution chokepoints (design doc §4/§5).
//! Nothing else is permitted to subtract from an NPC's health, decide a
//! hit landed, or despawn a kill — same chokepoint discipline as
//! `apply_transaction`/`request_unlock_node`/`request_turn_in`.

use crate::def::{DamageType, EnemyTable};
use crate::ledger::{CombatChain, CombatEvent};
use crate::{EnemyId, NpcInstanceId};
use nexus_equipment::ArmorStatBlock;
use nexus_progression::ProgressionStore;
use nexus_quests::{apply_xp_gain, QuestId, QuestStore};
use nexus_world::grid::ChunkCoord;
use std::collections::HashMap;

pub type PlayerId = u64;

#[derive(Debug, thiserror::Error, PartialEq)]
pub enum CombatError {
    #[error("NPC instance {0} doesn't exist (already dead, or never spawned)")]
    NpcNotFound(NpcInstanceId),
    #[error("enemy definition {0} doesn't exist in this table")]
    EnemyDefMissing(EnemyId),
    #[error("attacker and target are farther apart than the weapon's range")]
    HitOutOfRange,
}

/// Minimal stand-in for the real server-side hit validation
/// `weapon-system.md` §4 describes ("re-derives it from authoritative
/// positions"). This checks straight-line distance against the weapon's
/// range; it is not a raycast/sweep and doesn't yet consult
/// `nexus_net`'s movement-reconciliation data (no concrete `Realm` impl
/// exists yet to supply it from — see ADR-020). Positions are world cm,
/// matching `nexus_net::MoveState::pos`'s units, so wiring the real thing
/// in later is a data-source swap, not a reshape.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct HitContext {
    pub attacker_pos: [f32; 3],
    pub target_pos: [f32; 3],
}

/// Groups the one weapon-derived input `resolve_damage_event` needs
/// (damage, range, damage type) into one value — not the whole real
/// `nexus_equipment::WeaponStatBlock` (ADR-022), because hit resolution
/// only ever reads three of its fields; the rest (`attack_speed`,
/// `stamina_or_resource_cost`, `stability`, `handling`) belong to a
/// client-feel/cast-economy layer this chokepoint has no business
/// touching. [`WeaponHit::from_stats`] builds one from a real resolved
/// `WeaponStatBlock`, so a caller holding one never has to pick the
/// three fields apart by hand.
#[derive(Clone, Debug, PartialEq)]
pub struct WeaponHit {
    pub damage: f32,
    pub range_cm: f32,
    pub damage_type: DamageType,
}

impl WeaponHit {
    /// Projects a resolved `nexus_equipment::WeaponStatBlock` (the output
    /// of `nexus_equipment::resolve_weapon_stats`) down to the three
    /// fields this chokepoint needs. `range` is assumed to already be in
    /// world-cm, matching `range_cm`'s own units.
    pub fn from_stats(stats: &nexus_equipment::WeaponStatBlock) -> Self {
        Self {
            damage: stats.damage,
            range_cm: stats.range,
            damage_type: stats.damage_type,
        }
    }
}

/// Horizontal distance only (ADR-037). An NPC's stored height is not
/// where it stands: worldgen spawns every NPC at its area's flat
/// `bounds.height`, and in a realm whose ground is generated client-side
/// (Cinderreach) the server has no terrain to put it on. The client
/// stands the NPC on its own ground, so a player next to it can be
/// metres below or above the stored height. Measuring that gap would
/// refuse every melee hit. Vertical reach is left to the client's own
/// trace against the NPC it shows, like the rest of the hit.
fn validate_hit(hit: &HitContext, weapon_range_cm: f32) -> bool {
    let dx = hit.target_pos[0] - hit.attacker_pos[0];
    let dy = hit.target_pos[1] - hit.attacker_pos[1];
    dx * dx + dy * dy <= weapon_range_cm * weapon_range_cm
}

/// The one place a `DamageType` is mapped onto its matching
/// `ArmorStatBlock` resist field (ADR-022). `True` damage — a concept
/// several game systems want for "ignores armor" effects, not named in
/// either design doc but a common enough convention to carry here —
/// always resolves to zero resist; everything else reads the named
/// physical or elemental field it shares a name with.
pub(crate) fn resist_for(armor: &ArmorStatBlock, damage_type: DamageType) -> f32 {
    match damage_type {
        DamageType::Slash => armor.physical_resist_slash,
        DamageType::Pierce => armor.physical_resist_pierce,
        DamageType::Blunt => armor.physical_resist_blunt,
        DamageType::Fire => armor.elemental_resist_fire,
        DamageType::Frost => armor.elemental_resist_frost,
        DamageType::Shock => armor.elemental_resist_shock,
        DamageType::Arcane => armor.elemental_resist_arcane,
        DamageType::Radiation => armor.elemental_resist_radiation,
        DamageType::True => 0.0,
    }
}

/// One live, spawned NPC. `instance_id` is distinct from `enemy_id` (the
/// table entry it was spawned from) — many wolves can share one
/// `EnemyDef`.
#[derive(Clone, Debug, PartialEq)]
pub struct NpcInstance {
    pub instance_id: NpcInstanceId,
    pub enemy_id: EnemyId,
    /// Which streamed chunk this spawn is anchored to, so it
    /// despawns/stops-simulating with its chunk like any other
    /// streaming-dependent entity (design doc §7). Also what a cell's
    /// density-cap bookkeeping (owned elsewhere — see
    /// [`crate::def::EnemyArchetype::density_cap_weight`]) would key on.
    pub chunk: ChunkCoord,
    pub pos: [f32; 3],
    pub health: f32,
}

#[derive(Debug)]
pub struct DamageReceipt {
    pub damage_dealt: f32,
    pub target_health_remaining: f32,
    /// `Some` exactly when this hit killed the target.
    pub kill: Option<KillReceipt>,
}

#[derive(Debug)]
pub struct KillReceipt {
    pub target: NpcInstanceId,
    pub enemy_id: EnemyId,
    pub xp_awarded: u64,
    pub levels_gained: u32,
    /// The id of the loot table to roll — rolling it (and spawning the
    /// resulting pickups) is `inventory-loot-bank-system.md`'s pipeline,
    /// which isn't a crate yet; this crate only carries the id through
    /// (design doc §5 step 1, see ADR-020).
    pub loot_table_id: String,
    /// Every `(quest, objective_index)` pair this kill's
    /// `report_kill_progress` calls actually touched for `attacker` —
    /// lets a caller (namely `nexus_server`) fan the same progress out
    /// to the attacker's party via `nexus_social::SocialStore::share_objective_progress`
    /// without re-deriving which quest/objective the kill fed. Empty for
    /// a kill that didn't advance anything.
    pub quest_progress: Vec<(QuestId, usize)>,
}

/// Every spawned NPC, the validated enemy table, and this crate's own
/// combat-event chain.
pub struct CombatStore {
    enemies: EnemyTable,
    instances: HashMap<NpcInstanceId, NpcInstance>,
    next_instance_id: NpcInstanceId,
    chain: CombatChain,
}

impl CombatStore {
    pub fn new(enemies: EnemyTable) -> Self {
        Self {
            enemies,
            instances: HashMap::new(),
            next_instance_id: 1,
            chain: CombatChain::new(),
        }
    }

    pub fn enemies(&self) -> &EnemyTable {
        &self.enemies
    }

    pub fn history(&self) -> &[CombatEvent] {
        self.chain.history()
    }

    pub fn instance(&self, id: NpcInstanceId) -> Option<&NpcInstance> {
        self.instances.get(&id)
    }

    pub fn instance_count(&self) -> usize {
        self.instances.len()
    }

    /// Every spawned NPC instance — the read `nexus_server`'s AOI-scoped
    /// aggro check (ADR-029) needs to scan instances near a moved
    /// player without a second, duplicate index of its own. No ordering
    /// guarantee, same as `HashMap::values`.
    pub fn instances(&self) -> impl Iterator<Item = &NpcInstance> {
        self.instances.values()
    }

    /// Moves a live instance (its AI walking, ADR-039), re-anchoring it to
    /// `chunk`. Returns false if there is no such instance.
    pub fn move_npc(&mut self, id: NpcInstanceId, pos: [f32; 3], chunk: ChunkCoord) -> bool {
        match self.instances.get_mut(&id) {
            Some(npc) => {
                npc.pos = pos;
                npc.chunk = chunk;
                true
            }
            None => false,
        }
    }

    /// Heals a live instance back to its table's full health (an enemy
    /// that gave up a chase, ADR-039). Returns false if there is no such
    /// instance.
    pub fn restore_npc_health(&mut self, id: NpcInstanceId) -> bool {
        let Some(npc) = self.instances.get_mut(&id) else {
            return false;
        };
        if let Some(def) = self.enemies.get(npc.enemy_id) {
            npc.health = def.max_health;
        }
        true
    }

    /// Not a chokepoint in the same sense as damage/kill resolution —
    /// spawn-density *enforcement* belongs to the shared spatial
    /// partition (design doc §4, "Spawn density"), which this crate
    /// doesn't depend on. The caller is expected to have already
    /// checked `enemy.archetype.density_cap_weight()` against that
    /// system's budget for `chunk` before calling this.
    pub fn spawn_npc(
        &mut self,
        enemy_id: EnemyId,
        chunk: ChunkCoord,
        pos: [f32; 3],
    ) -> Result<NpcInstanceId, CombatError> {
        let def = self
            .enemies
            .get(enemy_id)
            .ok_or(CombatError::EnemyDefMissing(enemy_id))?;
        let instance_id = self.next_instance_id;
        self.next_instance_id += 1;
        self.instances.insert(
            instance_id,
            NpcInstance {
                instance_id,
                enemy_id,
                chunk,
                pos,
                health: def.max_health,
            },
        );
        Ok(instance_id)
    }

    /// Chokepoint 1 (design doc §4): validates the hit, mitigates
    /// damage through the target's `ArmorStatBlock` (ADR-022), subtracts
    /// health, and — if this hit was lethal — immediately calls through
    /// to [`Self::resolve_kill`] as one atomic step, same as the design
    /// doc specifies.
    pub fn resolve_damage_event(
        &mut self,
        quests: &mut QuestStore,
        progression: &mut ProgressionStore,
        attacker: PlayerId,
        target: NpcInstanceId,
        weapon: WeaponHit,
        hit: HitContext,
    ) -> Result<DamageReceipt, CombatError> {
        if !validate_hit(&hit, weapon.range_cm) {
            return Err(CombatError::HitOutOfRange);
        }

        let def = {
            let instance = self
                .instances
                .get(&target)
                .ok_or(CombatError::NpcNotFound(target))?;
            self.enemies
                .get(instance.enemy_id)
                .ok_or(CombatError::EnemyDefMissing(instance.enemy_id))?
                .clone()
        };

        let resist = resist_for(&def.armor, weapon.damage_type);
        let mitigated = (weapon.damage * (1.0 - resist.clamp(0.0, 1.0))).max(0.0);

        let new_health = {
            let instance = self
                .instances
                .get_mut(&target)
                .ok_or(CombatError::NpcNotFound(target))?;
            instance.health -= mitigated;
            instance.health
        };

        self.chain.append(CombatEvent::damage(
            attacker,
            target,
            mitigated,
            new_health.max(0.0),
        ));

        let kill = if new_health <= 0.0 {
            Some(self.resolve_kill(quests, progression, attacker, target)?)
        } else {
            None
        };

        Ok(DamageReceipt {
            damage_dealt: mitigated,
            target_health_remaining: new_health.max(0.0),
            kill,
        })
    }

    /// Chokepoint 2 (design doc §5), the join point: one kill, three
    /// already-specified downstream calls (loot id passthrough, XP via
    /// `nexus_quests::apply_xp_gain`, quest progress via
    /// `nexus_quests::QuestStore::report_kill_progress`), logged once.
    /// Despawns the NPC; respawn timers are an open decision (design
    /// doc §9) this crate doesn't implement yet.
    pub fn resolve_kill(
        &mut self,
        quests: &mut QuestStore,
        progression: &mut ProgressionStore,
        attacker: PlayerId,
        target: NpcInstanceId,
    ) -> Result<KillReceipt, CombatError> {
        let instance = self
            .instances
            .remove(&target)
            .ok_or(CombatError::NpcNotFound(target))?;
        let def = self
            .enemies
            .get(instance.enemy_id)
            .ok_or(CombatError::EnemyDefMissing(instance.enemy_id))?
            .clone();

        let xp_outcome = apply_xp_gain(progression, quests.level_table(), attacker, def.xp_award);

        let mut quest_progress: Vec<(QuestId, usize)> = Vec::new();
        for tag in &def.quest_kill_tags {
            quest_progress.extend(quests.report_kill_progress(attacker, tag, 1));
        }

        self.chain.append(CombatEvent::kill(
            attacker,
            target,
            def.enemy_id,
            def.xp_award,
            xp_outcome.levels_gained,
        ));

        Ok(KillReceipt {
            target,
            enemy_id: def.enemy_id,
            xp_awarded: def.xp_award,
            levels_gained: xp_outcome.levels_gained,
            loot_table_id: def.loot_table_id,
            quest_progress,
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::def::{BehaviorTier, EnemyArchetype, EnemyDef};
    use nexus_economy::Ledger;
    use nexus_equipment::ArmorStatBlock;
    use nexus_progression::SkillTreeTable;
    use nexus_quests::{
        LevelTable, ObjectiveDef, QuestDef, QuestGiverRef, QuestTable, RepeatRule, RewardBundle,
    };

    fn unarmored() -> ArmorStatBlock {
        ArmorStatBlock {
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

    fn wolf(id: EnemyId, armor: ArmorStatBlock) -> EnemyDef {
        EnemyDef {
            enemy_id: id,
            archetype: EnemyArchetype::Grunt,
            tier: 1,
            max_health: 50.0,
            armor,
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

    fn harness(enemy: EnemyDef) -> (CombatStore, QuestStore, Ledger, ProgressionStore) {
        let combat = CombatStore::new(EnemyTable::build(vec![enemy]).unwrap());
        let quests = QuestStore::new(
            QuestTable::build(vec![]).unwrap(),
            LevelTable::new(1).with_threshold(1_000_000),
        );
        let economy = Ledger::new();
        let progression = ProgressionStore::new(SkillTreeTable::build(vec![]).unwrap());
        (combat, quests, economy, progression)
    }

    fn adjacent_hit() -> HitContext {
        HitContext {
            attacker_pos: [0.0, 0.0, 0.0],
            target_pos: [100.0, 0.0, 0.0],
        }
    }

    #[test]
    fn a_hit_within_range_mitigates_damage_by_the_target_s_block() {
        let (mut combat, mut quests, _economy, mut progression) = harness(wolf(
            1,
            ArmorStatBlock {
                physical_resist_slash: 0.5,
                ..unarmored()
            },
        ));
        let npc = combat
            .spawn_npc(1, ChunkCoord::default(), [100.0, 0.0, 0.0])
            .unwrap();

        let receipt = combat
            .resolve_damage_event(
                &mut quests,
                &mut progression,
                7,
                npc,
                WeaponHit {
                    damage: 20.0,
                    range_cm: 500.0,
                    damage_type: DamageType::Slash,
                },
                adjacent_hit(),
            )
            .unwrap();

        assert_eq!(receipt.damage_dealt, 10.0); // 20 * (1 - 0.5)
        assert_eq!(receipt.target_health_remaining, 40.0);
        assert!(receipt.kill.is_none());
    }

    #[test]
    fn a_hit_out_of_range_is_refused_and_deals_no_damage() {
        let (mut combat, mut quests, _economy, mut progression) = harness(wolf(1, unarmored()));
        let npc = combat
            .spawn_npc(1, ChunkCoord::default(), [100.0, 0.0, 0.0])
            .unwrap();

        let err = combat
            .resolve_damage_event(
                &mut quests,
                &mut progression,
                7,
                npc,
                WeaponHit {
                    damage: 20.0,
                    range_cm: 50.0, // shorter than the 100cm gap
                    damage_type: DamageType::Slash,
                },
                adjacent_hit(),
            )
            .unwrap_err();
        assert_eq!(err, CombatError::HitOutOfRange);
        assert_eq!(combat.instance(npc).unwrap().health, 50.0);
    }

    #[test]
    fn range_is_measured_horizontally_so_a_flat_spawn_height_doesnt_refuse_hits() {
        // ADR-037: worldgen NPCs sit at a flat stored height, but the
        // player stands on the client's ground far below (or above) it.
        let (mut combat, mut quests, _economy, mut progression) = harness(wolf(1, unarmored()));
        let npc = combat
            .spawn_npc(1, ChunkCoord::default(), [100.0, 0.0, 500.0])
            .unwrap();
        let hit = |range_cm| WeaponHit {
            damage: 20.0,
            range_cm,
            damage_type: DamageType::Slash,
        };
        let at_ground = HitContext {
            attacker_pos: [0.0, 0.0, 90.0],
            target_pos: [100.0, 0.0, 500.0],
        };
        // 100 cm apart on the ground, 410 cm apart in height: in reach.
        combat
            .resolve_damage_event(&mut quests, &mut progression, 7, npc, hit(150.0), at_ground)
            .unwrap();
        assert_eq!(combat.instance(npc).unwrap().health, 30.0);
        // Still refused when it's horizontally too far.
        let err = combat
            .resolve_damage_event(&mut quests, &mut progression, 7, npc, hit(50.0), at_ground)
            .unwrap_err();
        assert_eq!(err, CombatError::HitOutOfRange);
    }

    #[test]
    fn a_matching_elemental_resistance_further_reduces_damage() {
        let (mut combat, mut quests, _economy, mut progression) = harness(wolf(
            1,
            ArmorStatBlock {
                elemental_resist_fire: 0.25,
                ..unarmored()
            },
        ));
        let npc = combat
            .spawn_npc(1, ChunkCoord::default(), [100.0, 0.0, 0.0])
            .unwrap();

        let receipt = combat
            .resolve_damage_event(
                &mut quests,
                &mut progression,
                7,
                npc,
                WeaponHit {
                    damage: 40.0,
                    range_cm: 500.0,
                    damage_type: DamageType::Fire,
                },
                adjacent_hit(),
            )
            .unwrap();
        assert_eq!(receipt.damage_dealt, 30.0); // 40 * (1 - 0.25)
    }

    #[test]
    fn a_lethal_hit_kills_awards_xp_and_despawns_the_instance() {
        let (mut combat, mut quests, _economy, mut progression) = harness(wolf(1, unarmored()));
        let npc = combat
            .spawn_npc(1, ChunkCoord::default(), [100.0, 0.0, 0.0])
            .unwrap();

        let receipt = combat
            .resolve_damage_event(
                &mut quests,
                &mut progression,
                7,
                npc,
                WeaponHit {
                    damage: 999.0,
                    range_cm: 500.0,
                    damage_type: DamageType::Slash,
                },
                adjacent_hit(),
            )
            .unwrap();

        let kill = receipt
            .kill
            .expect("999 damage should be lethal to a 50hp wolf");
        assert_eq!(kill.xp_awarded, 25);
        assert_eq!(kill.loot_table_id, "wolf_common");
        assert_eq!(progression.progression(7).xp, 25);
        assert!(combat.instance(npc).is_none());
        assert_eq!(combat.instance_count(), 0);
        assert_eq!(combat.history().len(), 2); // one Damage entry, one Kill entry
    }

    #[test]
    fn a_kill_advances_a_matching_active_quest_s_kill_count_objective() {
        let quest_table = QuestTable::build(vec![QuestDef {
            quest_id: 1,
            giver: QuestGiverRef::Board("concourse_board".to_string()),
            realm_scope: None,
            prerequisites: vec![],
            min_level: None,
            objectives: vec![ObjectiveDef::KillCount {
                target: "wolf".to_string(),
                count: 1,
            }],
            rewards: RewardBundle {
                xp: 10,
                shards: None,
                items: vec![],
                bonus_skill_points: 0,
                sets_flags: vec![],
            },
            repeatable: RepeatRule::Once,
            party_shareable: false,
        }])
        .unwrap();

        let mut combat = CombatStore::new(EnemyTable::build(vec![wolf(1, unarmored())]).unwrap());
        let mut quests = QuestStore::new(quest_table, LevelTable::new(1).with_threshold(1_000_000));
        let mut economy = Ledger::new();
        let mut progression = ProgressionStore::new(SkillTreeTable::build(vec![]).unwrap());

        quests.request_accept_quest(7, 1, 1, None, 0).unwrap();
        let npc = combat
            .spawn_npc(1, ChunkCoord::default(), [100.0, 0.0, 0.0])
            .unwrap();
        let receipt = combat
            .resolve_damage_event(
                &mut quests,
                &mut progression,
                7,
                npc,
                WeaponHit {
                    damage: 999.0,
                    range_cm: 500.0,
                    damage_type: DamageType::Slash,
                },
                adjacent_hit(),
            )
            .unwrap();

        // The kill receipt names exactly the (quest, objective_index) it
        // touched — what nexus_server needs to fan the same progress out
        // to the attacker's party, without re-walking the quest table.
        assert_eq!(receipt.kill.unwrap().quest_progress, vec![(1, 0)]);

        quests
            .request_turn_in(&mut economy, &mut progression, 7, 1, 0)
            .unwrap();
        assert!(quests.is_completed(7, 1));
    }

    #[test]
    fn a_kill_matching_no_quest_tag_reports_empty_quest_progress() {
        let (mut combat, mut quests, _economy, mut progression) = harness(wolf(1, unarmored()));
        let npc = combat
            .spawn_npc(1, ChunkCoord::default(), [100.0, 0.0, 0.0])
            .unwrap();
        let receipt = combat
            .resolve_damage_event(
                &mut quests,
                &mut progression,
                7,
                npc,
                WeaponHit {
                    damage: 999.0,
                    range_cm: 500.0,
                    damage_type: DamageType::Slash,
                },
                adjacent_hit(),
            )
            .unwrap();
        // Player 7 has no active quests at all, so even though the wolf
        // carries a "wolf" quest_kill_tag, there's nothing to advance —
        // the kill still resolves, it just has nothing to fan out.
        assert!(receipt.kill.unwrap().quest_progress.is_empty());
    }

    #[test]
    fn resolving_damage_against_an_unknown_instance_is_refused() {
        let (mut combat, mut quests, _economy, mut progression) = harness(wolf(1, unarmored()));
        let err = combat
            .resolve_damage_event(
                &mut quests,
                &mut progression,
                7,
                999,
                WeaponHit {
                    damage: 10.0,
                    range_cm: 500.0,
                    damage_type: DamageType::Slash,
                },
                adjacent_hit(),
            )
            .unwrap_err();
        assert_eq!(err, CombatError::NpcNotFound(999));
    }

    #[test]
    fn weapon_hit_from_stats_projects_only_the_three_fields_it_needs() {
        let stats = nexus_equipment::WeaponStatBlock {
            damage: 12.0,
            damage_type: DamageType::Pierce,
            attack_speed: 1.8,
            range: 4500.0,
            stamina_or_resource_cost: 0.0,
            stability: 0.7,
            handling: 0.65,
            noise_emission: 0.5,
        };
        let hit = WeaponHit::from_stats(&stats);
        assert_eq!(
            hit,
            WeaponHit {
                damage: 12.0,
                range_cm: 4500.0,
                damage_type: DamageType::Pierce,
            }
        );
    }

    #[test]
    fn a_weapon_hit_built_from_resolved_equipment_stats_resolves_damage_end_to_end() {
        let (mut combat, mut quests, _economy, mut progression) = harness(wolf(
            1,
            ArmorStatBlock {
                physical_resist_pierce: 0.2,
                ..unarmored()
            },
        ));
        let npc = combat
            .spawn_npc(1, ChunkCoord::default(), [100.0, 0.0, 0.0])
            .unwrap();

        let rifle = nexus_equipment::WeaponDef {
            weapon_id: 1,
            class: nexus_equipment::WeaponClass::RangedFirearm,
            era_tag: nexus_equipment::EraTag::Modern,
            base_stats: nexus_equipment::WeaponStatBlock {
                damage: 25.0,
                damage_type: DamageType::Pierce,
                attack_speed: 2.0,
                range: 6000.0,
                stamina_or_resource_cost: 0.0,
                stability: 0.6,
                handling: 0.7,
                noise_emission: 0.5,
            },
            slot_layout: vec![],
            archetype: "Rifle".to_string(),
        };
        let resolved = nexus_equipment::resolve_weapon_stats(&rifle, &[]).unwrap();

        let receipt = combat
            .resolve_damage_event(
                &mut quests,
                &mut progression,
                7,
                npc,
                WeaponHit::from_stats(&resolved),
                adjacent_hit(),
            )
            .unwrap();

        assert_eq!(receipt.damage_dealt, 20.0); // 25 * (1 - 0.2)
    }
}
