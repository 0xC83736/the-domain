# ADR-019: Quests, XP and Leveling (`nexus_quests`)

## Status

Accepted.

## Context

`quest-experience-leveling-system.md` fills a gap `skills-progression-system.md` §4
deliberately left open: that doc treats XP gain and level-up as "existing/assumed
gameplay systems" feeding `PlayerProgressionComponent.xp`/`level`, and specifies only
what happens *after* a level crosses a threshold (skill points awarded via
`ProgressionStore::grant_level`). This ADR records the crate that supplies the missing
piece — `apply_xp_gain` — plus the quest system that is its primary caller.

Like `nexus_economy::Ledger::apply` and `nexus_progression::request_unlock_node`, this
is a third chokepoint: nothing outside `nexus_quests` is permitted to set a completed-
quest bit, credit XP, or flip a `QuestFlag(id)` bit. UE5/Blueprint pushes available
quests and pulls `request_accept_quest`/`request_turn_in`; it never computes quest
state itself.

## Decision

### Crate placement and dependencies

`nexus_quests` is a sibling to `nexus_economy` and `nexus_progression`, depending on
both directly:

- `nexus_economy`, because quest rewards settle as a `QuestReward` faucet transaction
  through `Ledger::apply` — the same chokepoint vendor sales and crafting byproducts
  already use.
- `nexus_progression`, because `apply_xp_gain` calls back into
  `ProgressionStore::grant_level` once it knows a level was crossed, and because the
  completed-quest and quest-flag bitsets reuse `nexus_progression::NodeBitset` rather
  than a third hand-rolled bitset type — both are "one bit per u32 id," the same shape
  `UnlockedNodesComponent` already needed for the same "flat cost at hundreds of
  realms" reason.

