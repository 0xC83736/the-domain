# ADR-021: Weapon & armor equipment data and mod-stat resolution

## Status

Accepted. Implements the data/mechanism slice of `weapon-system.md` and
`armor-equipment-system.md` as the new `nexus_equipment` crate.

## Context

`nexus_combat` (ADR-020) deliberately used local placeholder types —
`EnemyStatBlock`, `WeaponHit`, a bare `DamageType` — in place of the real
weapon/armor stat shapes, because those two design docs hadn't been built
yet. Both docs describe the "real" item next: one `WeaponDef`/`ArmorDef`
ECS shape per side, a small, class-specific `ModSlotType` set, and mods
that are "just items with a stat-delta payload," reusing — on paper — the
economy doc's `StatAffixComponent`/`RarityComponent` rolling algorithm.

That reuse point doesn't exist in the repo: `nexus_economy` as built is a
wallet/Shard-faucet/Ledger crate (ADR-011-ish), not an item/rarity/affix
system. Both weapon and armor docs lean on an itemization layer that was
never in scope for `nexus_economy`'s own slice. Building the real
itemization/rolling system, a stateful equip/inventory store, and the
crafting pipeline (mining-building-system.md §13) all at once, just to
satisfy "weapon and armor data," would be a much larger slice than
anything else built this session and would require inventing contracts
several other unbuilt systems are supposed to own.

## Decision

Build `nexus_equipment` as a **leaf content/mechanism crate**, not a
chokepoint:

- `WeaponDef`/`WeaponStatBlock`/`WeaponClass` and `ArmorDef`/
  `ArmorStatBlock`/`ArmorWeightClass`, matching both docs' field lists
  minus the two fields that need a runtime, not a static table (see
  below).
- One shared `ModSlotType` enum (not a `WeaponModSlotType`/
  `ArmorModSlotType` pair), because both docs describe the identical
  `ModSlot { slot_id, slot_type, required }` schema and explicitly call
  `Material`/`Charm` "the same universal slot" on both sides.
- `WeaponModDef`/`ArmorModDef` carrying `stat_deltas: Vec<(Field,
  Modifier)>` and an `ItemRarityTier`, but **not rolling anything** —
  the tier is authored/assigned data here, not the output of a rolling
  algorithm.
- `WeaponTable`/`ArmorTable`: duplicate-id and duplicate-slot-id
  validation only (no DAG — unlike `SkillTreeTable`/`QuestTable`, gear
  pieces have no prerequisite graph).
- `resolve_weapon_stats` / `resolve_armor_stats`: pure functions that
  validate an `(slot_id, mod)` loadout against a def's `slot_layout` and
  class/weight-class compatibility, then fold every delta onto the base
  stat block — flat deltas summed first, then the multiplicative
  deltas applied as one product (see "Modifier ordering" below).

What's deliberately **not** in this crate:

