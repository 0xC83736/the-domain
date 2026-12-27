# ADR-025: Mining-claim ownership and ore-yield chokepoints

## Status

Accepted. Implements the claim-ownership (§4) and ore-model (§5) slices
of `mining-building-system.md` as the new `nexus_claims` crate, plus a
small additive `is_member_of` method on the already-merged
`nexus_social` crate.

## Context

`mining-building-system.md` scopes Regolith's whole dig/build/claim
stack, but most of it is already built: the roadmap's `nexus_world`
(Phase 2) row already lists "SVO octree, marching-cubes meshing,
sandbox zones and the saved edit log (ADR-006) built and in use in
Regolith's dig site." What the roadmap still flags as "Designed,
unbuilt" is narrower — claims and the ore-as-economy-good model — and
the design doc's own §10 names exactly why: "claims and ore-as-economy-
good are blocked on `nexus_economy` for the Shard sink and item-def
plumbing." `nexus_economy` has existed since PR #44; this ADR closes
that gap.

## Decision

Build `nexus_claims` as the seventh chokepoint crate, with its own
hash-chained `ClaimChain`.

- **`ClaimComponent`**: keyed by `CellId` — plain `(i32, i32, i32)`
  fields, not a `nexus_world::ChunkCoord` dependency (see "Why not
  depend on `nexus_world`" below). `owner: GroupRef` (reusing
  `nexus_social`'s type directly) so a claim can be staked by a party or
  guild, resolving §14's "Collaborative claims" bullet at the data-shape
  level.
- **Chokepoints**: `request_claim_cell` (spends a real Shard cost via
  `nexus_economy::Ledger::apply`, called directly — the cost originates
  here, same precedent as `nexus_social::request_create_guild`'s
  charter), `request_pay_upkeep` (the recurring sink §4 calls "the
  land/property-tax backlog idea" from the economy doc),
  `request_release_claim` (authorization-checked against
  `nexus_social::SocialStore::is_member_of`).
- **`owner` vs. `payer`**: kept as two separate parameters on both
  staking and upkeep calls. A claim can be *owned* by a group, but
  Shard cost is always paid from one individual's wallet — the same
  "upkeep stays per-player-paid even on a shared claim" line ADR-024
  drew for guild Shard pooling, applied here to the stake/upkeep cost
  too, so this crate never needs a group wallet concept that doesn't
  exist.
- **`check_and_lapse`**: a separate path from the lapse-on-reclaim logic
  inside `request_claim_cell`, so a background sweep (or the next dig
  attempt at a stale cell) can empty a claim back into the unclaimed
  pool even when nobody ever tries to restake it — §4's "a grace period
  before an unpaid claim lapses back into the unclaimed pool" doesn't
  specify who triggers the lapse, so both paths are covered.
- **`may_dig_or_build`**: a pure, read-only predicate — exists so a
  (not-yet-built) voxel-edit chokepoint can ask "is this player allowed
  to edit this cell" without this crate reaching into `nexus_world` at
  all. Returns `false` for unclaimed ground; the doc's own §11 open
  decision (fully open / reduced-yield / locked on unclaimed ground) is
  deliberately left to whatever caller consults this predicate, not
  baked in here.
- **`compute_dig_yield`**: a pure function over a validated `OreTable`
  (dedup-checked, same discipline as `WeaponTable`/`SkillTreeTable`) and
  a per-cell `OreDeposit` (ore id + richness multiplier) — §13's "vein-
  based deposits, not uniform scatter." Tool-tier lookups clamp to the
  table's last entry rather than erroring, so a new tool tier added
  later never retroactively breaks an already-authored `OreDef`.

## Why not depend on `nexus_world`

`mining-building-system.md` §9 describes claims as living "inside the
existing `nexus_world` crate," but that crate's actual job — the SVO
chunk data structure, marching-cubes meshing, the saved edit log — is
real engine machinery this project has deliberately kept separate from
every gameplay-systems chokepoint crate so far (`nexus_combat` doesn't
reach into `nexus_world` for hit validation either; ADR-020 explicitly
defers that until a `Realm` impl exists). `nexus_claims` only needs a
stable key for "the cell a caller already identified," so `CellId`
mirrors `nexus_world::ChunkCoord`'s three `i32` fields without taking
that crate as a dependency — exactly the "caller-supplied bundle instead
of an owned lookup" pattern `nexus_combat::WeaponHit` and
`nexus_inventory::StackPolicy` already established, just for a
coordinate instead of a stat bundle.

## What's deliberately not in this slice

- **Any actual voxel editing, remeshing, or networking** (§2, §3, §8).
  All engine-side, all already built in `nexus_world`, none of it
  touched here.
- **Build-prop placement and footprint caps** (§6). The doc's own §10
  says this "can share whatever item-def/validator work the avatar
  clothing system needs" — a separate slice once that itemization
  question is settled, same gap ADR-021 and ADR-023 both named.
- **Claim beacons/fast-travel, Hall of Builders, blueprint/schematic
  sharing** (§14). Content/UX layered on top of ownership, not
  architecture this crate needs to provide to be useful.
- **Standing-gated claim discounts** (§4). The optional per-realm
  currency isn't built in `nexus_economy` either (that crate's own
  ADR-017 scope boundary, still true).
- **`nexus_worldgen` actually populating deposits.** §5's noise-seeded
  ore pass doesn't exist as code; `ClaimStore::register_deposit` is the
  seam that generator would call into once it does, deliberately not a
  chokepoint itself since population happens at realm-generation time,
  not per-player.

## Alternatives considered

- **Take `nexus_world::ChunkCoord` as a real dependency** instead of a
  mirrored local type. Rejected: this crate never constructs an actual
  chunk address or does anything SVO-aware with one — adding the
  dependency would buy nothing but coupling two crates that don't share
  behavior, only a coordinate shape.
- **A single owner field with no separate `payer`.** Rejected per
  "owner vs. payer" above — would force this crate to invent a
  group-wallet concept the moment a party/guild claim's upkeep came due,
  contradicting ADR-024's explicit per-player-paid line.
- **Fold ore yield into `nexus_equipment`'s item/data-table pattern**
  instead of a local `OreTable`. Rejected: ore isn't a weapon or armor
  mod, and `nexus_equipment` has no reason to depend on mining claims —
  a small local table, same shape, is cheaper than cross-wiring two
  otherwise-unrelated crates.

## Testing

12 tests: staking spends Shards and records ownership (1), staking an
already-claimed cell within grace is refused (1), a lapsed claim can be
restaked (1), upkeep extends the paid-through epoch (1),
`check_and_lapse` only fires past grace (1), dig legality checks group
membership including unclaimed ground (1), only a group member may
release a claim (1), dig yield scales with tool tier (clamped) and vein
richness, including a no-deposit `None` case (1), chain append/tamper
(2), an every-chokepoint-appends integration test (1), and a fresh-store
smoke test (1).

Also added to `nexus_social` (non-breaking): `SocialStore::is_member_of(GroupRef,
PlayerId) -> bool`, with a dedicated test covering all three `GroupRef`
variants plus unknown-id cases — the predicate `nexus_claims` needed to
check collaborative-claim membership without duplicating party/guild
membership logic.

Full workspace gate green: `cargo test --workspace --release` (every
crate including the new one, 0 failed), `cargo fmt --all --check`,
`cargo clippy --workspace --all-targets -- -D warnings` (only the same
pre-existing unrelated unused-dependency warnings).

## Consequences

- `nexus_claims` is the 16th workspace crate, depending on
  `nexus_economy` and `nexus_social` — both already on `main`, so no
  stacking was needed.
- `GroupRef`, defined in ADR-024 but unconsumed until now, has its
  first real consumer.
- Natural next slices this unblocks: the actual voxel-edit chokepoint
  in `nexus_world` consulting `may_dig_or_build`/`compute_dig_yield`
  before committing an SVO edit (the piece that makes this crate
  observably matter in-game); `nexus_worldgen` wiring its noise pass
  into `register_deposit`; and the guild-bank extension ADR-024
  deferred, now that collaborative claims (this ADR) exist to make the
  rest of §5 worth doing together.
