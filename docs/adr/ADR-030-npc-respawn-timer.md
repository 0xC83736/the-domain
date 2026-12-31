# ADR-030: A flat NPC respawn timer, and the `npc_targets` cleanup it exposed

## Status
Accepted (settles `combat-npc-encounter-system.md` §9's open "respawn
timers" decision; also fixes a gap in ADR-029's just-merged aggro
wiring — `npc_targets` was never cleared when its instance was killed).

## Context
Prompted by: "would we be in a good place to add the first enemy-npc-ai
that can be farmed at this point to test the latest work?" Investigating
turned up two things:

1. Cinderreach already has real, farmable-shaped enemy content from PR
   #78 (Cinder Wretch, Slag Warden — real `aggro_range_cm`, armor, loot
   tables), so no new content-authoring was needed. The actual blocker
   is that `nexus_combat::CombatStore::resolve_kill` permanently removes
   a killed instance — its own doc comment already named this as
   `combat-npc-encounter-system.md` §9's unresolved "respawn timers"
   open decision. Without a respawn, an enemy is a one-shot kill, not
   something to farm.
2. A real gap in ADR-029's own just-merged work: `RealmState::npc_targets`
   is never cleaned up when an aggroed NPC is killed via `ResolveHit`.
   Since instance ids are never reused, this particular stale entry is
   inert rather than actively wrong (it can never match a future
   instance) — but it's a leak, and it would have been silently
   confusing to debug later. Worth fixing alongside the respawn work
   that also touches `ResolveHit`'s kill handling.

## Decision
- **`NPC_RESPAWN_SECONDS: f64 = 30.0`** (`nexus_server`) — a flat
  placeholder, not scaled with player count, following the same
  "simplest default, nothing yet pushes toward the other" discipline
  already used for `UNCLAIMED_DIG_YIELD_FRACTION` and similar constants.
  Measured against `RealmState::clock` in real continuous seconds —
  deliberately *not* `CLAIM_EPOCH_SECONDS` (24 real hours), which is
  already flagged elsewhere in this codebase as too coarse for anything
  game-paced.
- **`PendingRespawn { enemy_id, chunk, pos, respawn_at }`** — a private,
  ephemeral `nexus_server`-only struct. `nexus_combat::resolve_kill` is
  deliberately left untouched: a respawn is always a brand-new
  `NpcInstanceId` via the existing `spawn_npc` chokepoint, never the
  dead instance returning. This keeps the same crate boundary ADR-029
  already drew for `npc_targets`: content-authored data and instance
  mechanics stay in `nexus_combat`; live, per-realm scheduling state
  stays in `nexus_server`.
- **`RealmState::npc_respawns: Vec<PendingRespawn>`** — queued on every
  kill, drained by a new `respawn_due_npcs` inherent method called at
  the end of `tick()`. A respawn whose enemy id no longer exists in the
  realm's current enemy table (only possible if `with_enemies` swapped
  tables between the kill and the respawn — can't happen from a live
  kill, since the id just came from one) is silently dropped rather than
  retried forever.
