# ADR-013: Server-simulated movement and server-owned terrain

## Status
Accepted (part 2 of ADR-012)

## Context
ADR-012 gave the server the levels' collision and a port of Unreal's character mover. The server still judged moves only by speed (ADR-010), so a player could walk through a wall at walking pace. Simulating characters needs the ground they walk on, and in the sandbox zones that ground is voxel terrain that players dig and build. Each game client kept its own edits on disk (ADR-006). Online, players would disagree about the terrain, and the server would disagree with all of them.

## Decision

**The server owns sandbox terrain while players are connected.** `nexus_server` builds each zone named in its realm file from the zone's seed and voxel size. These are the same `nexus_world` terrain and mesher the game uses, so the voxels are identical. It replays the zone's edit log from `--data-dir`, which defaults to `realm-data/<realm>` beside the executable. Its collision gets one triangle mesh per chunk.

Players ask for edits with `Request::EditTerrain`, giving the centre in cm from the zone's minimum corner, which is the frame the edit log uses. The server checks four things:
- the zone exists;
- the radius is 25–600 cm, like the tool's brush;
- the centre is inside the zone, give or take the radius;
- the edit is within reach: 31 m of the server's copy of the player, which is the tool's 25 m plus room for the third-person camera.

It also allows at most 20 edits a second. It applies the edit, re-meshes the chunks it touched, and sends `Notice::TerrainEdited { index, edit }` to everyone holding the zone and to the editor. An edit that changes nothing gets an answer and isn't logged.

A client holds a zone after `Request::SyncZone`. The answer is `Notice::ZoneEdits` in parts of up to 1024 edits, and a part starting at 0 tells the client to regenerate first. Changed logs are saved every two seconds, written beside the old file and then swapped in. `--no-save` keeps them in memory, for tests.

**Clients don't predict edits.** Connected, `UNexusNetSubsystem` syncs every zone with a `PersistenceId` in the current level. `ANexusSandboxZone` then stops saving locally; it saves anything pending first. A dig or build returns `ENexusTerrainEditResult::Sent` and shows when the server's notice arrives, so everyone applies edits in the same order. The zone re-meshes once per tick however many edits arrived. A refusal reaches the tool through `OnTerrainEditRefused` and is shown on the HUD notice. If the server doesn't hold a zone, its SyncZone is refused and the zone stays local. Leaving the server regenerates the zone and loads its local save again.

**The server replays each player's input.** Every frame, the game records the input the character moved with:
- the acceleration it used, as a share of its maximum, in world XY;
- the frame's length;
- whether a jump started (`JumpCurrentCount` went up).

Each move report carries the last 0.25 s of these frames, at most 64, numbered so the server can skip the ones it has applied. The server steps its own copy of the character through the new frames with `nexus_physics::step`, using the realm's `character` parameters. It compares the reported position with where its copy got. Within `tolerance_cm` (50) the report stands, and snapshots carry it. Beyond that, the server sends a `Correction` with its own position, velocity and whether the character is airborne. The game takes all three on, so the two carry on alike.

A frame may claim no more time than has passed: the server banks real time per player, up to one second, plus `input_slack_s` (0.25 s). Frames beyond that are dropped. A frame may be up to 0.5 s long, which covers Unreal's eight 0.05 s sub-steps.

Moves without usable input fall back to ADR-010's speed check: the first move, or one after a gap longer than the overlap. The server then takes the reported state as its own. So does a realm the server has no collision for.

**Realm files carry the character.** `realms/<Realm>.json` gains each zone's `voxel_cm` and `seed`, and a `character` block of `MoveParams`. Regolith's block has its gravity scale (0.17) and jump scale (0.6) already applied, and its air control. The Concourse now has a file, for its creator plot. `TheDomain.Net.RealmFiles` loads both maps in PIE. It fails if a zone's origin, size, voxel size or seed differs from its file, or if any of the character's 17 movement values differs from the player character's after the realm's settings are applied.

`PROTOCOL_VERSION` is now 5.

## Testing
- `nexus_server` unit tests (22):
  - an honest client running the same mover is never corrected, over 300 frames of walking, turning and jumping onto the dig site;
  - a 2 m lie is corrected to the server's state, and play carries on;
  - 6.4 s of input claimed in one tick moves the character at most what time allows;
  - an edit reaches those holding the zone, and digging under a player drops them;
  - edits outside the zone, out of reach, too large, too fast or from an unplaced player are refused;
  - logs over 1024 edits arrive in parts;
  - logs are saved and loaded again;
  - bots walk on the ground;
  - both launch realms build with their collision.
- `round_trip` over UDP, two new tests:
  - edits reach a far-away player holding the zone, and a late joiner gets the log;
  - with collision, a move that its input doesn't explain is corrected, even though the speed rules would allow it.
- `TheDomain.Net.Terrain`, in PIE against a real server:
  - the dig site is handed over and its log replayed;
  - a tool dig is `Sent`, then arrives back here and at a second client;
  - the second client's build arrives here;
  - an edit 45 m away is refused;
  - walking about 6 m and jumping in Regolith's gravity gives no corrections;
  - a 1 m hop the input doesn't explain is corrected back to within a few cm;
  - leaving gives the zone back to its local save.
- `TheDomain.Net.Movement` still passes. Its 50 m teleport, made while falling, is corrected once, and the falling carries on from the server's velocity. Before corrections carried velocity, the game landed in one place and was put back in mid-air with the wrong speed, and was corrected again.

## Alternatives considered
- **Client-predicted edits with rollback.** Edits would feel instant, but every client would need to undo and replay its log when the server's order differs. With no prediction, the delay is one round trip: unnoticeable on loopback and LAN, and worth revisiting when players connect over the internet.
- **Send meshes or voxels, not edits.** Both sides run the same deterministic edit code, so an edit of about 20 bytes reproduces the voxels exactly. Chunks would be kilobytes each.
- **Server rewinds and replays with corrected input (full rollback netcode).** It's more than a walking game needs now. The client snaps to the correction instead. Snaps are rare when the movers agree, as the tests show.
- **A larger tolerance and no input.** That is ADR-010's check, which can't see walls.

## Consequences
- A player can't walk through what the server knows about: level collision and every zone's current voxels.
- Accepted reports can sit up to 50 cm from the server's copy. Others see the reported position, so a cheat can gain that much and no more, and the offset doesn't accumulate.
- The server holds each zone's voxels in memory. Regolith's 4×4×1 chunks take about half a second to build at start-up in a release build.
- **Known gap:** scraping along the steep walls of a freshly dug pit, Unreal's mover and the port can differ by 30–45 cm. Players there may be corrected now and then. Extending `TheDomain.Physics.MatchesUnreal` to voxel pits and walls is the next step for the mover.
- A character teleported with `SetActorLocation` and left standing still doesn't look for the floor in Unreal, so it hovers while the server's copy falls. Game code teleports with `TeleportTo`, which checks the floor, and so do the tests.
- Bots walk with the mover when the realm has collision, so they stand on the terrain.
- `nexus_server --verbose` prints each correction (reported and simulated state) and dropped input.
