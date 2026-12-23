# ADR-006: Saving sandbox zone edits

**Status:** Accepted  
**Date:** 2026-12-23  
**Relates to:** ADR-003 (hybrid world model), ADR-005 (realm manifest and portal travel)

## Context
Sandbox zones rebuild their terrain from a seed every time a level loads, so anything a player dug or built was lost on leaving. Now that players travel between the Concourse and Regolith, a dig site that resets on every visit breaks the dig-and-build loop.

## Decision

### Save the edit log, not the voxels
`nexus_world::Zone` records every sphere edit that changed it (`SphereEdit`: centre, radius, add or remove). A save is the zone's config plus that log. Loading rebuilds the seeded terrain and replays the log through the same `apply_sphere` code that ran live, so the result matches bit for bit. This is tested on density and on meshes.

- **Small:** 36 bytes of header and 17 bytes an edit. A thousand digs is about 17 KB, where a voxel snapshot of a 4 × 4 × 1 chunk zone runs to megabytes near the surface.
- **Ready for networking:** the same edit records are what `nexus_net` will send between players and what a server will validate.
- **Safe to load:** the header holds the zone's chunk counts, voxel size and seed. A save made for a different zone is rejected (`ConfigMismatch`), because the same edits on different terrain carve different shapes. Corrupt or truncated saves are rejected before anything is applied, so a failed load leaves the zone untouched.

The format is versioned (`NXZE`, version 1) and documented in `core/nexus_world/src/persist.rs`. FFI: `nexus_zone_edit_count`, `nexus_zone_save_edits` (two calls: the first asks for the size) and `nexus_zone_load_edits`.

### In Unreal
- `ANexusSandboxZone::PersistenceId` turns saving on for a zone, for example `Regolith.DigSite` or `Concourse.CreatorPlot`. Zones without one, such as `L_Sandbox`'s, still throw edits away when play ends.
- Saves live in `<Project>/Saved/SandboxZones/<PersistenceId>.nxze`. A save is written to a temp file and then swapped in, so a crash cannot leave half a file.
- Play start: generate terrain, replay the save, re-mesh. Saving happens at end of play (travel, quit, end of PIE) and every `AutosaveInterval` seconds (default 10) while edits are pending.
- A save that does not match or does not parse is renamed to `.stale` with a warning, so the next save does not overwrite something a person might want back.
- `ClearSavedEdits()` deletes the save and regenerates untouched terrain.

## Consequences
- `TheDomain.World.RegolithDigPersists` digs in Regolith, travels away and back, and checks the hole is still there.
- Changing a zone's seed, size or voxel size in its level script orphans existing saves (they become `.stale`). That is acceptable while levels are blockouts, but needs a migration story before real players have saves.
- The log only grows, and load time grows with it (one dig replays in well under a millisecond, and re-meshing dominates). If heavy building makes loads slow, compact the log, for example by snapshotting the octree and keeping only the edits after the snapshot.
- Saves are per machine for now. With `nexus_net`, the server owns the save and clients receive edits.