- **No new wire protocol for the respawn itself.** NPC existence and
  position were never broadcast to clients at all (a pre-existing gap
  this doesn't widen — nothing yet syncs spawned NPCs to observers), so
  a respawn is exactly as "visible" as the original spawn already was.
  Whoever builds that sync gets both for free.
- **The `npc_targets` cleanup**: `ResolveHit`'s kill handling now does
  `self.npc_targets.remove(target)` in the same branch that queues the
  `PendingRespawn`, right before the existing kill-receipt handling.

## Testing
Two new tests:
- `nexus_server`'s in-process unit test
  `a_killed_npc_respawns_and_can_be_farmed_again`: aggroes an NPC, kills
  it, confirms it's gone (`npc_instance_count() == 0`) immediately and a
  moment later, waits out `NPC_RESPAWN_SECONDS` via a simulated `tick`,
  confirms a fresh instance exists, and confirms that instance can be
  aggroed again.
- A new real-network round-trip test in
  `nexus_server/tests/round_trip.rs`,
  `an_npc_can_be_aggroed_killed_and_farmed_again_after_it_respawns`:
  the full loop over a real UDP connection — connect, walk into a real
  spawned NPC's aggro range (`NpcAggroed`), land a lethal `ResolveHit`
  (`NpcKilled`), wait out the respawn window, then walk away and back in
  and confirm a *different* instance id aggroes. This is slow (~30 real
  seconds, since the timer runs against the server's real clock) but
  proves ADR-029's aggro wiring and this respawn timer work together
  end to end, the way a real client would actually see them — not just
  through the existing in-process `RealmState::tick(Duration)` shortcut.
  Caught two real bugs while writing it, both fixed (see below).

`cargo build --workspace`, `cargo test --workspace` (all green, 103+2
in `nexus_server`), and `cargo clippy -p nexus_server --all-targets` are
clean — no new warnings beyond the three pre-existing, unrelated
workspace-dependency ones.

## Bugs found while testing
- **`request`/`wait_for` silently drop a notice that arrives in the
  same batch as the response it's waiting for.** `wait_for` returns the
  first event matching its predicate and discards the rest of that
  `client.update()` batch — so a lethal hit's `Response::HitResolved`
  and its `Notice::NpcKilled` can arrive together and the notice gets
  lost. Not a new bug (the helper itself is unchanged, pre-existing in
  this file), but previously unexercised by any test that needed both
  from one request. Fixed by using the existing (also pre-existing)
  `request_then` helper instead, which was built for exactly this.
- **A single real `std::thread::sleep` across the respawn wait drops
  the connection.** `nexus_net::ticket::TIMEOUT_SECONDS` is 15 seconds
  without packets before either side drops the session — well under
  `NPC_RESPAWN_SECONDS` (30s). The client-side netcode layer only sends
  its own keepalives when `NetClient::update` is actually called, so a
  test that just sleeps real wall-clock time without polling the client
  silently loses the connection partway through the wait, and every
  assertion after it sees nothing. Fixed by waiting with the existing
  `listen()` helper (polls `client.update()` every `STEP` for the whole
  duration) instead of a bare sleep.

## Alternatives considered
- **Scaling the respawn timer by player count or realm population.**
  Rejected for v1: no per-realm population signal is read anywhere else
  for a similar purpose yet, and a flat timer is the simpler default
  until something concrete pushes toward the other (matching this
  project's existing placeholder-constant discipline).
- **Reviving the dead `NpcInstanceId` instead of spawning a fresh one.**
  Rejected: `CombatStore` doesn't support resurrecting a removed
  instance without changing its own invariants (ADR-029 already
  decided instance ids are a `nexus_combat` concern); a brand-new
  instance via the existing `spawn_npc` chokepoint needs no changes
  there at all.
- **Broadcasting a respawn notice to nearby players.** Rejected for
  this pass: there's no existing notice for "an NPC now exists" at all
  (spawning was never visible to clients either), so adding one just
  for respawn would be inventing a protocol feature nothing else uses
  yet, ahead of whoever builds real NPC-existence sync.
- **Folding this into ADR-029 as an amendment instead of a new ADR.**
  Rejected: ADR-029 is already merged and describes a complete, coherent
  piece of work (the aggro wiring) on its own; the respawn timer is a
  related but separable decision with its own alternatives worth
  recording on their own terms, even though it touches the same
  `ResolveHit` handler.

## Addendum, 2026-12-31 (same day): jittered instead of flat
Widened `NPC_RESPAWN_SECONDS` (a single flat 30s) into
`NPC_RESPAWN_SECONDS_MIN`/`NPC_RESPAWN_SECONDS_MAX` (5s..20s), so
several NPCs killed around the same moment don't all pop back in
lockstep. Rolled via a new `roll_respawn_delay(seed)`, seeded per-kill
from the dead instance's id combined with the kill's clock time —
deterministic for a given seed (so a test can reason about it), but
different across kills even if the same enemy is farmed repeatedly in
quick succession.

Followed the same no-`rand`-crate discipline `nexus_equipment::itemization`
already established for rarity/affix rolling: a small, dependency-free
splitmix64-style hash (`nexus_server::hash_u64`, mirroring that module's
own `hash_u64`/`roll_unit` exactly) scaled into the target range, rather
than adding the `rand` crate for one scalar. Duplicated rather than
shared across crates, since itemization rolling and respawn timing are
unrelated concerns that happen to want the same small utility — the two
existing tests (the in-process unit test and the real-network
round-trip test) were updated to wait out `NPC_RESPAWN_SECONDS_MAX`
(the worst case) rather than an exact value, and both still pass.
