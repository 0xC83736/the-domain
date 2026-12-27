# ADR-022: Rewire `nexus_combat` onto `nexus_equipment`'s real types

## Status

Accepted. Follow-up to ADR-020 and ADR-021, closing the gap both of
those ADRs flagged as deliberately left open.

## Context

ADR-020 built `nexus_combat` before any weapon/armor crate existed, and
used local placeholder types — `EnemyStatBlock` (a flat `mitigation:
f32` plus a `Vec<(DamageType, f32)>` resistance list) and a bare
`DamageType` enum (`Physical` / `Elemental(String)`) — explicitly "same
field *roles*" as the real thing, so a later swap would be a type
substitution, not a redesign. ADR-021 then built `nexus_equipment`'s
real `ArmorStatBlock`/`WeaponStatBlock`/`DamageType`, but deliberately
left the `nexus_combat` rewire for a separate slice.

This ADR is that slice.

## Decision

- `nexus_combat` now depends on `nexus_equipment`.
- `nexus_combat::def::DamageType` is gone; the crate re-exports
  `nexus_equipment::DamageType` in its place (`pub use
  nexus_equipment::DamageType;` in `def.rs`), so existing call sites
  spelling `nexus_combat::DamageType` keep compiling unchanged.
- `EnemyDef.stat_block: EnemyStatBlock` is gone. `EnemyDef` now carries
  `max_health: f32` directly and `armor: nexus_equipment::ArmorStatBlock`
  — an NPC's defenses are just armor, the same stat shape a player's
  equipped gear resolves to (hand-authored per enemy here, rather than
  built up from equipped pieces, but the same type).
- The old flat `mitigation: f32` layer is gone outright.
  `ArmorStatBlock` has no single catch-all mitigation field, only
  per-damage-type resists, so there's nothing for it to map onto. A new
  free function, `combat::resist_for(armor, damage_type) -> f32`, is
  the one place a `DamageType` variant is mapped to its matching
  `ArmorStatBlock` field (`Slash`→`physical_resist_slash`,
  `Fire`→`elemental_resist_fire`, and so on). `DamageType::True` —
  not named in either design doc, but a common enough "ignores armor"
  convention worth carrying — always resolves to zero resist.
- `resolve_damage_event`'s mitigation math simplifies from two
  multiplied factors (flat mitigation × matching resist) to one:
  `damage * (1 - resist_for(armor, damage_type))`.
- `combat::WeaponHit` (the three-field bundle `resolve_damage_event`
  takes) is unchanged in shape, but its `damage_type` field is now
  `nexus_equipment::DamageType`. A new `WeaponHit::from_stats(&
  nexus_equipment::WeaponStatBlock) -> WeaponHit` projects a *resolved*
  weapon stat block (the output of `nexus_equipment::resolve_weapon_stats`)
  down to the three fields hit-resolution actually needs, so a caller
  holding one never has to pick fields apart by hand. The other four
  `WeaponStatBlock` fields (`attack_speed`, `stamina_or_resource_cost`,
  `stability`, `handling`) are left out on purpose — they belong to a
  client-feel/cast-economy layer this chokepoint has no business
  touching, not something this rewire should start consuming just
  because it's now reachable.
- `nexus_combat::lib` re-exports `nexus_equipment::{ArmorStatBlock,
  WeaponStatBlock}` directly, so a caller building an `EnemyDef` or
  calling `WeaponHit::from_stats` doesn't need a separate
  `nexus_equipment` import.

## What this rewire does not do

- **No itemization/rarity rolling, no equip/inventory store, no
  crafting.** All still out of scope per ADR-021 — this slice only
  changes which *type* `nexus_combat` points at, not what
  `nexus_equipment` itself does.
- **`nexus_combat`'s own placeholders for things `nexus_equipment`
  doesn't model are untouched.** `validate_hit`'s distance check,
  loot-by-id passthrough, and the lack of a `nexus_net` dependency are
  unrelated gaps ADR-020 already named and still stand.
- **No change to `nexus_equipment` itself.** `resolve_weapon_stats`,
  `WeaponDef`/`ArmorDef`, and everything else from ADR-021 are used
  as-is.

## Alternatives considered

- **Keep `EnemyStatBlock`'s flat `mitigation` field alongside the real
  `ArmorStatBlock`**, applying both. Rejected: that's inventing a stat
  `armor-equipment-system.md` never specifies, just to avoid a one-line
  simplification to the damage formula. The doc's own `ArmorStatBlock`
  is the full specification of an armor piece's defensive stats; adding
  a parallel ad hoc field back in would be the opposite of "a type
  substitution, not a redesign."
- **Pass the whole `WeaponStatBlock` into `resolve_damage_event`**
  instead of the narrower `WeaponHit`. Rejected: the chokepoint has no
  use for `attack_speed`/`stamina_or_resource_cost`/`stability`/
  `handling`, and taking them as parameters it silently ignores would
  be worse API hygiene than the explicit, documented projection
  `WeaponHit::from_stats` gives.
- **Leave `nexus_combat`'s own `DamageType` in place and add a
  conversion function between the two enums.** Rejected: the two enums
  describe the same concept at different levels of fidelity (3 physical
  + free-form elemental vs. 8 named variants), and keeping both around
  means every future damage-type addition has to update a lossy mapping
  function instead of one enum.

## Testing

- Every existing `nexus_combat` test updated in place: `EnemyStatBlock`
  literals become `ArmorStatBlock` literals (via a shared `unarmored()`
  helper plus struct-update syntax for the one resist field a test
  cares about); `DamageType::Physical`/`Elemental("fire")` become
  `DamageType::Slash`/`DamageType::Fire`. All 11 pre-existing tests
  still pass with identical assertions (same damage numbers), which is
  the whole point — this is a type substitution.
- Two new tests: `weapon_hit_from_stats_projects_only_the_three_fields_it_needs`
  (unit-level, no combat store involved) and
  `a_weapon_hit_built_from_resolved_equipment_stats_resolves_damage_end_to_end`
  (builds a real `nexus_equipment::WeaponDef`, resolves it with
  `resolve_weapon_stats`, feeds the result through `WeaponHit::from_stats`
  into `resolve_damage_event`, and checks the mitigated damage) — the
  first real cross-crate integration test between the two crates.
- Full workspace gate re-run clean: `cargo test --workspace --release`
  (every crate green, `nexus_combat` now 13 tests), `cargo fmt --all
  --check`, `cargo clippy --workspace --all-targets -- -D warnings`
  (only the same pre-existing unrelated unused-dependency warnings).

## Consequences

- `nexus_combat` and `nexus_equipment` are now genuinely connected:
  `nexus_equipment`'s API shape has been validated against a real
  caller, not just its own unit tests.
- The remaining named gaps in NPC combat (ADR-020's distance-check hit
  validation, loot-by-id passthrough, no `nexus_net` dependency) are
  unchanged by this slice and still await the systems that would let
  them become real (an instance server with authoritative positions,
  the inventory/loot crate).
