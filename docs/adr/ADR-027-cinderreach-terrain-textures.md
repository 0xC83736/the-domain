# ADR-027: Cinderreach terrain textures (baked assets only)

## Status
Accepted (baked texture assets only; FFI, UE5 wiring, the master terrain
material and the actual Cinderreach `ANexusSandboxZone` placement are all
still deferred — see Context, and ADR-026).

## Context
ADR-026 added `TerrainRecipe::volcanic_caldera` and `BiomeMaterialRule`
(data: height/slope → an opaque material slot name) but no UE5-side
consumer and no texture assets — both were explicitly out of scope for
that pass. This ADR covers the next, independently-shippable slice named
in `cinderreach-terrain-texture-generation.md` §6: the baked half of the
two-track texturing plan, i.e. the tileable PNGs a master terrain material
will eventually sample per `BiomeMaterialRule::cinderreach()` slot.

Building the FFI/UE5 wiring (§8's "next" item, also ADR-026's Alternatives)
remains blocked on the same constraint as before: this is a repo-only
tracking session with no live Unreal Editor connection, and ADR-015 was
explicit that scaffolding an FFI surface before a real caller exists is
the wrong order of operations. Writing a header or Build.cs change nobody
can compile-check also has real blast radius (a wrong linker setting can
break the whole plugin build), unlike this session's prior Rust-only
passes, which `cargo test`/`cargo clippy` verify directly. The texture
assets, by contrast, need nothing from UE5 to produce or verify: they're
plain PNGs, generated and inspected (dimensions, mode, visual sanity) in
this sandbox exactly like `tools/asset-gen/portals/generate_textures.py`'s
precedent for the Concourse hero portal.

## Decision
**`tools/asset-gen/terrain/generate_textures.py`** — a numpy/PIL script,
same track as the portal precedent, baking four 512×512 tileable PNGs:

- `obsidian_flat.png` — glossy near-black caldera-floor glass, angular
  conchoidal-fracture facets and a few thin glowing cooling-crack fissures.
- `ash.png` — fine grey ash dust with sparse ember speckle, for the
  mid-slope band.
- `volcanic_rock.png` — cracked basalt with a warm soot wash. Deliberately
  shared by **both** `scorched_rock` and `cooled_crust` (two of
  `BiomeMaterialRule::cinderreach()`'s four height bands): the master
  material tints/darkens the same bake differently per band rather than
  baking a near-identical fourth rock texture. "The same graph, different
  textures/thresholds" (the design doc's §7), applied one level down to
  the bakes themselves.
- `volcanic_scree.png` — loose angular rock chips for the slope-override
  slot (too steep for ash to have settled).

All four are built to tile exactly at the edge: periodic noise uses
frequencies that are whole multiples of one cycle per image, and every
scattered feature (voronoi cell centers, fissure line segments, ember
speckle) is evaluated against its point set's 9 periodic copies so a
feature crossing one edge wraps correctly to the opposite edge. This is a
deliberate improvement over the portal script's own grime-blotch/rivet
placement, which doesn't wrap — harmless on a single hero mesh, but would
show visible seams tiled across an open terrain ground plane the way these
four will be.

**Still not done, and still correctly blocked on a live-engine session:**
the master terrain material that actually samples these four PNGs via
Generated/Object (triplanar) coordinates and `BiomeMaterialRule`'s
height/slope thresholds as material parameters; the `nexus_worldgen` FFI
module and `NexusWorldgenFFI.h` header; `ANexusSandboxZone`'s hardcoded
`Zone::terrain()` call being replaced with a recipe-selecting path; and
giving Cinderreach's `realms/Cinderreach.json` an actual non-empty `zones`
entry. All four are one connected piece of work that needs a live Unreal
Editor pass to author and verify the material graph and compile the C++
change together — attempting them split across unverifiable tracking
sessions risks exactly the silent-staleness failure mode ADR-026's
Alternatives section already named for PR #76.

## Testing
Ran the script in this sandbox and verified all four PNGs exist at
512×512, RGB. No UE5-side verification is possible here (no material
graph, no live editor) — that remains for the live-engine pass above.

## Alternatives considered
- **Hand-authoring these in a paint tool, or sourcing from a texture
  pack.** Rejected — against the project's established discipline
  (`concourse-planet-scale-and-portal-modelling.md` §4.1): no DCC tool, no
  downloaded texture, bespoke patterns stay procedural and reproducible.
- **A fourth distinct bake for `cooled_crust` instead of sharing
  `volcanic_rock.png` with `scorched_rock`.** Rejected: the two bands read
  as the same cracked-basalt material at different weathering, which a
  material-parameter tint already captures; a near-duplicate bake would
  just be more to maintain for no visual gain.
- **Building the master material and FFI/UE5 wiring in this same pass.**
  Rejected for the reasons in Context — no way to verify either here, and
  doing all four remaining pieces together in one live-engine session
  keeps them consistent instead of guessing at a material graph against
  code nobody has compiled yet.
