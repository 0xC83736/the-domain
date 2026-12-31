# ADR-032: A catalogued placeholder model for the Cinder Wretch, and an `EnemyDef::visual_asset` field to carry the decision

## Status
Accepted (settles part of "does the wretch have a model yet": which
catalogued asset to use, and where that decision is recorded; actually
importing, rigging and spawning it in UE5 remains a separate,
unstarted step — see Follow-up).

## Context
Prompted by a new, wider Cinderreach PvE design (an uploaded
implementation spec plus an interactive design workspace) and a request
to use one of the catalogued monster assets for the Cinder Wretch's
model. The project's asset catalogue (`docs/assets/asset-catalogue.csv`,
newly committed here — previously only existed outside the repo) lists
dozens of CC0/CC-BY candidate packs across several review passes, but
nothing had yet picked one for a specific enemy, and `EnemyDef`
(`core/nexus_combat/src/def.rs`) had no field at all to record such a
pick — confirmed in a prior session's investigation ("no mesh/visual-
asset field... confirmed via grep returning nothing").

## Decision
**Asset chosen: Quaternius' "Easy Enemy Pack"**
(`https://quaternius.com/packs/easyenemy.html`) — CC0, five low-poly
animated enemy models, FBX/OBJ/Blend. Reasons:
- **CC0**, the catalogue's explicitly preferred license tier (no
  attribution bookkeeping, no commercial-use ambiguity to track per
  the spec's own "record... licence, attribution... for every asset"
  priority) — unlike most of the thematically closer volcanic/elemental
  creature models in the catalogue's later batches (Giant Stone Magma
  Golem, Volcanic Stone Lava Magma Golem, Rock Elemental, Fire and Ice
  Elemental), every one of which is CC BY and several of which are
  explicitly flagged high-poly/AI-assisted/rig-not-verified.
- **Already animated**, from the same source (Quaternius) as the large
  majority of the catalogue's other accepted packs — the asset
  catalogue priorities section of the new spec names "model, rig,
  locomotion/attack/hit/death animations" as the first-priority asset
  need for exactly this enemy, and a pack already built as "animated
  enemies" needs no separate rigging pass the way a static photogrammetry
  scan or a skull reference model would.
- **Named for the role**: a "starter melee" grunt (the design doc's own
  description of the Cinder Wretch) fits a low-poly, generic enemy pack
  better than a bespoke volcanic elemental sized for an elite/boss
  encounter — Slag Warden (tier 2, Elite archetype) is the more natural
  future fit for one of the volcanic-elemental candidates, left as a
  separate, later decision rather than bundled into this one.
- **Stylistically consistent**: the catalogue's accepted, non-candidate
  rows (expansion batches 4–5, i.e. the ones already past "candidate")
  are overwhelmingly Quaternius CC0 packs — picking from the same
  source for the realm's very first NPC model keeps the whole project's
  placeholder art in one consistent low-poly style rather than mixing a
  single high-detail photogrammetry/AI-generated creature in among it.

**`EnemyDef::visual_asset: Option<String>`** (`nexus_combat::def`) — a
new, optional, `#[serde(default)]` field: a stable reference key into
the asset catalogue (here, `"quaternius_easy_enemy_pack"`), not a
Content Browser path. It's deliberately *not* a UE5 asset path string
(unlike `REGOLITH_HERO_MESH_PATH` in `build_concourse_graybox.py`):
`EnemyDef` is server-only content, never serialized to a client (only
`enemy_id` reaches one, via `NpcSnapshot`, ADR-031) — a client-side
import path belongs in a future UE5 DataTable keyed by `enemy_id`, not
in server data the server has no reason to know. This field instead
records *which catalogued asset a human (or a future session) should
use* when building that DataTable, the same authoring-reference role
`loot_table_id`/`quest_kill_tags` already play for their own downstream
systems — discoverable at content-authoring time rather than needing a
separate, easy-to-forget cross-reference doc.

`core/nexus_server/realms/Cinderreach.worldgen.json`'s Cinder Wretch
entry (`enemy_id: 201`) now carries
`"visual_asset": "quaternius_easy_enemy_pack"`.

**`docs/assets/asset-catalogue.csv`** is committed to the repo for the
first time (it previously existed only as an external working
document) so this and future asset decisions are versioned alongside
the content that references them. The Easy Enemy Pack row's `status`
column is updated to record the selection and that the pack is **not
yet downloaded or imported** — this ADR settles *which* asset, not the
import/rig/animation-wiring work itself.

## Testing
`cinderreachs_shipped_worldgen_file_parses_and_runs_the_ember_rally_content`
(the existing end-to-end test loading the shipped JSON) extended with
an assertion that `enemy_id: 201`'s `visual_asset` resolves to
`"quaternius_easy_enemy_pack"`. Six pre-existing Rust `EnemyDef` struct
literals (across `nexus_combat::def`/`combat`/`stealth` and
`nexus_server`'s own tests/`lib.rs`) updated with `visual_asset: None`
for the new field (serde's `#[serde(default)]` only affects
deserialization from JSON; a Rust struct literal still needs every
field named).

`cargo build --workspace`, `cargo test --workspace` (all green), and
`cargo clippy --workspace --all-targets` are clean — only the three
pre-existing, unrelated workspace-dependency warnings remain.

## Alternatives considered
- **A full Content Browser path on `EnemyDef` now** (`/Game/Cinderreach/
  Meshes/SK_CinderWretch...`), mirroring `REGOLITH_HERO_MESH_PATH`
  exactly. Rejected: that constant lives in a *UE5-side* Python tool
  script, not server game content, because a Content Browser path is
  meaningless without the asset already imported into the project —
  writing one into `EnemyDef` now would be a path to an asset that
  doesn't exist in the project yet, indistinguishable from a typo until
  someone actually imports it. The catalogue-reference string records
  the decision without pretending the import has happened.
- **A volcanic-elemental model instead** (Rock Elemental, Fire and Ice
  Elemental, either Magma Golem). Rejected for the *starter* Cinder
  Wretch specifically, for the CC-BY/high-poly/unverified-rig reasons
  above — flagged in this ADR as a good fit for Slag Warden or a later
  elite/boss instead.
- **Picking and wiring a model for every enemy in the new spec's wider
  8-enemy roster in this same pass.** Rejected: only Cinder Wretch and
  Slag Warden exist as real, shipped content at all right now (Ember
  Rally, PR #78); the other six (Ashfang Stalker, Obsidian Carapacer,
  Magma Colossus, Emberwing, Ashbound Harbinger, Riftmaw, Infernal
  Sovereign) are design-only in the new spec and have no `EnemyDef`
  content to attach an asset reference to yet. See the new
  `claude/cinderreach-pve-loop-expansion.md` project doc for how that
  wider roster reconciles with what's actually built so far.

## Follow-up (explicitly not done here)
Same shape as ADR-031's: this records which asset to use and gives it
a stable name in content, but does not import it. Still needed, in a
live Unreal Editor session: downloading the Easy Enemy Pack, importing
and picking the specific mesh/skeleton that reads as the Cinder Wretch,
building a skeletal mesh + Animation Blueprint (idle/locomotion/attack/
hit/death, per the spec's own asset priorities), an NPC pawn/actor
class to spawn one per `nexus_net_remote_npcs` entry (ADR-031), and a
`enemy_id -> asset` DataTable so a future second enemy (Slag Warden,
or any of the wider roster) doesn't need bespoke per-enemy actor code.
None of that exists yet.
