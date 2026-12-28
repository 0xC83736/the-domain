# ADR-020: NPC Combat Resolution (`nexus_combat`)

## Status

Accepted.

## Context

`combat-npc-encounter-system.md` closes a gap `implementation-roadmap.md` §4 flagged:
`weapon-system.md`'s three damage resolvers, `armor-equipment-system.md`'s mitigation
step, and `quest-experience-leveling-system.md`'s combat-kill XP source and
`KillCount` objective all assume an NPC health/death/spawn system exists. This is the
fourth chokepoint crate, alongside `Ledger::apply`, `request_unlock_node` and
`request_turn_in`: `resolve_damage_event` (all three weapon-doc resolvers funnel into
it) and `resolve_kill` (the join point — loot, XP and quest progress from one event).

Unlike the previous three crates, this one's design doc names real dependencies on
crates that already exist in this repo (`nexus_world`, `nexus_net`) rather than only on
sibling gameplay crates built in this same slice. It also references two systems with
no crate yet: `weapon-system.md`'s `WeaponStatBlock`/`armor-equipment-system.md`'s
`ArmorStatBlock`, and `inventory-loot-bank-system.md`'s loot pipeline. This ADR records
how each of those is handled for this slice.

## Decision

### Dependencies: `nexus_world` for `ChunkCoord`, not `nexus_net` yet

