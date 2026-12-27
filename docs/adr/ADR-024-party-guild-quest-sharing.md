# ADR-024: Party, guild and quest-sharing chokepoints

## Status

Accepted. Implements the Party (§2) and Guild (§3) shapes and the
quest-sharing extension (§4) of `party-guild-social-system.md` as the
new `nexus_social` crate, with a small additive change to the existing
`nexus_quests` crate.

## Context

`party-guild-social-system.md` resolves three loose threads other docs
left open: the quest doc's §7 "party/shared quests" open decision, the
mining doc's "Collaborative claims"/"Hall of Builders" bullets, and the
generic `chat` RPC the networking doc already names without specifying
channels. It states its own core principle up front: "two
social-grouping shapes, not one" — a `Party` (small, ephemeral,
session-scoped) and a `Guild` (larger, persistent, cross-session),
sharing one `GroupRef` concept everywhere else in the project that
needs to point at "a player or a group."

## Decision

Build `nexus_social` as the sixth chokepoint crate, with its own
hash-chained `SocialChain`, same reasoning as every chokepoint crate
before it.

- **`PartyComponent`**: `request_create_party`, `request_invite_to_party`,
  `request_leave_party`. No Shard cost (§2: "forming a party is free and
  frictionless by design"). Leaving drops membership to one or zero and
  auto-disbands, per §2, rather than exposing a separate disband call.
  A soft `DEFAULT_MAX_PARTY_SIZE` (6, the doc's own example figure)
  gates invites — kept as a store-level constant, not baked into the
  component, since §10 flags party size as "a tuning number, not
  architecture."
- **`GuildComponent`**: `request_create_guild` (spends a real Shard
  charter cost through `nexus_economy::Ledger::apply`, called directly
  — the cost genuinely originates here, same precedent
  `nexus_quests::request_turn_in` set for its own payouts), plus
  `request_guild_invite`/`request_guild_kick`/`request_guild_rank_change`,
  each gated by `GuildRank` (Member/Officer/Leader) per §3.
- **`GroupRef`** (`Player`/`Party`/`Guild`): defined here as the shared
  concept §1 describes, but — deliberately — not yet consumed by
  anything else in the workspace (see below).
- **Quest-sharing (§4)**: one new field, `QuestDef.party_shareable: bool`,
  added to the already-merged `nexus_quests` crate (default `false` at
  every existing construction site), plus a public `QuestStore::quest_def`
  accessor so a caller can read it without this crate needing a second,
  duplicate quest-lookup table. `nexus_social::SocialStore::share_objective_progress`
  loops over a party's members and calls `QuestStore::report_objective_progress`
  for each — the doc's own guarantee ("nothing outside
  `report_objective_progress` is permitted to touch `QuestLogComponent`")
  holds exactly, since this is just that same chokepoint called once per
  member, not a parallel progress-tracking path. A member who hasn't
  independently accepted the quest is silently skipped
  (`QuestError::NotActive`, ignored) — sharing progress never implies
  acceptance, matching the doc's explicit statement of that rule.

## What's deliberately not in this slice

- **`GroupRef` claim ownership (§5)**. `OwnerComponent` on a mining
  claim is a `mining-building-system.md` concept, and that system's own
  roadmap row is still "Designed, unbuilt" — there is no claim entity
  to extend with a `GroupRef` variant yet. `GroupRef` is defined here,
  ready for that crate to consume once it exists, but nothing wires it
  in.
- **Guild bank (§5)**. Would reuse `nexus_inventory::Container`
  verbatim per the doc — technically buildable today, since
  `nexus_inventory` exists — but needs `GuildRank`-gated deposit/withdraw
  logic layered on top of a plain container, which is new surface this
  slice chose not to open. Left for a follow-up once collaborative
  claims (above) make the rest of §5 worth doing in one pass.
- **Chat channel-scoping (§7)**. The doc describes this as routing
  detail on an already-named `chat` RPC. No crate in the workspace
  implements an RPC surface as literal code yet (networking slice 4
  part 2, instances, is still next) — there is nothing to scope a
  channel on top of.
- **Hall of Builders guild entries (§6)**. Depends on the Hall of
  Legends pattern, which isn't built in `nexus_economy` either (that
  crate's own ADR-017 scope boundary).
- **Guild Shard pooling**. Explicitly out of scope per the doc's own
  §1/§5/§10 — kept strictly per-player, unchanged.
- **Loot-rule *resolution***. `SocialStore::loot_attribution_target`
  decides *who* a kill's loot should go to given a party's `LootRule`,
  but `nexus_combat::resolve_kill` still passes loot through by id
  (ADR-020) — nothing wires this function into combat yet, since that
  would require `nexus_combat` to take a `nexus_social` dependency,
  which is its own separate rewire slice (the same shape as ADR-022's
  `nexus_equipment` rewire), not bundled into this one.

## The `nexus_quests` change

Adding `party_shareable: bool` to an already-merged crate's public
struct is a breaking change to every existing `QuestDef` struct
literal. Five construction sites across three crates
(`nexus_quests::lib`/`def`/`store` and `nexus_combat::combat`'s
cross-crate integration test) were updated to `party_shareable: false`,
preserving every pre-existing test's behavior exactly — this is the
same "pure type substitution, not a redesign" discipline ADR-022 used
for the `nexus_combat` rewire, just a field addition instead of a type
swap. `QuestStore::quest_def` is a one-line public wrapper around the
existing private `def` accessor — no behavior change, just visibility.

## Alternatives considered

- **Give `nexus_social` its own quest-progress tracking for shared
  objectives**, instead of calling back into `nexus_quests`. Rejected
  outright by the doc's own stated guarantee (§4): "nothing outside
  `report_objective_progress` is permitted to touch `QuestLogComponent`."
  A second tracker would either duplicate that guarantee's enforcement
  or violate it.
- **Take `&mut Ledger` in a guild constructor, deferred as a parameter
  for a *caller* to settle the sink afterward** (the pattern
  `nexus_inventory::request_expand_container` uses for its own,
  not-yet-built Shard-sink). Rejected here specifically, because unlike
  bag expansion, a guild charter's cost is this call's entire reason to
  exist — there's no sensible "create the guild, then separately maybe
  charge for it" sequencing, so calling `Ledger::apply` inline keeps the
  cost atomic with creation.
- **Model `Party`/`Guild` as one generic `Group` type with a `kind`
  enum field**, instead of two structs. Rejected per the doc's own
  framing (§1): different lifetimes (in-memory-only vs.
  persistence-tier-shaped) and different field sets (`loot_rule` has no
  guild analogue; `GuildRank`/`created_at_epoch` have no party
  analogue) make one shared struct a worse fit than two small ones
  joined only by `GroupRef`.

## Testing

13 tests: party create/join-size-limits/leave-disbands/leader-succession
(4), guild create-spends-charter/rank-gated-invite/kick (3),
quest-sharing reaches-only-accepted-members and no-ops on a
non-shareable quest (2), chain append/tamper (2), a
every-chokepoint-appends integration test (1), and a fresh-store smoke
test (1).

Full workspace gate green: `cargo test --workspace --release` (every
crate including the two new/changed ones, 0 failed), `cargo fmt --all
--check`, `cargo clippy --workspace --all-targets -- -D warnings` (only
the same pre-existing unrelated unused-dependency warnings).

## Consequences

- `nexus_social` is the 15th workspace crate, depending on
  `nexus_economy` and `nexus_quests` — the first chokepoint crate with
  a real cross-crate dependency at creation time (every other
  gameplay-systems crate was either standalone or rewired onto a
  dependency *after* merging). No stacking was needed since both
  dependencies were already on `main`.
- `nexus_quests` gained one public field and one public accessor —
  callers outside this crate (UI, future content tooling) can now
  author `party_shareable: true` quests and read it back.
- Natural next slices this unblocks: wiring `GroupRef` into claim
  ownership once a mining-claims crate exists; the guild-bank extension
  once that lands; and a `nexus_combat` → `nexus_social` rewire (mirror
  of ADR-022) to make `resolve_kill`'s loot attribution actually consult
  `loot_attribution_target` instead of ignoring party membership.
