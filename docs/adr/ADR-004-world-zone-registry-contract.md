# ADR-004: WorldZoneRegistry interface contract

**Status:** Accepted  
**Date:** 2026-12-22  
**Relates to:** ADR-003 (hybrid world model), issue #7

## Context
ADR-003 splits every realm into authored Nanite space and player-editable SVO
sandbox space, and says a `WorldZoneRegistry` enforces the boundary. The
Concourse is the first realm to be built, and it needs that boundary on day
one. It is a safe zone with no combat. Its gates lead to the other launch
realms, and its one Creator Plot is the only place players may build.

The original issue proposed two interfaces, `IStaticWorldRegion` and
`ISandboxZone`. Building the Concourse graybox showed that designers place
zones in the level the same way whatever their kind, and that the rules
differ more by zone than by kind. So each zone is one placed volume, and its
kind is a property of that volume.

## Decision

### Types (NexusCore plugin)
| Type | Role |
|---|---|
| `ENexusZoneKind` | `Authored`, `Sandbox`, `Portal`. |
| `FNexusZoneRules` | `bAllowCombat`, `bAllowBuilding`. Both default to false, so a zone is safe until a designer opts in. |
| `ANexusZoneVolume` | A placed, oriented box. It carries `Kind`, `ZoneId` (for example `Concourse.Gate.Regolith`), `Rules`, and for portals `DestinationRealm` plus an optional `DestinationMap`. |
| `UNexusZoneRegistry` | A `UWorldSubsystem`, one per Game or PIE world. It holds every live zone volume and answers every zone question. |

### Registry API
- `FindZoneAt(Location)` returns the **smallest** zone that contains the point, or null. Volumes may nest, so a gate inside the Concourse volume wins over the Concourse volume.
- `GetZonesOfKind(Kind)` and `GetZoneCount()`.
- `IsBuildingAllowedAt(Location)` is true only inside a `Sandbox` zone whose rules allow building. This is the ADR-003 boundary. `ANexusSandboxZone::ApplySphereEdit` refuses edits wherever it is false.
- `IsCombatAllowedAt(Location)` is false inside any zone whose rules forbid combat.
- A level with **no** zone volumes and no realm manifest is unrestricted: both checks return true. Test maps such as `L_Sandbox` need no setup. (With a realm, points outside every zone follow the realm's default rules; see ADR-005.)

### Population
Each volume registers itself in `BeginPlay` and unregisters in `EndPlay`.
Zone volumes default to `bIsSpatiallyLoaded = false`, so World Partition
never streams a rule out from under a player.

### Transitions
- **Portals.** A pawn overlapping a `Portal` volume raises `OnPortalEntered`, which Blueprint can bind to, and `OnPortalEnteredNative` for C++. For the locally controlled player, the registry then opens `DestinationMap`. If no map is set because the realm is not built yet, it shows a "not open yet" message.
- **Zone kind or rules.** There is no enter or leave event yet. Systems ask the registry at the point of action, such as an edit, a hit or an ability. Push events can be added when something needs them, such as HUD zone banners.

### Threading
The registry lives on the game thread. Registration and queries are game
thread only. Voxel meshing worker threads never consult it: edits are
validated before they are queued. When zones need to be read from Rust or
worker threads, for example for server-side validation in `nexus_net`, the
registry will publish an immutable snapshot rather than take a lock.

## Consequences
- A realm's zones are visible and editable in its level. Realm-wide settings (gravity, the lighting preset and density caps) live in the realm manifest. See ADR-005, which also covers travel between realms and the realm's default rules outside every zone.
- Lookup is linear in the zone count. That is fine at hub scale, which is about ten zones. Add a spatial index if a realm passes a few hundred zones.
- Rules are enforced client-side for now. Once `nexus_net` lands, the server must repeat the same checks, so the client can never be the only gate.
