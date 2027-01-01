//! Detection and stealth (`stealth-detection-system.md`): `DetectionProfile`/
//! `StealthProfile` components and the one chokepoint that reads both,
//! [`resolve_detection_check`]. Extends this crate rather than adding a new
//! one — the doc's own §6: these components sit on the same entities that
//! already carry `EnemyStatBlock`/equipped-item components, and nothing
//! here needs a dependency `nexus_combat` doesn't already have.
//!
//! **A formula bug found and fixed while implementing this.** The design
//! doc's §5 pseudocode literally reads `detected = (distance *
//! effective_visibility) <= effective_radius`, but its own prose on the
//! same line says the opposite of what that produces: "cheaper visibility
//! pushes the detection threshold closer" (a stealthier target should be
//! safe except at close range), yet `distance * visibility <= radius`
//! rearranges to `distance <= radius / visibility` — for a *low*
//! (stealthy) visibility value that's a *larger* safe-distance threshold,
//! i.e. a stealthy target would be detectable from farther away than an
//! unstealthed one. That's backwards. The comparison actually implemented
//! below is `distance <= effective_radius * effective_visibility`, which
//! matches the doc's own prose and every other place `visibility_modifier`
//! is described (lower = stealthier = safe only up close; the post-fire
//! noise spike, which is supposed to make the shooter detectable from
//! farther away, only does so under this corrected version).
//!
//! What this builds: the detection formula itself, server-side, pure and
//! stateless (no new `*Store` — unlike `resolve_damage_event`, a detection
//! check has nothing to persist; it's a yes/no read of existing state).
//! What this doesn't build yet, named plainly (doc §8, and beyond it):
//! - **Ambient lighting as a stealth input** — doc §8's own open decision;
//!   `VisionModifierKind::NightVision` is wired into the formula below as a
//!   no-op placeholder for exactly that reason, not an oversight.
//! - **Deriving `DetectionProfile::vision_modifier` /
//!   `StealthProfile::equipment_stealth_mult` from a player's actually
//!   equipped items.** There's no per-player `EquipmentComponent` store
//!   anywhere in this codebase yet (`implementation-roadmap.md` names this
//!   gap repeatedly for `nexus_equipment`) — both fields are plain data a
//!   caller sets, same as `EnemyDef`'s stats are authored data rather than
//!   derived from a live equip state.
//! - **A network chokepoint calling this from `nexus_server`.** No
//!   `Request` variant exists for "am I detected" — NPC aggro
//!   (`combat-npc-encounter-system.md` §3's Idle/Patrol→Aggro transition)
//!   is the doc's named first caller, and wiring that transition is
//!   `nexus_server`'s job, not this crate's.

use crate::def::DamageType;
use crate::EnemyId;

/// The shared vision-modifier hook `weapon-system.md` §3.2's Sight mod and
/// `armor-equipment-system.md` §8's Visor/Optic mod both resolve through
/// (design doc §1's "same hook, designed twice" fix). `None` is the
/// default for an observer with no vision-enhancing gear equipped.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum VisionModifierKind {
    #[default]
    None,
    /// Reads heat signatures: sees through equipment/ability-sourced
    /// concealment (a cloak, a Relic stealth window) but not plain
    /// movement-based stealth (crouching emits the same heat either way)
    /// — see [`resolve_detection_check`]'s doc comment for exactly which
    /// term this zeroes.
    Thermal,
    /// Negates a darkness-based visibility penalty. Currently a
    /// documented no-op: §2's formula has no `environment_stealth_mult`
    /// term yet (doc §8 — deliberately deferred until `nexus_world`
    /// exposes lighting data), so there is nothing for this variant to
    /// negate until that term exists.
    NightVision,
}

/// On any entity that can detect — NPCs today (via [`crate::EnemyDef`]
/// content, resolved the same way `EnemyDef::armor`/`EnemyDef::max_health`
/// already are), players once PvP needs player-vs-player visibility
/// (design doc §1).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct DetectionProfile {
    pub base_detection_radius: f32,
    /// Full cone angle in radians; `0.0` means omnidirectional (no
    /// facing check at all), matching the doc's `sight_cone_angle`
    /// field description.
    pub sight_cone_angle: f32,
    pub vision_modifier: VisionModifierKind,
}

