# ADR-023: Container/slot inventory and world-loot chokepoints

## Status

Accepted. Implements the container/interaction-layer slice of
`inventory-loot-bank-system.md` as the new `nexus_inventory` crate.

## Context

`nexus_combat`'s `KillReceipt.loot_table_id` (ADR-020) and
`nexus_quests::RewardBundle.items` (ADR-019) have both been carrying
loot/reward items through by id since the day they were built, waiting
on an inventory crate to actually move an item anywhere. This ADR builds
that crate.

`inventory-loot-bank-system.md` states its own scope boundary up front:
it's the *container and interaction* layer only — it never decides what
drops or at what rarity, and it reuses "the item ECS shape the economy
doc already defines" (`ItemComponent`, `RarityComponent`,
`StatAffixComponent`, `ItemBindingComponent`, `OwnerComponent`) rather
than inventing a second item representation. That itemization layer
doesn't exist as a crate — the same gap ADR-021 (`nexus_equipment`) hit
and resolved the same way: build the real mechanism, treat the item
itself as an opaque id a caller supplies.

## Decision

Build `nexus_inventory` as the fifth chokepoint crate (after
`nexus_economy`, `nexus_progression`, `nexus_quests`, `nexus_combat`),
with its own hash-chained audit trail (`InventoryChain`), same reasoning
as the other four.

- **One `Container` shape, three owner kinds** (`ContainerOwner::Player`,
  `::Bank`, `::WorldLoot`), matching the design doc's "N owner kinds,
  one shape" principle (§1). The doc's fourth owner kind, `Escrow`,
  reuses `economy-system.md`'s own `OwnerComponent`, which isn't built
  either — left out rather than invented against nothing.
- **An item is an opaque `ItemInstanceId` (`u64`).** Where the design
  doc would look stackability up on an `ItemDef` (§2.1), this crate
  takes it as a caller-supplied `StackPolicy { stackable, max_stack_size }`
  parameter on every call that needs it — the same pattern ADR-022 used
  for `WeaponHit` taking damage data as a parameter rather than this
  crate owning a weapon table it has no business owning.
- **Chokepoints**: `request_move_item` (intra-container reorder),
  `request_transfer_item` (cross-container — merges onto a matching
  partial stack when `policy.stackable` and the combined count fits
  under `max_stack_size`, otherwise refuses an occupied destination),
  `request_expand_container` (grows slot count), `spawn_world_item`
  (the single entry point for anything hitting the ground — combat
  kills, chest opens, player discards), `request_pickup_item`
  (loot-window-gated claim into a destination slot, despawning the
  world container on success), `request_drop_item` (vacates a bag slot
  and calls back through `spawn_world_item`, mirroring the design doc's
  own §4.4 wiring).
- **The loot window** (`LootWindow { owner, expires_at_epoch }`) is the
  one gameplay rule this crate enforces itself, per the design doc's own
  framing (§4.2) — an opaque `now_epoch: u64` the caller supplies, same
  "epoch" pattern `nexus_quests::QuestStore::request_accept_quest`
  already uses for its own cooldown timing, rather than this crate
  owning a wall-clock.
- A refused `request_move_item`/`request_transfer_item`/
  `request_pickup_item` always restores the source slot before
  returning the error — tested explicitly, since a silent item loss on
  a refused call would be a far worse bug than the refusal itself.

## What's deliberately not in this crate

- **No `ItemDef` catalog, no rarity/affix rolling.** Same
  `economy-system.md` §4 gap ADR-021 named; this crate goes one step
  further than `nexus_equipment` by not even defining a local
  `StackPolicy`-rolling mechanism — the policy is caller-supplied data,
  never computed here.
- **`request_split_stack` is not implemented.** Splitting a stack
  conceptually mints a *new* item instance for the split portion (the
  doc's own model has `item_instance_id` point at a specific rolled
  entity) — nothing in the repo mints item instance ids yet, so there is
  no honest way to implement this today. Deferred, not stubbed.