- **Itemization/rarity rolling.** `ItemRarityTier` and `stat_deltas` are
  carried through as already-decided data. Actually rolling a mod onto
  the tier table ("the same `StatAffixComponent`/`RarityComponent`
  algorithm" both docs reference) is `economy-system.md` §4's job and
  isn't built in `nexus_economy` yet. Revisit once it is.
- **A stateful equip/inventory store.** Both docs describe a server-
  authoritative `request_equip_item`/`request_socket_mod` chokepoint
  resolving slot conflicts against a player's actual owned items. That
  needs an inventory system (which item instances a player owns, which
  are currently socketed where) that doesn't exist yet. This crate's
  `resolve_*_stats` functions take the equipped loadout as an argument
  rather than owning it — a caller-supplied snapshot, not a store.
- **Crafting/upgrade.** The "reuse the mining/crafting pipeline" section
  in both docs needs the resource/recipe system from
  `mining-building-system.md` §13, also unbuilt.
- **`shield_pool`/`falloff_curve`/`resource_pool`.** Both docs call for
  fields that tick over time or distance (ranged damage falloff, the
  Energy/Magic resource pool, the energy-armor/warding regenerating
  absorb shield). A static data table isn't the right owner for a value
  that changes at runtime; the not-yet-built combat/casting loop is.
  Carried as an explicit gap, not a stubbed-out always-zero field.
- **Rewiring `nexus_combat`.** `nexus_combat::EnemyStatBlock`/
  `WeaponHit`/`DamageType` still stand. Swapping them for
  `nexus_equipment::ArmorStatBlock`/`WeaponStatBlock`/`DamageType` is a
  real (if mechanical) follow-up slice — new fields, a different
  `DamageType` shape (this crate's has named variants per resist
  category; combat's is `Physical`/`Elemental(String)`), and every
  existing `nexus_combat` test touching those types needs updating. Left
  as the next PR rather than folded into this one, same discipline as
  every other crate this session: one slice, one ADR, one PR.

### WeaponClass vs. the doc's nested "Ranged" grouping

The doc's table nests Projectile/Firearm/Energy under one "Ranged"
heading. `WeaponClass` flattens them to five sibling variants
(`Melee`, `RangedProjectile`, `RangedFirearm`, `RangedEnergy`, `Magic`)
rather than `Ranged(RangedKind)`, because `WeaponModDef.compatible_classes`
needs to name exactly which of the three a mod fits (a `Magazine` mod
fits `RangedFirearm`, not `RangedEnergy`'s heat-pool mechanic) — a flat
`Vec<WeaponClass>` membership check is simpler than matching through a
nested enum at every call site.

### `archetype` is a `String`, not a closed enum

Both docs' archetype tables ("Sword | Axe | Bow | Pistol | ... —
examples, not exhaustive") are explicitly open-ended content, the same
"data, not code" principle the project applies to quest/skill-node
content. A closed enum would mean a code change for every new weapon
archetype a designer adds.

### Modifier ordering

Neither doc specifies how multiple mods' deltas on the same stat combine
— both just say "same affix math as the economy doc," which doesn't
exist yet to specify it either. This crate picks the common game-stat
convention — sum every `Flat` delta first, then apply the product of
every `Multiplicative` delta — and documents it here as a decision to
revisit if the real economy-doc affix system specifies something
different.

### `required` on `ModSlot` is carried, not enforced

A slot's `required: bool` (a sword's blade slot can't be emptied) has no
meaning without an equip/unequip state machine to check it against. This
crate carries the field for data fidelity but doesn't check it anywhere
— there is nothing yet to check it before (no "currently equipped mods"
state outside the loadout a caller passes in for one resolve call).

## Alternatives considered

- **Build the full itemization/rarity-rolling system now, inside this
  crate, so weapon/armor mods can actually roll.** Rejected: that's
  `economy-system.md` §4's system, shared by every item class in the
  game (not just weapons/armor), and belongs with the rest of the
  economy work, not bolted onto this slice to unblock two docs.
- **Build a stateful `EquipmentStore` with a `request_equip_item`
  chokepoint and its own hash chain now.** Rejected: there's no
  inventory system yet recording which item instances a player owns,
  so an equip chokepoint would have nothing real to validate ownership
  against — it would be a chokepoint in name only.
- **Two separate crates, `nexus_weapons` and `nexus_armor`.** Rejected:
  the docs are tightly coupled by design (shared `ModSlotType`,
  identical slot schema, the shared `EraTag`, both resolving through
  "one shared mitigation/resolver step" the combat doc already
  references) — splitting them would duplicate the shared types or
  force an artificial dependency between the two crates for no benefit.
- **Rewire `nexus_combat` to use these real types in this same PR.**
  Rejected per the "what's not in this crate" section above — scoped
  out as a clean, separate follow-up slice.
- **Model `WeaponClass::Ranged` as a single variant with a nested
  sub-kind enum**, matching the doc's literal table structure. Rejected
  per the `WeaponClass` section above — flattening made
  `compatible_classes` membership checks simpler with no loss of
  information.

## Testing

- `armor.rs`: table build/duplicate-id rejection, base-stats-unchanged
  with no mods, a compatible mod folding its deltas in order, weight-
  class mismatch refusal, slot-type mismatch refusal.
- `weapon.rs`: table build/duplicate-id/duplicate-slot-id rejection,
  base-stats-unchanged with no mods, a compatible mod folding its
  deltas in order, slot-type mismatch refusal, class mismatch refusal,
  unknown-slot refusal, same-slot-twice refusal.
- `common.rs`: the flat-then-multiplicative fold itself, in isolation.
- `lib.rs`: one crate-root smoke test resolving both a weapon and an
  armor piece with an empty loadout through the public re-exports.

## Consequences

- `nexus_equipment` is the 13th workspace crate, a dependency-free leaf
  (serde + thiserror only) — nothing else in the workspace depends on
  it yet, so it does not need a stacked branch and can go straight to
  `main`.
- The next natural slice (not part of this PR) is rewiring
  `nexus_combat`'s placeholder types to depend on and use
  `nexus_equipment`'s real `WeaponStatBlock`/`ArmorStatBlock`/
  `DamageType`, which will also be the first real consumer validating
  this crate's API shape against an actual caller.
