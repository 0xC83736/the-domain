# ADR-026: Cinderreach terrain recipe & biome material rule (data only)

## Status
Accepted (content + a reusable resolver only; FFI, UE5 wiring and the actual
texture/material assets are explicitly deferred — see Context).

## Context
Cinderreach has shipped "Ember Rally" PvE content (enemies, loot tables,
chests — PR #78) since 2026-12-28, but `realms/Cinderreach.json` still reads
`"zones": []`: there is no terrain anywhere in Cinderreach, hand-authored or
generated. Meanwhile `nexus_worldgen::terrain`'s `TerrainRecipe` (ADR-015)
has existed, tested and unused, since the same day — ADR-015 explicitly
deferred FFI "until a real caller exists," and none ever has: `ANexusSandboxZone`
(the only thing that currently builds a zone players stand on) only ever
calls `nexus_world::Zone::terrain()`, the crate's own fixed rolling-hills
profile, never `nexus_worldgen::TerrainRecipe`.

Separately, there is no material/texture channel of any kind below the UE5
material slot: `ChunkMesh` carries positions/normals/indices only,
`nexus_world::Octree` stores one `f32` density per sample (hard-coded, not
generic over a value type), and `ANexusSandboxZone::Material` is a single
`UMaterialInterface` applied uniformly to every chunk of a zone — true for
Regolith's sandbox terrain today as much as any future generated realm's.
`mining-building-system.md` §2's "density field and material field" language
was never actually implemented past the density half.

This ADR covers `cinderreach-terrain-texture-generation.md`'s first pass: a
real volcanic `TerrainRecipe` for Cinderreach plus a new, data-only
`BiomeMaterialRule` type that a UE5 master terrain material will eventually
read as parameters. It deliberately does not add per-voxel material storage,
FFI, or any UE5-side change — see that doc's §3 and §6 for why, and for the
full phased plan this is step one of.

## Decision

**`TerrainRecipe::volcanic_caldera(octaves, dims_xy_cells)`** — ridged
(`ridged: true`) heightfield plus three `FeatureStamp::Crater` bowls (one
large central caldera, two smaller secondary vents), placed and sized as
fractions of the zone's horizontal extent rather than fixed cell offsets, so
the same recipe looks proportionally right at any `ZoneConfig` size. No new
`FeatureStamp` variant: a caldera is the same smoothstep-bowl primitive as an
impact crater at a different radius/depth, matching ADR-015's own "a realm's
specific look is which recipe + seed, not a bespoke generator" framing.

**`BiomeMaterialRule`** (`nexus_worldgen::manifest`) — an ordered list of
`MaterialHeightBand { max_height_frac, material_slot }` (checked ascending,
must cover `0..=1` with no gaps) plus a `slope_threshold`/`slope_override_slot`
pair that wins outright on steep ground regardless of height band.
`material_slot`/`slope_override_slot` are opaque names, resolved by a UE5
master material's parameters, not asset references — this crate still has
no UE dependency. `BiomeMaterialRule::material_slot(height_frac, slope)` is
the one resolver function; `BiomeMaterialRule::cinderreach()` is the realm's
authored content (obsidian at caldera floors, ash and scorched rock on mid
slopes, cooled crust at ridge tops, volcanic scree wherever the slope
override fires).

**Why no per-voxel material channel.** Considered and rejected for this
pass: `Octree` is hard-coded to `f32`, not generic, so a second channel means
either doubling it to `Octree<T>` (touches every call site across
`nexus_world`, `nexus_worldgen`, `nexus_server`, the FFI surface and
`persist.rs`'s on-disk edit-log format) or a second parallel tree (doubles
memory/remesh cost for a value that, for Cinderreach's purposes, is a pure
function of height and slope anyway). A height/slope-driven rule resolved
once by the render-side material is strictly additive data, touches no
existing storage, and costs the same at any zone size — the same trade-off
countless voxel-terrain games make for "grass on top, rock on slopes." A real
per-voxel channel is deferred, not rejected forever: revisit only if a future
system needs *player-authored* material choice while digging/building (the
mining doc's still-unimplemented ore/rock-type palette), as its own decision.

## Testing
- `terrain`: `volcanic_caldera` is ridged with exactly three calderas, all
  in-bounds; caldera radius and the two off-centre vents scale with zone
  size while the primary caldera stays centred; the recipe is
  bit-for-bit deterministic for a given seed (same guarantee ADR-015's
  recipes already give); it visibly differs from `rolling_hills`.
- `manifest`: `BiomeMaterialRule::cinderreach()` validates; `material_slot`
  resolves each authored height band correctly and the slope override wins
  outright at both low and high ground, but not exactly at the threshold;
  empty bands, non-ascending bands, bands that don't reach `1.0`, bad
  fractions, empty slot names and an out-of-range slope threshold are all
  rejected by `validate()`.

## Alternatives considered
- **Adding per-voxel material storage now, since the mining doc always
  implied it.** Rejected — see Decision above; real, invasive, cross-crate
  surgery with no live-engine session available in this pass to verify a
  UE5-side change against it.
- **A new `FeatureStamp` variant for calderas specifically.** Rejected: the
  existing `Crater` stamp already is a caldera at different parameters: a
  distinct variant would duplicate the same smoothstep-bowl math for no
  behavioural difference, against ADR-015's own "N recipes, one resolver"
  discipline.
- **Building the FFI/UE5 wiring in the same pass.** Rejected: no live
  Unreal Editor connection in this tracking session to verify a NexusCore
  compile against a new C ABI — the same limitation every prior UE5-facing
  gap in `implementation-roadmap.md` already names (e.g. PR #76's
  `NexusNetFFI.h` rewrite, PR #55's Regolith gate). Scaffolding FFI nobody
  can call yet risks the exact kind of silent staleness PR #76 found and
  fixed for `nexus_net`.
