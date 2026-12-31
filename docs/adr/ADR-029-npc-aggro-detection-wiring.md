# ADR-029: Wiring NPC aggro to the detection chokepoint in `nexus_server`

## Status
Accepted (first real-time caller of `nexus_combat::resolve_detection_check`:
server-authoritative aggro/de-aggro state and two new client-visible
notices; still missing a real per-player stealth profile and an NPC AI
tick loop — see Context and the "known v1 limitations" doc comment on
`RealmState::update_npc_aggro`).

## Context
ADR-028 built `nexus_combat::stealth` — `DetectionProfile`,
`StealthProfile`, `resolve_detection_check` — as a pure, stateless
chokepoint, deliberately leaving its first real caller (NPC aggro,
`combat-npc-encounter-system.md` §3's Idle/Patrol→Aggro transition,
replacing the doc's flat `aggro_range` proximity check) to a later,
server-side pass, since that's `nexus_server`'s job and needed new
per-instance state nothing built yet. This is that pass.

**Where to hook it in.** Player movement doesn't flow through the
`Request`/`Notice` request-response enum at all — it's a separate
`MoveReport`/`InputFrame` mechanism consumed by `RealmState::player_moved`,
already a `Realm` trait method returning `Result<Vec<Outgoing>, MoveState>`
on every accepted move (both a brand-new player's first placement and
every subsequent move). That return type already carries outgoing
notices out to the caller, unlike `RealmState::tick`, which (per
`verdance-realm-system.md`'s light-phase work, PR #89) has no return
value at all — a tick-driven aggro check couldn't broadcast anything
today. So `player_moved` is the only chokepoint that both (a)
knows the server's own authoritative position for the moving player
(`p.sim.position`, the same trust model `ResolveHit`/`EditTerrain`
already use — never a client-supplied position) and (b) can already
carry a notice out. This means the check runs only when a player moves,
never on a timer and never for any other player's movement — named
explicitly as a v1 limitation rather than silently accepted.

**NPCs have no behavior state today.** `combat::NpcInstance` only
tracks `{instance_id, enemy_id, chunk, pos, health}` — no aggro/target
field at all, and no NPC movement or AI loop exists anywhere. Rather
than add a `BehaviorTier` field to `NpcInstance` itself (`nexus_combat`
owning content-authored enemy *data*, not per-realm live *aggro* state —
same separation the doc's own §6 draws between `DetectionProfile`/
`StealthProfile` as components and whatever tracks them live), this adds
a `RealmState::npc_targets: HashMap<NpcInstanceId, PlayerId>` — server-side,
ephemeral bookkeeping, the same category as `self.players` or
`self.harvest_instances`: not persisted, rebuilt from nothing on restart,
same as every spawned `NpcInstance` itself already is.

## Decision
- **`CombatStore::instances(&self) -> impl Iterator<Item = &NpcInstance>`**
  (`nexus_combat`) — the one addition needed there: a way to scan
  spawned instances without `nexus_server` keeping a second, duplicate
  index of its own.
- **`RealmState::npc_targets: HashMap<NpcInstanceId, PlayerId>`** — which
  player, if any, each NPC instance is currently aggroed onto. Absent
  from the map means idle/patrol.
- **`RealmState::update_npc_aggro(player) -> Vec<Outgoing>`** — called
  from both branches of `player_moved` (a brand-new player's first
  placement, and every subsequent accepted move). For each spawned NPC
  instance:
  - Skipped by distance *unless* it's already aggroed on this exact
    player, in which case it's always re-checked regardless of distance.
    (Without this carve-out, walking far enough away to leave the AOI
    interest radius would leave the NPC stuck aggroed forever instead of
    de-aggroing — caught by this PR's own test before it was named a
    "limitation" that didn't need to exist.)
  - Builds its `DetectionProfile` via `detection_profile_for_enemy`, and
    checks `resolve_detection_check` against the player's position and
    `StealthProfile::UNSTEALTHED` (see limitations below).
  - On a fresh detection: records the target in `npc_targets` and emits
    `Notice::NpcAggroed { instance, enemy_id, target }`.
  - On losing detection of its current target: clears the entry and
    emits `Notice::NpcLostAggro { instance, enemy_id }`.
  - An NPC already aggroed on *a different* player is left alone (no
    contested/refreshed aggro in v1 — named below).
- **Two new `Notice` variants** (`nexus_net::protocol`, `PROTOCOL_VERSION`
  18→19): `NpcAggroed { instance, enemy_id, target }` and
  `NpcLostAggro { instance, enemy_id }`, broadcast to the same
  chunk-radius audience `Notice::NpcKilled` already uses. Purely
  presentational — `npc_targets` is already authoritative server state
  the moment it's updated, same as every other notice in this codebase.
- **`NexusNetEvent` FFI mapping** (`nexus_net::ffi`) — both notices fit
  the existing generic flat event struct with no layout change at all:
  `NEXUS_NET_EVENT_NPC_AGGROED = 31` (`player` = instance id, `cell[0]`
  = enemy id, `cell[1]` = target player id, truncated to `i32` — same
  convention `PARTY_JOINED`/`PARTY_LEFT` already use) and
  `NEXUS_NET_EVENT_NPC_LOST_AGGRO = 32` (`player` = instance id, `code`
  = enemy id). `NexusNetFFI.h`'s matching constants were added in the
  same PR (unlike the Cinderreach FFI work, this is an inert, pure-data
  header addition to an already-linked, already-functioning mechanism —
  no new extern "C" function, no struct layout change, nothing a live
  Unreal Editor session is needed to verify), though no UE5-side
  consumer logic for these two event kinds exists yet — that's for
  whoever builds the client-side aggro indicator.

**Known v1 limitations** (documented in full on
`RealmState::update_npc_aggro`'s own doc comment, named here rather than
silently accepted):
- An NPC already aggroed onto some player is never offered a different
  target, and an NPC whose target disconnects without moving again
  stays aggroed forever (no player-left hook exists yet either).
- Every player presents `StealthProfile::UNSTEALTHED` to every NPC — no
  `Player` field yet carries a real stealth profile, because no
  per-player equipment-component store exists to derive
  `movement_stealth_mult`/`equipment_stealth_mult`/`noise_spike` from
  (the same gap ADR-028 already named). Every player looks identical to
  every NPC today.
- NPCs are omnidirectional observers (`detection_profile_for_enemy`
  sets `sight_cone_angle: 0.0`; content-authored facing isn't modeled),
  so the `observer_forward` passed in is an arbitrary non-zero vector,
  never actually consulted.
- `current_tick` is `self.clock` (continuous seconds) truncated to
  `u64`, not a real per-tick counter — harmless today since
  `StealthProfile::UNSTEALTHED` has no `temporary_override` or
  `noise_spike` for a tick value to matter against, but worth
  revisiting once either exists on a real player stealth profile.

## Testing
A new `nexus_server` test,
`moving_into_an_npcs_detection_radius_aggroes_it_and_moving_back_out_deaggroes_it`:
places a player outside an enemy's `aggro_range_cm` (no notice), moves
them inside it (`NpcAggroed`, with the right instance/enemy/target),
moves again while still in range (no re-fire — already aggroed on this
player), then moves back out (`NpcLostAggro`). The first draft of this
test caught the AOI-distance bug named above: de-aggro silently never
fired until the already-aggroed carve-out was added. `cargo build
--workspace`, `cargo test --workspace` (103 passed in `nexus_server`,
every other crate unaffected) and `cargo clippy -p nexus_server -p
nexus_combat -p nexus_net --all-targets` are all clean — no new
warnings beyond the three pre-existing, unrelated workspace-dependency
ones.

## Alternatives considered
- **A `BehaviorTier`/aggro-target field on `combat::NpcInstance` itself.**
  Rejected: `nexus_combat` holds content-authored enemy *data*
  (`EnemyDef`) and a few of its instantiations; live per-realm aggro
  bookkeeping is a `nexus_server` concern, the same split the design
  doc already draws between components and whatever tracks them.
  `RealmState::npc_targets` keeps that boundary.
- **Driving the check from `RealmState::tick` instead of
  `player_moved`.** Rejected for this pass: `tick` has no return value
  to carry outgoing notices through (same gap the Verdance light-phase
  work already ran into), and there's no NPC movement/AI loop yet for a
  tick-driven check to meaningfully re-evaluate against besides "did any
  player move" — which `player_moved` already tells us directly, for
  free, with less to re-derive.
- **Letting a newly-detecting player steal aggro from an NPC already
  aggroed on someone else.** Rejected for v1: no leash-range/threat
  model exists to decide who "should" hold aggro in a contested case,
  and getting that wrong (thrashing between two players) is worse than
  the documented, simpler limitation of "first detected, stays until
  that exact player loses detection."
- **A real per-player `StealthProfile` in this same pass (wiring it to
  equipped armor's `stealth_mult`/movement state).** Rejected for scope:
  no per-player equipment-component store exists anywhere yet to read
  from (ADR-028 already named this gap) — building one is its own,
  larger, unrelated piece of work, not specific to aggro wiring.
- **Skipping the `NexusNetFFI.h` constant update, deferring it the way
  earlier Request/Notice work sometimes left the header to catch up in
  a later batch (e.g. PR #76).** Rejected here specifically: unlike a
  new encoder function or a struct layout change, a header-only
  `uint32_t` constant carries zero compile risk and needs no live
  engine session to verify, so there's no reason to leave it stale.