`nexus_combat` depends on `nexus_world` directly, but only for `grid::ChunkCoord` —
`NpcInstance::chunk` anchors a spawn to a streamed chunk (design doc §7: "so NPCs
despawn/stop-simulating with their chunk like any other streaming-dependent entity"),
needing no voxel/SVO internals. This matches the design doc's own placement note in
§8: "doesn't need to wait for `nexus_world` to be feature-complete, only for a
chunk-coordinate type to exist."

`nexus_net` is **not** a dependency yet, despite the design doc naming it ("server-side
hit validation needs authoritative positions, which is `nexus_net`'s
movement-reconciliation data"). Inspecting `nexus_net` as built: it exposes
`MoveState { pos: [f32; 3], .. }` and a `Realm` trait that something else implements to
hold per-player authoritative position state — but no concrete `Realm` implementation
exists yet in this repo to call into `resolve_damage_event` from. Taking the Cargo
dependency now, with nothing on the other end to wire it to, would be decorative: an
unused coupling that looks integrated and isn't. Instead, `HitContext` carries plain
`[f32; 3]` positions in the same units (`world cm`) `nexus_net::MoveState::pos` already
uses, so that wiring a real `Realm` implementation's position data into
`resolve_damage_event` later is a call-site change, not a reshape of this crate's own
types.

### `validate_hit` is a distance check, not a raycast

`weapon-system.md` §4's "re-derives it from authoritative positions" is honored at the
shape level (`HitContext` carries both parties' positions, `resolve_damage_event`
checks them server-side before any damage is applied — a client can't claim a hit that
didn't happen), but the check itself is straight-line distance versus the weapon's
range, not a sweep/raycast against world geometry. The three weapon-doc resolvers
(melee sweep, ballistic hitscan/projectile, magic cast) each have their own real hit-
detection math to do before they ever call this chokepoint; that math isn't this
crate's job and isn't built yet. `resolve_damage_event`'s contract is "something
upstream already decided this hit geometrically plausible, now authoritatively settle
the damage" — the distance check is this slice's placeholder for that upstream
decision, not a claim that it replaces real hit detection.

### `WeaponHit`/`EnemyStatBlock` stand in for the real weapon/armor types

`weapon-system.md`'s `WeaponStatBlock` and `armor-equipment-system.md`'s
`ArmorStatBlock` aren't implemented as crates yet. Rather than block this slice on
building those first (a much larger scope than this doc asked for), `nexus_combat`
defines minimal local types with the same field *roles*:

- `EnemyStatBlock { max_health, mitigation: f32 (flat 0..1), resistances: Vec<(DamageType,
  f32)> }` stands in for an NPC "wearing" the real `ArmorStatBlock`.
- `WeaponHit { damage, range_cm, damage_type }` is the one piece of weapon-derived input
  `resolve_damage_event` needs, standing in for the real `WeaponStatBlock`.
- `DamageType::Elemental` takes a free-form `String` rather than a closed enum, since
  the concrete element list isn't built yet (same reasoning ADR-019 gave for leaving
  `Standing` out of `RewardBundle`).

Swapping in the real types later is a type substitution at these three spots, not a
redesign of `resolve_damage_event`'s shape or the mitigation formula itself
(`damage * (1 - mitigation) * (1 - resistance)`, matching the design doc's "same
combat-resolution step" framing from the armor doc).

### Loot is passed through by id, not rolled

`resolve_kill`'s `KillReceipt.loot_table_id` is the enemy's configured table id, carried
through unchanged — this crate does not roll the table or spawn pickups, because
`inventory-loot-bank-system.md`'s pipeline isn't a crate yet. The design doc's own
framing ("no new drop system") supports this: the roll belongs to that pipeline once it
exists, not to combat resolution.

### `resolve_kill` calls into `nexus_quests`, not `nexus_economy` directly

A kill awards XP (`nexus_quests::apply_xp_gain`, using `QuestStore::level_table()` so
combat and quest-reward XP share one level curve — not two copies) and advances any
active `KillCount` objectives (`QuestStore::report_kill_progress`, a new method added in
this slice — see below). It does **not** pay Shards directly; the design doc's kill-
resolution step list (§5) has no Shard payout of its own, only loot/XP/quest-progress.
Shard rewards from combat, if any are ever wanted, would come from a quest's own reward
bundle at turn-in, already handled by `nexus_quests::request_turn_in`.

### Two small additions to `nexus_quests` in this stacked PR

- `QuestStore::level_table(&self) -> &LevelTable` — lets `resolve_kill` call
  `apply_xp_gain` against the same table `QuestStore` already uses internally for quest-
  reward XP, rather than `nexus_combat` owning a second `LevelTable` instance that could
  drift out of sync with the real one.
- `QuestStore::report_kill_progress(player, target_tag, delta)` — the kill-resolution
  join point (design doc §5 step 3) doesn't know which quest or objective index a kill
  should advance, only the target's tag(s). This method walks the player's active
  quests for `KillCount` objectives whose `target` matches and increments each — same
  saturating-at-target, not-chain-logged-per-tick behavior as
  `report_objective_progress`, just addressed by tag instead of by
  `(quest_id, objective_index)`. A tag matching nothing active is a quiet no-op (most
  kills don't feed any quest), consistent with `report_objective_progress`'s existing
  contract that only the gameplay system that owns an event calls in — here, that
  system is `nexus_combat` itself.

### Spawn-density enforcement is explicitly not this crate's job

`EnemyArchetype::density_cap_weight()` is a pure helper (Grunt=1, Elite=2, MiniBoss=4,
Boss=8) that some other system's cap bookkeeping would consult. `CombatStore::spawn_npc`
does not itself enforce any cap — the design doc is explicit that NPC density is "one
more entity class against an existing budget" owned by the shared spatial partition
(`multiplayer-architecture.md` §5), which this crate has no dependency on. Building a
second, parallel cap system here would contradict the design doc's own point.

### Respawn timers deferred

`resolve_kill` despawns (removes) the NPC instance outright; it does not queue a
respawn. The design doc flags the respawn cadence as an open decision (§9, "per-spawn-
point data field, not yet tuned... open whether it's a flat timer or scales with how
many players are in the realm") — nothing to implement yet without a chosen policy.

## Testing

- `def.rs`: a table with unique ids builds; a duplicate enemy id is rejected; density
  cap weights scale with archetype as specified.
- `ledger.rs`: appended events link and verify; tampering with a payload breaks
  verification.
- `combat.rs`: a hit within range mitigates damage by the target's block; a hit out of
  range is refused and deals no damage; a matching elemental resistance further reduces
  damage; a lethal hit kills, awards XP, carries the loot-table id through, and
  despawns the instance (both a Damage and a Kill entry land in this crate's chain); a
  kill advances a matching active quest's `KillCount` objective end-to-end through to a
  successful `request_turn_in`; resolving damage against an unknown instance is
  refused.
- `nexus_quests`: two new tests for `report_kill_progress` — advances only matching
  active `KillCount` objectives (a non-matching tag is a no-op, a matching one
  completes the objective without ever calling `report_objective_progress` by index
  directly); is a quiet no-op for a player with no active quests at all.
- Full workspace: `cargo test --workspace --release`, `cargo fmt --all` (touched only
  this PR's files), `cargo clippy -p nexus_combat -p nexus_quests --all-targets --
  -D warnings` — all clean. (One clippy finding along the way: `resolve_damage_event`
  originally took 9 arguments; grouped the three weapon-derived values into the new
  `WeaponHit` struct to bring it under clippy's `too_many_arguments` threshold — also a
  closer match for "pass the real `WeaponStatBlock`" once that type exists.)

## Alternatives considered

- **Depend on `nexus_net` now, wire `HitContext` from `MoveState` directly.** Rejected
  for this slice — no `Realm` implementation exists yet to call `resolve_damage_event`
  from, so the dependency would have nothing real on the other end. Revisit once a
  game-server-side `Realm` impl exists.
- **Build `weapon-system.md`/`armor-equipment-system.md` as real crates first.**
  Rejected as out of scope for this slice — a much larger undertaking than "give combat
  a health/death/spawn chokepoint," and the local `WeaponHit`/`EnemyStatBlock` stand-ins
  are shaped so that swapping in the real types later doesn't require redesigning this
  crate's chokepoints.
- **Roll the loot table here instead of passing the id through.** Rejected —
  `inventory-loot-bank-system.md`'s pipeline doesn't exist, and this crate shouldn't
  invent a second, throwaway loot-roll implementation that the real pipeline would
  later have to replace wholesale.
- **Have `nexus_combat` enforce its own spawn-density cap.** Rejected — the design doc
  is explicit this is the shared spatial partition's job; a parallel cap here would be
  redundant and could disagree with the real one.
