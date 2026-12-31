# ADR-035: Discoverable fast-travel outposts, reconciled against the §8 design, plus the Ashfall Outpost's structure asset

## Status
Accepted (closes `cinderreach-pve-loop-expansion.md` §4.2's first-POI gap
— build-order item 3 — framed, per the user's own request, as a
scattered "safe haven" outpost the player discovers and can then fast
travel to from Cinderreach's arrival portal, rather than a combat POI).

## Context
`multiplayer-architecture.md` §8 already designed a fast-travel system in
real depth — `PointRole::{PrimaryEntry, FastTravel}`, `GateCondition`,
`shard_cost`, Loop vs. Linear topology — and `nexus_worldgen::manifest`
already carries a `FastTravelPointDef` shape (`name`, `is_primary_entry`,
`position`). None of it was ever wired into anything a client or server
actually runs: no `nexus_server` content section loads fast-travel
points, no `Request`/`Response` lets a player discover or use one, and
`nexus_worldgen::manifest::RealmManifestDef` itself is a forward-looking,
not-yet-connected module per its own doc comment ("`WorldZoneRegistry`...
and any future `request_create_realm` op are what actually read and
write it").

The user's ask: scattered outpost buildings a player discovers once by
reaching them, after which the realm's arrival portal can fast-travel
them there directly — a "safe haven" implying no hostile spawns nearby.

## Decision

### Scope taken from §8, scope deferred
Built: a named point is either the realm's always-available
`PrimaryEntry` or a `FastTravel` point gated on prior discovery — the
core of §8's `PointRole` split. Deferred, each flagged below rather than
silently dropped:
- **No `GateCondition`/`shard_cost`.** Every non-primary point gates on
  discovery alone. A Shard cost is a real future extension, but nothing
  in Cinderreach today needs balancing against one yet — adding the
  field now would be speculative schema with no content to validate it
  against, the same reasoning ADR-026 gave for not adding a terrain
  material channel speculatively.
- **No `topology`/`Linear` shape.** Every point here is `multiplayer-
  architecture.md` §8's "Loop" case (one position, works as both
  departure and return). Nothing in this project yet names a realm
  whose *internal* travel needs a spawn/finish pair (that shape already
  exists, just for instance entry/exit, not open-world fast travel).
- **No cross-realm travel.** §8 is explicit that realm-to-realm travel
  (Concourse portal to Regolith) is a full disconnect/reconnect, a
  different mechanism entirely; this ADR is purely a realm's *internal*
  fast-travel points, matching what the user described (one realm's
  portal to one realm's outpost).

### New content surface: `nexus_server::fast_travel`
A `FastTravelPointDef`/`FastTravelTable` pair, built the same way as
every other per-realm content catalog in this crate
(`chest::ChestDef`/`ChestTable`, `harvest::ResourceNodeDef`/Table): a
local mirror type, not a reuse of `nexus_worldgen::manifest`'s
same-named, not-yet-wired struct — same "mirrored here rather than
depending on that crate" reasoning `nexus_net::protocol`'s own doc
comments already give for `LootRule`/`LightPhase`. `WorldgenDef` gains
an optional `fast_travel_points: Vec<FastTravelContentEntry>` section,
installed via a new `RealmState::with_fast_travel_points`, following the
exact `with_chests`/`with_loot_tables` builder pattern.

Each point carries, beyond position and `is_primary_entry`:
- `safe_radius_cm: f32` — the "safe haven" property. `RealmState::
  populate_npc_spawns` (ADR-033's own extension point) now skips any
  placement within this radius of any point that sets it, the same
  "a content gap, not a caller bug" silent-skip discipline that
  function already uses for a missing-tier placement.
- `visual_asset: Option<String>` — a catalogued-asset reference, the
  same role `EnemyDef::visual_asset` plays for an enemy (ADR-032),
  carried on the fast-travel point itself since that, not an `EnemyDef`,
  is this feature's content unit.

### Wire protocol: two new requests, one new response
`Request::DiscoverFastTravelPoint(String)` — refused if the name is
unknown in this realm or the sender is too far to reach it (reusing the
`OpenChest`/`HarvestTarget` reach-check idiom, a new
`FAST_TRAVEL_DISCOVERY_RADIUS_CM` constant at the same 500cm value those
already use). Re-discovering an already-known point is **not** refused
— unlike a chest's one-shot-forced refusal, there's no scarce resource a
second discovery would double-spend, so it's simply an idempotent
success.

`Request::FastTravelTo(String)` — refused if the name is unknown, or
(unless the point is the realm's primary entry) the sender hasn't
discovered it. On success, answers `Response::FastTraveled { pos }` and
the server directly sets the sender's own `MoveState`/`CharacterState`/
`ChunkCoord` to the point's position — no new push/Notice machinery
needed, since the travel is player-initiated: the client already knows
to place itself at the position its own response carries. `self.entered`
runs afterward so claim-visibility notices for the new area reach the
traveler, the same call `player_moved` already makes on an ordinary
chunk change.

`PROTOCOL_VERSION` 20→21. FFI gets matching `nexus_net_encode_
discover_fast_travel_point`/`nexus_net_encode_fast_travel_to` encoders
and a `NEXUS_NET_EVENT_FAST_TRAVELED` event (header-only, not verified
against a live UE5/MSVC compile — same caveat as every prior FFI
addition in this project).

### Content: Cinderreach's "Cinderford" and "Ashfall Outpost"
`Cinderreach.worldgen.json` names the realm's `PrimaryEntry` point
"Cinderford" (the user's own name for the arrival portal) at a corner
of the existing NPC bounds, and one `FastTravel` point, "Ashfall
Outpost," at the opposite corner, with `safe_radius_cm: 1200.0` and
`visual_asset: "quaternius_ultimate_modular_ruins_pack"` (picked below).

### Asset pick: Ultimate Modular Ruins Pack
Reviewed every building/structure candidate in
`docs/assets/asset-catalogue.csv`: Ultimate Buildings Pack and Modular
Medieval Building Pack (both Quaternius, CC0) read as too clean/urban or
too intact-medieval for a weathered waystation in a volcanic wasteland;
Sci-Fi Modular Outpost Free Pack is the wrong genre (sci-fi/industrial)
with licensing only "review required," not confirmed CC0/CC BY; three
single CC-BY photogrammetry scans (Forest house ruin, Unfinished villa
ruin, Old building 3d scan) are each one fixed asset, not modular, and
add attribution-tracking burden for no real benefit over a CC0
alternative.

**Ultimate Modular Ruins Pack** (Quaternius, CC0, ~90 pieces, "Ruins,
dungeons and props") wins on every axis: CC0 (no attribution tracking,
matching the Cinder Wretch's pick rather than the Slag Warden's CC-BY
one), the same stylized/low-poly Quaternius art direction as the
already-selected Cinder Wretch model (visual consistency across
Cinderreach's first real assets), modular (an outpost can be assembled
from ruin pieces — walls, a tower, a gate — rather than needing one
bespoke building mesh, matching this project's "recipe, not bespoke"
content discipline), and "ruins" reads naturally as a scattered,
weathered safe haven a player stumbles across, rather than a pristine
building that would look out of place in an ash-blasted realm.

The catalogue carries two rows for this pack (an earlier, more
cautious batch-1 entry and a later batch-4 re-review marked
`duplicate_of` the first); the canonical batch-1 row's `status` is
updated, the duplicate row left untouched, matching how a duplicate
entry is meant to be read in this catalogue.

## What this does and doesn't do
Same scope boundary as every prior asset-pick ADR: this wires the
whole discovery/fast-travel mechanism and records which catalogued
asset the outpost should render as. It does not download, import, or
place any mesh in a UE5 level, build the actual outpost geometry from
the pack's modular pieces, or add any client-side "you've discovered a
new fast-travel point" UI moment — all blocked on a live Unreal Editor
session, the same standing limitation named in every UE5-side item this
project has tracked.

## Testing
`core/nexus_server/src/fast_travel.rs`: table build/duplicate-rejection/
empty-table/safe-zones-filter unit tests, mirroring `chest.rs`'s own.

`core/nexus_server/src/lib.rs`: six new integration tests — discovery
requires reach and is idempotent on repeat; discovering an unknown point
is refused; the primary entry needs no discovery from anywhere; a
non-primary point requires discovery first, in order; an unknown
destination is refused; and `populate_npc_spawns_skips_placements_
inside_a_safe_haven_radius` proves the safe-radius exclusion actually
holds across many rolled placements. The existing end-to-end worldgen
test is extended to load Cinderreach's real "Cinderford"/"Ashfall
Outpost" content and exercise discover→refuse→discover→succeed through
the real realm file, not just synthetic fixtures.

`cargo build --workspace`, `cargo test --workspace`, and `cargo clippy
--workspace --all-targets` are clean — only the pre-existing, unrelated
workspace-dependency warnings remain.

## Follow-up (not done here)
- A Shard cost (`GateCondition`) for fast travel, once real economy
  balancing wants one.
- Every other realm's own primary-entry/outpost content — this ADR only
  wires the mechanism and authors Cinderreach's first two points.
- Actually building the Ashfall Outpost's geometry from the Ultimate
  Modular Ruins Pack's pieces, and any client-side discovery UI, in a
  live Unreal Editor session.
- A richer "safe haven" property beyond no-spawn (e.g. PvP-disabled, if
  Cinderreach ever ships the open-world partial-loss ruleset
  `cinderreach-pve-loop-expansion.md` §4.5 names) — out of scope until
  that ruleset itself is designed.
