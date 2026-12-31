# ADR-034: Selecting a placeholder model for the Slag Warden

## Status
Accepted (closes `cinderreach-pve-loop-expansion.md` §8's "Slag Warden:
not yet selected" line, and is build-order item 2 from that doc's §9 —
"a second, differently-tiered... enemy with its own asset pick... proving
the schema holds for more than one visual-asset reference").

## Context
ADR-032 added `EnemyDef::visual_asset: Option<String>` and proved the
mechanism end-to-end for exactly one enemy, the Cinder Wretch. Ember
Rally's second shipped enemy, the Slag Warden (`enemy_id 202`, tier 2,
`Elite` archetype, `docs/assets/asset-catalogue.csv`'s "Easy Enemy Pack"
row already spoken for), still had `visual_asset: null` — no model
picked. `cinderreach-pve-loop-expansion.md` §8 had already flagged the
candidate direction (a heavier volcanic-elemental model, since the
Elite archetype calls for something bulkier than another Quaternius
grunt) but explicitly deferred the actual pick, since every volcanic-
elemental row in the catalogue needed its own review first.

## Candidates reviewed
From `docs/assets/asset-catalogue.csv`'s batch-9 "volcanic" rows:

| Candidate | Triangles | License | Flags |
|---|---|---|---|
| Giant Stone Magma Golem | ~1,000,000 | CC BY | high-poly; rig not verified |
| Volcanic Stone Lava Magma Golem | ~972,000 | CC BY | high-poly; rig not verified |
| Storm Golem — Lightning Elemental | ~2,000,000 | CC BY | AI-assisted; rig not verified; off-theme (lightning, not fire/stone) |
| Fire and Ice Elemental | 3,300 | CC BY | stylized/painted; animation count not listed |
| **Rock Elemental** | **3,400** | **CC BY** | **3 named animations (idle, flying walk, attack); low-poly; by "Adam"** |

Both Magma Golems and the Storm Golem were ruled out on the same grounds
ADR-032 used to rule out volcanic elementals for the Cinder Wretch:
near- or over-a-million triangles is well past what an RTX-2060-class
minimum spec can afford for a single mid-tier mob (this project's
whole architectural premise, named in the project description, is
PC-resource efficiency), and "rig not verified" is a real risk for
anything meant to actually animate in an Elite-tier encounter. Fire and
Ice Elemental is low-poly enough but its listing names no animations,
only that it's painted/stylized — a real gap for a melee Elite that
needs at least an attack animation to read as a threat, not just a
model to look at.

## Decision
**Rock Elemental** (Sketchfab, by "Adam",
`https://sketchfab.com/3d-models/rock-elemental-1ffc25dee83048f8a6239c116ad77c44`),
recorded as `"sketchfab_rock_elemental_adam"` in
`EnemyDef::visual_asset`. At 3.4k triangles it's in the same low-poly
range as the Cinder Wretch's Quaternius pick, and it's the only
volcanic/elemental candidate in the catalogue with named animations
(idle, flying walk, attack) — a real signal the rig actually works,
versus every other elemental candidate's "rig not verified" flag. CC BY
means attribution to "Adam" is required wherever the asset ships or is
credited (tracked here and in the catalogue's own `status` column,
same discipline the catalogue already asks for every CC-BY row), unlike
the Cinder Wretch's CC0 pick which needed none.

A rock elemental reads as a reasonable stand-in for "Slag Warden" —
molten slag is, visually, superheated stone — closer to the intended
silhouette than either an all-stone golem (too generic, no fire
identity) or the stylized Fire and Ice Elemental (half its identity,
ice, is actively wrong for a volcanic realm's Elite).

## What this does and doesn't do
Same scope boundary as ADR-032: this records which catalogued model
the Slag Warden *should* render as. It does not download, import, rig,
or build any UE5 actor/Blueprint/DataTable entry — all of that remains
blocked on a live Unreal Editor session, as every prior UE5-side item
in this project has been. `docs/assets/asset-catalogue.csv`'s Rock
Elemental row is updated to `"selected: Slag Warden skeletal mesh
(ADR-034, 2026-12-31); CC BY, attribution to \"Adam\" required; not yet
downloaded/imported"`, mirroring the Cinder Wretch row's status
language from ADR-032.

## Testing
Extended the existing end-to-end test
`cinderreachs_shipped_worldgen_file_parses_and_runs_the_ember_rally_content`
with an assertion that `enemy_id 202`'s `visual_asset` is
`Some("sketchfab_rock_elemental_adam")`, alongside the existing
Cinder Wretch assertion — proving the schema now holds for more than
one enemy in the same realm, not just the first one it was added for.

`cargo build --workspace`, `cargo test --workspace`, and `cargo clippy
--workspace --all-targets` are clean — only the pre-existing, unrelated
workspace-dependency warnings remain.

## Follow-up (not done here)
- Actually downloading, importing, and rigging the Rock Elemental model
  in a live Unreal Editor session, and recording the required "Adam"
  attribution wherever the project's credits/licensing page lives
  (no such page exists yet in this repo; worth creating once any
  CC-BY asset is actually imported, not just selected).
- Every other named enemy in the wider roster (Ashfang Stalker,
  Obsidian Carapacer, Magma Colossus, Emberwing, Ashbound Harbinger,
  Riftmaw, Infernal Sovereign) still has no `EnemyDef`, let alone a
  `visual_asset` — this ADR only resolves the two enemies that already
  exist as real content.
