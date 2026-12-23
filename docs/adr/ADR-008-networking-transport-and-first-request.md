# ADR-008: Networking transport, wire format and the first request

## Status
Accepted (slice 1 of the networking plan)

## Context
The master build reference ("Multiplayer Systems") specifies `nexus_net`:

- one authority model for every system: clients send requests, the realm server validates them and pushes what changed;
- a headless Rust realm server (`nexus_server`) with no Unreal Engine;
- a poll-style FFI into the game;
- short-lived connect tickets issued by a gateway.

It left two decisions open, each to be settled by a short spike:

- the transport: `quinn` (QUIC) or `renet` with `renetcode`;
- the wire format: `bitcode` or `rkyv`.

It suggests building in slices. Slice 1 is the transport, the reliable channel and one real request round trip, with `request_claim_cell` as the smoke test.

## Spikes
Both were run on Windows, in release builds, over loopback.

**Transport.** Each spike ran a secure handshake, then 300 round trips on a reliable channel and 300 on an unreliable one.

| | renet 2 + renet_netcode | quinn 0.11 + rustls |
|---|---|---|
| Handshake | 6.7 ms (netcode connect token) | 6.2 ms (TLS 1.3, self-signed certificate) |
| Loopback round trip | about 1.6 ms, set by the spike's 200 µs poll loop | about 80 µs |
| Program size | 0.5 MB | 4.6 MB |
| Crates pulled in | 28 | 73 |
| Threads and runtime | none: the caller polls | a tokio runtime, inside the game process |
| Connect tickets | built in: netcode.io connect tokens | ours to design, on top of TLS |

The round-trip numbers don't decide it. Real latency comes from the network and from the tick rate (30 Hz is 33 ms a tick), not from the library. What decides it:

- renet is poll-based, which is exactly the "call once per tick" FFI the reference asks for.
- It needs no async runtime or extra threads in the game, on the RTX 2060 budget.
- Its netcode connect tokens already are the reference's "short-lived connection tickets issued by the gateway": encrypted with a key that only the gateway and the realm servers hold, tied to a player id the client can't change, valid for a set time, and accepted from one address only.

**Wire format.** The spike encoded a 100-player movement snapshot and a wallet.

| | bitcode 0.6 | rkyv 0.8 |
|---|---|---|
| Snapshot size | 2,929 bytes | 4,012 bytes |
| Encode | 2.0 µs | 0.14 µs |
| Decode | 0.73 µs (full) | 0.2 µs (full), or validated zero-copy access |
| Wallet size | 11 bytes | 32 bytes |

Both cost under a microsecond per snapshot, which is negligible even at 30 Hz. Size is the budget line that matters. bitcode is 27 % smaller on snapshots and about 3 times smaller on small messages, and most messages are small deltas.

## Decision

### Transport and wire format
- **renet 2 with renet_netcode** over UDP.
- Channel 0 (`CHANNEL_RELIABLE`, reliable and ordered) carries requests, responses and notices.
- Channel 2 (`CHANNEL_SNAPSHOTS`, unreliable) is reserved for snapshots from slice 3.
- **bitcode** for every message (`protocol.rs`).
- `PROTOCOL_ID` contains `PROTOCOL_VERSION`, so a client and server built with different message shapes refuse each other at the handshake.

### Messages
| Message | Direction | Contents |
|---|---|---|
| `ClientMessage::Request { id, request }` | client to server | The client picks the id; the `Request` variant says which system handles it. |
| `ServerMessage::Welcome { player, realm }` | server to client | The first message on every connection. |
| `ServerMessage::Response { id, response }` | server to client | The answer to one request. |
| `ServerMessage::Notice(..)` | server to clients | What changed. It goes to everyone in the realm for now; area of interest arrives in slice 2. |

Slice 1 has one request:

- `Request::ClaimCell(CellRef { zone, cell })` takes a claim on a cell.
- Its answer is `Granted`, `AlreadyYours` or `ClaimedByOther { owner }`, or `Response::Refused { reason }` for a zone the realm doesn't have.
- A grant pushes `Notice::CellClaimed`.
- The claim's Shard cost waits for `nexus_economy`.

### Identity and tickets
- A player's id comes only from their ticket. No message can claim to be someone else.
- If a message from a client doesn't decode, the server disconnects that client. Our own clients never send such messages.
- There is no gateway yet:
  - `nexus_server --dev` accepts tickets minted with the public `DEV_KEY`. Anyone can mint those, so `--dev` is for local development only.
  - Without `--dev`, the server needs `--key-file`.
  - The gateway will mint tickets with that key.

### Processes
- **`nexus_server`** (`core/nexus_server`) is the headless realm server.
  - It runs a 30 Hz loop over `NetServer` and a `Realm`.
  - Slice 1's realm is `ClaimRealm`, which holds claims in memory. The persistence tier is still an open decision.
  - The ECS world and terrain edits will move in behind the same `Realm` trait.
- **The game** links `nexus_net` through `NexusNetFFI.h`:
  - `nexus_net_client_connect` takes a ticket.
  - `nexus_net_poll_events` is called once per tick and returns flat `NexusNetEvent`s.
  - `nexus_net_send_request` is the single send path, fed by request encoders such as `nexus_net_encode_claim_cell`.
  - `nexus_net_dev_ticket` mints development tickets.
  - Windows builds also link `bcrypt.lib`, for secure random numbers.
- **`UNexusNetSubsystem`** (game instance) wraps that FFI.
  - It ticks while the game is paused.
  - It exposes `ConnectDev`, `RequestClaimCell`, `GetClaimResult` and `GetKnownOwner`, plus Blueprint events.
  - `-NexusServer=ip:port [-NexusPlayer=id]` connects on start-up. The console commands are `nexus.Connect`, `nexus.Claim` and `nexus.Disconnect`.

### Trying it
```
cargo build --release --workspace
target\release\nexus_server.exe --realm Regolith --dev
```
Then, in the game's console:
```
nexus.Connect 127.0.0.1:5000
nexus.Claim Regolith.DigSite 1 0 2
```

## Tests
- **`nexus_net` unit tests:**
  - messages and tickets round trip;
  - garbage doesn't decode.
- **`nexus_server` tests:**
  - claim rules;
  - an integration test over real UDP: two players claim cells and hear each other's claims, a ticket minted with another key never gets in, and a client that sends garbage is dropped.
- **`TheDomain.Net.ClaimCell`** (automation, PIE): starts a real `nexus_server.exe` and connects through the subsystem as player 1001. It checks the grant, the notice, "already yours", a second player being told 1001 holds the cell, the refusal of a zone from another realm, and leaving.

## Consequences
- The game stays client-thin by construction: the subsystem only records what the server answered and pushed.
- Each new system adds a `Request` variant, a handler on the server's `Realm` and an encoder for the game, all on the same send path.
- The Unreal Engine's own replication is not used. Player movement will be synchronised through `nexus_net` in slice 3, with prediction and reconciliation, as the reference specifies.
- Until a gateway exists, every connection uses development tickets.

## Next slices
Following the reference's order:

1. **Slice 2: area of interest.** Fan notices and deltas out by chunk and claim cell, not to the whole realm. This needs a shared chunk-coordinate type in `nexus_world`.
2. **Slice 3: movement.** Prediction and reconciliation on the unreliable channel, and remote players interpolated (other players visible in the world).
3. **Slice 4: instances.** Instance handoff and the gateway.
