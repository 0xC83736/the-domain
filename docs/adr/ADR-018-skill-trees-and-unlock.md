# ADR-018: Skill trees, player progression and request_unlock_node

## Status

Accepted. Scaffolds `nexus_progression` per the skills-progression-system
design doc. Stacks on ADR-017 (`nexus_economy`) — a shard-gated node's cost
settles through that crate's `Ledger::apply` directly, so this PR is based
on `claude/economy` (PR #44), not `main`, and should be merged after it.
Content for the four named trees (Combat, Traversal, Crafting &
Engineering, Trade & Influence) is explicitly out of scope — this ADR is
about the mechanism nodes plug into, not the nodes themselves.

## Context

Design doc §1: "every skill node can require a minimum level, a Skill
Point spend, a Shards spend, or any combination... one unlock path, not
two systems bolted together." The doc explicitly assumes `nexus_economy`'s
entry points already exist and extends them rather than inventing a
parallel currency path, which is why this work was sequenced right after
ADR-017.

## Decision

- **One node shape, three gate fields.** `SkillNodeDef` always carries
  `min_level: Option<u32>`, `skill_point_cost: u32` and
  `shard_cost: Option<u64>` — a pure level-gate, a pure currency-gate and
  a hybrid capstone are the same struct with different fields populated,
  per design-doc §2.
- **`NodeBitset`, one bit per node id**, not a `HashSet<NodeId>` — design
  doc §4 calls this out explicitly for lookup/memory cost that stays flat
  regardless of tree size or how many nodes a player has unlocked, since
  it's checked on every ability-use and stat-calc. Implemented as a
  growable `Vec<u64>` of words rather than a fixed-size array, so it
  doesn't need to know the largest node id up front.
- **`SkillTreeTable::build` validates the whole node set once**: every
  prerequisite must resolve to a node also in the same call, no node may
  name itself, no duplicate ids, and — via a DFS with a visiting/done
  mark — no prerequisite cycle. A tree with a cycle would make every node
  in that cycle permanently unlockable by nothing, so this is rejected at
  build time rather than discovered as a stuck player later.
- **`request_unlock_node` is the single entry point**, mirroring
  `nexus_economy::Ledger::apply`'s shape exactly: every check (node
  exists, not already unlocked, every prerequisite unlocked, level gate,
  skill-point budget) runs before the one side effect with external
  consequences (the Shard debit through `economy.apply`, only if
  `shard_cost` is `Some`), and nothing — bit, skill-point count, or audit
  entry — is written unless that debit also succeeds. A refused call
  leaves every wallet, bitset and chain untouched.
- **A second, parallel hash chain for skill points** (`ProgressionChain`),
  not a reuse of `nexus_economy`'s Shard chain. The design doc's §4 says a
  level-up's point award is "appended to the transaction log... auditable
  the same way Shard supply is" — read as "use the same *pattern*", not
  "write Shards and skill points into the same chain": the two are
  different units moving between a different pair of accounts (a tree's
  implicit point supply vs. the player, rather than player-to-player), and
  conflating them would make "replay this chain" ambiguous about which
  unit a given entry's amount is in. `ProgressionChain::replay_totals`
  gives the same audit guarantee `Ledger::replay_balance` does, just
  scoped to skill points.
- **Respec blocks on dependents rather than cascading.** Design doc §5
  flags this as an implementation choice ("pick one... both are a single
  graph-walk on the existing DAG"). This crate picks "refuse with the list
  of dependents" (`UnlockError::HasDependents`) over "auto-clear the whole
  subtree," since a silent cascade that also refunds or re-charges Shards
  down a chain is a much larger blast radius for a caller to reason about
  than asking them to respec leaf-first. A respec never refunds the Shards
  spent on the node's own `shard_cost` — only its skill points — per
  design doc §5's explicit "that was the sink, refunding it would undo the
  whole point of having it."

## Testing

`cargo test -p nexus_progression --release`: 22 unit tests (bitset
round-trip/grow/clear; tree validation — valid DAG, duplicate id, missing
prerequisite, self-prerequisite, longer cycle, dependents-of filtering;
chain linking, tampering detection and replay; and the store's full
`request_unlock_node`/`request_respec_node` behaviour — level-gated,
currency-gated, missing prerequisite, already-unlocked/unknown node,
insufficient skill points, respec refunding points but not Shards, respec
blocked by a live dependent) plus one crate-root smoke test chaining a
level-gated and a Shard-gated unlock together and checking the economy
ledger, the bitset and the skill-point budget all agree. All pass;
`cargo test --workspace --release` stays green (200+ assertions across
every crate); `cargo fmt --all` and `cargo clippy --all-targets -- -D
warnings` are clean for both `nexus_economy` and `nexus_progression`.

Also adds `Reason::SkillTraining` to `nexus_economy`'s `Reason` enum (a
one-line addition on top of ADR-017, included in this PR's diff since it
stacks on that branch) — the design doc names "training" as the sink
category for a shard-gated node, distinct from `Reason::Respec` since the
two move Shards in opposite directions on the same node.

## Alternatives considered

- **A `HashSet<NodeId>` or `Vec<NodeId>` instead of a bitset.** Rejected
  per the design doc's own reasoning above — this is the one place in the
  crate checked on a hot path (every ability-use/stat-calc), so the flat
  cost matters more here than almost anywhere else in the project so far.
- **Reusing `nexus_economy`'s hash chain for skill-point grants too.**
  Considered, since the design doc's wording points that way at a glance;
  rejected because `TransactionPayload::amount` is explicitly Shards, and
  bolting a second unit onto the same field (or adding a unit tag per
  entry) would make every existing economy-chain consumer need to check
  which unit it's reading. A second, identically-shaped chain keeps both
  auditable without that ambiguity.
- **Auto-cascading respec.** See "Decision" above — rejected in favor of
  refusing with the dependent list, for a smaller and easier-to-reason-about
  blast radius.
