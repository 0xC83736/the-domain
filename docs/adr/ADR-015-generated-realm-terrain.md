# ADR-015: Generated-realm terrain in `nexus_worldgen`

## Status
Accepted (terrain half only; population half deferred — see Context)

## Context
`nexus_worldgen` has sat in the workspace as a Phase 1 stub since the project began. `worldgen-realm-content-pipeline.md` designed its full scope: flagship realms (Concourse, Regolith, …) stay hand-authored forever; a much larger set of generated realms get their terrain, biome dressing and population assembled from data instead of bespoke code, which is what makes "hundreds of realms" an operational target rather than an authoring one.

The design doc's own §8 splits this in two: the population half (picking which `EnemyDef`/`QuestDef`/loot-table rows populate a realm) needs `nexus_combat`, `nexus_economy` and `nexus_quests` to exist first, and none of them are scaffolded yet. The terrain half only needs `nexus_world`'s chunk storage, which is done. So this ADR implements the terrain half now and leaves the population half as inert data shapes, to be filled in once those crates land.

## Decision

**`RealmManifestDef` is the realm-identity row** (`nexus_worldgen::manifest`), matching the design doc's shape: `realm_id`, `authoring_tier` (`Flagship` | `Generated`), `physics_profile`, `biome_palette`, an optional `terrain_generator`, `population_tables`, `fast_travel_points`. `validate()` enforces the one invariant this crate can check today — a `terrain_generator` is present if and only if the realm is `Generated` — and leaves `biome_palette`, `population_tables` and `fast_travel_points` uninterpreted, since their consumers don't exist yet.

**`TerrainRecipe` is "N recipes, one resolver"**, the same discipline the project already applies to weapons, armor and NPCs: a recipe (base height, amplitude, noise scale/octaves, a ridged/plain switch, and a list of `FeatureStamp`s) plus a seed and a `ZoneConfig` deterministically produces a `nexus_world::Zone` via `Zone::from_fn`, writing into the exact same SVO chunk storage a hand-authored flagship realm already occupies. Nothing downstream — meshing, streaming, replication — needs to know which path produced a chunk's data.

`FeatureStamp::Crater` is the one stamp implemented: a smoothstep bowl carved into the heightfield, local to its radius. Ridgelines are covered by the recipe's `ridged` flag (`1 - |fbm|` instead of plain fbm); cave-mouth openings are a documented, unimplemented extension — adding a stamp variant doesn't change how recipes are resolved, so it's a content addition, not an architecture change.

**Generation is server-side and once-only**, per the design doc's "client-thin" rule: nothing here runs per client or per frame. A caller (an ops tool, or eventually `request_create_realm`) calls `TerrainRecipe::generate` once per realm/seed and persists the resulting zone's edit log exactly like any other realm (ADR-006).

**No FFI yet.** Unlike `nexus_world`/`nexus_physics`/`nexus_net`, this crate isn't linked into the NexusCore UE staticlib. There is no concrete UE-side caller yet — realm creation is still an ops-only concept (design doc §9 leaves "player-facing realm creation" as an open decision) — so a C ABI would be speculative. Add one when a real caller exists.

## Testing
- `manifest`: a Flagship and a Generated manifest are both valid in their own shape; a Flagship realm with a generator, or a Generated realm without one, is rejected; empty realm id and non-finite/non-positive gravity are rejected.
- `terrain`: the same recipe + seed + config is bit-for-bit deterministic; a different seed changes the terrain; `ridged` produces different terrain than plain fbm; a crater lowers density under it and leaves terrain far from it untouched; out-of-range fractions/scale are rejected before generation runs; a bad `ZoneConfig` surfaces as `ZoneError` through `WorldgenError::Zone` rather than being re-validated here.

## Alternatives considered
- **A bespoke generator per realm.** Rejected for the same reason the project avoids bespoke-per-case elsewhere (realm travel topology, armor appearance-override): it doesn't scale to "hundreds of realms," and a recipe library is exactly the N-archetypes-one-resolver shape the rest of the codebase already uses.
- **Building the population half now with placeholder data tables.** Rejected: placeholder `EnemyDef`/`QuestDef` shapes invented here would almost certainly not match whatever `nexus_combat`/`nexus_economy`/`nexus_quests` actually define, meaning this crate would need a breaking rewrite the moment those land. Carrying `PopulationTableRef` as opaque id lists costs nothing today and commits to nothing.
- **Reusing `Zone::terrain`'s built-in noise directly instead of a new recipe type.** Rejected: `Zone::terrain` is one fixed rolling-hills profile with no parameters exposed, by design (`nexus_world`'s own doc comment: "good enough rolling hills, not a replacement for `nexus_worldgen`"). A recipe type is what lets terrain vary by realm without changing `nexus_world`.
