# ADR-017: The Shards wallet and hash-chained transaction ledger

## Status

Accepted. Scaffolds the core of `nexus_economy` — the wallet and the
ledger — per the economy-system design doc §2 and §7. The Exchange
(listings, escrow, P2P trade), Relics/Trial Chambers and the Hall of
Legends described in the same doc are each their own later slice of work
and are not built here.

## Context

`nexus_economy` has been flagged since the networking (`nexus_net`) build
as the next real gap: `nexus_progression`'s Shard-gated skill nodes and
`nexus_quests`' Shard rewards both need `apply_transaction` to exist before
either crate can scaffold its own FFI surface (master build reference,
"Roadmap & Decisions"). This ADR is that first slice: a player's Shard
balance (`WalletComponent`) and the single chokepoint every change to it
goes through (`Ledger::apply`), with the hash-chained log the design doc
asks for in §7 so a balance is always something that could be re-derived
by replaying the chain, not just a trusted stored number.

## Decision

- **One crate, two files, no dependencies on sibling gameplay crates.**
  `nexus_economy` depends on nothing but serialization (`serde`,
  `bincode`) and hashing (`sha2`) — not `nexus_net`, not `nexus_ecs`, not
  `nexus_world`. The direction of dependency is the other way: whichever
  crate goes on to wire this to entities (`nexus_ecs`) or to the wire
  (`nexus_net`/the realm server) depends on `nexus_economy`, matching the
  same "don't let the leaf crate reach up" shape `nexus_worldgen` already
  set with ADR-015.
- **`PlayerId` is a bare `u64` in this crate**, not `nexus_net::PlayerId`
  re-exported, for the same reason: the two types already share a
  representation (`nexus_net::PlayerId` is `u64`), so whichever layer
  glues a realm server to both crates converts for free, and
  `nexus_economy` stays buildable and testable with no knowledge that
  networking exists.
- **`Ledger::apply(from, to, amount, reason)` is the one entry point.**
  `from: None` mints Shards (a faucet), `to: None` burns them (a sink),
  both `Some` is a transfer. The debit is checked and staged before the
  credit is applied, and neither wallet is written and no log entry is
  appended unless the whole operation would succeed — there is no
  partially-applied transaction to clean up on a refusal.
- **Hash-chaining**, per the design doc's `{seq, prev_hash, payload, hash}`
  shape: each entry's hash covers its sequence number, its predecessor's
  hash and its own payload (`bincode`-encoded, then SHA-256), so editing
  any past entry breaks every hash after it. `Ledger::verify_chain` walks
  the whole chain and `Ledger::replay_balance` recomputes a player's
  balance from the log alone — both exist so an audit can check the
  stored balance and the log actually agree, not just trust the former.
- **`Reason` is a closed enum with an `Other(String)` escape hatch**,
  covering every faucet/sink named in the design doc's §5 (quest reward,
  vendor sell-back/purchase, Exchange listing fee/sale fee/settlement,
  repair, fast-travel, respec, cosmetic purchase) plus player trades, so
  the live-ops telemetry the doc's §8 asks for can group by reason without
  parsing free text, while a system with a genuinely new reason isn't
  blocked on a crate release.
- **No persistence in this slice.** Like `nexus_worldgen`'s terrain half,
  `Ledger` is in-memory; a realm server or the gateway owning
  "`nexus_economy`/`nexus_progression`-as-authority with realm servers as
  forwarders" (an open decision on the multiplayer page) is what will
  eventually load/save it, same open question as the rest of the
  persistence tier.

## Testing

`cargo test -p nexus_economy --release`: 15 unit tests (wallet credit/debit
behaviour and its failure mode; faucet/sink/transfer shapes; the refusal
cases — zero amount, no parties, same account, insufficient balance, each
leaving every wallet and the log untouched; chain linking and
`verify_chain`; a tampered entry being caught; `replay_balance` agreeing
with the stored balance; a quest-reward-then-vendor-purchase smoke test
standing in for the systems that will call this crate next). All pass;
`cargo test --workspace --release` stays green (50+ tests across every
crate); `cargo fmt --all` and `cargo clippy --workspace --all-targets -- -D
warnings` are clean.

## Alternatives considered

- **A full blockchain / distributed consensus ledger.** The design doc
  explicitly separates the *data structure* (hash-chaining, adopted here)
  from *consensus* (multiple untrusting nodes voting on state) — the
  server is already the trusted single authority, so consensus would only
  add block-time latency with no corresponding guarantee this project
  needs, and on-chain items are freely transferable by default, which
  directly fights the account-bound Relic design elsewhere in the doc.
- **Depending on `nexus_net::PlayerId` directly** instead of a local type
  alias. Rejected to keep `nexus_economy` a leaf crate with zero sibling
  dependencies, consistent with ADR-015's reasoning for `nexus_worldgen`.
- **Scaffolding the Exchange in the same PR.** The wallet/ledger chokepoint
  is the actual blocker for `nexus_progression`/`nexus_quests`; the
  Exchange's escrow and global listing index is a materially larger, more
  speculative piece of work (and depends on `nexus_net` existing for its
  networked index, per the design doc's scaling note) that deserves its
  own slice and its own review.