- **No Shard-sink payment behind `request_expand_container`.** The
  design doc ties bag/bank expansion to a Shard cost via
  `apply_transaction` (§2.2/§5). This crate's `request_expand_container`
  just grows the slot array; a caller is expected to have already
  settled payment through `nexus_economy::Ledger::apply` before calling
  it, the same way `nexus_progression`'s unlock chokepoints don't
  re-derive their own Shard costs.
- **No `ItemBindingComponent`/account-bound refusal.** `request_drop_item`
  doesn't check whether an item is tradeable/bindable — there's no
  binding component to check. A caller that already knows an item is
  bound is expected to refuse the drop itself before calling this.
- **No replication, no AOI, no networking.** Every `request_*` call here
  is a plain synchronous function; wiring it onto `nexus_net`'s RPC
  surface (design doc §6) is a separate slice, same as every other
  chokepoint crate this session.
- **No multi-item drop piles.** The design doc allows a `WorldLoot`
  container with `capacity: N` for a multi-item pile; this crate's
  `spawn_world_item` always creates a single-slot container. A caller
  wanting a pile of three items calls it three times — nothing here
  needs to distinguish "one pile of three" from "three piles," so the
  simpler shape was kept.
- **No party/group resolution.** `DropSource::NpcKill` takes a single
  `PlayerId` standing in for a party id (no party/group crate exists).

## Alternatives considered

- **Build a local `ItemDef`/rarity catalog inside this crate** so
  `StackPolicy` could be looked up instead of passed in. Rejected: that
  catalog belongs to `economy-system.md` §4, shared by every item class
  in the game (currency, weapons, armor, materials), not something to
  duplicate per consuming crate — `nexus_equipment` made the identical
  call for its own mods' `ItemRarityTier`.
- **Implement `request_split_stack` by reusing the same
  `item_instance_id` on both halves of the split**, treating the
  "new instance" requirement as a detail to paper over. Rejected: that
  would silently violate the design doc's own model (two stacks sharing
  one instance id is observably wrong the moment either half's instance
  is looked up anywhere else), for a feature that isn't load-bearing for
  anything else built so far.
- **Wire `request_expand_container` straight into
  `nexus_economy::Ledger::apply`** by taking a `&mut Ledger` parameter.
  Rejected: that would make this crate depend on `nexus_economy` for a
  single call path, when every other chokepoint crate's precedent
  (`nexus_quests::request_turn_in` *does* take `&mut Ledger`, but that's
  because turn-in rewards are quests' own payout) is to only take a
  ledger reference where the payout genuinely originates in this crate.
  Expansion cost is a design/tuning decision layered on top, not
  something `nexus_inventory` itself pays out.

## Testing

- `def.rs`/`ledger.rs`: no dedicated unit tests beyond the hash-chain
  append/tamper pair (mirroring every other chain's test shape).
- `lib.rs` (13 tests): fresh-container shape; move into empty slot;
  move into occupied slot refused with the source restored; loot window
  refuses a non-owner before expiry and admits the owner; loot window
  opens to anyone after expiry; drop spawns a public world container and
  vacates the source slot; expand grows capacity without disturbing
  existing slots; cross-container transfer; stackable-merge transfer;
  over-cap stackable transfer refused with the source restored; the
  whole chain verifies after a representative sequence of every
  chokepoint call.

Full workspace gate green: `cargo test --workspace --release` (every
crate including the new one, 0 failed), `cargo fmt --all --check`,
`cargo clippy --workspace --all-targets -- -D warnings` (only the same
pre-existing unrelated unused-dependency warnings).

## Consequences

- `nexus_inventory` is the 14th workspace crate. Nothing else in the
  workspace depends on it yet, so — like `nexus_equipment` — it needed
  no stacked branch and went straight to `main`.
- The natural next slices this unblocks: wiring `nexus_combat::resolve_kill`'s
  `loot_table_id` passthrough into an actual `spawn_world_item` call (once
  there's a loot-table roller to call it from), and wiring
  `nexus_quests::request_turn_in`'s `RewardBundle.items` the same way —
  both still need the not-yet-built itemization/rolling system from
  `economy-system.md` §4 to produce real `ItemInstanceId`s to hand this
  crate, so neither is started here.
