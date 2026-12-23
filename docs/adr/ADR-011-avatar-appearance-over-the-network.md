# ADR-011: Avatar appearance over the network

## Status
Accepted (follows slice 3 of the networking plan)

## Context
After ADR-010, other players moved in the world but all wore the default avatar. The master build reference says a look should travel as "a compact parameter block (slider values plus item ids, about 100–200 bytes), sent once on spawn and cached by hash". The interim avatars (ADR-007) have eight fields: body, three colours, finish, height, headgear and backpack.

## Decision

**A 25-byte block.** `FNexusAvatarAppearance::ToBlock` writes a format version byte (1), then body, finish, headgear and backpack (one byte each), height, and the three colours' RGB channels. Height and colours are each a 16-bit fraction of their range, so the error is 1/65535: far inside the struct's equality tolerance, and invisible. `FromBlock` refuses other versions and other lengths, and sanitizes what it reads, so a hostile block can't produce an invalid avatar. When the owned base mesh arrives with its ~100 sliders, the block gets a new version, and the server doesn't change.

**The server doesn't read looks.** `Request::SetLook(bytes)` stores up to 256 bytes per player (`MAX_LOOK_BYTES`), answered with `Response::Ok`, or refused if larger. Looks are opaque to `nexus_server`: the game owns the format, and the server only bounds the size.

**Snapshots name looks by hash.** Each `PlayerSnapshot` carries `look`, the block's 64-bit FNV-1a hash (0 for none). Before a snapshot first names a hash to a viewer, the server sends that viewer the block once, as a reliable `Notice::Look { hash, block }`. It remembers which hashes each viewer has had, so a look shared by many players, or seen again after leaving range, is never resent. The client caches up to 1,024 blocks by hash and never surfaces the notice as an event. The game asks for a block with `nexus_net_look(client, hash, …)`.

**In the game.** `UNexusNetSubsystem` sends the local pawn's look on connecting and again whenever it changes. It compares blocks each tick, which costs a 25-byte encode, so edits in the avatar editor go out as they happen. Each `ANexusRemotePlayer` applies a look once its block is in the cache (`ApplyLook`), through the same `UNexusAvatarComponent::SetAppearance` the editor uses. Until then it wears the default.

`PROTOCOL_VERSION` is now 4.

## Alternatives considered
- **Looks inside every snapshot.** 25 bytes per player at 30 Hz is wasted bandwidth for something that rarely changes.
- **The JSON profile.** About 300 bytes and needs a parser. The block is a twelfth of the size and has fixed layout.
- **The server parsing and validating looks.** It would tie the headless server to the avatar format. Bounding the size and sanitizing on the client is enough, because a look can't affect anyone's gameplay.

## Consequences
- Remote players wear their own avatars, including body, colours, finish, height, headgear and backpack. UE tests: `TheDomain.Player.AvatarAppearance` covers the block round trip and refusals. `TheDomain.Net.Movement` checks a second player's look on their character, and that they receive ours.
- Development bots (`--dev-bots`) set no look and wear the default.
- Changing the block format means a new version byte. Old clients refuse new blocks and show the default rather than misreading them.
