# ADR-031: Server→client NPC existence/position/health sync

## Status
Accepted (closes the push side of `combat-npc-encounter-system.md` §6;
answers half of "does the wretch currently have any model to be visible
in game" — the other half, UE5-side rendering, is explicitly deferred;
see Alternatives and Follow-up below).

## Context
Prompted by: "does the wretch currently have any model to be visible in
game". Investigating turned up that the Cinder Wretch (and every other
NPC) is entirely server-side: it has real stats, aggroes, is killable,
drops loot, and respawns (ADR-028/029/030) — but nothing syncs its
existence or position to any connected client, and no pawn/actor/mesh
class exists anywhere in `plugins/NexusCore` to render it with even if
something did. `EnemyDef` itself has no mesh/visual-asset field. The
wire protocol only carried point notifications
(`NEXUS_NET_EVENT_NPC_KILLED`/`_AGGROED`/`_LOST_AGGRO`) — nothing like
"here is what's near you right now."

Given no live Unreal Editor session is available in this environment
(as throughout this project's history), this ADR scopes and implements
only the engineerable, repo-only half: getting NPC existence, position
and health onto the wire and into the client, ready for a pawn/mesh to
read from once one exists. The UE5-side actor/mesh/Blueprint work is
out of scope here and remains a separate, still-open item.

## Decision
**Extend the existing player-snapshot mechanism, rather than build a
new one.** `Realm::snapshots()` already computes, once per server tick,
a per-viewer AOI-filtered list of nearby players, sent as
`ServerMessage::Snapshot` on the unreliable `CHANNEL_SNAPSHOTS` channel
and smoothed client-side by `RemoteView`'s interpolation buffer. Rather
than inventing a parallel `Notice`-based broadcast (`NpcSpawned`/
`NpcMoved`/`NpcDespawned`, with its own bookkeeping), this adds a
sibling `NpcSnapshot` list to the same message, reusing the same
per-viewer `at`/`self.radius` AOI filter already computed for players.
This is the smaller, more idiomatic change, and it reuses
already-tested filtering logic rather than duplicating it.

- **`NpcSnapshot { instance, enemy_id, pos, health_fraction }`**
  (`nexus_net::protocol`) — a new struct alongside `PlayerSnapshot`.
  `health_fraction` (not raw health) is sent so a client never needs the
  enemy table just to draw a health bar; it's computed server-side as
  `(health / max_health).clamp(0.0, 1.0)`. `PROTOCOL_VERSION` bumped
  19 → 20 (folded into `PROTOCOL_ID`, so an old client/server pair
  simply fails the handshake instead of silently misreading the new
  field — the same scheme every prior protocol change in this project
  has relied on, e.g. ADR-029's 18→19 bump).
- **`ServerMessage::Snapshot` gained `npcs: Vec<NpcSnapshot>`.**
  `Realm::snapshots()`'s trait signature changed from
  `Vec<(PlayerId, Vec<PlayerSnapshot>)>` to
  `Vec<(PlayerId, Vec<PlayerSnapshot>, Vec<NpcSnapshot>)>` — aliased as
  `ViewerSnapshots` (a `pub type` in `nexus_net::server`) once clippy's
  `type_complexity` lint flagged the inline tuple-of-tuples as hard to
  read.
- **NPC positions are *not* interpolated, unlike players.** No NPC AI
  tick loop exists yet (`combat-npc-encounter-system.md` §3) — an NPC's
  position is either constant (while alive) or an instantaneous jump
  (on respawn, ADR-030). Interpolating a value that never moves
  continuously would be smoothing noise, not motion, so
  `NetClient::remote_npcs()` is backed by a much simpler
  "replace-whole-list-on-every-newer-snapshot" cache
  (`remote_npcs: Vec<NpcSnapshot>` + `remote_npcs_time: f64`, with a
  local monotonic-time guard), deliberately not routed through
  `RemoteView`'s interpolation buffer at all.
- **FFI**: `NexusNetNpc` (`#[repr(C)]`) and
  `nexus_net_remote_npcs(client, out, cap) -> usize` added to
  `nexus_net::ffi`, mirroring `NexusNetRemotePlayer`/
  `nexus_net_remote_players` exactly. `NexusNetFFI.h` updated with the
  matching struct and declaration, following the additive,
  header-stays-in-step discipline this project has kept since the
  28 Dec 2026 header catch-up noted in that file's own top comment.
  **Not yet verified against a live UE5/MSVC compile-and-link pass** —
  same caveat as every other FFI addition in this project's history
  (e.g. PR #76).
- **Opportunistic fix, found while touching the same code path**:
  `RealmState::player_left` now also does
  `self.npc_targets.retain(|_, target| *target != player)`. ADR-029's
  own doc comment had named "an NPC whose target disconnects without
  moving again stays aggroed forever" as a known v1 gap; `player_left`
  already existed as the right hook, it just wasn't wired to clean up
  `npc_targets`. One line closes it. (A `NpcLostAggro` notice is still
  not sent on this path, since `player_left` has no `Outgoing`-return
  capability — the same structural limitation `tick()` has; left as is,
  since adding that capability is a separate, larger change.)

## Testing
- `nexus_net`'s existing protocol-level bitcode round-trip test and
  packet-fit test updated to construct `Snapshot` with the new `npcs`
  field.
- New `nexus_server` in-process unit test
  `players_see_only_the_npcs_near_them_with_a_correct_health_fraction`:
  spawns one NPC near player 1 and one far away (at player 2's
  position), confirms each viewer's snapshot only contains the NPC(s)
  within their own AOI radius, confirms the near NPC's
  `health_fraction` drops from `1.0` to `0.5` after a 50%-damage
  `ResolveHit`, and confirms player 2 — who stands exactly where the far
  NPC was spawned — correctly sees that one (not the one near player 1).
- New real-network round-trip test
  `a_spawned_npc_is_visible_over_the_wire_and_its_health_fraction_updates`
  (`nexus_server/tests/round_trip.rs`): connects over real UDP, confirms
  a client standing far from a spawned NPC sees none, walks to the
  NPC's position and confirms it appears with `health_fraction == 1.0`,
  lands a 50%-damage `ResolveHit`, and confirms the next snapshot shows
  `health_fraction == 0.5`. Reuses the existing `TestServer::start_with_enemy`
  constructor built for ADR-030's own round-trip test.

`cargo build --workspace`, `cargo test --workspace` (all green), and
`cargo clippy --workspace --all-targets` are clean — only the three
pre-existing, unrelated workspace-dependency warnings remain.

## Bugs found while testing
- First draft of the new unit test asserted player 2 (standing at the
  far NPC's exact spawn position) would see *no* NPCs — wrong, since
  that NPC is correctly within their own AOI radius. Test-design
  mistake on my part, not a production bug; fixed the assertion to
  expect player 2 sees the far NPC specifically (not the near one).

## Alternatives considered
- **A new `Notice`-based NPC broadcast** (`NpcSpawned`/`NpcMoved`/
  `NpcDespawned`). Rejected: would duplicate the AOI-filtering and
  per-viewer bookkeeping the snapshot mechanism already has working and
  tested for players, for no benefit — NPCs don't need "moved" events
  at all yet (see interpolation decision above), and "spawned"/
  "despawned" reduce to "is or isn't in this tick's snapshot," which the
  simpler list-replacement client cache already captures for free.
- **Routing NPCs through `RemoteView`'s interpolation buffer** (same as
  players). Rejected: nothing moves continuously yet to interpolate —
  see the dedicated point in Decision above. Revisit once an NPC AI tick
  loop exists.
- **Sending raw `health`/`max_health` instead of a precomputed
  `health_fraction`.** Rejected: a client-side health bar needs the
  fraction, not the absolute numbers, and computing it server-side
  means a client never needs to carry (or go stale on) a copy of the
  enemy table just to render one. `max_health` from a stale or
  not-yet-loaded enemy table on the client would be a worse failure mode
  than a server that already has the authoritative table in hand.
- **Doing the UE5-side pawn/mesh work in this same pass.** Rejected:
  this environment has no live Unreal Editor session (same limitation
  noted throughout this project, e.g. ADR-026/027's Cinderreach FFI
  work), so there is no way to author, compile-check or visually verify
  a Blueprint/actor/mesh pipeline here. Scoping this ADR to the
  server→client sync half keeps it a complete, testable, mergeable unit
  on its own, with the remaining half explicitly named rather than
  silently dropped.

## Follow-up (explicitly not done here)
Making the Cinder Wretch actually *visible* in-game still needs, on the
UE5 side, in a live Editor session: an NPC pawn/actor class, a mesh
(even a placeholder) and material assigned to it, and Blueprint or C++
wiring that reads `nexus_net_remote_npcs` each tick and
spawns/moves/despawns/destroys actors to match — plus a health-bar
widget driven by `health_fraction`. None of that is started. This ADR
only delivers the data such a pipeline would consume.