/// On any entity that can be detected. `visibility_modifier` (§2's
/// formula) is `movement_stealth_mult * equipment_stealth_mult`, with
/// `temporary_override` replacing that whole product (not multiplying
/// into it) while active, and `noise_spike` — this crate's addition for
/// §3's "firing briefly raises detectability" mechanic, which the design
/// doc describes as feeding into `equipment_stealth_mult`'s calculation
/// but which a flat override/product term can't represent as a *temporary
/// increase* without a third slot — multiplying in on top of either.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct StealthProfile {
    pub movement_stealth_mult: f32,
    pub equipment_stealth_mult: f32,
    /// `(flat visibility value, expiry tick)` — a Relic stealth/evasion
    /// ability window (design doc §4). `None` means no override active.
    pub temporary_override: Option<(f32, u64)>,
    /// `(visibility multiplier, expiry tick)` — the post-fire noise spike
    /// (§3), set by [`Self::trigger_fire_noise_spike`]. Always >= 1.0 by
    /// construction: firing a weapon can only ever make the shooter more
    /// detectable, never less.
    pub noise_spike: Option<(f32, u64)>,
}

impl StealthProfile {
    /// An entity with no active stealth modifiers at all — full
    /// visibility, no override, no noise spike. The natural starting
    /// point for an NPC (which has no equipment-stealth or Relic-ability
    /// concept yet) or a player with nothing currently affecting them.
    pub const UNSTEALTHED: Self = Self {
        movement_stealth_mult: 1.0,
        equipment_stealth_mult: 1.0,
        temporary_override: None,
        noise_spike: None,
    };

    /// Resolves this profile's visibility multiplier at `current_tick` —
    /// smaller means stealthier (detected only from closer in, per
    /// [`resolve_detection_check`]'s corrected comparison — see this
    /// module's doc comment). `temporary_override` wins outright over
    /// everything else while it hasn't expired, same as design doc §2
    /// specifies; otherwise the movement/equipment product applies, with
    /// an unexpired noise spike multiplying on top.
    pub fn visibility_modifier(&self, current_tick: u64) -> f32 {
        if let Some((value, expiry_tick)) = self.temporary_override {
            if current_tick < expiry_tick {
                return value;
            }
        }
        let mut visibility = self.movement_stealth_mult * self.equipment_stealth_mult;
        if let Some((spike_mult, expiry_tick)) = self.noise_spike {
            if current_tick < expiry_tick {
                visibility *= spike_mult;
            }
        }
        visibility
    }

    /// Design doc §3: firing a weapon contributes a brief, time-boxed
    /// spike to the shooter's effective detectability, scaled by the
    /// weapon's resolved `noise_emission` (post-suppressor-mod deltas).
    /// Cheap and bounded — one field set at the moment of firing (the
    /// same moment `resolve_damage_event` already runs), not a travelling
    /// sound-propagation simulation (doc §7's performance guardrail).
    pub fn trigger_fire_noise_spike(
        &mut self,
        weapon_noise_emission: f32,
        current_tick: u64,
        window_ticks: u64,
    ) {
        let spike_mult = 1.0 + weapon_noise_emission.max(0.0);
        self.noise_spike = Some((spike_mult, current_tick + window_ticks));
    }

    /// Sets (or clears, with `duration_ticks: 0`) a Relic stealth/evasion
    /// window (design doc §4) at a near-zero visibility value — the
    /// economy doc's "temporary stealth/evasion" `RelicAbilityComponent`
    /// variant resolves through this one setter, same
    /// `ability_kind`/`cooldown`/`charges` shape every other Relic
    /// ability already uses there; this crate only owns what the window
    /// *does* to detection, not the ability-activation bookkeeping
    /// itself.
    pub fn activate_stealth_override(
        &mut self,
        visibility_value: f32,
        current_tick: u64,
        duration_ticks: u64,
    ) {
        self.temporary_override = Some((visibility_value, current_tick + duration_ticks));
    }
}

/// The one place this crate maps a `DamageType` onto whether `Thermal`
/// vision would plausibly reveal it as a heat signature — reserved for a
/// future refinement (e.g. a construct with no real heat signature);
/// every damage type behaves identically under Thermal today, so this
/// function exists only so a future distinction doesn't need to change
/// `resolve_detection_check`'s signature. Deliberately unused by
/// `resolve_detection_check` itself for v1 — kept here, not deleted, as
/// the named extension point.
#[allow(dead_code)]
fn thermal_sees_through(_damage_type_hint: Option<DamageType>) -> bool {
    true
}

