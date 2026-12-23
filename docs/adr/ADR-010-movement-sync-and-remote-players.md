# ADR-010: Movement sync and remote players

## Status
Accepted (slice 3 of the networking plan). It departs from the master build reference on one point, server-side simulation, explained below.

## Context
The master build reference makes movement the one exception to wait-for-the-server: client-side prediction with server reconciliation. The client applies input at once and sends it with a sequence number. The server simulates authoritatively and returns a tagged position. The client then replays the newer inputs from the correction. Remote players are interpolated, never predicted. The security section adds server-side plausibility checks (maximum speed, collision against the authoritative world) that reject and snap-correct.

`nexus_server` has no collision geometry. The Concourse and Regolith are Unreal Engine levels: walls, platforms and Nanite meshes the headless server cannot load. Only the sandbox zones' voxels exist in Rust, and the server doesn't hold those yet either. A server that simulated characters from input would walk them through walls and off the edge of every platform, then correct the client into the same place.

## Decision

**The client simulates; the server checks.** The game keeps Unreal Engine's `CharacterMovementComponent` as is and reports the result. `ClientMessage::Move { epoch, seq, state }` carries position, velocity, facing and an airborne flag, on the unreliable channel, up to `MoveRate` (30) times a second. The server accepts a move if it could have happened in the time since the last accepted one: horizontal speed, climb and fall are each bounded, plus a little slack. Elapsed time is capped at 0.5 s, so standing still doesn't bank a teleport. The limits are generous (12 m/s horizontal, 15 m/s up, 60 m/s down, 1.5 m slack) and per realm, in the realm file's optional `movement` block. Only the newest current-epoch move per update is judged. Non-finite values are always rejected. A player's first move places them. Checking it against the realm's spawn points waits for the gateway.

**Rejected moves are corrected.** The server keeps the last accepted state and replies on the reliable channel with `ServerMessage::Correction { epoch, seq, pos }`. The epoch then goes up by one. Moves from the old epoch, sent before the client heard of the correction, are ignored, so one bad move costs one correction, not a storm. The client reconciles: it adopts the epoch and moves the character to the server's position plus whatever it moved since the rejected move (`ClientEvent::Corrected`). The jump that caused the rejection is undone, and legitimate movement after it is kept.

**Snapshots and interpolation.** Every server update (30 Hz), each player gets `ServerMessage::Snapshot { time, players }` on the unreliable channel. It lists the other players within the interest radius (ADR-009), with full state. Anyone missing has left range. A 100-player snapshot is under 4 KB. `nexus_net::interp::RemoteView` keeps the recent samples per player and shows them 0.1 s (about three ticks) behind the newest snapshot. It interpolates position, velocity and facing (the short way round), ignores late or repeated snapshots, and eases its clock toward the target delay. All of this is in Rust and unit-tested. The game reads the result with `nexus_net_remote_players` once per frame.

**Remote players in the game.** `UNexusNetSubsystem` spawns an `ANexusRemotePlayer` for each player in range, moves it each frame, and destroys it when they leave or the connection drops. It's an `ACharacter` whose `UNexusRemoteMovementComponent` simulates nothing. It only holds the velocity, acceleration and walking or falling mode that the animation Blueprint (`ABP_Unarmed`) reads, so remote players walk, run and fall with the right animation. It copies the local player's body mesh, animation class and avatar assets, and wears the default avatar until appearance sync (below).

**The pause menu no longer pauses online.** Connected to a realm server, opening the menu stops only the player's movement and look input. The world, the connection and the other players keep going. Offline it still pauses.

**Development bots.** `nexus_server --dev-bots N` adds N stand-in players walking circles in the realm's first zone, at the height of the first real player. Remote players can then be seen without a second machine. Their ids count down from 9×10¹⁸, which stays positive as an `int64` in Blueprint.

`PROTOCOL_VERSION` is now 3.

## Why not simulate on the server now
- **No geometry.** Without the levels' collision, server simulation is wrong wherever a wall, step or platform matters, which is everywhere in the Concourse.
- **The check catches what simulation would.** Speed and teleport hacks are the threats the reference names. Plausibility checks reject both. What they miss is walking through walls, which needs collision on the server whichever model is used.
- **It keeps the door open.** The protocol already carries sequence numbers and corrections, and reconciliation already replays from the corrected move. When the server gets collision, from exported level collision plus the authoritative voxels, `player_moved` can simulate from input instead. Clients would then send input alongside state, without new message types.

## Alternatives considered
- **Input-only moves with Rust-side simulation** (the reference as written). Deferred for the reason above.
- **Unreal Engine's own replication** (a listen or dedicated UE server). Ruled out by ADR-008: the realm server is headless Rust.
- **Extrapolating remote players.** It hides latency but overshoots on every stop and turn. The reference asks for interpolation.
- **Delta snapshots.** They come with the ECS replication system (the reference's dirty-bit delta sync). Full snapshots of a few dozen players are small enough at 30 Hz for now.

## Consequences
- A modified client can still walk through walls within the speed limits. Collision on the server closes that, and it is now the main open item for movement.
- Anything that teleports the local pawn while connected (respawn, debug teleports) needs a server-side counterpart, or it gets corrected back. Realm travel is unaffected: it reconnects.
- Remote players all look the same until appearance travels. The reference's compact appearance block, sent on entering interest and cached by hash, is the next step for this slice.
- UE tests: `TheDomain.Net.Movement` covers a remote player walking, a correction after a 50 m teleport, the pause menu staying unpaused online, and the remote player leaving. `TheDomain.Net.ClaimCell` now brings its third player in near instead of teleporting.
