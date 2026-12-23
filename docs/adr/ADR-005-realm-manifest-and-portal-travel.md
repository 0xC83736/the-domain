# ADR-005: Realm manifest and portal travel

**Status:** Accepted  
**Date:** 2026-12-23  
**Relates to:** ADR-003 (hybrid world model), ADR-004 (WorldZoneRegistry)

## Context
ADR-004 left realm-wide settings for later: gravity, the lighting look and density caps. The Concourse gates also had nowhere to go. Regolith, the lunar dig-and-build realm, is the first realm beyond the hub. It needs Moon gravity, and a way in from the Concourse and back.

## Decision

### Types (NexusCore plugin)
| Type | Role |
|---|---|
| `UNexusRealmManifest` | A `UPrimaryDataAsset`, one per realm, saved in `/Game/Realms` (for example `RM_Regolith`). It holds `RealmId`, `DisplayName`, `Map`, `GravityScale`, `JumpVelocityScale`, `AirControl`, `LightingPreset`, `WorldMode` (`Authored`, `Sandbox` or `Mixed`), `MaxPlayersPerZone`, `MaxNpcsPerZone` and `DefaultRules`. |
| `UNexusLightingPreset` | A `UPrimaryDataAsset` in `/Game/Realms/Lighting` (for example `LP_HardSun`, `LP_Dusk`) holding a lighting look: sun angle, brightness and colour; sky atmosphere on or off; sky light; height fog; pinned exposure and bloom. Realms share presets. `tools/levels/lighting_presets.py` defines them. |
| `ANexusRealmInfo` | Placed once in a realm's level, it names the level's manifest. It is never spatially loaded. |

`DefaultGame.ini` registers manifests as a primary asset type, so the asset manager can find them by `RealmId` and cooks every manifest and its map.

### Applying a manifest
When play starts, `UNexusZoneRegistry` finds the level's `ANexusRealmInfo` and:
- sets world gravity to the project's default times `GravityScale`;
- scales every character's `JumpZVelocity` by `JumpVelocityScale`, and sets `AirControl` when it is 0 or more. This applies to characters already spawned and to every one spawned later;
- applies `LightingPreset`, if set: `UNexusLightingPreset::ApplyToWorld` finds the level's sun, sky light, sky atmosphere, height fog and unbound post-process volume, spawns any that are missing, removes an atmosphere or fog the preset turns off, and sets them all from the preset. The level scripts call the same function when they build a level, so the editor shows the same look;
- falls back to `DefaultRules` wherever no zone volume covers a point. Building still needs a `Sandbox` zone. A level with a realm but no zones is therefore not unrestricted.

The preset is the source of truth for those lights: edits made to them in the level are overwritten when play starts. Lights that are not part of the preset, such as point lights, are left alone.

The density caps are recorded but not yet enforced. They wait for `nexus_net`.

### Portal travel
- A portal's `DestinationMap` wins when it is set. Otherwise the registry looks up the manifest for `DestinationRealm` and opens its `Map`.
- The travel URL's portal names the realm being left, for example `/Game/Maps/L_Regolith#Concourse`. The engine spawns the player at the `PlayerStart` whose tag matches. Each realm puts one such start in front of each gate, tagged with that gate's realm, so players arrive at the gate they came through.
- With no tag match, `ADomainGameMode` picks an untagged `PlayerStart`, so a fresh login lands at the realm's normal arrival point and not at a random gate.
- A realm that has no manifest or map yet still shows "not open yet".

## Consequences
- The Concourse to Regolith round trip is the first playable loop. `TheDomain.World.RegolithRoundTrip` covers it in PIE.
- Realms are tuned in data. A new realm needs a manifest (with a lighting preset, new or shared), a level with an `ANexusRealmInfo`, and a tagged `PlayerStart` at each end of every gate.
- Scaling character movement assumes characters are spawned into the realm's world. When seamless travel or persistent pawns arrive, the registry must reset the values to the character defaults first, instead of multiplying what it finds.
- Travel is client-side `OpenLevel`. With `nexus_net`, the server decides travel and the client follows.