/// The chokepoint (design doc §5): is `target` detected by `observer`?
/// Both positions are world-cm, matching `HitContext`'s convention
/// elsewhere in this crate. `observer_forward` is the observer's facing
/// direction (need not be pre-normalized) — ignored when
/// `sight_cone_angle` is `0.0` (omnidirectional).
///
/// Resolution order:
/// 1. **Facing gate.** A non-omnidirectional observer with `target`
///    outside its sight cone never detects it, regardless of distance or
///    stealth — independent of everything below.
/// 2. **Effective visibility.** Ordinarily `target`'s full
///    [`StealthProfile::visibility_modifier`]. Under `Thermal` vision,
///    this crate's documented interpretation of doc §5 step 2 ("ignoring
///    a cloak that only blocks visual light") is that Thermal bypasses
///    every *equipment/ability-sourced* concealment term —
///    `equipment_stealth_mult` and an active `temporary_override` alike,
///    since a Relic stealth window is still a visual-concealment effect,
///    not a heat-signature one — leaving only `movement_stealth_mult`
///    (a heat signature doesn't care whether its source is crouching).
///    `NightVision` and `None` both use the full, unmodified formula:
///    `NightVision` has nothing to negate yet (see the module doc).
/// 3. **Comparison.** `distance <= effective_radius * effective_visibility`
///    — see this module's doc comment for why this, not the design doc's
///    literal (self-contradictory) formula: a stealthier (lower)
///    visibility value shrinks the effective detection range; a noisier
///    (higher) one, from `noise_spike` or simply no stealth at all,
///    extends it.
pub fn resolve_detection_check(
    observer: &DetectionProfile,
    observer_pos: [f32; 3],
    observer_forward: [f32; 3],
    target: &StealthProfile,
    target_pos: [f32; 3],
    current_tick: u64,
) -> bool {
    let delta = [
        target_pos[0] - observer_pos[0],
        target_pos[1] - observer_pos[1],
        target_pos[2] - observer_pos[2],
    ];
    let dist_sq = delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2];

    if observer.sight_cone_angle > 0.0 && dist_sq > 0.0 {
        let dist = dist_sq.sqrt();
        let to_target = [delta[0] / dist, delta[1] / dist, delta[2] / dist];
        let forward_len_sq = observer_forward[0] * observer_forward[0]
            + observer_forward[1] * observer_forward[1]
            + observer_forward[2] * observer_forward[2];
        if forward_len_sq > 0.0 {
            let forward_len = forward_len_sq.sqrt();
            let cos_angle = (observer_forward[0] * to_target[0]
                + observer_forward[1] * to_target[1]
                + observer_forward[2] * to_target[2])
                / forward_len;
            let angle = cos_angle.clamp(-1.0, 1.0).acos();
            if angle > observer.sight_cone_angle * 0.5 {
                return false;
            }
        }
    }

    let effective_visibility = match observer.vision_modifier {
        VisionModifierKind::Thermal => target.movement_stealth_mult,
        VisionModifierKind::NightVision | VisionModifierKind::None => {
            target.visibility_modifier(current_tick)
        }
    };

    dist_sq.sqrt() <= observer.base_detection_radius * effective_visibility
}

