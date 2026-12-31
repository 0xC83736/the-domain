# ADR-028: Stealth & detection scaffold in `nexus_combat`

## Status
Accepted (engineering scaffold: components + the detection chokepoint,
all pure/stateless and fully unit-tested; network wiring and
per-player-equipment-derived inputs are explicitly deferred — see
Context).

## Context
`stealth-detection-system.md` was design-only, listed in
`implementation-roadmap.md` as "designed, not yet scaffolded." Unlike the
Cinderreach terrain/texture work, nothing about this doc's first slice
needs a live Unreal Editor session: `DetectionProfile`/`StealthProfile`
are plain components (no new crate — the doc's own §6 places them in
`nexus_combat`, alongside `EnemyDef`'s existing data), and
`resolve_detection_check` is pure, stateless Rust, exactly like
`resist_for` or `validate_hit` already are in this crate. This made it
the strongest next item to progress while the Cinderreach FFI/UE5 wiring
stays correctly blocked (ADR-027).

**A real formula bug found and fixed along the way.** The design doc's
§5 pseudocode reads `detected = (distance * effective_visibility) <=
effective_radius`, but its own prose on the same line contradicts that:
"cheaper visibility pushes the detection threshold closer" describes a
stealthy target being safe except at close range, which requires
`distance <= radius * visibility` (low visibility shrinks the safe
threshold), not `distance <= radius / visibility` (what the literal
formula as written actually produces — low visibility would *extend* the
safe distance, the opposite of stealth). Implemented the corrected
version; see `stealth.rs`'s module doc comment for the full derivation.
This is the same class of thing PR #77 found in
`nexus_worldgen::generate_ore_deposits` — a doc's own prose and its
formula disagreeing, caught by actually implementing and testing it
rather than transcribing the pseudocode verbatim.

## Decision
**`nexus_combat::stealth`** (new module, no new crate):

- `VisionModifierKind { None, Thermal, NightVision }` — the shared hook
  weapon-doc §3.2's Sight mod and armor-doc §8's Visor/Optic mod both
  resolve through (design doc §1). `NightVision` is a documented no-op
  for now: there's no `environment_stealth_mult` term to negate until
  `nexus_world` exposes lighting data (doc §8's own open decision).
- `DetectionProfile { base_detection_radius, sight_cone_angle,
  vision_modifier }` and `StealthProfile { movement_stealth_mult,
  equipment_stealth_mult, temporary_override, noise_spike }` — the
  latter's `noise_spike` field is this implementation's addition: the
  design doc describes the post-fire noise spike (§3) as feeding into
  `equipment_stealth_mult`'s calculation, but a flat override/product
  pair can't represent a *temporary increase* layered on top of either
  without a third slot, so `noise_spike` is that third slot, multiplying
  in on top of whichever of the product or the override currently
  applies.
- `resolve_detection_check(observer, observer_pos, observer_forward,
  target, target_pos, current_tick) -> bool` — the chokepoint: a facing-
  cone gate, then the corrected visibility/radius comparison, with
  `Thermal` bypassing `equipment_stealth_mult` and an active
  `temporary_override` alike (both are equipment/ability-sourced visual
  concealment; a heat signature doesn't care about either) while still
  reading `movement_stealth_mult` (a heat signature doesn't crouch away).
- `detection_profile_for_enemy(table, enemy_id)` — the thin bridge the
  doc's §5 closing note calls for: `combat-npc-encounter-system.md`'s
  flat `EnemyDef::aggro_range_cm` becomes `base_detection_radius` without
  a second field to author.
- `WeaponStatBlock::noise_emission` (`nexus_equipment`) + a matching
  `WeaponStatField::NoiseEmission` mod-delta variant — the doc's §3 "a
  `Suppressor` mod adds a `noise_emission_delta`... one more
  `stat_deltas` entry on an existing `WeaponModDef`" literally, no new
  mod shape.

## Testing
10 new tests in `nexus_combat::stealth`, covering: plain radius
detection; combined movement+equipment stealth shrinking the threshold;
the sight-cone facing gate (and that an omnidirectional observer ignores
facing entirely); the temporary override replacing rather than
multiplying into the product, and falling back correctly once expired;
the noise spike temporarily extending detection range and then expiring;
Thermal bypassing equipment/override stealth but not movement stealth;
and `detection_profile_for_enemy`'s bridge from `EnemyDef`. `cargo test
--workspace` is green (all pre-existing crates unaffected); `cargo
clippy -p nexus_combat -p nexus_equipment --all-targets` has no new
warnings.

## Alternatives considered
- **Transcribing the design doc's detection formula exactly as written.**
  Rejected — see Context: the literal formula contradicts the same
  sentence's own prose and every other place the doc describes stealth
  (lower visibility = harder to detect). Implementing it as written
  would have shipped a chokepoint where firing a gun made you *harder*
  to find and crouching made you *easier*.
- **A new crate for stealth/detection.** Rejected per the design doc's
  own §6: these components sit on entities `nexus_combat` already owns,
  and the chokepoint needs nothing `nexus_combat` doesn't already
  depend on.
- **Deriving `vision_modifier`/`equipment_stealth_mult` from real
  equipped-item state in this pass.** Rejected: there is no per-player
  `EquipmentComponent` store anywhere in this codebase yet
  (`implementation-roadmap.md` names this gap repeatedly) — building one
  is its own, larger, unrelated piece of work. Both fields are plain
  data a caller sets for now, the same way `EnemyDef`'s stats are
  authored content rather than derived from a live equip state.
- **Wiring NPC aggro (`combat-npc-encounter-system.md` §3's
  Idle/Patrol→Aggro transition) to this chokepoint in the same pass.**
  Rejected for scope: that's `nexus_server`'s job (no NPC AI tick loop
  exists there yet to call it from), a separate, server-side follow-on
  once this engineering half is in place — same two-step split the
  project already uses repeatedly (e.g. `nexus_worldgen::population`
  then its `nexus_server` wiring, PRs #65/#66).
