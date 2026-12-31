# ADR-033: Deterministic selection among same-tier enemies, closing the "second enemy is unreachable" gap

## Status
Accepted (closes `cinderreach-pve-loop-expansion.md` §4.1, the smallest
of that doc's ranked remaining gaps — "unblocks every later
roster-growth step").

## Context
`EnemyTable::ids_at_tier` returns every enemy at a given tier, but
`RealmState::populate_npc_spawns` resolved that list by sorting and
taking the first (lowest) id — a deliberate, documented v1 shortcut
dating back to Ember Rally's own authoring (PR #78: "deliberately one
per tier, since `EnemyTable::ids_at_tier` resolves same-tier ties to
the lowest id, so a second same-tier enemy would be unreachable
content"). The new, wider Cinderreach PvE spec names an 8-enemy roster
across far fewer than 8 distinct threat tiers, so growing the roster at
all needs this fixed first — flagged in `cinderreach-pve-loop-expansion.md`
§4.1 as exactly this ADR's job, with two options: (a) real selection
among same-tier candidates, or (b) giving every enemy its own unique
tier as a simpler v1.

## Decision
**Option (a)**: real, deterministic, uniform selection among same-tier
candidates, via a new `nexus_worldgen::population::SpawnPlacement::variant_roll:
f32` field (`0.0..=1.0`), computed the same way every other per-cell
roll in `generate_spawn_points` already is —
`value_noise(seed.wrapping_add(4), gx, gy) * 0.5 + 0.5`, one more
independent axis alongside `presence`/`tier_roll`/`jitter_x`/`jitter_y`.
`nexus_worldgen` still never depends on `nexus_combat`, so it has no
idea how many enemies share a tier or what picking among them even
means — exactly like `tier` itself, `variant_roll` is an opaque,
seed-deterministic number handed to the caller to resolve against real
content.

`RealmState::populate_npc_spawns` resolves it: sort `ids_at_tier`'s
result (so the roll-to-index mapping doesn't depend on the table's
unspecified internal iteration order), then
`idx = (variant_roll * candidates.len() as f32) as usize, clamped to
the last index`. With one candidate this is exactly the old behavior
(index 0, always); with several, each gets a roughly equal share of
placements, and — because `variant_roll` is seed-deterministic — the
same seed/table/recipe still always spawns the same enemies at the
same spots, the same guarantee `tier_roll` already gives the tier
itself.

**Option (b) rejected**: giving every enemy a unique tier would avoid
touching `nexus_worldgen` at all, but it conflates "threat tier" (a
real, meaningful difficulty/level scalar other systems read, per
`combat-npc-encounter-system.md` §2) with "distinct roster slot" (an
unrelated bookkeeping need) — two different enemies at genuinely the
same difficulty (the new spec's own roster has several entries that
read as same-threat-tier variety, e.g. multiple "common"-rank
creatures) would be forced into artificially different tiers just to
make both reachable, which would then also skew `tier_weights`'
density/scarcity authoring in ways that have nothing to do with the
intended tier distribution.

**Uniform, not weighted, among same-tier candidates.** The design doc's
§4.1 named "real weighted selection" as one option; this ADR ships the
simpler uniform case (every same-tier enemy equally likely) rather than
adding a second per-enemy weight axis on top of `tier_weights`. Picked
as the smaller, honestly-scoped v1 — explicitly flagged below as a
later, separate extension if real content ever wants, say, a rare
same-tier variant that should spawn less often than the common one.

## Testing
New `nexus_server` unit test
`populate_npc_spawns_reaches_every_enemy_sharing_a_tier`: two tier-1
enemies (ids 1 and 2), a large area with `density: 1.0` to roll many
independent placements, confirms both ids actually get spawned (not
just the lower one). The two pre-existing `populate_npc_spawns` tests
(`..._resolves_tiers_to_real_enemies_and_skips_unmatched_tiers`,
`..._rejects_a_bad_recipe`) needed no changes — both use a single-enemy
table, where the new resolution is index-0-always, identical to the
old behavior.

`cargo build --workspace`, `cargo test --workspace` (all green —
`nexus_worldgen`'s 43 existing tests all still pass unmodified, since
the only `SpawnPlacement` construction site is inside
`generate_spawn_points` itself), and `cargo clippy --workspace
--all-targets` are clean — only the three pre-existing, unrelated
workspace-dependency warnings remain.

## Alternatives considered
- **A weighted (not uniform) selection**, giving each same-tier
  `EnemyDef` its own spawn-weight field. Rejected for this pass as
  more schema than the current content needs — Ember Rally's own
  tier-1/tier-2 split is still one enemy per tier today, so there's no
  real authored case yet to validate a weight field against. Flagged
  as the natural follow-on once a real roster addition wants it.
- **Resolving the pick inside `nexus_worldgen` itself** (teaching that
  crate about `EnemyId`/`EnemyTable`). Rejected: breaks the crate's own
  documented boundary ("this module does not know what an `OreId` or
  enemy tier actually means in game terms, and it never will" — its own
  `Cargo.toml` has no dependency on `nexus_combat`), for no real
  benefit — the caller already has the enemy table in hand.
- **A separate RNG call instead of reusing `value_noise`.** Rejected:
  every other per-cell roll in this function already uses
  `seed.wrapping_add(N)` against the same noise function for a reason —
  one consistent, already-tested determinism mechanism, not a second
  one introduced for a single new field.

## Follow-up (not done here)
- Per-enemy spawn weights within a shared tier, if/when real content
  wants non-uniform odds among same-tier candidates.
- Actually authoring a second same-tier enemy for Cinderreach (or any
  other realm) — this ADR only makes that reachable; no new roster
  content is added here. See `cinderreach-pve-loop-expansion.md` §9's
  build order for what's next once this is merged.