/// Builds a [`DetectionProfile`] from an [`EnemyId`]'s existing content —
/// a thin bridge so `combat-npc-encounter-system.md`'s flat
/// `aggro_range_cm` field (`EnemyDef`) becomes
/// `DetectionProfile.base_detection_radius` without a second place to
/// author it (design doc §5's closing note). Returns `None` if
/// `enemy_id` isn't in `table` — same `Option` convention
/// [`crate::EnemyTable::get`] already uses, left for the caller to turn
/// into a `CombatError` the way every other lookup here does.
pub fn detection_profile_for_enemy(
    table: &crate::EnemyTable,
    enemy_id: EnemyId,
) -> Option<DetectionProfile> {
    let def = table.get(enemy_id)?;
    Some(DetectionProfile {
        base_detection_radius: def.aggro_range_cm,
        sight_cone_angle: 0.0, // omnidirectional until a per-archetype cone is authored content
        vision_modifier: VisionModifierKind::None,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn observer(radius: f32) -> DetectionProfile {
        DetectionProfile {
            base_detection_radius: radius,
            sight_cone_angle: 0.0,
            vision_modifier: VisionModifierKind::None,
        }
    }

    #[test]
    fn unstealthed_target_is_detected_within_radius_not_beyond() {
        // visibility = 1.0, so the threshold is exactly the radius.
        let obs = observer(1000.0);
        let target = StealthProfile::UNSTEALTHED;
        assert!(resolve_detection_check(
            &obs,
            [0.0, 0.0, 0.0],
            [1.0, 0.0, 0.0],
            &target,
            [900.0, 0.0, 0.0],
            0,
        ));
        assert!(!resolve_detection_check(
            &obs,
            [0.0, 0.0, 0.0],
            [1.0, 0.0, 0.0],
            &target,
            [1100.0, 0.0, 0.0],
            0,
        ));
    }

    #[test]
    fn crouching_and_equipment_stealth_shrink_effective_radius() {
        // visibility = 0.5 * 0.5 = 0.25, radius 1000 -> threshold 250cm.
        let obs = observer(1000.0);
        let mut target = StealthProfile::UNSTEALTHED;
        target.movement_stealth_mult = 0.5; // crouching
        target.equipment_stealth_mult = 0.5; // cloak
        assert!(resolve_detection_check(
            &obs,
            [0.0, 0.0, 0.0],
            [1.0, 0.0, 0.0],
            &target,
            [200.0, 0.0, 0.0],
            0,
        ));
        assert!(!resolve_detection_check(
            &obs,
            [0.0, 0.0, 0.0],
            [1.0, 0.0, 0.0],
            &target,
            [300.0, 0.0, 0.0],
            0,
        ));
    }

    #[test]
    fn sight_cone_blocks_detection_outside_the_cone_regardless_of_stealth() {
        let obs = DetectionProfile {
            base_detection_radius: 1000.0,
            sight_cone_angle: std::f32::consts::FRAC_PI_2, // 90 degrees
            vision_modifier: VisionModifierKind::None,
        };
        let target = StealthProfile::UNSTEALTHED;
        // Directly behind the observer's facing -- well outside a 90 deg cone.
        assert!(!resolve_detection_check(
            &obs,
            [0.0, 0.0, 0.0],
            [1.0, 0.0, 0.0],
            &target,
            [-100.0, 0.0, 0.0],
            0,
        ));
        // Directly ahead -- inside the cone and in range.
        assert!(resolve_detection_check(
            &obs,
            [0.0, 0.0, 0.0],
            [1.0, 0.0, 0.0],
            &target,
            [100.0, 0.0, 0.0],
            0,
        ));
    }

    #[test]
    fn omnidirectional_observer_ignores_facing_entirely() {
        let obs = observer(1000.0); // sight_cone_angle: 0.0
        let target = StealthProfile::UNSTEALTHED;
        assert!(resolve_detection_check(
            &obs,
            [0.0, 0.0, 0.0],
            [1.0, 0.0, 0.0],
            &target,
            [-900.0, 0.0, 0.0], // behind the observer
            0,
        ));
    }

    #[test]
    fn temporary_override_replaces_the_product_not_multiplies_into_it() {
        // Product would be 0.1*0.1=0.01 (threshold 10cm); the override
        // (0.9) replaces it outright (threshold 900cm).
        let obs = observer(1000.0);
        let mut target = StealthProfile::UNSTEALTHED;
        target.movement_stealth_mult = 0.1;
        target.equipment_stealth_mult = 0.1;
        target.activate_stealth_override(0.9, 0, 100);
        assert!(resolve_detection_check(
            &obs,
            [0.0, 0.0, 0.0],
            [1.0, 0.0, 0.0],
            &target,
            [800.0, 0.0, 0.0],
            0,
        ));
    }

    #[test]
    fn expired_override_falls_back_to_the_product_formula() {
        let obs = observer(1000.0);
        let mut target = StealthProfile::UNSTEALTHED;
        target.movement_stealth_mult = 0.1;
        target.equipment_stealth_mult = 0.1;
        target.activate_stealth_override(0.9, 0, 100);
        // At tick 150 the override (expiry 100) has lapsed; the 0.01
        // product applies (threshold 10cm), undetectable at the same
        // 800cm that was detected above while the override was live.
        assert!(!resolve_detection_check(
            &obs,
            [0.0, 0.0, 0.0],
            [1.0, 0.0, 0.0],
            &target,
            [800.0, 0.0, 0.0],
            150,
        ));
    }

    #[test]
    fn noise_spike_temporarily_extends_detection_range_then_expires() {
        // Base visibility 0.1 (threshold 100cm); the spike (mult 10.0)
        // raises it to 1.0 (threshold 1000cm) for its window.
        let obs = observer(1000.0);
        let mut target = StealthProfile {
            equipment_stealth_mult: 0.1,
            ..StealthProfile::UNSTEALTHED
        };
        assert!(!resolve_detection_check(
            &obs,
            [0.0, 0.0, 0.0],
            [1.0, 0.0, 0.0],
            &target,
            [500.0, 0.0, 0.0],
            0,
        ));

        target.trigger_fire_noise_spike(9.0, 0, 50); // spike_mult = 1.0 + 9.0 = 10.0
        assert!(resolve_detection_check(
            &obs,
            [0.0, 0.0, 0.0],
            [1.0, 0.0, 0.0],
            &target,
            [500.0, 0.0, 0.0],
            0,
        ));

        // Past the spike's expiry (tick 50), back to the un-spiked threshold.
        assert!(!resolve_detection_check(
            &obs,
            [0.0, 0.0, 0.0],
            [1.0, 0.0, 0.0],
            &target,
            [500.0, 0.0, 0.0],
            60,
        ));
    }

    #[test]
    fn thermal_sees_through_equipment_and_override_stealth_but_not_crouching() {
        let obs = DetectionProfile {
            base_detection_radius: 1000.0,
            sight_cone_angle: 0.0,
            vision_modifier: VisionModifierKind::Thermal,
        };

        // Thermal ignores both equipment_stealth_mult and an active
        // override, leaving only movement_stealth_mult (1.0 here):
        // detected exactly like an unstealthed target (threshold 1000cm).
        let mut cloaked = StealthProfile::UNSTEALTHED;
        cloaked.equipment_stealth_mult = 0.01; // heavy cloak
        cloaked.activate_stealth_override(0.01, 0, 100); // Relic stealth window too
        assert!(resolve_detection_check(
            &obs,
            [0.0, 0.0, 0.0],
            [1.0, 0.0, 0.0],
            &cloaked,
            [900.0, 0.0, 0.0],
            0,
        ));

        // A heat signature doesn't crouch away -- Thermal still reads
        // movement_stealth_mult (0.1 here, threshold 100cm), proving it
        // isn't a blanket "detect everything" vision mode.
        let mut crouching = StealthProfile::UNSTEALTHED;
        crouching.movement_stealth_mult = 0.1;
        assert!(resolve_detection_check(
            &obs,
            [0.0, 0.0, 0.0],
            [1.0, 0.0, 0.0],
            &crouching,
            [50.0, 0.0, 0.0],
            0,
        ));
        assert!(!resolve_detection_check(
            &obs,
            [0.0, 0.0, 0.0],
            [1.0, 0.0, 0.0],
            &crouching,
            [150.0, 0.0, 0.0],
            0,
        ));
    }

    #[test]
    fn detection_profile_for_enemy_reads_aggro_range_as_the_radius() {
        use crate::def::{BehaviorTier, EnemyArchetype, EnemyDef, EnemyTable};
        use nexus_equipment::ArmorStatBlock;

        let def = EnemyDef {
            enemy_id: 1,
            archetype: EnemyArchetype::Grunt,
            tier: 1,
            max_health: 100.0,
            armor: ArmorStatBlock {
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
            },
            behavior: BehaviorTier::Aggro,
            aggro_range_cm: 1500.0,
            flees_below_health: None,
            loot_table_id: "test".into(),
            xp_award: 10,
            quest_kill_tags: vec![],
            visual_asset: None,
            ai: None,
        };
        let table = EnemyTable::build(vec![def]).unwrap();
        let profile = detection_profile_for_enemy(&table, 1).unwrap();
        assert_eq!(profile.base_detection_radius, 1500.0);
        assert_eq!(profile.vision_modifier, VisionModifierKind::None);
        assert!(detection_profile_for_enemy(&table, 999).is_none());
    }
}