No dependency on `nexus_net` yet. Party-shared objective progress
(`party-guild-social-system.md` §4's `party_shareable` flag) needs it, but looping over
party members is out of scope for this slice — the single-player chokepoints are
complete and testable without it, and adding the dependency only to leave it unused
would be premature.

### `credit_xp` added to `nexus_progression::ProgressionStore`

`apply_xp_gain` needed a way to add to a player's XP total without going through
`grant_level` (which both sets level *and* appends a skill-point chain entry — the
wrong shape for "just credit some XP"). Added
`ProgressionStore::credit_xp(player, amount) -> u64` as a one-line primitive:
no level resolution, no chain entry. `nexus_quests` owns the level table and the
decision of *when* a level-up fires; `nexus_progression` still owns writing the
result. This mirrors the existing split where `nexus_quests::request_turn_in` decides
a Shard payout is due but `nexus_economy::Ledger::apply` is what actually writes it.

**Not logged to the skill-point chain.** That chain's replay guarantee
(`ProgressionChain::replay_totals`) is scoped to skill points, same reasoning ADR-018
gave for keeping it separate from the Shard ledger. A third kind of data (raw XP)
sharing that chain would make "replay this chain" ambiguous about which unit it is
summing.

### Quests get a third, separate hash chain

Quest accept/turn-in events are recorded in `nexus_quests::QuestChain`, independent of
both the economy ledger and the progression chain. The design doc's wording ("append
one combined entry to the hash-chained log" for turn-in) could be read as reusing an
existing chain; as in ADR-018, the chosen reading is "reuse the pattern, not the
literal chain" — a quest-chain entry answers "what did this player accept/turn in and
when," a different question from either existing chain's "what is the balance" or
"how many skill points were granted." The Shard and skill-point side effects of a
turn-in are still recorded in *their own* chains via the `apply`/`grant_level` calls
`request_turn_in` makes internally; the quest chain records the quest-level fact that
triggered them, not a duplicate of the money movement itself.

### `RewardBundle` omits Standing

The design doc's `RewardBundle` includes an optional `standing: Option<(faction_id,
u32)>` field. `economy-system.md` marks per-realm Standing as "optional scope, not
required for v1," and `nexus_economy` as built has no Standing ledger to credit this
into. A field that type-checks but is silently dropped on every turn-in is worse than
no field at all — it would look wired up and not be. Left out of this scaffold;
revisit once a Standing system actually exists to credit.

The same reasoning drops `min_standing` as a quest-accept gate for now — no backing
data to check it against.

### Quest-table validation duplicates `SkillTreeTable`'s DAG check

`QuestTable::build`'s duplicate-id, missing-prerequisite and cycle checks are a close
copy of `nexus_progression::SkillTreeTable::build`'s. Sharing this as one generic
implementation across both crates would need either a shared trait over "has an id and
a list of prerequisite ids" or a small shared crate — judged out of scope for this
slice (would touch the already-merged-pending `nexus_progression` crate's public shape
for a ~40-line savings). Worth revisiting if a fourth DAG-shaped table shows up.

### Daily reset cadence left to the caller

`RepeatRule::Daily` compares an opaque `epoch: u64` the caller supplies to
`request_accept_quest`/`request_turn_in`, rather than this crate owning a clock. The
design doc flags the reset cadence (server wall-clock vs. per-player rolling timer) as
an open decision (§7); an opaque epoch lets either policy be layered on by whatever
calls into this crate, without this crate needing to care which.

### Respec-style "has dependents" cascade not needed here

Unlike skill-node respec, nothing in the quest design calls for "undo a completed
quest." `completed` only ever gets set, never cleared, by this chokepoint set — no
analog to `nexus_progression::request_respec_node` was built.

## Testing

- `def.rs`: valid DAG builds; duplicate/unknown-prerequisite/self-prerequisite/cycle
  are all rejected; a quest with no objectives is rejected; objective target counts
  match their kind.
- `leveling.rs`: XP below threshold grants nothing; crossing one threshold awards base
  + milestone points; a single large grant crossing two thresholds awards both levels
  at once; XP past the table's last threshold still accumulates with no further level
  (this *is* the level-cap answer — the table simply running out); two separate grants
  crossing the same threshold match one combined grant of the same total.
- `store.rs`: full accept → progress → turn-in cycle settles XP, Shards and the
  completed bit together; turning in before objectives finish is refused and charges
  nothing; a `Once` quest can't be re-accepted after completion; a missing prerequisite
  blocks accept; a realm-scoped quest is refused outside its realm; a `Daily` quest can
  be re-accepted in a new epoch but not the same one; turn-in sets quest flags; progress
  can't be reported against a quest that was never accepted.
- `lib.rs`: one crate-root smoke test chaining accept → progress → turn-in, checking the
  Shard balance, the progression level (crossed by this one turn-in's XP), the
  completed-quest state, the quest-flag bitset and the quest chain's length all land
  consistently in a single scenario.
- `nexus_progression`: added a test for the new `credit_xp` primitive confirming it
  only touches XP, never level or skill points.
- Full workspace: `cargo test --workspace --release`, `cargo fmt --all` (touched only
  the new crate plus the one `nexus_progression` file `credit_xp` was added to),
  `cargo clippy -p nexus_quests -p nexus_progression --all-targets -- -D warnings` —
  all clean.

## Alternatives considered

- **Reuse `nexus_progression`'s skill-point chain for XP too.** Rejected — see "Quests
  get a third, separate hash chain" above; conflates two units in one replay.
- **Put `apply_xp_gain` inside `nexus_progression` instead of `nexus_quests`.** The
  progression design doc explicitly frames XP/leveling as *not* its concern ("existing/
  assumed gameplay systems... feeding" its component) and the quest doc explicitly
  claims the function ("the exact function the progression doc deferred... lives
  here"). Keeping it in `nexus_quests` also avoids giving `nexus_progression` a
  dependency on quest content, which would invert the intended dependency direction.
- **Generic DAG-table abstraction shared with `SkillTreeTable`.** Deferred; see above.
- **Depend on `nexus_net` now for party-shared progress.** Deferred; not needed for the
  chokepoints this slice implements, and `party-guild-social-system.md`'s
  `party_shareable` flag is itself still an open decision in the design doc (§7).
