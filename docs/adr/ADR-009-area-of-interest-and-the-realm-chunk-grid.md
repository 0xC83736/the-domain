# ADR-009: Area of interest and the realm chunk grid

## Status
Accepted (slice 2 of the networking plan)

## Context
In slice 1 (ADR-008) every notice went to everyone in the realm. The master build reference asks that notices and deltas go only to the players they concern, fanned out by chunk and claim cell, with a full snapshot when a player comes into range. That needs:

- one way to say where things are that the server, the terrain and the game all agree on;
- the server to know where each player is;
- the server to know where each claim cell is, without loading Unreal Engine levels.

## Decision

**One realm chunk grid.** `nexus_world::grid` defines `ChunkCoord`: a cell of a world-aligned grid with 16 m edges (`REALM_CHUNK_CM = 1600`), the same size as a sandbox chunk at the default 50 cm voxel (32 voxels). `ChunkCoord::from_world` rounds down. Non-finite input maps to chunk 0, and out-of-range input saturates. Distance is Chebyshev: the furthest axis, in chunks. "Within N chunks" is therefore a cube, which is cheap and has no gaps at the edges.

**Players report their position.** `ClientMessage::Position { pos }` travels on the unreliable snapshot channel (channel 2). Only the latest one per update counts. The game's `UNexusNetSubsystem` sends the local pawn's position when the welcome arrives and every `PositionInterval` seconds (0.2 s) after that. Slice 3 replaces this with movement input and server-side simulation, and the same hook (`Realm::player_moved`) is then fed from the simulation instead. `PROTOCOL_VERSION` is now 2.

**Realms decide who hears what.** `Realm::handle` returns the response plus a list of `Outgoing { to, notice }`. Two new hooks have default implementations: `player_moved` returns notices for a player who changed chunk, and `player_left` forgets a player. `NetServer` delivers each `Outgoing` only to the players it names. A player whose position the server doesn't know yet hears nothing.

**Snapshot on entering range.** When a player's chunk changes, `ClaimRealm` sends them every claim that has just come within the radius and was not within it before. These are sorted by zone and cell, so the order is the same every time. Claims never change hands yet, so the deltas are only grants. A grant goes to every player within the radius of the claimed cell's centre.

**Interest radius.** The default is 8 chunks (128 m), set with `nexus_server --interest-radius`. This is a starting value, to be tuned once movement and remote players exist in slice 3.

**Realm files.** The server learns each sandbox zone's layout from `core/nexus_server/realms/<Realm>.json`: its id (the persistence id), the minimum corner in world cm, the cell edge in cm, and the number of cells per axis. A claim cell is one sandbox chunk. The launch realms' files are compiled in (`RealmDef::builtin`). `--realm-file` loads another. Claims outside a zone's cells are now refused. The Unreal Engine test `TheDomain.Net.RealmFiles` checks every `ANexusSandboxZone` in the level against its file, including location, cell size, cell counts and that the zone is unrotated and unscaled. A level edit that drifts from its file therefore fails CI instead of putting claims in the wrong place.

## Alternatives considered
- **Euclidean radius.** It is rounder, but no more accurate at chunk resolution, and needs a square root or squared distances in every check.
- **Spatial hash of players per chunk.** It is cheaper than scanning every player for each notice, but at the reference's 100 players per shard the scan is trivial. It can be added behind `audience` if profiling asks for it.
- **Exporting zones from the editor on save.** This avoids hand-written files, but ties the server build to an editor step. A checked file plus a test keeps the server buildable on any machine.
- **Positions over the reliable channel.** Stale positions are worthless, so resending them only adds head-of-line blocking.

## Consequences
- The game must report a position before it hears anything. The UE test `TheDomain.Net.ClaimCell` moves the pawn into the dig site, and checks that a second player far away hears nothing, then is sent the claim when it comes near.
- Every new realm with sandbox zones needs a realm file, which the test then guards.
- Terrain edits and movement in later slices reuse `ChunkCoord`, `player_moved` and `Outgoing` without changing the transport.
