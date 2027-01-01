//! # nexus_server
//!
//! The headless realm server (ADR-008): one process per realm shard,
//! authoritative for that realm, no Unreal Engine. It holds the realm's
//! mining claims and sandbox terrain, moves players' characters from their
//! input against the level's collision (ADR-012), and decides who hears
//! about each change and sees whom (area of interest, ADR-009). The ECS
//! world and the persistence tier move in behind the same `Realm` interface
//! later.
//!
//! Seven gameplay-system chokepoint crates are wired into a live server so
//! far: `nexus_economy`/`nexus_claims` (`ClaimCell` spends real Shards
//! through `nexus_economy::Ledger` and records real ownership through
//! `nexus_claims::ClaimStore`, rather than the free, zone-unaware
//! `HashMap<CellRef, PlayerId>` this crate used before), `nexus_progression`/
//! `nexus_quests` (`UnlockNode`, `AcceptQuest` and `TurnInQuest`),
//! `nexus_combat` (`ResolveHit`, settling damage, armor mitigation and kill
//! rewards through `nexus_combat::CombatStore`), `nexus_inventory`
//! (`MoveItem`, `PickupItem`, `DropItem`, and now `DepositToBank`/
//! `WithdrawFromBank` through `nexus_inventory::InventoryStore`),
//! `nexus_social`'s party half (`CreateParty`, `InviteToParty`,
//! `LeaveParty` through `nexus_social::SocialStore`), and now
//! `nexus_claims`'s upkeep and release chokepoints too (`PayClaimUpkeep`,
//! `ReleaseClaim`). The guild half of `nexus_social`, and ore yield
//! (`nexus_claims`'s own remaining piece, which is waiting on a
//! not-yet-built `nexus_worldgen` chokepoint) are still not wired here;
//! this is still a narrow, incremental slice, not the whole job.
//! Known limits of what's wired so far, to revisit as the next chokepoint
//! gets wired in:
//! - One realm, one `ClaimStore`: `CellId` has no zone field, so two
//!   zones in the same realm with overlapping cell coordinates would
//!   collide. Every launch realm currently defines exactly one sandbox
//!   zone, so this is safe today but not a real invariant.
//! - Claim ownership is always `GroupRef::Player` here — a party now
//!   exists to own one (`nexus_social`'s party half is wired), but
//!   nothing yet lets `ClaimCell` stake on a party's or guild's behalf
//!   (mining doc §14) rather than the staking player's own; that's a
//!   `ClaimCell` reshape this slice deliberately doesn't do.
//! - Ore yield is wired now: `EditTerrain`'s handler calls
//!   [`RealmState::compute_dig_yield`] on every dig (never a build),
//!   through the private `dig_yield_drop` helper. Mining doc §11's open
//!   decision (default posture on unclaimed ground) is decided —
//!   reduced-yield — so a dig never refuses for lack of a claim;
//!   `nexus_claims::may_dig_or_build` instead decides whether a dig gets
//!   full yield (claimed, and the digger is a member of the owner) or
//!   [`UNCLAIMED_DIG_YIELD_FRACTION`] of it (unclaimed, or someone
//!   else's claim). The tool tier is hardcoded to
//!   [`DIG_YIELD_TOOL_TIER`] rather than trusted from the client — same
//!   trust-boundary reasoning as `ResolveHit`'s weapon stats, just
//!   resolved the conservative way here since this path pays out a
//!   reward. Delivery reuses `Request::DropItem`'s existing mechanism
//!   wholesale (`nexus_inventory::spawn_world_item` plus
//!   `Notice::WorldItemDropped`) rather than inventing a second one — a
//!   dig's ore lands as a public world-loot pickup at the dig site,
//!   claimed the same way a dropped item already is
//!   (`Request::PickupItem`). The deposit map itself can be populated
//!   for real: `nexus_server --worldgen-file` loads a [`WorldgenDef`]
//!   and runs [`RealmState::populate_ore_deposits`]/
//!   [`RealmState::populate_npc_spawns`] at startup (PR #70's
//!   realm-creation flow for PR #65/#66's population methods) — no
//!   recipes exist yet for Regolith or Concourse specifically, that's
//!   content to author, not an engineering gap, so a launch realm's
//!   deposit map is still empty in practice until that content exists.
//!   `PayClaimUpkeep` and `ReleaseClaim` are wired, so upkeep and
//!   release are no longer part of this gap either.
//! - `PayClaimUpkeep`'s Shard cost ([`CLAIM_UPKEEP_COST_SHARDS`]) and
//!   extension period ([`CLAIM_UPKEEP_PERIOD_EPOCHS`]) are both flat,
//!   server-chosen placeholders, same spirit as `CLAIM_STAKE_COST_SHARDS`
//!   — `nexus_claims` itself doesn't gate who may pay a claim's upkeep
//!   on being its owner, so any player can.
//! - `nexus_progression`'s skill tree, `nexus_quests`' quest table and
//!   `nexus_combat`'s enemy table are all empty by default
//!   ([`RealmState::new`]): the design docs' actual trees, quests and
//!   NPCs are content to author, not this crate's job to invent, so a
//!   realm has nothing to unlock, accept or fight until
//!   [`RealmState::with_skill_tree`]/[`RealmState::with_quests`]/
//!   [`RealmState::with_enemies`] installs some. **The skill tree is the
//!   one exception, as of PR #81**: unlike the (realm-scoped, per-realm,
//!   worldgen-file-loaded) quest and enemy tables, [`builtin_skill_tree`]
//!   is loaded unconditionally by `nexus_server`'s real startup path
//!   (main.rs), the same content for every `--realm` — a real realm
//!   server never actually runs with an empty skill tree; only a bare
//!   `RealmState::new()` in a test does. A worldgen-driven spawn
//!   loop does exist now ([`RealmState::populate_npc_spawns`], run once
//!   at startup by `nexus_server --worldgen-file`, PR #70) — but it still
//!   needs an enemy table installed first to resolve a placement's tier
//!   into a real `EnemyId`, so with no table installed (the default)
//!   every spawn is silently skipped, same as an empty table always was.
//!   `request_respec_node` and party-shared quest objective
//!   progress (needs `nexus_social`) aren't exposed over the network
//!   either, only unlock/accept/turn-in.
//! - `ResolveHit` trusts the client for the hit's damage/range/damage
//!   type: there is no `EquipmentComponent` store yet (`nexus_equipment`,
//!   ADR-021 — a leaf crate with no chokepoint of its own to wire, since
//!   there's no per-player equipped-gear state for one to guard) for the
//!   server to resolve a player's actually-equipped weapon stats itself.
//!   Only the target's position (read from the server's own `NpcInstance`)
//!   and the attacker's position (read from the realm's own last-accepted
//!   move, same as `EditTerrain`) are server-authoritative here.
//! - A kill is broadcast to nearby players ([`Notice::NpcKilled`]) so the
//!   NPC visibly despawns for everyone, not just its killer; a
//!   non-lethal hit is not — NPC health isn't synced to observers at all
//!   yet (no snapshot entry for NPCs, unlike players).
//! - Each player's personal bag and bank are both created lazily, on
//!   first use, at flat default capacities ([`DEFAULT_BAG_CAPACITY`],
//!   [`DEFAULT_BANK_CAPACITY`]) — there's no character-creation/
//!   starting-kit flow yet to size or seed either from. Bag↔bank moves
//!   are wired (`DepositToBank`/`WithdrawFromBank`, over
//!   `nexus_inventory::request_transfer_item`), under one flat,
//!   every-item-stacks-the-same [`DEFAULT_STACK_POLICY`] placeholder
//!   pending the economy doc's itemization/rarity catalog (§4).
//!   `nexus_inventory`'s `request_expand_container` chokepoint (needs a
//!   Shard cost decided first, same as claim staking) still isn't
//!   exposed over the network. `PickupItem` checks the sender's own (server-known) position
//!   against the drop's tracked position — [`PICKUP_RANGE_CM`] — but
//!   nothing yet checks that a drop's loot window admits this player
//!   (every drop this crate creates has none, so every drop is public
//!   immediately). `nexus_inventory::ItemStackRef` can carry a rolled
//!   result (`RolledItem`, PR #73), and
//!   [`RealmState::spawn_rolled_weapon_item`]/[`RealmState::spawn_rolled_armor_item`]
//!   actually call `nexus_equipment::itemization::roll_tier`/
//!   `roll_weapon_mods`/`roll_armor_mods` and attach the result to the
//!   spawned stack. **PR #74** closed the one piece
//!   those two left open: [`RealmState::roll_loot_drop`] resolves a
//!   kill's `nexus_combat::KillReceipt::loot_table_id` against a new
//!   [`loot::LootTable`] (installed via [`RealmState::with_loot_tables`],
//!   empty by default — same "content, not engineering" split as the
//!   enemy/skill/quest/ore tables) and, on a hit, spawns a real rolled
//!   item at the kill site via the existing `Notice::WorldItemDropped`
//!   mechanism. A later pass closed the chest half too: `chest` module
//!   gives a realm real placed chests (installed via
//!   [`RealmState::with_chests`], empty by default — same discipline),
//!   and `Request::OpenChest` resolves one against the same `loot`
//!   content and `roll_loot_drop` a kill uses — `DropSource::ChestOpen`
//!   is no longer just a drop-source tag used by tests/tooling.
//!   [`RealmState::spawn_world_item`] is still a direct passthrough for
//!   tests/tooling, not the roller.
//! - The Shard wallet, claim store, skill-tree state, quest log, combat
//!   store, inventory store and social store are all in-memory only,
//!   same as the claims they replace were — persisting them alongside
//!   the zone edit logs `save()` already handles is a follow-up.
//! - Only the party half of `nexus_social` is wired: `CreateParty`,
//!   `InviteToParty` and `LeaveParty`. The guild half (`request_create_guild`
//!   and its own invite/kick/rank-change chokepoints) isn't exposed over
//!   the network yet — it needs a charter-cost decision first, the same
//!   kind of gap `nexus_inventory`'s `request_expand_container` has.
//!   Neither is the quest-sharing extension (`SocialStore::share_objective_progress`,
//!   which needs hooking into `AcceptQuest`/`TurnInQuest`/`ResolveHit`'s
//!   quest-progress calls to actually fan progress out to a party) or
//!   `loot_attribution_target` (which `ResolveHit`'s kill payout doesn't
//!   consult yet — every kill still credits only the player who landed
//!   the hit). Party/guild claim ownership (mining doc §14) still isn't
//!   wired either, for the same reason this module's claims section
//!   above already names. [`RealmState::player_parties`] exists only
//!   because `nexus_social::SocialStore` has no public "this player's
//!   current party" lookup of its own (`party_of` is private to that
//!   crate) — the same reason [`RealmState::world_item_positions`]
//!   exists beside `nexus_inventory`.

pub mod chest;
pub mod fast_travel;
pub mod harvest;
pub mod loot;
pub mod movement;
pub mod npc_ai;
pub mod terrain;

pub use chest::{ChestDef, ChestTable, ChestTableError};
pub use fast_travel::{FastTravelPointDef, FastTravelTable, FastTravelTableError};
pub use harvest::{
    CreatureDef, CreatureTable, HarvestCatalogError, HarvestInstance, HarvestKind, ResourceNodeDef,
    ResourceNodeTable,
};
pub use loot::{LootItemKind, LootTable, LootTableEntry, LootTableError};
pub use movement::MoveRules;
pub use nexus_economy::Reason;
pub use nexus_physics::{CollisionWorld, MoveParams};

use nexus_claims::{CellId, ClaimError, ClaimStore, OreTable, DEFAULT_UPKEEP_GRACE_EPOCHS};
use nexus_combat::{
    detection_profile_for_enemy, resolve_detection_check, CombatError, CombatStore, EnemyId,
    EnemyTable, HitContext, NpcInstanceId, StealthProfile, WeaponHit,
};
use nexus_economy::{EconomyError, Ledger};
use nexus_equipment::{
    itemization::{roll_armor_mods, roll_tier, roll_weapon_mods, ItemizationError, TierWeights},
    ArmorModDef, ModSlotType, WeaponModDef,
};

/// The roll-specific inputs to [`RealmState::spawn_rolled_weapon_item`]/
/// [`RealmState::spawn_rolled_armor_item`], bundled into one parameter
/// so neither method's argument count grows with how many knobs a roll
/// needs (`seed`, `weights`, `slot_type` today).
#[derive(Clone, Copy)]
pub struct ItemRollSpec<'a> {
    pub seed: u64,
    pub weights: &'a TierWeights,
    pub slot_type: ModSlotType,
}
use loot::roll_unit;
use nexus_inventory::{
    ContainerId, ContainerOwner, ContainerVisibility, DropSource, InventoryError, InventoryStore,
    ItemInstanceId, ItemRarityTier, RolledItem, StackPolicy,
};
use nexus_net::{
    look_hash, CellRef, ClaimGroup as WireClaimGroup, ClaimOutcome, ClaimOwner as WireClaimOwner,
    DamageType as WireDamageType, GuildRank as WireGuildRank, KillOutcome,
    LootRule as WireLootRule, MoveReport, MoveState, Notice, NpcSnapshot, Outgoing, PlayerId,
    PlayerSnapshot, Realm, Request, Response, TerrainEdit, ViewerSnapshots, MAX_LOOK_BYTES,
    MOVE_AIRBORNE, ZONE_EDITS_PER_NOTICE,
};
use nexus_physics::{CharacterState, MoveInput, MoveMode};
use nexus_progression::{ProgressionStore, SkillTreeTable};
use nexus_quests::{LevelTable, QuestEventKind, QuestStore, QuestTable};
use nexus_social::{GroupRef, GuildRank, LootRule, PartyId, SocialStore};
use nexus_world::{ChunkCoord, ChunkRange};
use serde::Deserialize;
use std::collections::HashMap;
use std::collections::HashSet;
use std::path::{Path, PathBuf};
use std::time::Duration;
use terrain::ZoneState;

/// Shards a claim stake costs. A placeholder tuning value — the mining
/// doc's §4 names Shards-for-claims and a Standing-gated discount as the
/// design, not a number; this is picked to be "a little more than a
/// single quest reward" until the economy's faucets are wired in and can
/// be balanced against it for real.
pub const CLAIM_STAKE_COST_SHARDS: u64 = 50;

/// Real-time seconds one claim epoch spans, for upkeep/grace-period
/// purposes. A placeholder (one real day) until the project settles on
/// a real in-game calendar; `RealmState::now_epoch` is the one place
/// this constant is read, so changing the definition of an epoch later
/// only touches this.
pub const CLAIM_EPOCH_SECONDS: f64 = 24.0 * 60.0 * 60.0;

/// Shards one `PayClaimUpkeep` costs. A placeholder tuning value, same
/// spirit as [`CLAIM_STAKE_COST_SHARDS`]: a flat "property tax" figure
/// cheaper than the initial stake, until the economy's faucets are
/// wired in and can be balanced against it for real.
pub const CLAIM_UPKEEP_COST_SHARDS: u64 = 10;

/// Epochs one `PayClaimUpkeep` extends a claim's paid-through epoch by,
/// from whichever is later: now, or the claim's current paid-through
/// epoch (so paying early never shortens what's already banked). A
/// placeholder tuning value — the design doc names upkeep as a recurring
/// sink (§4) without a cadence, so this is picked to comfortably outlast
/// [`DEFAULT_UPKEEP_GRACE_EPOCHS`], not a doc-confirmed number.
pub const CLAIM_UPKEEP_PERIOD_EPOCHS: u64 = 30;

/// Shards a guild charter costs (`CreateGuild`). A placeholder tuning
/// value, same spirit as [`CLAIM_STAKE_COST_SHARDS`]: a flat figure a
/// bit steeper than a claim stake, since a guild is a standing
/// commitment several players share rather than one player's plot —
/// `party-guild-social-system.md` §3 names a charter cost without a
/// number, so this isn't a doc-confirmed figure either.
pub const GUILD_CHARTER_COST_SHARDS: u64 = 200;

/// A sandbox zone as the server sees it: where its claim cells are, and
/// how to build its terrain.
#[derive(Clone, Debug, Deserialize, PartialEq)]
pub struct ZoneDef {
    /// The zone's persistence id ("Regolith.DigSite").
    pub id: String,
    /// World position (cm) of the zone's minimum corner.
    pub origin_cm: [f32; 3],
    /// Edge length of one claim cell (one sandbox chunk), in cm.
    pub cell_cm: f32,
    /// How many cells the zone has along each axis.
    pub cells: [i32; 3],
    /// Edge length of one voxel, cm (the zone actor's VoxelSize).
    #[serde(default = "default_voxel_cm")]
    pub voxel_cm: f32,
    /// Terrain seed (the zone actor's Seed).
    #[serde(default = "default_seed")]
    pub seed: u64,
}

fn default_voxel_cm() -> f32 {
    50.0
}

fn default_seed() -> u64 {
    1337
}

impl ZoneDef {
    pub fn contains(&self, cell: [i32; 3]) -> bool {
        (0..3).all(|i| (0..self.cells[i]).contains(&cell[i]))
    }

    /// World position (cm) of a cell's centre.
    pub fn cell_centre(&self, cell: [i32; 3]) -> [f32; 3] {
        let c = |i: usize| self.origin_cm[i] + (cell[i] as f32 + 0.5) * self.cell_cm;
        [c(0), c(1), c(2)]
    }

    /// The claim cell a world position (cm) falls in — the other
    /// direction of [`ZoneDef::cell_centre`]. `ClaimCell`/`ClaimCellFor`
    /// never need this (the client already names a cell directly, from
    /// the same holographic grid overlay this constant implies — mining
    /// doc §4), but `EditTerrain` only ever carries a raw position, so
    /// dig-yield wiring (mining doc §3/§11) needs the inverse mapping to
    /// find out which cell, if any, a dig lands in.
    pub fn cell_at(&self, world_pos: [f32; 3]) -> [i32; 3] {
        std::array::from_fn(|i| ((world_pos[i] - self.origin_cm[i]) / self.cell_cm).floor() as i32)
    }
}

/// What the server needs to know about a realm's layout. The launch
/// realms' files live in `core/nexus_server/realms/` and are built in; the
/// UE test `TheDomain.Net.RealmFiles` checks them against the levels.
#[derive(Clone, Debug, Deserialize, PartialEq)]
pub struct RealmDef {
    pub realm: String,
    pub zones: Vec<ZoneDef>,
    /// How far reported moves may stray (defaults if left out).
    #[serde(default)]
    pub movement: MoveRules,
    /// The player character's movement tuning in this realm: capsule,
    /// speeds, gravity, jump (Unreal's defaults if left out).
    #[serde(default)]
    pub character: MoveParams,
    /// Epochs one full day/night cycle spans — `verdance-realm-system.md`
    /// §5. `0` (the default, `#[serde(default)]`) means this realm has no
    /// day/night cycle at all: [`RealmState::light_phase`] returns `None`
    /// and [`harvest::ResourceNodeDef`]/[`harvest::CreatureDef`]'s
    /// `active_phase` gate never fires, so every realm but Verdance is
    /// unaffected by this field's mere existence.
    #[serde(default)]
    pub day_length_epochs: u64,
}

impl RealmDef {
    pub fn from_json(text: &str) -> Result<Self, String> {
        serde_json::from_str(text).map_err(|e| e.to_string())
    }

    /// The built-in definition of a launch realm, or a realm with no
    /// sandbox zones if we have none.
    pub fn builtin(realm: &str) -> Self {
        let text = match realm {
            "Regolith" => Some(include_str!("../realms/Regolith.json")),
            "Concourse" => Some(include_str!("../realms/Concourse.json")),
            // Minimal real realm, added for the Ember Rally PvE pass
            // (cinderreach-pvp-ruleset.md's new §5): no sandbox zones —
            // Cinderreach has no dig/build terrain, only a hand-placed
            // combat encounter — so `zones` is empty and moves are
            // plausibility-checked only (no `builtin_collision` entry
            // below). Full PvP (Team Deathmatch, instance allocation,
            // hazard zones) remains design-only/deferred; this realm
            // file is scoped to hosting the PvE encounter alone.
            "Cinderreach" => Some(include_str!("../realms/Cinderreach.json")),
            // `verdance-realm-system.md` §9 step 3: a minimal real realm,
            // mirroring Cinderreach's own precedent above — floating
            // islands have no sandbox/diggable terrain, so `zones` is
            // empty and moves are plausibility-checked only (no
            // `builtin_collision` entry below). `character.glide_*`
            // turns on the new `MoveMode::Gliding` primitive (§3); the
            // tuning values are placeholders, same "a real figure, not a
            // locked one, until it's tuned against real geometry" shape
            // §8 names for `UNCLAIMED_DIG_YIELD_FRACTION`'s own
            // precedent. `day_length_epochs` is deliberately left at its
            // default `0` (no day/night cycle yet): `now_epoch()`'s
            // existing epoch unit is `CLAIM_EPOCH_SECONDS`, one real
            // day — far too coarse to subdivide into a fast in-game
            // day/night cycle, so picking a content value now would
            // either do nothing (day_length_epochs=1 rounds its own
            // half-length down to 0, making the realm permanently
            // Night) or cycle over real days, not minutes. Resolving
            // that needs its own clock granularity decision, not a
            // number picked here; `active_phase`-gated gathering content
            // (§9 step 4) stays blocked on it. Hybrid Nanite+SVO caves
            // (§8's own open decision: islands-first) aren't modelled
            // here either — this is the "zero zones" shape §8
            // recommends shipping first.
            "Verdance" => Some(include_str!("../realms/Verdance.json")),
            _ => None,
        };
        text.and_then(|t| Self::from_json(t).ok())
            .unwrap_or_else(|| Self {
                realm: realm.to_owned(),
                zones: Vec::new(),
                movement: MoveRules::default(),
                character: MoveParams::default(),
                day_length_epochs: 0,
            })
    }
}

/// Optional worldgen content for a realm: which cells get an ore vein and
/// where NPCs spawn, over `nexus_worldgen`'s deterministic selection
/// algorithms (design doc §4). Loading one of these and feeding it to
/// [`RealmState::populate_ore_deposits`]/[`RealmState::populate_npc_spawns`]
/// is the realm-creation flow this module's doc comment named as missing
/// (PR #65/#66 built the population methods themselves; nothing beyond
/// test fixtures called them until now). Both sections are optional and
/// independent — a file with neither, or no `--worldgen-file` at all,
/// generates nothing, exactly as before. Real content now exists for
/// Regolith (`realms/Regolith.worldgen.json` — ore, PR #77) and
/// Cinderreach (`realms/Cinderreach.worldgen.json` — enemies/loot/chests,
/// PR #78). **Concourse's own `realms/Concourse.worldgen.json` ships too,
/// but deliberately empty (seed only, no `ore`/`npcs`/`loot_tables`/
/// `chests`)** — not an unauthored gap, a content decision: Concourse is
/// the social hub, not a mining or combat realm (mining is Regolith's
/// signature per `mining-building-system.md`, hostile NPCs are
/// Cinderreach's per `combat-npc-encounter-system.md`), and its own design
/// doc (`concourse-planet-scale-and-portal-modelling.md` §2.1) names the
/// Stage layer as the only one with "gameplay collision, claim logic, or
/// NPCs" without ever describing a hostile one — every NPC it actually
/// specifies there is the hero-portal *asset*, not a worldgen-spawned
/// entity. A future Concourse vendor/quest-giver would be a hand-placed
/// `NamedNpc` (`worldgen-realm-content-pipeline.md` §4), not an
/// `EnemyDef`/`SpawnTableRecipe` entry — outside this struct's scope
/// entirely, same as it is for every other flagship realm.
#[derive(Clone, Debug, Deserialize, PartialEq, Default)]
pub struct WorldgenDef {
    /// Seed for both sections — ore and NPC placement already use
    /// separate internal salts off the same seed (`nexus_worldgen`'s own
    /// doc comments), so one seed per realm is enough.
    #[serde(default)]
    pub seed: u64,
    #[serde(default)]
    pub ore: Option<OreGenDef>,
    #[serde(default)]
    pub npcs: Option<NpcGenDef>,
    /// Real loot-table content, installed via
    /// [`RealmState::with_loot_tables`] before anything resolves a
    /// `loot_table_id` — same "content has nowhere to load from yet"
    /// gap `OreGenDef::ore_defs`/`NpcGenDef::enemy_defs` close for ore
    /// and enemies; without this, an `EnemyDef.loot_table_id` authored
    /// in `npcs.enemy_defs` would resolve against the empty
    /// [`RealmState::new`] default and every kill would silently drop
    /// nothing. Optional and independent of the other sections, same as
    /// they are of each other.
    #[serde(default)]
    pub loot_tables: Vec<LootTableContentEntry>,
    /// Real chest placements, installed via [`RealmState::with_chests`].
    /// Independent of `loot_tables` in loading order (chests resolve
    /// their own `loot_table_id` lazily, on open, not at install time),
    /// but a chest naming a table absent from `loot_tables` simply rolls
    /// nothing when opened — same "a dangling id is a content gap, not a
    /// load-time error" choice `loot_table_id`/`quest_kill_tags` already
    /// make elsewhere in this file.
    #[serde(default)]
    pub chests: Vec<ChestContentEntry>,
    /// Real flora-node content and placement, installed via
    /// [`RealmState::with_resource_nodes`]/[`RealmState::populate_harvest_nodes`]
    /// — `gathering-harvesting-system.md`'s per-realm selection surface
    /// over the global `ResourceNodeDef`/`CreatureDef` catalog shape
    /// (§4 there: the deliberate opposite of the skill tree's "no
    /// selection surface at all"). Optional and independent of every
    /// other section, same as they are of each other.
    #[serde(default)]
    pub nodes: Option<HarvestNodeGenDef>,
    /// [`WorldgenDef::nodes`]'s fauna sibling, installed via
    /// [`RealmState::with_creatures`]/[`RealmState::populate_harvest_creatures`].
    #[serde(default)]
    pub creatures: Option<HarvestCreatureGenDef>,
    /// Real fast-travel point placements, installed via
    /// [`RealmState::with_fast_travel_points`] (`fast_travel` module,
    /// ADR-035) — same independent, optional-section discipline as
    /// every other field here.
    #[serde(default)]
    pub fast_travel_points: Vec<FastTravelContentEntry>,
}

/// One named entry for [`WorldgenDef::fast_travel_points`] — same
/// named-tuple shape [`ChestContentEntry`]/[`LootTableContentEntry`]
/// already give worldgen-file authors, for the same reason (a bare
/// 2-element array is easy to miswrite).
#[derive(Clone, Debug, Deserialize, PartialEq)]
pub struct FastTravelContentEntry {
    pub name: String,
    pub point: fast_travel::FastTravelPointDef,
}

/// One named entry for [`WorldgenDef::loot_tables`] — `LootTable::build`
/// itself takes `Vec<(String, LootTableEntry)>`, but a bare 2-tuple
/// serializes as a terse, easy-to-miswrite 2-element JSON array; this
/// gives worldgen-file authors a named `id`/`entry` shape instead, at
/// the one call site that needs the tuple back ([`RealmState::with_loot_tables`]'s
/// caller in `main.rs`).
#[derive(Clone, Debug, Deserialize, PartialEq)]
pub struct LootTableContentEntry {
    pub id: String,
    pub entry: loot::LootTableEntry,
}

/// [`WorldgenDef::chests`]'s sibling of [`LootTableContentEntry`], same
/// named-shape-over-bare-tuple reasoning, for `ChestTable::build`'s own
/// `Vec<(String, ChestDef)>`.
#[derive(Clone, Debug, Deserialize, PartialEq)]
pub struct ChestContentEntry {
    pub id: String,
    pub chest: chest::ChestDef,
}

/// The bounds and recipes [`RealmState::populate_ore_deposits`] needs,
/// plus the ore catalog those recipes' `ore_id`s resolve against.
/// `ore_defs` is loaded into [`RealmState::with_ore_table`] *before*
/// `populate_ore_deposits` runs (the order that builder's own doc
/// comment requires) — without it, `--worldgen-file` would place real
/// deposits against a realm whose `OreTable` is still
/// [`RealmState::new`]'s empty default, and `ClaimStore::compute_dig_yield`
/// would silently return `None` for every one of them (no matching
/// `OreDef`), so every dig would yield nothing. Optional, like `recipes`'
/// own content: a file that omits it leaves whatever `OreTable` the
/// realm already has (empty, unless something else installed one).
#[derive(Clone, Debug, Deserialize, PartialEq)]
pub struct OreGenDef {
    #[serde(default)]
    pub ore_defs: Vec<nexus_claims::OreDef>,
    pub bounds: nexus_worldgen::CellBounds,
    pub recipes: Vec<nexus_worldgen::OreVeinRecipe>,
}

/// The bounds and recipe [`RealmState::populate_npc_spawns`] needs, plus
/// the enemy catalog each placement's tier resolves against.
/// `enemy_defs` is loaded into [`RealmState::with_enemies`] *before*
/// `populate_npc_spawns` runs — the same ordering [`OreGenDef::ore_defs`]
/// needs relative to `populate_ore_deposits`, for the same reason:
/// without it, `--worldgen-file` would place spawn points against a
/// realm whose `EnemyTable` is still [`RealmState::new`]'s empty
/// default, `EnemyTable::ids_at_tier` would return nothing for every
/// placement's tier, and `populate_npc_spawns`'s own "no enemy at this
/// tier" skip (its doc comment) would silently discard every single
/// placement rather than spawning any NPC at all. Optional, like
/// `OreGenDef::ore_defs`: a file that omits it leaves whatever
/// `EnemyTable` the realm already has (empty, unless something else
/// installed one).
#[derive(Clone, Debug, Deserialize, PartialEq)]
pub struct NpcGenDef {
    #[serde(default)]
    pub enemy_defs: Vec<nexus_combat::EnemyDef>,
    pub bounds: nexus_worldgen::AreaBounds,
    pub recipe: nexus_worldgen::SpawnTableRecipe,
}

/// One named entry for [`HarvestNodeGenDef::node_defs`] — same
/// named-shape-over-bare-tuple reasoning as [`LootTableContentEntry`],
/// for [`harvest::ResourceNodeTable::build`]'s own `Vec<(String,
/// ResourceNodeDef)>`.
#[derive(Clone, Debug, Deserialize, PartialEq)]
pub struct HarvestNodeContentEntry {
    pub id: String,
    pub node: harvest::ResourceNodeDef,
}

/// [`HarvestNodeContentEntry`]'s fauna sibling, for
/// [`harvest::CreatureTable::build`].
#[derive(Clone, Debug, Deserialize, PartialEq)]
pub struct HarvestCreatureContentEntry {
    pub id: String,
    pub creature: harvest::CreatureDef,
}

/// The bounds and recipes [`RealmState::populate_harvest_nodes`] needs,
/// plus the flora catalog those recipes' `node_id`s resolve against —
/// same "install the catalog before population runs" ordering
/// [`OreGenDef::ore_defs`] needs relative to `populate_ore_deposits`,
/// for the identical reason: without it, a placed node's `loot_table_id`
/// lookup would resolve against the empty [`RealmState::new`] default
/// and every harvest would silently drop nothing. Optional, like
/// `node_defs`' own content: a file that omits it leaves whatever
/// [`harvest::ResourceNodeTable`] the realm already has (empty, unless
/// something else installed one).
#[derive(Clone, Debug, Deserialize, PartialEq)]
pub struct HarvestNodeGenDef {
    #[serde(default)]
    pub node_defs: Vec<HarvestNodeContentEntry>,
    pub bounds: nexus_worldgen::CellBounds,
    pub recipes: Vec<nexus_worldgen::NodePlacementRecipe>,
}

/// [`HarvestNodeGenDef`]'s fauna sibling.
#[derive(Clone, Debug, Deserialize, PartialEq)]
pub struct HarvestCreatureGenDef {
    #[serde(default)]
    pub creature_defs: Vec<HarvestCreatureContentEntry>,
    pub bounds: nexus_worldgen::AreaBounds,
    pub recipe: nexus_worldgen::CreatureSpawnRecipe,
}

impl WorldgenDef {
    pub fn from_json(text: &str) -> Result<Self, String> {
        serde_json::from_str(text).map_err(|e| e.to_string())
    }
}

/// The built-in static collision of a launch realm, exported from its
/// level (`realms/<Realm>.collision.json`, ADR-012).
pub fn builtin_collision(realm: &str) -> Option<CollisionWorld> {
    let text = match realm {
        "Regolith" => include_str!("../realms/Regolith.collision.json"),
        "Concourse" => include_str!("../realms/Concourse.collision.json"),
        _ => return None,
    };
    CollisionWorld::from_json(text).ok()
}

/// Parses a skill-tree JSON file — a bare array of
/// [`nexus_progression::SkillNodeDef`] — into a validated
/// [`nexus_progression::SkillTreeTable`]. Pulled out of
/// [`builtin_skill_tree`] so a `--skill-tree-file` override (main.rs) goes
/// through the exact same validation the built-in table does, rather than
/// main.rs special-casing it.
pub fn skill_tree_from_json(text: &str) -> Result<nexus_progression::SkillTreeTable, String> {
    let nodes: Vec<nexus_progression::SkillNodeDef> =
        serde_json::from_str(text).map_err(|e| e.to_string())?;
    nexus_progression::SkillTreeTable::build(nodes).map_err(|e| e.to_string())
}

/// The single global skill tree every realm server loads, identically,
/// regardless of `--realm` — unlike ore/enemy/loot/chest content (all
/// deliberately realm-scoped via [`WorldgenDef`]/`--worldgen-file`), a
/// skill tree has no per-realm variant at all. `skills-progression-system.md`
/// §1 draws this line explicitly: "a player's unlocked nodes are a
/// property of the player, not the realm they're standing in" — so there
/// is exactly one [`nexus_progression::SkillTreeTable`] in this project,
/// not six (one per launch realm), and it is not something a realm's own
/// worldgen file can override or diverge from. Covers all four v1 trees
/// design doc §3 names (Combat, Traversal, Crafting & Engineering, Trade
/// & Influence) as rows of one flat, validated table —
/// [`nexus_progression::SkillNodeDef::tree_id`] already distinguishes
/// sub-trees within it, so one table, not four, matching
/// [`nexus_progression::ProgressionStore`]'s own "one `SkillTreeTable`
/// per store" shape.
///
/// **What this does and doesn't fix:** this guarantees every realm
/// server process installs byte-for-byte the same tree content — the
/// "per-realm skill trees" architecture gap is closed by construction
/// (there is no code path left that could load a different one per
/// realm). It does **not** by itself make a player's *unlocked bits*
/// follow them between two different realm servers' separate processes
/// — `ProgressionStore`'s own doc comment already flags that a real
/// cross-realm persistence tier (`multiplayer-architecture.md` §9) is
/// still unbuilt; until it exists, reconnecting to a different realm
/// server still starts a player from an empty `unlocked` bitset in that
/// process; same pre-existing limitation every other per-player state in
/// this codebase has before persistence lands, not something new or
/// specific to skill trees.
pub fn builtin_skill_tree() -> nexus_progression::SkillTreeTable {
    skill_tree_from_json(include_str!("../global/SkillTree.json"))
        .expect("the shipped global skill tree is valid JSON and a valid DAG")
}

/// How far players hear about changes by default: 8 realm chunks (128 m)
/// in every direction.
pub const DEFAULT_INTEREST_RADIUS: u32 = 8;

/// Farthest from a player an edit may be centred: the terrain tool's reach
/// (25 m), plus room for the third-person camera.
pub const EDIT_REACH_CM: f32 = 3100.0;
/// Edit radius limits (the tool's brush is 0.5–6 m).
pub const MIN_EDIT_RADIUS_CM: f32 = 25.0;
pub const MAX_EDIT_RADIUS_CM: f32 = 600.0;
/// Longest input frame the server applies, s.
pub const MAX_FRAME_S: f32 = 0.5;
/// Fastest a player may edit terrain, edits per second.
pub const MAX_EDITS_PER_S: f64 = 20.0;

/// The tool tier `EditTerrain` assumes for every dig (mining doc §3's
/// "hand tool" tier, the first and always-available one). There's no
/// `EquipmentComponent` store yet (`nexus_equipment`, ADR-021) for the
/// server to know which tool tier a player actually has equipped —
/// same gap `ResolveHit`'s weapon-stats trust boundary has — so rather
/// than trust a client-claimed tier for something that pays out a
/// reward, every dig is scored at the baseline tier until real
/// equipped-tool state exists to check instead.
pub const DIG_YIELD_TOOL_TIER: usize = 0;

/// Mining doc §11's "default posture on unclaimed ground" open
/// decision — decided 28 Dec 2026: reduced-yield, not locked or fully
/// open. A dig on ground the digger isn't a member of the claim's
/// owner for (unclaimed, or someone else's claim) still succeeds and
/// still yields ore, just at this flat fraction of a claimed dig's
/// yield. A placeholder figure, not balance-tested — revisit once
/// there's real ore-recipe content to playtest against (same caveat
/// `CLAIM_STAKE_COST_SHARDS` and its siblings carry).
pub const UNCLAIMED_DIG_YIELD_FRACTION: f32 = 0.25;

/// `combat-npc-encounter-system.md` §9's "respawn timers" open decision
/// — decided 31 Dec 2026: flat bounds, not scaled with how many players
/// are in the realm. `self.players.len()` is already available if
/// scaling is wanted later; flat is the simpler default when nothing yet
/// pushes toward the other option, same reasoning
/// `UNCLAIMED_DIG_YIELD_FRACTION` and its siblings already use for an
/// untested placeholder figure. Widened from a single flat 30s (this
/// ADR's original shipped value) to a jittered 5..20s range the same
/// day, so simultaneously-killed NPCs don't all pop back in lockstep —
/// see [`roll_respawn_delay`]. Measured in real seconds against
/// [`RealmState`]'s own continuous `clock`, not [`CLAIM_EPOCH_SECONDS`]
/// (far too coarse — that unit is one real day, explicitly already
/// flagged elsewhere as unsuitable for anything game-paced).
pub const NPC_RESPAWN_SECONDS_MIN: f64 = 5.0;
pub const NPC_RESPAWN_SECONDS_MAX: f64 = 20.0;

/// A small, dependency-free splitmix64-style hash — deterministic,
/// well-distributed, good enough for "pick a number in this range"
/// without pulling in the `rand` crate for one scalar. Mirrors
/// `nexus_equipment::itemization::hash_u64`/`roll_unit` exactly (that
/// module's own doc comment explains why this project rolls its own
/// rather than taking a `rand` dependency); duplicated here rather than
/// made `pub` there, since itemization rolling and respawn timing are
/// unrelated concerns that happen to want the same small utility.
fn hash_u64(mut x: u64) -> u64 {
    x = x.wrapping_add(0x9E37_79B9_7F4A_7C15);
    let mut z = x;
    z = (z ^ (z >> 30)).wrapping_mul(0xBF58_476D_1CE4_E5B9);
    z = (z ^ (z >> 27)).wrapping_mul(0x94D0_49BB_1331_11EB);
    z ^ (z >> 31)
}

/// A deterministic respawn delay in [`NPC_RESPAWN_SECONDS_MIN`],
/// [`NPC_RESPAWN_SECONDS_MAX`]) from `seed` — same `seed` always yields
/// the same delay (useful for tests), different seeds spread out
/// respawns that would otherwise land on the same tick. Callers seed
/// with the dead instance's id combined with the kill's clock time, so
/// two kills never roll the same delay even if a future change ever
/// reused an instance id (today's instance ids never repeat at all —
/// see [`PendingRespawn`]'s own doc comment).
fn roll_respawn_delay(seed: u64) -> f64 {
    let unit = (hash_u64(seed) >> 11) as f64 / (1u64 << 53) as f64;
    NPC_RESPAWN_SECONDS_MIN + unit * (NPC_RESPAWN_SECONDS_MAX - NPC_RESPAWN_SECONDS_MIN)
}

/// A kill queued to reappear as a fresh spawn once its rolled
/// [`roll_respawn_delay`] has passed — tracked only in `nexus_server`
/// (ephemeral, not persisted, same as [`RealmState::npc_targets`]), not
/// in `nexus_combat`: a respawn is a brand-new [`NpcInstanceId`], never
/// the dead one come back, so there's no instance-level state for the
/// crate itself to own.
#[derive(Debug, Clone, Copy)]
struct PendingRespawn {
    enemy_id: EnemyId,
    chunk: ChunkCoord,
    pos: [f32; 3],
    respawn_at: f64,
}

/// `gathering-harvesting-system.md` §8's "claimed-ground interaction"
/// open decision — decided 29 Dec 2026, mirroring
/// [`UNCLAIMED_DIG_YIELD_FRACTION`]'s precedent for consistency across
/// the two "take something from the world" mechanics. A loot-table roll
/// isn't a scalable quantity the way an ore stack's `u32` amount is
/// (`roll_loot_drop` awards exactly one rolled item or nothing), so the
/// translation is a coin flip rather than a smaller amount: outside a
/// claim you're a member of, a harvest still succeeds and still consumes
/// the target's respawn timer, but its loot roll only resolves this
/// fraction of the time. Applies only where a harvest target actually
/// falls inside some zone's claim-cell grid at all (see
/// `RealmState::request_harvest`'s doc comment) — a realm with no
/// sandbox zones, or a harvest target outside every zone's bounds, has
/// no claim concept to apply here and always yields in full. Same
/// placeholder-figure caveat as its sibling constant.
pub const UNCLAIMED_HARVEST_YIELD_FRACTION: f32 = 0.25;

/// A personal bag's slot count when [`RealmState::bag_of`] creates one
/// lazily, on first use — a placeholder until a character-creation/
/// starting-kit flow exists to size and seed it instead.
pub const DEFAULT_BAG_CAPACITY: u32 = 30;
/// A personal bank's slot count when [`RealmState::bank_of`] creates one
/// lazily, on first use — same placeholder reasoning as
/// [`DEFAULT_BAG_CAPACITY`], and deliberately roomier than a bag since a
/// bank is meant for longer-term storage.
pub const DEFAULT_BANK_CAPACITY: u32 = 60;
/// Farthest from a world-loot drop's tracked position a player may stand
/// to pick it up — plausibility-checked, same spirit as [`EDIT_REACH_CM`].
pub const PICKUP_RANGE_CM: f32 = 500.0;
/// Farthest from a chest's placed position a player may stand to open
/// it — a separate constant from [`PICKUP_RANGE_CM`] even though it
/// shares the same value today, since opening a chest and picking up a
/// drop are conceptually different reach checks that happen to agree by
/// coincidence, not by one standing for the other.
pub const OPEN_CHEST_REACH_CM: f32 = 500.0;
/// Farthest from a placed [`harvest::HarvestInstance`]'s position a
/// player may stand to harvest it — same "its own constant even at the
/// same value" reasoning as [`OPEN_CHEST_REACH_CM`].
pub const HARVEST_REACH_CM: f32 = 500.0;
/// Farthest from a [`fast_travel::FastTravelPointDef`]'s position a
/// player may stand to discover it (`Request::DiscoverFastTravelPoint`,
/// ADR-035) — own constant even at the same value, same "a separate
/// reach check that happens to agree by coincidence" reasoning as
/// [`OPEN_CHEST_REACH_CM`].
pub const FAST_TRAVEL_DISCOVERY_RADIUS_CM: f32 = 500.0;
/// The stacking rule `DepositToBank`/`WithdrawFromBank` apply to every
/// item alike — a flat placeholder, same spirit as
/// [`CLAIM_STAKE_COST_SHARDS`], until the economy doc's itemization/
/// rarity catalog (§4) exists to say which items actually stack and how
/// high. Every item is treated as stackable up to this count rather than
/// not stacking at all, since a bag/bank with one slot per ore chunk
/// would make mining (mining doc §5) unusable.
pub const DEFAULT_STACK_POLICY: StackPolicy = StackPolicy {
    stackable: true,
    max_stack_size: 99,
};

/// A player the realm has seen move.
#[derive(Clone, Copy, Debug)]
struct Player {
    /// What others see: their last accepted report, or where the server
    /// put them.
    state: MoveState,
    chunk: ChunkCoord,
    /// Realm clock when their last move was accepted.
    accepted_at: f64,
    /// The server's own copy of their character (ADR-012).
    sim: CharacterState,
    /// The number of the next input frame the server will apply.
    next_frame: u32,
    /// Seconds of input the player may still send: real time passed, less
    /// the input applied. Stops a client claiming more time than passed.
    budget: f32,
}

/// A realm's claims, terrain, and where its players are.
pub struct RealmState {
    def: RealmDef,
    /// Real claim ownership and the staking/upkeep/release chokepoints
    /// (ADR-025) — see this module's doc comment for what isn't wired
    /// here yet (upkeep, release, ore yield, party/guild ownership).
    claims: ClaimStore,
    /// Every player's Shard wallet and the hash-chained ledger behind it
    /// (ADR-017). Shared by every chokepoint this realm wires in that
    /// touches Shards, `ClaimStore::request_claim_cell` first among them.
    economy: Ledger,
    /// Skill trees and every player's unlocked nodes/skill points
    /// (ADR-018) — empty tree by default, see this module's doc comment.
    progression: ProgressionStore,
    /// Quests, XP/leveling and every player's quest log (ADR-019) —
    /// empty quest table by default, see this module's doc comment.
    quests: QuestStore,
    /// The enemy table, every spawned NPC, and damage/kill resolution
    /// (ADR-020) — empty enemy table by default, see this module's doc
    /// comment.
    combat: CombatStore,
    /// Every container (bags, banks, world-loot drops) and the
    /// chokepoints that mutate them (ADR-023).
    inventory: InventoryStore,
    /// Each player's personal bag, created lazily on first use (see
    /// [`RealmState::bag_of`]).
    bags: HashMap<PlayerId, ContainerId>,
    /// Each player's personal bank, created lazily on first use (see
    /// [`RealmState::bank_of`]).
    banks: HashMap<PlayerId, ContainerId>,
    /// Where each live world-loot drop is, so `PickupItem` can check
    /// reach and a despawn notice can reach the right audience —
    /// `nexus_inventory` itself tracks no position for a container (see
    /// this module's doc comment).
    world_item_positions: HashMap<ContainerId, [f32; 3]>,
    /// Parties and guilds and the chokepoints that mutate them
    /// (ADR-024) — only the party half is wired here, see this module's
    /// doc comment.
    social: SocialStore,
    /// Each player's current party, if any — `nexus_social` itself has
    /// no public lookup for "this player's current party" (its own
    /// `party_of` is private to that crate), so this mirrors it here,
    /// the same reason [`RealmState::world_item_positions`] exists
    /// beside `nexus_inventory`.
    player_parties: HashMap<PlayerId, PartyId>,
    /// Per-party counter for `nexus_social::loot_attribution_target`'s
    /// caller-owned `round_robin_index` (its own doc comment: that
    /// crate decides *who* a `RoundRobin` rotation points at, never
    /// *which call this is* — this is where that state actually
    /// lives). Only touched for a party that has had at least one
    /// kill attributed; absent means "never consulted," same as
    /// starting at 0.
    loot_round_robin: HashMap<PartyId, usize>,
    /// What a kill's `loot_table_id` actually resolves to — empty by
    /// default, same discipline as the enemy/skill/quest/ore tables (see
    /// [`RealmState::with_loot_tables`]).
    loot_tables: LootTable,
    /// Monotonic counter behind every loot roll's seed (see
    /// [`RealmState::roll_loot_drop`]) — two draws per roll (the
    /// drop-chance coin flip, then the item roll itself), so this
    /// advances by 2 each time a kill resolves against a present loot
    /// table entry.
    loot_roll_seq: u64,
    /// Where every placed chest is and what it rolls — empty by default,
    /// same discipline as [`Self::loot_tables`] (see
    /// [`RealmState::with_chests`]).
    chests: ChestTable,
    /// Which chests (by id) have already been opened — a chest opens
    /// once, ever (see `chest`'s own module doc for why). Absent means
    /// "never opened," same shape as [`Self::loot_round_robin`] starting
    /// unconsulted rather than at an explicit zero/false entry.
    chests_opened: HashSet<String>,
    /// Every named fast-travel point this realm knows about — empty by
    /// default, same discipline as [`Self::loot_tables`] (see
    /// [`RealmState::with_fast_travel_points`], `fast_travel` module,
    /// ADR-035).
    fast_travel_points: FastTravelTable,
    /// Which fast-travel points each player has discovered, by name —
    /// absent/empty means none yet, same shape as [`Self::chests_opened`].
    /// Ephemeral, same as [`Self::players`]: not persisted, rebuilt from
    /// nothing on restart (see `fast_travel`'s own module doc).
    discovered_fast_travel: HashMap<PlayerId, HashSet<String>>,
    /// What harvesting a flora node actually drops, and its respawn
    /// timer — empty by default, same discipline as [`Self::loot_tables`]
    /// (see [`RealmState::with_resource_nodes`]).
    resource_nodes: harvest::ResourceNodeTable,
    /// [`Self::resource_nodes`]'s fauna sibling (see
    /// [`RealmState::with_creatures`]).
    creatures: harvest::CreatureTable,
    /// Every placed, harvestable flora node and creature in this realm,
    /// keyed by a generated instance id (see
    /// [`RealmState::populate_harvest_nodes`]/
    /// [`RealmState::populate_harvest_creatures`]) — empty until one of
    /// those installs some, same discipline as [`Self::world_item_positions`]
    /// starting empty.
    harvest_instances: HashMap<String, harvest::HarvestInstance>,
    /// Monotonic counter behind every generated
    /// [`Self::harvest_instances`] key, so two placements never collide.
    harvest_instance_seq: u64,
    /// Which player, if any, each NPC instance is currently aggroed onto
    /// (`stealth-detection-system.md` §5's `resolve_detection_check`,
    /// wired in at ADR-029). Absent from the map means idle/patrol — no
    /// separate `BehaviorTier` state machine exists yet (see this
    /// module's doc comment on [`Self::update_npc_aggro`] for what that
    /// means today). Ephemeral, like [`Self::players`]: not persisted,
    /// rebuilt from nothing (empty) on restart, same as every spawned
    /// [`NpcInstance`][nexus_combat::NpcInstance] itself already is.
    npc_targets: HashMap<NpcInstanceId, PlayerId>,
    /// Kills waiting to reappear as a fresh spawn (`combat-npc-encounter-system.md`
    /// §9's respawn-timer open decision, settled at [`NPC_RESPAWN_SECONDS_MIN`]/[`NPC_RESPAWN_SECONDS_MAX`]).
    /// Drained in [`Self::tick`]. Ephemeral, same as [`Self::npc_targets`].
    npc_respawns: Vec<PendingRespawn>,
    /// Players who have reported a move.
    players: HashMap<PlayerId, Player>,
    radius: u32,
    /// Seconds since the realm started.
    clock: f64,
    /// Development stand-ins walking in circles (`--dev-bots`).
    bots: Vec<Bot>,
    /// Each player's appearance block and its hash (ADR-011).
    looks: HashMap<PlayerId, (u64, Vec<u8>)>,
    /// The look hashes each player has been sent.
    looks_sent: HashMap<PlayerId, HashSet<u64>>,
    /// The level's collision and the zones' terrain, if this realm has
    /// collision; without it moves are only checked for plausibility.
    physics: Option<CollisionWorld>,
    /// Sandbox terrain, in `def.zones` order.
    zones: Vec<ZoneState>,
    /// The zones each player has asked for (SyncZone), so they hear edits.
    synced: HashMap<PlayerId, HashSet<usize>>,
    /// When each player last edited terrain.
    last_edit: HashMap<PlayerId, f64>,
    /// Where edit logs are saved (None: not saved).
    data_dir: Option<PathBuf>,
    corrections: u64,
    /// Print each correction and dropped input (`--verbose`).
    verbose: bool,
    /// Land generated from a seed, the same the client builds (ADR-039).
    land: Option<npc_ai::Land>,
    /// What each NPC with an AI is doing (ADR-039). Ephemeral.
    npc_brains: HashMap<NpcInstanceId, npc_ai::Brain>,
    /// Each placed player's health (ADR-039). Ephemeral.
    vitals: HashMap<PlayerId, npc_ai::Vitals>,
    /// Notices raised outside a request or move (enemies striking, health
    /// changing), sent with the next snapshots.
    pending: Vec<Outgoing>,
    /// Seconds of enemy thinking owed.
    ai_accum: f32,
    /// Until when (realm clock) each player who just fell has every move
    /// taken as where they are (ADR-039): moves sent before their client
    /// heard they fell are still arriving.
    fell_until: HashMap<PlayerId, f64>,
}

/// A development stand-in for a player: walks a circle at walking pace, so
/// remote players can be seen without a second machine.
#[derive(Clone, Copy, Debug)]
struct Bot {
    id: PlayerId,
    centre: [f32; 3],
    radius: f32,
    phase: f32,
}

/// Bots' player ids count down from here: far from any real player's, and still positive as an int64 in the game.
pub const FIRST_BOT_ID: PlayerId = 9_000_000_000_000_000_000;

/// Bots walk at half speed.
const BOT_PACE: f32 = 0.5;

fn character_from(state: &MoveState) -> CharacterState {
    CharacterState {
        position: state.pos,
        velocity: state.vel,
        mode: if state.flags & MOVE_AIRBORNE != 0 {
            MoveMode::Falling
        } else {
            MoveMode::Walking
        },
    }
}

fn distance(a: [f32; 3], b: [f32; 3]) -> f32 {
    (0..3).map(|i| (a[i] - b[i]).powi(2)).sum::<f32>().sqrt()
}

fn zone_chunk_key(zone: usize, chunk: [i32; 3]) -> u64 {
    // Chunk coordinates are at most 32 per axis.
    ((zone as u64) << 32) | ((chunk[0] as u64) << 16) | ((chunk[1] as u64) << 8) | chunk[2] as u64
}

/// A `nexus_net::CellRef`'s coordinates as the `nexus_claims` crate's
/// own key type. Drops the zone name — see this module's doc comment on
/// the one-`ClaimStore`-per-realm assumption that makes that safe today.
fn cell_id_of(cell: &CellRef) -> CellId {
    CellId::new(cell.cell[0], cell.cell[1], cell.cell[2])
}

/// `nexus_equipment::ItemRarityTier` (what `itemization::roll_tier`
/// returns) as `nexus_inventory`'s own mirrored
/// [`ItemRarityTier`] (what [`RolledItem`] stores) — same
/// mirrored-enum reasoning as [`claim_owner_of`], just between two
/// gameplay crates instead of a gameplay crate and the wire: this crate
/// is the only one that depends on both `nexus_equipment` and
/// `nexus_inventory`, so it's the one that translates between their two
/// same-shaped enums rather than either crate depending on the other.
fn to_inventory_rarity_tier(tier: nexus_equipment::ItemRarityTier) -> ItemRarityTier {
    use nexus_equipment::ItemRarityTier as Eq;
    match tier {
        Eq::Common => ItemRarityTier::Common,
        Eq::Uncommon => ItemRarityTier::Uncommon,
        Eq::Rare => ItemRarityTier::Rare,
        Eq::Epic => ItemRarityTier::Epic,
        Eq::Legendary => ItemRarityTier::Legendary,
        Eq::Relic => ItemRarityTier::Relic,
    }
}

/// `nexus_social::GroupRef` as the wire's [`WireClaimOwner`] — same
/// mirrored-enum reasoning as [`damage_type_of`] below, just in the
/// other direction (gameplay type to wire type, since a response or
/// notice is what needs to report an owner).
fn claim_owner_of(owner: GroupRef) -> WireClaimOwner {
    match owner {
        GroupRef::Player(id) => WireClaimOwner::Player(id),
        GroupRef::Party(id) => WireClaimOwner::Party(id),
        GroupRef::Guild(id) => WireClaimOwner::Guild(id),
    }
}

/// The wire's [`WireClaimGroup`] (from `ClaimCellFor`) as a
/// `nexus_social::GroupRef` — always `Party` or `Guild`, never
/// `Player`: staking for yourself is plain `ClaimCell`, which builds
/// its own `GroupRef::Player` directly rather than through this.
fn group_ref_of(group: &WireClaimGroup) -> GroupRef {
    match *group {
        WireClaimGroup::Party(id) => GroupRef::Party(id),
        WireClaimGroup::Guild(id) => GroupRef::Guild(id),
    }
}

/// The wire's [`WireLootRule`] (from `SetPartyLootRule`) as
/// `nexus_social`'s own `LootRule`.
fn loot_rule_of(rule: WireLootRule) -> LootRule {
    match rule {
        WireLootRule::FreeForAll => LootRule::FreeForAll,
        WireLootRule::RoundRobin => LootRule::RoundRobin,
        WireLootRule::LeaderDecides => LootRule::LeaderDecides,
    }
}

/// `nexus_social`'s own `LootRule` as the wire's [`WireLootRule`] (for
/// `Notice::PartyLootRuleChanged`) — the other direction of
/// [`loot_rule_of`].
fn wire_loot_rule_of(rule: LootRule) -> WireLootRule {
    match rule {
        LootRule::FreeForAll => WireLootRule::FreeForAll,
        LootRule::RoundRobin => WireLootRule::RoundRobin,
        LootRule::LeaderDecides => WireLootRule::LeaderDecides,
    }
}

/// The wire's [`WireDamageType`] as `nexus_combat`'s own (re-exported
/// from `nexus_equipment`) — kept as two separate enums rather than one
/// shared type so the wire layer never depends on a gameplay crate (see
/// this module's doc comment's reasoning for `NodeId`/`QuestId` staying
/// plain integers; a damage type needs its variants, not just an id, so
/// it's a mirrored enum instead of a mirrored alias).
fn damage_type_of(d: WireDamageType) -> nexus_combat::DamageType {
    use nexus_combat::DamageType as D;
    match d {
        WireDamageType::Slash => D::Slash,
        WireDamageType::Pierce => D::Pierce,
        WireDamageType::Blunt => D::Blunt,
        WireDamageType::Fire => D::Fire,
        WireDamageType::Frost => D::Frost,
        WireDamageType::Shock => D::Shock,
        WireDamageType::Arcane => D::Arcane,
        WireDamageType::Radiation => D::Radiation,
        WireDamageType::True => D::True,
    }
}

impl RealmState {
    pub fn new(def: RealmDef) -> Self {
        let zones = def
            .zones
            .iter()
            .filter_map(|z| match ZoneState::build(z) {
                Ok(zone) => Some(zone),
                Err(e) => {
                    eprintln!("nexus_server: zone left out: {e}");
                    None
                }
            })
            .collect();
        Self {
            def,
            claims: ClaimStore::new(OreTable::default()),
            economy: Ledger::new(),
            // Empty by default: no skill tree or quest content is
            // authored yet (see this module's doc comment). An empty
            // `Vec` always validates, so these never fail.
            progression: ProgressionStore::new(
                SkillTreeTable::build(Vec::new()).expect("an empty skill tree always validates"),
            ),
            quests: QuestStore::new(
                QuestTable::build(Vec::new()).expect("an empty quest table always validates"),
                LevelTable::new(1),
            ),
            combat: CombatStore::new(
                EnemyTable::build(Vec::new()).expect("an empty enemy table always validates"),
            ),
            inventory: InventoryStore::new(),
            bags: HashMap::new(),
            banks: HashMap::new(),
            world_item_positions: HashMap::new(),
            social: SocialStore::new(),
            player_parties: HashMap::new(),
            loot_round_robin: HashMap::new(),
            loot_tables: LootTable::default(),
            loot_roll_seq: 0,
            chests: ChestTable::default(),
            chests_opened: HashSet::new(),
            fast_travel_points: FastTravelTable::default(),
            discovered_fast_travel: HashMap::new(),
            resource_nodes: harvest::ResourceNodeTable::default(),
            creatures: harvest::CreatureTable::default(),
            harvest_instances: HashMap::new(),
            harvest_instance_seq: 0,
            npc_targets: HashMap::new(),
            npc_respawns: Vec::new(),
            players: HashMap::new(),
            radius: DEFAULT_INTEREST_RADIUS,
            clock: 0.0,
            bots: Vec::new(),
            looks: HashMap::new(),
            looks_sent: HashMap::new(),
            physics: None,
            zones,
            synced: HashMap::new(),
            last_edit: HashMap::new(),
            data_dir: None,
            corrections: 0,
            verbose: false,
            land: None,
            npc_brains: HashMap::new(),
            vitals: HashMap::new(),
            pending: Vec::new(),
            ai_accum: 0.0,
            fell_until: HashMap::new(),
        }
    }

    /// Prints each correction, and input dropped for claiming more time
    /// than has passed.
    pub fn with_verbose(mut self, verbose: bool) -> Self {
        self.verbose = verbose;
        self
    }

    /// Sets how far (in realm chunks) players hear about changes.
    pub fn with_interest_radius(mut self, radius: u32) -> Self {
        self.radius = radius;
        self
    }

    /// Moves characters against `world` (the level's static collision)
    /// and the zones' terrain, from players' input (ADR-012).
    pub fn with_collision(mut self, world: CollisionWorld) -> Self {
        self.physics = Some(world);
        for i in 0..self.zones.len() {
            let all = self.zones[i].all_chunks();
            self.remesh(i, all);
        }
        self
    }

    /// Installs this realm's skill tree, replacing the empty one
    /// [`RealmState::new`] starts with. Any player state already recorded
    /// against the old tree (unlocks, skill points) is kept as-is —
    /// installing a tree mid-flight is a test/tooling convenience, not a
    /// live content-reload story (that's a separate follow-up).
    pub fn with_skill_tree(mut self, tree: SkillTreeTable) -> Self {
        self.progression = ProgressionStore::new(tree);
        self
    }

    /// Installs this realm's quest table and level curve, replacing the
    /// empty ones [`RealmState::new`] starts with. Same caveat as
    /// [`RealmState::with_skill_tree`] about player state already
    /// recorded.
    pub fn with_quests(mut self, quests: QuestTable, levels: LevelTable) -> Self {
        self.quests = QuestStore::new(quests, levels);
        self
    }

    /// Installs this realm's enemy table, replacing the empty one
    /// [`RealmState::new`] starts with. Any NPC already spawned against
    /// the old table is kept as-is — same caveat as
    /// [`RealmState::with_skill_tree`].
    pub fn with_enemies(mut self, enemies: EnemyTable) -> Self {
        self.combat = CombatStore::new(enemies);
        self
    }

    /// Installs this realm's ore table, replacing the empty one
    /// [`RealmState::new`] starts with (`ClaimStore::new(OreTable::default())`).
    /// Any claim or deposit already recorded is dropped along with the
    /// old store — call this before [`RealmState::populate_ore_deposits`],
    /// not after, same ordering [`RealmState::with_enemies`] needs
    /// relative to [`RealmState::populate_npc_spawns`].
    pub fn with_ore_table(mut self, ores: OreTable) -> Self {
        self.claims = ClaimStore::new(ores);
        self
    }

    /// Installs this realm's loot tables, replacing the empty one
    /// [`RealmState::new`] starts with — what a kill's `loot_table_id`
    /// (an `EnemyDef` field carried unresolved through `KillReceipt`/
    /// `KillOutcome` since ADR-020) actually awards. Same "content, not
    /// engineering" reasoning as [`RealmState::with_enemies`]/
    /// [`RealmState::with_quests`]/[`RealmState::with_skill_tree`]: a
    /// realm has nothing to drop until this installs something.
    pub fn with_loot_tables(mut self, tables: LootTable) -> Self {
        self.loot_tables = tables;
        self
    }

    /// Installs this realm's chest placements, replacing the empty one
    /// [`RealmState::new`] starts with — where a chest is, and which
    /// loot table ([`RealmState::with_loot_tables`]'s content) opening it
    /// rolls. Same "content, not engineering" reasoning as
    /// [`RealmState::with_loot_tables`] itself: a realm has no chests to
    /// open until this installs some.
    pub fn with_chests(mut self, chests: ChestTable) -> Self {
        self.chests = chests;
        self
    }

    /// Installs this realm's fast-travel points, replacing the empty one
    /// [`RealmState::new`] starts with — same "content, not engineering"
    /// reasoning as [`RealmState::with_chests`] (`fast_travel` module,
    /// ADR-035).
    pub fn with_fast_travel_points(mut self, points: FastTravelTable) -> Self {
        self.fast_travel_points = points;
        self
    }

    /// Installs this realm's flora-node catalog, replacing the empty one
    /// [`RealmState::new`] starts with — same "content, not engineering"
    /// reasoning as [`RealmState::with_loot_tables`]/[`RealmState::with_chests`].
    /// Call before [`RealmState::populate_harvest_nodes`], not after,
    /// same ordering [`RealmState::with_ore_table`] needs relative to
    /// [`RealmState::populate_ore_deposits`].
    pub fn with_resource_nodes(mut self, nodes: harvest::ResourceNodeTable) -> Self {
        self.resource_nodes = nodes;
        self
    }

    /// [`RealmState::with_resource_nodes`]'s fauna sibling.
    pub fn with_creatures(mut self, creatures: harvest::CreatureTable) -> Self {
        self.creatures = creatures;
        self
    }

    /// Spawns an NPC from this realm's enemy table. Not a network
    /// request — spawning is a worldgen/server-tick concern (design doc
    /// §4), not something a client asks for, and no such loop calls this
    /// yet (see this module's doc comment); it exists today for
    /// tests/tooling and as the hook a real spawn system will call once
    /// one exists.
    pub fn spawn_npc(
        &mut self,
        enemy_id: EnemyId,
        chunk: ChunkCoord,
        pos: [f32; 3],
    ) -> Result<NpcInstanceId, CombatError> {
        // On generated land, on the ground (ADR-039).
        let (chunk, pos) = if self.land.is_some() {
            let pos = self.settle(pos);
            (ChunkCoord::from_world(pos), pos)
        } else {
            (chunk, pos)
        };
        self.combat.spawn_npc(enemy_id, chunk, pos)
    }

    /// How many NPC instances are currently spawned in this realm —
    /// mainly a hook for tests/tooling and a future status/metrics
    /// surface, same spirit as [`RealmState::claim_count`].
    pub fn npc_instance_count(&self) -> usize {
        self.combat.instance_count()
    }

    /// Server-side ore yield for a dig at `cell` (`nexus_claims::ClaimStore::compute_dig_yield`)
    /// — a thin pass-through so a caller resolving `EditTerrain` against
    /// a mined-out cell has a single `RealmState` surface to call,
    /// without reaching into `self.claims` directly. Not yet called
    /// from the terrain-edit handler: this module's doc comment's
    /// ore-yield gap is this crate's own remaining half of it — the
    /// deposit map itself is populated now ([`RealmState::populate_ore_deposits`],
    /// PR #65), but turning a real dig into a real item stack through
    /// `nexus_inventory` is a separate follow-up.
    pub fn compute_dig_yield(
        &self,
        cell: CellId,
        tool_tier: usize,
    ) -> Option<(nexus_claims::OreId, u32)> {
        self.claims.compute_dig_yield(cell, tool_tier)
    }

    /// Populates this realm's ore-deposit map from `nexus_worldgen`'s
    /// deterministic selection algorithm (design doc §4; PR #65),
    /// replacing the empty map [`RealmState::new`] starts with —
    /// exactly the generator call `ClaimStore::register_deposit`'s own
    /// doc comment says a real deployment makes once per cell at
    /// realm-generation time, instead of nothing calling it at all.
    /// Returns how many cells received a deposit. A bad recipe or
    /// bounds is the caller's bug (content authoring, not a runtime
    /// condition), so this propagates `nexus_worldgen`'s own validation
    /// error rather than silently skipping it.
    pub fn populate_ore_deposits(
        &mut self,
        seed: u64,
        bounds: &nexus_worldgen::CellBounds,
        recipes: &[nexus_worldgen::OreVeinRecipe],
    ) -> Result<usize, nexus_worldgen::PopulationError> {
        let placements = nexus_worldgen::generate_ore_deposits(seed, bounds, recipes)?;
        let count = placements.len();
        for p in placements {
            self.claims.register_deposit(
                CellId::new(p.cell[0], p.cell[1], p.cell[2]),
                nexus_claims::OreDeposit {
                    ore_id: p.ore_id,
                    richness: p.richness,
                },
            );
        }
        Ok(count)
    }

    /// Spawns NPCs from `nexus_worldgen`'s deterministic spawn-point
    /// selection (design doc §4; PR #65), resolving each placement's
    /// opaque `tier` to a real `EnemyId` via `EnemyTable::ids_at_tier`.
    /// **ADR-033**: when more than one enemy shares a tier, `p.variant_roll`
    /// (also seed-deterministic, so repeated calls against the same
    /// table/seed still spawn the same enemies) picks uniformly among
    /// them, sorted by id first so the roll-to-candidate mapping itself
    /// doesn't depend on the table's internal (unspecified) iteration
    /// order. Before ADR-033 this always took the lowest-numbered id,
    /// making every other same-tier enemy unreachable content; every
    /// enemy a tier's `tier_weights` can select is now actually
    /// spawnable, given more than one is authored there. A placement
    /// whose tier has no enemy in this realm's table is silently skipped
    /// — a content gap (no enemy authored at that tier yet), not a
    /// caller bug, same spirit as an empty enemy table starting empty
    /// rather than erroring ([`RealmState::new`]). **ADR-035**: a
    /// placement inside any fast-travel point's `safe_radius_cm`
    /// (`fast_travel::FastTravelTable::safe_zones`) is skipped too, the
    /// same "a content gap, not a caller bug" way — a scattered outpost
    /// only reads as a safe haven if hostile NPCs genuinely never spawn
    /// near it. Returns how many NPCs were actually spawned (placements
    /// skipped for a missing tier or a safe zone don't count).
    pub fn populate_npc_spawns(
        &mut self,
        seed: u64,
        bounds: &nexus_worldgen::AreaBounds,
        recipe: &nexus_worldgen::SpawnTableRecipe,
    ) -> Result<usize, nexus_worldgen::PopulationError> {
        let placements = nexus_worldgen::generate_spawn_points(seed, bounds, recipe)?;
        let safe_zones: Vec<([f32; 3], f32)> = self
            .fast_travel_points
            .safe_zones()
            .map(|(pos, radius)| (*pos, radius))
            .collect();
        let mut spawned = 0;
        for p in placements {
            if safe_zones
                .iter()
                .any(|(center, radius)| distance(p.pos, *center) <= *radius)
            {
                continue;
            }
            let mut candidates = self.combat.enemies().ids_at_tier(p.tier);
            candidates.sort();
            if candidates.is_empty() {
                continue;
            }
            let idx = ((p.variant_roll * candidates.len() as f32) as usize)
                .min(candidates.len() - 1);
            let enemy_id = candidates[idx];
            let chunk = ChunkCoord::from_world(p.pos);
            if self.spawn_npc(enemy_id, chunk, p.pos).is_ok() {
                spawned += 1;
            }
        }
        Ok(spawned)
    }

    /// Places harvestable flora-node instances from
    /// `nexus_worldgen::harvest`'s deterministic selection
    /// (`gathering-harvesting-system.md` §9 step 2/3), the gathering
    /// analogue of [`RealmState::populate_ore_deposits`]. Each placement
    /// becomes a [`harvest::HarvestInstance`] under a freshly generated
    /// instance id, available to harvest immediately (`available_at_epoch:
    /// 0`) — same "starts ready, not mid-cooldown" choice a fresh ore
    /// deposit or chest already makes. Returns how many instances were
    /// placed. A bad recipe or bounds is the caller's bug (content
    /// authoring, not a runtime condition), same as
    /// [`RealmState::populate_ore_deposits`].
    pub fn populate_harvest_nodes(
        &mut self,
        seed: u64,
        bounds: &nexus_worldgen::CellBounds,
        recipes: &[nexus_worldgen::NodePlacementRecipe],
    ) -> Result<usize, nexus_worldgen::PopulationError> {
        let placements = nexus_worldgen::generate_node_placements(seed, bounds, recipes)?;
        let count = placements.len();
        for p in placements {
            let id = format!("node_{}", self.harvest_instance_seq);
            self.harvest_instance_seq += 1;
            // Cell placements have no inherent world-space position (the
            // same gap `cell_at`/`cell_centre` bridge for claims) —
            // without a zone to resolve the cell against here, this
            // stores the cell coordinates themselves as a placeholder
            // position; a caller wiring a specific zone's node content
            // is expected to resolve a real world position before
            // installing it, the same way `EditTerrain`'s handler
            // resolves `cell_at` rather than this module guessing one.
            let pos = [p.cell[0] as f32, p.cell[1] as f32, p.cell[2] as f32];
            self.harvest_instances.insert(
                id,
                harvest::HarvestInstance {
                    kind: harvest::HarvestKind::Node,
                    catalog_id: p.node_id,
                    pos,
                    available_at_epoch: 0,
                },
            );
        }
        Ok(count)
    }

    /// [`RealmState::populate_harvest_nodes`]'s fauna sibling, the
    /// gathering analogue of [`RealmState::populate_npc_spawns`] — but
    /// unlike that method, there is no tier-to-id resolution step here:
    /// `nexus_worldgen::generate_creature_spawns` already picked the
    /// final `creature_id` itself (that module's own doc comment
    /// explains why), so every placement becomes an instance
    /// unconditionally. Returns how many instances were placed.
    pub fn populate_harvest_creatures(
        &mut self,
        seed: u64,
        bounds: &nexus_worldgen::AreaBounds,
        recipe: &nexus_worldgen::CreatureSpawnRecipe,
    ) -> Result<usize, nexus_worldgen::PopulationError> {
        let placements = nexus_worldgen::generate_creature_spawns(seed, bounds, recipe)?;
        let count = placements.len();
        for p in placements {
            let id = format!("creature_{}", self.harvest_instance_seq);
            self.harvest_instance_seq += 1;
            self.harvest_instances.insert(
                id,
                harvest::HarvestInstance {
                    kind: harvest::HarvestKind::Creature,
                    catalog_id: p.creature_id,
                    pos: p.pos,
                    available_at_epoch: 0,
                },
            );
        }
        Ok(count)
    }

    /// This player's personal bag, creating one at [`DEFAULT_BAG_CAPACITY`]
    /// the first time it's needed (see this module's doc comment on why
    /// there's no earlier, sized/seeded creation point yet).
    fn bag_of(&mut self, player: PlayerId) -> ContainerId {
        *self.bags.entry(player).or_insert_with(|| {
            self.inventory.create_container(
                ContainerOwner::Player(player),
                DEFAULT_BAG_CAPACITY,
                ContainerVisibility::Private,
            )
        })
    }

    /// This player's personal bank, creating one at [`DEFAULT_BANK_CAPACITY`]
    /// the first time it's needed — same lazy-creation shape as
    /// [`RealmState::bag_of`], for the same reason (no character-creation
    /// flow yet to size or seed it from).
    fn bank_of(&mut self, player: PlayerId) -> ContainerId {
        *self.banks.entry(player).or_insert_with(|| {
            self.inventory.create_container(
                ContainerOwner::Bank(player),
                DEFAULT_BANK_CAPACITY,
                ContainerVisibility::Private,
            )
        })
    }

    /// Who a kill's loot should go to (`nexus_social::loot_attribution_target`),
    /// advancing `killer`'s party's round-robin counter if it has one and
    /// the attribution actually needs it. A player with no current party
    /// always keeps their own kill (that crate's own `None` branch), so
    /// the counter is never touched for them.
    fn loot_owner_for(&mut self, killer: PlayerId) -> GroupRef {
        let round_robin_index = match self.player_parties.get(&killer) {
            Some(&party) => {
                let counter = self.loot_round_robin.entry(party).or_insert(0);
                let index = *counter;
                *counter = counter.wrapping_add(1);
                index
            }
            None => 0,
        };
        self.social
            .loot_attribution_target(killer, round_robin_index)
    }

    /// Puts an item on the ground at `pos`, publicly lootable
    /// immediately (no loot window). Not a network request — a real kill
    /// or chest drop goes through [`Self::roll_loot_drop`] now, which
    /// this method predates (a rolled item, not a flat one); this one
    /// exists today for tests/tooling and for `DropItem`'s plain re-drop.
    pub fn spawn_world_item(
        &mut self,
        item_instance_id: nexus_inventory::ItemInstanceId,
        stack_count: u32,
        pos: [f32; 3],
    ) -> ContainerId {
        let drop = self.inventory.spawn_world_item(
            item_instance_id,
            stack_count,
            DropSource::ChestOpen,
            None,
        );
        self.world_item_positions.insert(drop, pos);
        drop
    }

    /// [`Self::spawn_world_item`]'s itemized sibling: rolls a rarity
    /// tier and that tier's weapon-mod affixes via
    /// `nexus_equipment::itemization`, then spawns the result the same
    /// way, carrying the roll on the dropped stack
    /// (`nexus_inventory::RolledItem`, via `spawn_rolled_world_item`).
    /// [`Self::roll_loot_drop`] is now the real caller for this, resolving
    /// a kill's or a chest's `loot_table_id` against [`loot::LootTable`]
    /// content to decide *which* item, at what tier weights, to roll
    /// here — this method itself stays the same shape
    /// `nexus_worldgen::population` (PR #65) was before `nexus_server`
    /// had a real caller for it (PR #66). `roll` bundles the roll's own
    /// inputs (`seed`/`weights`/`slot_type`) into one parameter rather
    /// than three, since this method and its armor sibling already take
    /// several of their own. `source` is passed straight through to
    /// `nexus_inventory::spawn_rolled_world_item` — a kill-drop and a
    /// chest-drop carry different `DropSource` tags even though they
    /// roll through this one method (this method used to hardcode
    /// `DropSource::ChestOpen` for every caller, mislabeling every
    /// kill-drop PR #74 produced; building the chest's own caller
    /// surfaced it).
    pub fn spawn_rolled_weapon_item(
        &mut self,
        item_instance_id: ItemInstanceId,
        stack_count: u32,
        pos: [f32; 3],
        roll: ItemRollSpec,
        candidates: &[WeaponModDef],
        source: DropSource,
    ) -> Result<ContainerId, ItemizationError> {
        let tier = roll_tier(roll.seed, roll.weights);
        let mods = roll_weapon_mods(roll.seed, tier, roll.slot_type, candidates)?;
        let rolled = RolledItem {
            tier: to_inventory_rarity_tier(tier),
            mod_ids: mods.iter().map(|m| m.mod_id).collect(),
        };
        let drop = self.inventory.spawn_rolled_world_item(
            item_instance_id,
            stack_count,
            source,
            None,
            Some(rolled),
        );
        self.world_item_positions.insert(drop, pos);
        Ok(drop)
    }

    /// [`Self::spawn_rolled_weapon_item`]'s armor-mod sibling — identical
    /// contract, `roll_armor_mods`/`ArmorModDef` in place of the weapon
    /// side.
    pub fn spawn_rolled_armor_item(
        &mut self,
        item_instance_id: ItemInstanceId,
        stack_count: u32,
        pos: [f32; 3],
        roll: ItemRollSpec,
        candidates: &[ArmorModDef],
        source: DropSource,
    ) -> Result<ContainerId, ItemizationError> {
        let tier = roll_tier(roll.seed, roll.weights);
        let mods = roll_armor_mods(roll.seed, tier, roll.slot_type, candidates)?;
        let rolled = RolledItem {
            tier: to_inventory_rarity_tier(tier),
            mod_ids: mods.iter().map(|m| m.mod_id).collect(),
        };
        let drop = self.inventory.spawn_rolled_world_item(
            item_instance_id,
            stack_count,
            source,
            None,
            Some(rolled),
        );
        self.world_item_positions.insert(drop, pos);
        Ok(drop)
    }

    /// Resolves a kill's `loot_table_id` into an actual spawned, rolled
    /// item — the one piece [`Self::spawn_rolled_weapon_item`]/
    /// [`Self::spawn_rolled_armor_item`] (PR #73) deliberately left open:
    /// *which* enemy drops *what*, at what chance, isn't engineering, so
    /// it's not decided here either — it's read from
    /// [`Self::with_loot_tables`]'s content, same as
    /// [`Self::spawn_npc`] reads from the enemy table rather than
    /// hardcoding a monster. `None` means either no entry for that id
    /// (an un-authored loot table, same as an empty enemy table meaning
    /// nothing spawns) or the drop-chance coin flip missed. Two draws
    /// from [`Self::loot_roll_seq`] keep the chance roll and the item
    /// roll decorrelated, same reasoning as every other seeded roll in
    /// this codebase using a distinct salt per sub-roll. `source` names
    /// what triggered the roll (a kill or a chest) and is carried
    /// straight onto the dropped stack's `DropSource` tag, metadata only
    /// — see [`Self::spawn_rolled_weapon_item`]'s doc comment.
    fn roll_loot_drop(
        &mut self,
        loot_table_id: &str,
        pos: [f32; 3],
        source: DropSource,
    ) -> Option<Outgoing> {
        let entry = self.loot_tables.get(loot_table_id)?.clone();
        let chance_seed = self.loot_roll_seq;
        let item_seed = self.loot_roll_seq.wrapping_add(1);
        self.loot_roll_seq = self.loot_roll_seq.wrapping_add(2);
        if roll_unit(chance_seed) > entry.drop_chance {
            return None;
        }
        let drop = match &entry.kind {
            LootItemKind::Weapon {
                slot_type,
                candidates,
            } => {
                let roll = ItemRollSpec {
                    seed: item_seed,
                    weights: &entry.weights,
                    slot_type: *slot_type,
                };
                self.spawn_rolled_weapon_item(
                    entry.item_instance_id,
                    1,
                    pos,
                    roll,
                    candidates,
                    source,
                )
            }
            LootItemKind::Armor {
                slot_type,
                candidates,
            } => {
                let roll = ItemRollSpec {
                    seed: item_seed,
                    weights: &entry.weights,
                    slot_type: *slot_type,
                };
                self.spawn_rolled_armor_item(
                    entry.item_instance_id,
                    1,
                    pos,
                    roll,
                    candidates,
                    source,
                )
            }
        }
        .ok()?;
        Some(Outgoing {
            to: self.audience(ChunkCoord::from_world(pos)),
            notice: Notice::WorldItemDropped {
                drop,
                item_instance_id: entry.item_instance_id,
                stack_count: 1,
                pos,
            },
        })
    }

    /// Loads the zones' saved edit logs from `dir`, and saves them there
    /// from now on ([`RealmState::save`]).
    pub fn with_data_dir(mut self, dir: impl Into<PathBuf>) -> Self {
        let dir = dir.into();
        for i in 0..self.zones.len() {
            let path = self.zones[i].save_path(&dir);
            let Ok(bytes) = std::fs::read(&path) else {
                continue;
            };
            match self.zones[i].load(&bytes) {
                Ok(n) => {
                    println!("nexus_server: {n} edits from {}", path.display());
                    let all = self.zones[i].all_chunks();
                    self.remesh(i, all);
                }
                Err(e) => {
                    // Keep it aside rather than overwrite it with the next save.
                    eprintln!(
                        "nexus_server: {} not loaded ({e}); kept as .stale",
                        path.display()
                    );
                    std::fs::rename(&path, path.with_extension("nxze.stale")).ok();
                }
            }
        }
        self.data_dir = Some(dir);
        self
    }

    /// Writes the edit logs that changed since the last save.
    pub fn save(&mut self) -> Vec<String> {
        let Some(dir) = self.data_dir.clone() else {
            return Vec::new();
        };
        let mut errors = Vec::new();
        for z in &mut self.zones {
            if let Err(e) = z.save_if_dirty(&dir) {
                errors.push(format!("{}: {e}", z.def.id));
            }
        }
        errors
    }

    /// Adds `count` development bots walking circles around `centre`
    /// (world cm). They show up in snapshots like players.
    pub fn with_bots(mut self, count: usize, centre: [f32; 3]) -> Self {
        for i in 0..count {
            self.bots.push(Bot {
                id: FIRST_BOT_ID - i as PlayerId,
                centre,
                radius: 400.0 + 250.0 * i as f32,
                phase: i as f32 * 2.1,
            });
        }
        self.move_bots(0.0);
        self
    }

    fn move_bots(&mut self, dt: f32) {
        if self.physics.is_some() {
            self.walk_bots(dt);
            return;
        }
        let speed = BOT_PACE * self.def.character.max_walk_speed;
        // Without collision the server knows no ground: walk at the height
        // of the first real player, who is presumably standing on it.
        let ground = self
            .players
            .iter()
            .filter(|(id, _)| !self.bots.iter().any(|b| b.id == **id))
            .min_by_key(|(id, _)| **id)
            .map(|(_, p)| p.state.pos[2]);
        for b in &self.bots {
            let angle = b.phase + self.clock as f32 * speed / b.radius;
            let (sin, cos) = angle.sin_cos();
            let state = MoveState {
                pos: [
                    b.centre[0] + b.radius * cos,
                    b.centre[1] + b.radius * sin,
                    ground.unwrap_or(b.centre[2]),
                ],
                vel: [-speed * sin, speed * cos, 0.0],
                yaw: (angle.to_degrees() + 90.0).rem_euclid(360.0),
                flags: 0,
            };
            self.players.insert(
                b.id,
                Player {
                    state,
                    chunk: ChunkCoord::from_world(state.pos),
                    accepted_at: self.clock,
                    sim: character_from(&state),
                    next_frame: 0,
                    budget: 0.0,
                },
            );
        }
    }

    /// With collision, bots walk on the ground like players: each steers
    /// along its circle and the mover does the rest.
    fn walk_bots(&mut self, dt: f32) {
        let Some(world) = &self.physics else {
            return;
        };
        for b in &self.bots {
            let p = self.players.entry(b.id).or_insert_with(|| {
                let (sin, cos) = b.phase.sin_cos();
                let pos = [
                    b.centre[0] + b.radius * cos,
                    b.centre[1] + b.radius * sin,
                    b.centre[2] + 300.0,
                ];
                let state = MoveState {
                    pos,
                    flags: MOVE_AIRBORNE,
                    ..Default::default()
                };
                Player {
                    state,
                    chunk: ChunkCoord::from_world(pos),
                    accepted_at: 0.0,
                    sim: character_from(&state),
                    next_frame: 0,
                    budget: 0.0,
                }
            });
            if dt > 0.0 {
                let [x, y, _] = p.sim.position;
                let (rx, ry) = (x - b.centre[0], y - b.centre[1]);
                let r = rx.hypot(ry).max(1.0);
                // Along the circle, leaning back onto it if pushed off.
                let pull = ((r - b.radius) / b.radius).clamp(-1.0, 1.0);
                let dir = [-ry / r - pull * rx / r, rx / r - pull * ry / r];
                let len = dir[0].hypot(dir[1]).max(1e-6);
                let input = MoveInput {
                    direction: [BOT_PACE * dir[0] / len, BOT_PACE * dir[1] / len],
                    jump: false,
                    // Bots never glide: nothing drives a bot's glide intent,
                    // and Verdance's own realm doesn't exist yet either.
                    glide_held: false,
                };
                p.sim = nexus_physics::step(world, &self.def.character, &p.sim, &input, dt);
            }
            let v = p.sim.velocity;
            p.state = MoveState {
                pos: p.sim.position,
                vel: v,
                yaw: if v[0].hypot(v[1]) > 1.0 {
                    v[1].atan2(v[0]).to_degrees().rem_euclid(360.0)
                } else {
                    p.state.yaw
                },
                flags: if p.sim.mode != MoveMode::Walking {
                    MOVE_AIRBORNE
                } else {
                    0
                },
            };
            p.chunk = ChunkCoord::from_world(p.state.pos);
            p.accepted_at = self.clock;
        }
    }

    pub fn def(&self) -> &RealmDef {
        &self.def
    }

    /// The cell's owner, if it's an individual player — `None` for an
    /// unclaimed cell, and also (for now — see this module's doc
    /// comment) for a party/guild-owned one, since those aren't
    /// resolvable to one player id without `nexus_social` wired in.
    pub fn owner(&self, cell: &CellRef) -> Option<PlayerId> {
        match self.claims.claim(cell_id_of(cell)).map(|c| c.owner)? {
            GroupRef::Player(p) => Some(p),
            GroupRef::Party(_) | GroupRef::Guild(_) => None,
        }
    }

    pub fn claim_count(&self) -> usize {
        self.claims.len()
    }

    /// This realm's claim epoch, derived from its clock — see
    /// `CLAIM_EPOCH_SECONDS`.
    fn now_epoch(&self) -> u64 {
        (self.clock / CLAIM_EPOCH_SECONDS) as u64
    }

    /// This realm's current light-cycle phase, or `None` if it has no
    /// day/night cycle at all (`def.day_length_epochs == 0` — every
    /// realm but Verdance, by default). A pure function of `now_epoch`,
    /// the same realm clock respawn bookkeeping already reads — no new
    /// scheduled job, same "resolved lazily on access" precedent
    /// `gathering-harvesting-system.md` §5 set for respawn, reused here
    /// per `verdance-realm-system.md` §5.
    fn light_phase(&self) -> Option<harvest::LightPhase> {
        let len = self.def.day_length_epochs;
        if len == 0 {
            return None;
        }
        Some(if self.now_epoch() % len < len / 2 {
            harvest::LightPhase::Day
        } else {
            harvest::LightPhase::Night
        })
    }

    /// Stakes `cell` for `owner` — an individual player (`ClaimCell`) or
    /// a party/guild (`ClaimCellFor`, once the caller has confirmed
    /// `player` is a member). Shard cost is always paid from `player`'s
    /// own wallet (`nexus_claims::request_claim_cell`'s owner/payer
    /// split), whoever `owner` names. "Already yours" means this exact
    /// `owner` already holds it — not just that `player` belongs to the
    /// group that does — which keeps the semantics the same whether
    /// `owner` is a player, a party or a guild.
    fn try_claim_cell(
        &mut self,
        player: PlayerId,
        cell: &CellRef,
        owner: GroupRef,
    ) -> (Response, Vec<Outgoing>) {
        let Some(zone) = self.def.zones.iter().find(|z| z.id == cell.zone) else {
            let reason = format!("{} has no sandbox zone {}", self.def.realm, cell.zone);
            return (Response::Refused { reason }, Vec::new());
        };
        if !zone.contains(cell.cell) {
            let reason = format!("{} has no cell {:?}", cell.zone, cell.cell);
            return (Response::Refused { reason }, Vec::new());
        }
        let cell_id = cell_id_of(cell);
        let now_epoch = self.now_epoch();
        if let Some(existing) = self.claims.claim(cell_id) {
            let active =
                now_epoch <= existing.upkeep_paid_through_epoch + DEFAULT_UPKEEP_GRACE_EPOCHS;
            if active {
                return if existing.owner == owner {
                    (Response::ClaimCell(ClaimOutcome::AlreadyYours), Vec::new())
                } else {
                    (
                        Response::ClaimCell(ClaimOutcome::ClaimedByOther {
                            owner: claim_owner_of(existing.owner),
                        }),
                        Vec::new(),
                    )
                };
            }
            // Past its grace period: fall through to request_claim_cell,
            // which records the lapse itself and lets this request
            // restake it.
        }
        match self.claims.request_claim_cell(
            &mut self.economy,
            cell_id,
            owner,
            player,
            CLAIM_STAKE_COST_SHARDS,
            now_epoch,
        ) {
            Ok(()) => {
                let at = self.chunk_of(cell).unwrap_or_default();
                let notice = Notice::CellClaimed {
                    cell: cell.clone(),
                    owner: claim_owner_of(owner),
                };
                (
                    Response::ClaimCell(ClaimOutcome::Granted),
                    vec![Outgoing {
                        to: self.audience(at),
                        notice,
                    }],
                )
            }
            Err(ClaimError::Economy(EconomyError::InsufficientBalance { have, need })) => (
                Response::Refused {
                    reason: format!("claiming costs {need} Shards; you have {have}"),
                },
                Vec::new(),
            ),
            Err(e) => (
                Response::Refused {
                    reason: e.to_string(),
                },
                Vec::new(),
            ),
        }
    }

    /// Credits `player`'s wallet. The entry point a quest reward, vendor
    /// sellback or other faucet will call once those systems are wired
    /// in here too — nothing else is permitted to credit a wallet
    /// directly (ADR-017's `Ledger::apply` is the one chokepoint).
    pub fn credit_shards(
        &mut self,
        player: PlayerId,
        amount: u64,
        reason: Reason,
    ) -> Result<(), EconomyError> {
        self.economy.apply(None, Some(player), amount, reason)?;
        Ok(())
    }

    pub fn shard_balance(&self, player: PlayerId) -> u64 {
        self.economy.balance(player)
    }

    /// The look hash `player` has set, if any.
    pub fn look(&self, player: PlayerId) -> Option<u64> {
        self.looks.get(&player).map(|(h, _)| *h)
    }

    /// Where the realm last accepted `player` to be.
    pub fn position(&self, player: PlayerId) -> Option<[f32; 3]> {
        self.players.get(&player).map(|p| p.state.pos)
    }

    /// Where the server's own copy of `player`'s character is.
    pub fn simulated_position(&self, player: PlayerId) -> Option<[f32; 3]> {
        self.players.get(&player).map(|p| p.sim.position)
    }

    /// Does this realm move characters itself (it has collision)?
    pub fn simulates(&self) -> bool {
        self.physics.is_some()
    }

    /// How many moves the server has rejected.
    pub fn correction_count(&self) -> u64 {
        self.corrections
    }

    /// How many edits a zone's log holds.
    pub fn edit_count(&self, zone: &str) -> Option<usize> {
        self.zones
            .iter()
            .find(|z| z.def.id == zone)
            .map(ZoneState::edit_count)
    }

    /// Re-meshes a zone's chunks into the collision world.
    fn remesh(&mut self, zone: usize, range: ChunkRange) {
        let Some(world) = &mut self.physics else {
            return;
        };
        let z = &self.zones[zone];
        for cz in range.min[2]..=range.max[2] {
            for cy in range.min[1]..=range.max[1] {
                for cx in range.min[0]..=range.max[0] {
                    let chunk = [cx, cy, cz];
                    let key = zone_chunk_key(zone, chunk);
                    match z.mesh(chunk) {
                        Some(m) => {
                            world.set_keyed_mesh(key, z.def.origin_cm, &m.positions, &m.indices);
                        }
                        None => world.set_keyed(key, None),
                    }
                }
            }
        }
    }

    /// The realm chunk a claim cell's centre is in (None for unknown zones).
    fn chunk_of(&self, cell: &CellRef) -> Option<ChunkCoord> {
        let zone = self.def.zones.iter().find(|z| z.id == cell.zone)?;
        Some(ChunkCoord::from_world(zone.cell_centre(cell.cell)))
    }

    /// Players near enough to `at` to hear about it.
    fn audience(&self, at: ChunkCoord) -> Vec<PlayerId> {
        let mut to: Vec<_> = self
            .players
            .iter()
            .filter(|(_, p)| p.chunk.within(at, self.radius))
            .map(|(p, _)| *p)
            .collect();
        to.sort_unstable();
        to
    }

    /// Claims a player moving from chunk `before` to `now` has just come
    /// in range of: a full snapshot on entering interest.
    fn entered(
        &self,
        player: PlayerId,
        before: Option<ChunkCoord>,
        now: ChunkCoord,
    ) -> Vec<Outgoing> {
        if before == Some(now) {
            return Vec::new();
        }
        let radius = self.radius;
        // One zone per realm today (see this module's doc comment), so
        // the single zone's id is every claim's zone.
        let zone_id = self.def.zones.first().map(|z| z.id.clone());
        let mut entered: Vec<Outgoing> = self
            .claims
            .iter()
            .filter_map(|(cell_id, claim)| {
                let owner = claim_owner_of(claim.owner);
                let cell = CellRef {
                    zone: zone_id.clone()?,
                    cell: [cell_id.x, cell_id.y, cell_id.z],
                };
                let at = self.chunk_of(&cell)?;
                let was_near = before.is_some_and(|b| b.within(at, radius));
                (now.within(at, radius) && !was_near).then(|| Outgoing {
                    to: vec![player],
                    notice: Notice::CellClaimed { cell, owner },
                })
            })
            .collect();
        entered.sort_by_key(|o| match &o.notice {
            Notice::CellClaimed { cell, .. } => (cell.zone.clone(), cell.cell),
            _ => (String::new(), [0; 3]),
        });
        entered
    }

    /// Checks every spawned NPC instance near `player`'s current position
    /// — or, if already aggroed on `player`, regardless of distance, so
    /// walking far enough away to leave the AOI radius still de-aggroes
    /// it rather than leaving it stuck — against [`resolve_detection_check`]
    /// (`stealth-detection-system.md` §5, wired in at ADR-029 to drive
    /// `combat-npc-encounter-system.md` §3's Idle/Patrol→Aggro transition)
    /// and updates [`Self::npc_targets`] accordingly, returning any
    /// `NpcAggroed`/`NpcLostAggro` notices this produced. Called from
    /// [`Self::player_moved`] — there's no NPC AI tick loop yet, so this
    /// runs only when a player's own position changes, never on a timer
    /// and never for any other player's movement.
    ///
    /// Known v1 limitations, named rather than silently accepted
    /// (matching this project's "say what's deliberately not built"
    /// discipline — see ADR-028's stealth scaffold and ADR-029 itself):
    /// - An NPC already aggroed onto some player is never offered a
    ///   different target: only the player it's aggroed on can trigger
    ///   its de-aggro check (by moving again). A second player wandering
    ///   into range doesn't contest or refresh that aggro, and an NPC
    ///   whose target disconnects without moving again stays aggroed
    ///   forever (no player-left hook exists yet either).
    /// - Every player presents [`StealthProfile::UNSTEALTHED`] to every
    ///   NPC: no `Player` field yet carries a real stealth profile,
    ///   because no equipment-component store exists to derive
    ///   `movement_stealth_mult`/`equipment_stealth_mult`/`noise_spike`
    ///   from (`stealth-detection-system.md`'s own open decisions). Every
    ///   player looks identical to every NPC today.
    /// - NPCs are omnidirectional observers: [`detection_profile_for_enemy`]
    ///   sets `sight_cone_angle: 0.0` (content-authored facing isn't
    ///   modeled yet), so the `observer_forward` passed here is an
    ///   arbitrary non-zero vector, never actually consulted by
    ///   [`resolve_detection_check`].
    /// - `current_tick` is `self.clock` (continuous seconds) truncated to
    ///   `u64`, not a real per-tick counter — harmless today, since
    ///   `StealthProfile::UNSTEALTHED` has no `temporary_override` or
    ///   `noise_spike` for a tick value to ever matter against, but worth
    ///   revisiting once either exists on a real player stealth profile.
    fn update_npc_aggro(&mut self, player: PlayerId) -> Vec<Outgoing> {
        let Some(p) = self.players.get(&player) else {
            return Vec::new();
        };
        let pos = p.sim.position;
        let chunk = p.chunk;
        let radius = self.radius;
        let current_tick = self.clock as u64;
        let enemies = self.combat.enemies();
        let mut out = Vec::new();
        for npc in self.combat.instances() {
            let aggroed_on_this_player = self.npc_targets.get(&npc.instance_id) == Some(&player);
            // AOI-scoped for a fresh aggro (avoids scanning every NPC in
            // the realm on every move), but an NPC already aggroed on
            // this player is always re-checked regardless of distance —
            // otherwise walking far enough away to leave the interest
            // radius would leave it stuck aggroed forever instead of
            // de-aggroing.
            if !aggroed_on_this_player && !npc.chunk.within(chunk, radius) {
                continue;
            }
            // Enemies with an AI look for players themselves (ADR-039).
            if enemies.get(npc.enemy_id).is_some_and(|d| d.ai.is_some()) {
                continue;
            }
            let Some(detection) = detection_profile_for_enemy(enemies, npc.enemy_id) else {
                continue;
            };
            let detected = resolve_detection_check(
                &detection,
                npc.pos,
                [1.0, 0.0, 0.0],
                &StealthProfile::UNSTEALTHED,
                pos,
                current_tick,
            );
            if detected && !self.npc_targets.contains_key(&npc.instance_id) {
                self.npc_targets.insert(npc.instance_id, player);
                out.push(Outgoing {
                    to: self.audience(npc.chunk),
                    notice: Notice::NpcAggroed {
                        instance: npc.instance_id,
                        enemy_id: npc.enemy_id,
                        target: player,
                    },
                });
            } else if !detected && aggroed_on_this_player {
                self.npc_targets.remove(&npc.instance_id);
                out.push(Outgoing {
                    to: self.audience(npc.chunk),
                    notice: Notice::NpcLostAggro {
                        instance: npc.instance_id,
                        enemy_id: npc.enemy_id,
                    },
                });
            }
        }
        out
    }

    /// Spawns every queued [`PendingRespawn`] whose rolled respawn delay
    /// has elapsed, as a brand-new instance at the same spot the kill
    /// happened — never the dead instance id come back (see
    /// [`PendingRespawn`]'s own doc comment). No notice goes out: the
    /// original spawn never broadcast one either (nothing yet syncs NPC
    /// existence/position to clients at all — a pre-existing gap this
    /// doesn't widen), so a respawn is exactly as "visible" as any other
    /// spawn is today. A spawn that fails (the realm's enemy table no
    /// longer has this `enemy_id` — can't happen from a live kill, since
    /// the id just came from one, but `with_enemies` could in principle
    /// swap tables between a kill and its respawn) is silently dropped
    /// rather than retried forever.
    fn respawn_due_npcs(&mut self) {
        let now = self.clock;
        let (due, pending): (Vec<_>, Vec<_>) =
            self.npc_respawns.drain(..).partition(|r| r.respawn_at <= now);
        self.npc_respawns = pending;
        for r in due {
            let _ = self.spawn_npc(r.enemy_id, r.chunk, r.pos);
        }
    }

    fn edit_terrain(&mut self, player: PlayerId, edit: &TerrainEdit) -> (Response, Vec<Outgoing>) {
        let refuse = |reason: String| (Response::Refused { reason }, Vec::new());
        let Some(zi) = self.zones.iter().position(|z| z.def.id == edit.zone) else {
            return refuse(format!(
                "{} has no sandbox zone {}",
                self.def.realm, edit.zone
            ));
        };
        if !edit.center.iter().all(|c| c.is_finite())
            || !(MIN_EDIT_RADIUS_CM..=MAX_EDIT_RADIUS_CM).contains(&edit.radius)
        {
            return refuse("that is not an edit the terrain tool makes".into());
        }
        let origin = self.zones[zi].def.origin_cm;
        let world: [f32; 3] = std::array::from_fn(|i| origin[i] + edit.center[i]);
        if !self.zones[zi].contains_world(world, edit.radius) {
            return refuse(format!("that is outside {}", edit.zone));
        }
        let Some(at) = self.players.get(&player).map(|p| p.sim.position) else {
            return refuse("the server doesn't know where you are yet".into());
        };
        if distance(at, world) > EDIT_REACH_CM + edit.radius {
            return refuse("that is out of reach".into());
        }
        if self
            .last_edit
            .get(&player)
            .is_some_and(|t| self.clock - t < 1.0 / MAX_EDITS_PER_S)
        {
            return refuse("too many edits at once".into());
        }
        self.last_edit.insert(player, self.clock);
        let Some(range) = self.zones[zi].apply(edit.center, edit.radius, edit.add) else {
            return (Response::Ok, Vec::new()); // changed nothing
        };
        self.remesh(zi, range);
        let index = (self.zones[zi].edit_count() - 1) as u32;
        // Everyone holding the zone hears it, in the server's order; the
        // editor too, since clients change terrain only when told.
        let mut to: Vec<PlayerId> = self
            .synced
            .iter()
            .filter(|(_, zones)| zones.contains(&zi))
            .map(|(p, _)| *p)
            .chain(std::iter::once(player))
            .collect();
        to.sort_unstable();
        to.dedup();
        let mut out = vec![Outgoing {
            to,
            notice: Notice::TerrainEdited {
                index,
                edit: edit.clone(),
            },
        }];
        // Ore yield (mining doc §3/§11) — digs only, never a build.
        if !edit.add {
            if let Some(drop) = self.dig_yield_drop(zi, player, world) {
                out.push(drop);
            }
        }
        (Response::Ok, out)
    }

    /// `EditTerrain`'s dig-yield half (mining doc §3, §11): looks up
    /// whether `world` falls in a registered ore deposit, scores the
    /// yield at [`DIG_YIELD_TOOL_TIER`], applies §11's reduced-yield
    /// policy, and — if anything's left to give — spawns it as a public
    /// world-loot drop the same way [`Request::DropItem`] does, rather
    /// than inventing a second item-delivery path. `None` either means
    /// no deposit there, or a yield that rounded down to nothing.
    fn dig_yield_drop(&mut self, zi: usize, player: PlayerId, world: [f32; 3]) -> Option<Outgoing> {
        let c = self.zones[zi].def.cell_at(world);
        let cell = CellId::new(c[0], c[1], c[2]);
        let (ore_id, base_amount) = self.claims.compute_dig_yield(cell, DIG_YIELD_TOOL_TIER)?;
        let full_yield = self.claims.may_dig_or_build(cell, player, &self.social);
        let amount = if full_yield {
            base_amount
        } else {
            ((base_amount as f32) * UNCLAIMED_DIG_YIELD_FRACTION).round() as u32
        };
        if amount == 0 {
            return None;
        }
        let drop = self.inventory.spawn_world_item(
            ore_id as ItemInstanceId,
            amount,
            DropSource::Mined,
            None,
        );
        self.world_item_positions.insert(drop, world);
        Some(Outgoing {
            to: self.audience(ChunkCoord::from_world(world)),
            notice: Notice::WorldItemDropped {
                drop,
                item_instance_id: ore_id as ItemInstanceId,
                stack_count: amount,
                pos: world,
            },
        })
    }

    fn sync_zone(&mut self, player: PlayerId, zone: &str) -> (Response, Vec<Outgoing>) {
        let Some(zi) = self.zones.iter().position(|z| z.def.id == zone) else {
            let reason = format!("{} has no sandbox zone {zone}", self.def.realm);
            return (Response::Refused { reason }, Vec::new());
        };
        self.synced.entry(player).or_default().insert(zi);
        let edits = self.zones[zi].edits();
        let mut out = Vec::new();
        let mut from = 0;
        loop {
            let part: Vec<_> = edits
                .iter()
                .skip(from)
                .take(ZONE_EDITS_PER_NOTICE)
                .copied()
                .collect();
            let n = part.len();
            out.push(Outgoing {
                to: vec![player],
                notice: Notice::ZoneEdits {
                    zone: zone.to_owned(),
                    from: from as u32,
                    edits: part,
                },
            });
            from += n;
            if from >= edits.len() {
                break;
            }
        }
        (Response::Ok, out)
    }

    /// Moves `p`'s character through the report's new input frames.
    /// Returns false if the input doesn't continue from the last frame
    /// applied (lost beyond the overlap, or none sent).
    fn replay(
        world: &CollisionWorld,
        params: &MoveParams,
        rules: &MoveRules,
        p: &mut Player,
        report: &MoveReport,
        verbose: bool,
    ) -> bool {
        let skip = p.next_frame.wrapping_sub(report.first_frame);
        if report.inputs.is_empty() || skip as usize > report.inputs.len() || skip >= 1 << 31 {
            return false;
        }
        for f in &report.inputs[skip as usize..] {
            // Unreal lets a hitch run to 0.4 s (8 steps of 0.05), and so does the mover.
            let dt = if f.dt.is_finite() {
                f.dt.clamp(0.0, MAX_FRAME_S)
            } else {
                0.0
            };
            if dt > p.budget + rules.input_slack_s {
                // More time than has passed: the rest is dropped.
                if verbose {
                    eprintln!(
                        "nexus_server: input beyond the time passed dropped (budget {:.3} s)",
                        p.budget
                    );
                }
                break;
            }
            p.budget -= dt;
            let input = MoveInput {
                direction: f.direction(),
                jump: f.jump,
                // `InputFrame` has no glide bit on the wire yet — gliding
                // is scaffolded in `nexus_physics` only so far
                // (`verdance-realm-system.md` §9 step 1); wiring a real
                // held-glide intent through `player_moved` is its own
                // later step.
                glide_held: false,
            };
            p.sim = nexus_physics::step(world, params, &p.sim, &input, dt);
        }
        p.next_frame = report.first_frame.wrapping_add(report.inputs.len() as u32);
        true
    }
}

impl Realm for RealmState {
    fn realm_id(&self) -> &str {
        &self.def.realm
    }

    fn layout_seed(&self) -> u32 {
        self.land().map_or(0, |l| l.seed as u32)
    }

    fn handle(&mut self, player: PlayerId, request: &Request) -> (Response, Vec<Outgoing>) {
        match request {
            Request::SetLook(block) => {
                if block.len() > MAX_LOOK_BYTES {
                    let reason = format!("a look is at most {MAX_LOOK_BYTES} bytes");
                    return (Response::Refused { reason }, Vec::new());
                }
                // Snapshots now name the new hash; viewers get the block
                // with the next one.
                self.looks.insert(player, (look_hash(block), block.clone()));
                (Response::Ok, Vec::new())
            }
            Request::EditTerrain(edit) => self.edit_terrain(player, edit),
            Request::SyncZone(zone) => self.sync_zone(player, zone),
            Request::ClaimCell(cell) => self.try_claim_cell(player, cell, GroupRef::Player(player)),
            Request::ClaimCellFor { cell, group } => {
                let owner = group_ref_of(group);
                if !self.social.is_member_of(owner, player) {
                    let reason = match group {
                        WireClaimGroup::Party(id) => format!("you're not a member of party {id}"),
                        WireClaimGroup::Guild(id) => format!("you're not a member of guild {id}"),
                    };
                    return (Response::Refused { reason }, Vec::new());
                }
                self.try_claim_cell(player, cell, owner)
            }
            Request::PayClaimUpkeep(cell) => {
                let Some(_zone) = self.def.zones.iter().find(|z| z.id == cell.zone) else {
                    let reason = format!("{} has no sandbox zone {}", self.def.realm, cell.zone);
                    return (Response::Refused { reason }, Vec::new());
                };
                let cell_id = cell_id_of(cell);
                let now_epoch = self.now_epoch();
                let extend_to_epoch = now_epoch + CLAIM_UPKEEP_PERIOD_EPOCHS;
                match self.claims.request_pay_upkeep(
                    &mut self.economy,
                    cell_id,
                    player,
                    CLAIM_UPKEEP_COST_SHARDS,
                    extend_to_epoch,
                ) {
                    Ok(()) => {
                        let paid_through_epoch = self
                            .claims
                            .claim(cell_id)
                            .map(|c| c.upkeep_paid_through_epoch)
                            .unwrap_or(extend_to_epoch);
                        (Response::UpkeepPaid { paid_through_epoch }, Vec::new())
                    }
                    Err(e) => (
                        Response::Refused {
                            reason: e.to_string(),
                        },
                        Vec::new(),
                    ),
                }
            }
            Request::ReleaseClaim(cell) => {
                let Some(_zone) = self.def.zones.iter().find(|z| z.id == cell.zone) else {
                    let reason = format!("{} has no sandbox zone {}", self.def.realm, cell.zone);
                    return (Response::Refused { reason }, Vec::new());
                };
                let cell_id = cell_id_of(cell);
                match self
                    .claims
                    .request_release_claim(cell_id, player, &self.social)
                {
                    Ok(()) => {
                        let at = self.chunk_of(cell).unwrap_or_default();
                        (
                            Response::Ok,
                            vec![Outgoing {
                                to: self.audience(at),
                                notice: Notice::ClaimReleased { cell: cell.clone() },
                            }],
                        )
                    }
                    Err(e) => (
                        Response::Refused {
                            reason: e.to_string(),
                        },
                        Vec::new(),
                    ),
                }
            }
            Request::GetBalance => (Response::Balance(self.economy.balance(player)), Vec::new()),
            Request::UnlockNode(node) => {
                match self
                    .progression
                    .request_unlock_node(&mut self.economy, player, *node)
                {
                    Ok(()) => (Response::Ok, Vec::new()),
                    Err(e) => (
                        Response::Refused {
                            reason: e.to_string(),
                        },
                        Vec::new(),
                    ),
                }
            }
            Request::AcceptQuest(quest) => {
                // One realm per server, so this realm's own id is the
                // only `current_realm` a quest's `realm_scope` can match.
                let level = self.progression.progression(player).level;
                let epoch = self.now_epoch();
                match self.quests.request_accept_quest(
                    player,
                    *quest,
                    level,
                    Some(self.def.realm.as_str()),
                    epoch,
                ) {
                    Ok(()) => (Response::Ok, Vec::new()),
                    Err(e) => (
                        Response::Refused {
                            reason: e.to_string(),
                        },
                        Vec::new(),
                    ),
                }
            }
            Request::TurnInQuest(quest) => {
                let epoch = self.now_epoch();
                match self.quests.request_turn_in(
                    &mut self.economy,
                    &mut self.progression,
                    player,
                    *quest,
                    epoch,
                ) {
                    Ok(event) => {
                        let QuestEventKind::TurnedIn {
                            xp,
                            shards,
                            levels_gained,
                        } = event.payload.kind
                        else {
                            unreachable!("request_turn_in's own event is always TurnedIn")
                        };
                        (
                            Response::QuestTurnedIn {
                                xp,
                                shards,
                                levels_gained,
                            },
                            Vec::new(),
                        )
                    }
                    Err(e) => (
                        Response::Refused {
                            reason: e.to_string(),
                        },
                        Vec::new(),
                    ),
                }
            }
            Request::ResolveHit {
                target,
                damage,
                range_cm,
                damage_type,
            } => {
                let Some(attacker_pos) = self.players.get(&player).map(|p| p.sim.position) else {
                    return (
                        Response::Refused {
                            reason: "the server doesn't know where you are yet".into(),
                        },
                        Vec::new(),
                    );
                };
                let Some(target_pos) = self.combat.instance(*target).map(|n| n.pos) else {
                    return (
                        Response::Refused {
                            reason: CombatError::NpcNotFound(*target).to_string(),
                        },
                        Vec::new(),
                    );
                };
                let hit = HitContext {
                    attacker_pos,
                    target_pos,
                };
                let weapon = WeaponHit {
                    damage: *damage,
                    range_cm: *range_cm,
                    damage_type: damage_type_of(*damage_type),
                };
                match self.combat.resolve_damage_event(
                    &mut self.quests,
                    &mut self.progression,
                    player,
                    *target,
                    weapon,
                    hit,
                ) {
                    Ok(receipt) => {
                        let mut out = if let Some(k) = &receipt.kill {
                            vec![Outgoing {
                                to: self.audience(ChunkCoord::from_world(target_pos)),
                                notice: Notice::NpcKilled {
                                    instance: *target,
                                    enemy_id: k.enemy_id,
                                },
                            }]
                        } else {
                            Vec::new()
                        };
                        // What the kill actually drops, if the enemy's
                        // `loot_table_id` resolves to anything —
                        // `RealmState::roll_loot_drop` is the one caller
                        // `spawn_rolled_weapon_item`/`spawn_rolled_armor_item`
                        // (PR #73) were still missing. A realm with no
                        // loot tables installed drops nothing, same as
                        // before this existed.
                        if let Some(k) = &receipt.kill {
                            if let Some(drop_notice) = self.roll_loot_drop(
                                &k.loot_table_id,
                                target_pos,
                                DropSource::NpcKill(player),
                            ) {
                                out.push(drop_notice);
                            }
                        }
                        // Fan the killer's own quest progress out to their
                        // party (if any) — `receipt.kill.quest_progress`
                        // already names exactly which (quest,
                        // objective_index) pairs this kill touched for
                        // `player`, so nothing here re-walks the quest
                        // table. `share_objective_progress` itself checks
                        // `party_shareable` and skips `player` (the
                        // reporter) to avoid double-counting their own
                        // kill, which `report_kill_progress` already
                        // applied inside `resolve_damage_event` above.
                        if let Some(k) = &receipt.kill {
                            if let Some(&party) = self.player_parties.get(&player) {
                                for &(quest, objective_index) in &k.quest_progress {
                                    let _ = self.social.share_objective_progress(
                                        &mut self.quests,
                                        party,
                                        player,
                                        quest,
                                        objective_index,
                                        1,
                                    );
                                }
                            }
                        }
                        // A kill means this instance is gone for good
                        // (`resolve_damage_event`/`resolve_kill` already
                        // removed it from `nexus_combat`'s own store) —
                        // any stale aggro entry for it would otherwise
                        // never be cleared (its instance id can never
                        // match again), and it's queued to reappear as a
                        // fresh spawn once a jittered delay passes (see
                        // `roll_respawn_delay`; `combat-npc-encounter-
                        // system.md` §9, ADR-029/ADR-030).
                        if let Some(k) = &receipt.kill {
                            self.npc_targets.remove(target);
                            let seed = target.wrapping_add(self.clock.to_bits());
                            // Back where it lived, not where it fell (ADR-039).
                            let home = self.respawn_spot(*target, target_pos);
                            self.npc_respawns.push(PendingRespawn {
                                enemy_id: k.enemy_id,
                                chunk: ChunkCoord::from_world(home),
                                pos: home,
                                respawn_at: self.clock + roll_respawn_delay(seed),
                            });
                        }
                        if receipt.kill.is_none() {
                            // Shot from afar, it comes anyway (ADR-039).
                            self.provoke(*target, player);
                        }
                        let kill = receipt.kill.map(|k| {
                            let loot_owner = self.loot_owner_for(player);
                            KillOutcome {
                                enemy_id: k.enemy_id,
                                xp_awarded: k.xp_awarded,
                                levels_gained: k.levels_gained,
                                loot_table_id: k.loot_table_id,
                                loot_owner: claim_owner_of(loot_owner),
                            }
                        });
                        (
                            Response::HitResolved {
                                damage_dealt: receipt.damage_dealt,
                                target_health_remaining: receipt.target_health_remaining,
                                kill,
                            },
                            out,
                        )
                    }
                    Err(e) => (
                        Response::Refused {
                            reason: e.to_string(),
                        },
                        Vec::new(),
                    ),
                }
            }
            Request::MoveItem { from_slot, to_slot } => {
                let bag = self.bag_of(player);
                match self.inventory.request_move_item(bag, *from_slot, *to_slot) {
                    Ok(()) => (Response::Ok, Vec::new()),
                    Err(e) => (
                        Response::Refused {
                            reason: e.to_string(),
                        },
                        Vec::new(),
                    ),
                }
            }
            Request::PickupItem {
                drop,
                destination_slot,
            } => {
                let Some(player_pos) = self.players.get(&player).map(|p| p.sim.position) else {
                    return (
                        Response::Refused {
                            reason: "the server doesn't know where you are yet".into(),
                        },
                        Vec::new(),
                    );
                };
                let Some(&drop_pos) = self.world_item_positions.get(drop) else {
                    return (
                        Response::Refused {
                            reason: InventoryError::ContainerNotFound(*drop).to_string(),
                        },
                        Vec::new(),
                    );
                };
                if distance(player_pos, drop_pos) > PICKUP_RANGE_CM {
                    return (
                        Response::Refused {
                            reason: "too far from that drop to pick it up".into(),
                        },
                        Vec::new(),
                    );
                }
                let bag = self.bag_of(player);
                let epoch = self.now_epoch();
                match self.inventory.request_pickup_item(
                    *drop,
                    player,
                    bag,
                    *destination_slot,
                    epoch,
                ) {
                    Ok(item) => {
                        self.world_item_positions.remove(drop);
                        (
                            Response::ItemPickedUp {
                                item_instance_id: item.item_instance_id,
                                stack_count: item.stack_count,
                            },
                            vec![Outgoing {
                                to: self.audience(ChunkCoord::from_world(drop_pos)),
                                notice: Notice::WorldItemRemoved { drop: *drop },
                            }],
                        )
                    }
                    Err(e) => (
                        Response::Refused {
                            reason: e.to_string(),
                        },
                        Vec::new(),
                    ),
                }
            }
            Request::DropItem { slot } => {
                let Some(player_pos) = self.players.get(&player).map(|p| p.sim.position) else {
                    return (
                        Response::Refused {
                            reason: "the server doesn't know where you are yet".into(),
                        },
                        Vec::new(),
                    );
                };
                let bag = self.bag_of(player);
                // Read the item before dropping it: request_drop_item
                // vacates the slot and we need its contents for the
                // notice, not just the new container id it returns.
                let dropped_item = self
                    .inventory
                    .container(bag)
                    .and_then(|c| c.slot(*slot).cloned().flatten());
                match self.inventory.request_drop_item(bag, *slot) {
                    Ok(drop) => {
                        self.world_item_positions.insert(drop, player_pos);
                        let out = dropped_item
                            .map(|item| {
                                vec![Outgoing {
                                    to: self.audience(ChunkCoord::from_world(player_pos)),
                                    notice: Notice::WorldItemDropped {
                                        drop,
                                        item_instance_id: item.item_instance_id,
                                        stack_count: item.stack_count,
                                        pos: player_pos,
                                    },
                                }]
                            })
                            .unwrap_or_default();
                        (Response::ItemDropped { drop }, out)
                    }
                    Err(e) => (
                        Response::Refused {
                            reason: e.to_string(),
                        },
                        Vec::new(),
                    ),
                }
            }
            Request::DepositToBank { from_slot, to_slot } => {
                let bag = self.bag_of(player);
                let bank = self.bank_of(player);
                match self.inventory.request_transfer_item(
                    bag,
                    *from_slot,
                    bank,
                    *to_slot,
                    DEFAULT_STACK_POLICY,
                ) {
                    Ok(()) => (Response::Ok, Vec::new()),
                    Err(e) => (
                        Response::Refused {
                            reason: e.to_string(),
                        },
                        Vec::new(),
                    ),
                }
            }
            Request::WithdrawFromBank { from_slot, to_slot } => {
                let bank = self.bank_of(player);
                let bag = self.bag_of(player);
                match self.inventory.request_transfer_item(
                    bank,
                    *from_slot,
                    bag,
                    *to_slot,
                    DEFAULT_STACK_POLICY,
                ) {
                    Ok(()) => (Response::Ok, Vec::new()),
                    Err(e) => (
                        Response::Refused {
                            reason: e.to_string(),
                        },
                        Vec::new(),
                    ),
                }
            }
            Request::CreateParty => match self.social.request_create_party(player) {
                Ok(party) => {
                    self.player_parties.insert(player, party);
                    (Response::PartyCreated { party }, Vec::new())
                }
                Err(e) => (
                    Response::Refused {
                        reason: e.to_string(),
                    },
                    Vec::new(),
                ),
            },
            Request::InviteToParty { target } => {
                let Some(&party) = self.player_parties.get(&player) else {
                    return (
                        Response::Refused {
                            reason: "you're not in a party".into(),
                        },
                        Vec::new(),
                    );
                };
                match self.social.request_invite_to_party(party, *target) {
                    Ok(()) => {
                        self.player_parties.insert(*target, party);
                        let to = self
                            .social
                            .party(party)
                            .map(|p| p.members.clone())
                            .unwrap_or_default();
                        (
                            Response::Ok,
                            vec![Outgoing {
                                to,
                                notice: Notice::PartyJoined {
                                    party,
                                    player: *target,
                                },
                            }],
                        )
                    }
                    Err(e) => (
                        Response::Refused {
                            reason: e.to_string(),
                        },
                        Vec::new(),
                    ),
                }
            }
            Request::LeaveParty => {
                let Some(&party) = self.player_parties.get(&player) else {
                    return (
                        Response::Refused {
                            reason: "you're not in a party".into(),
                        },
                        Vec::new(),
                    );
                };
                // Capture the full roster before leaving: a disbanding
                // leave (membership drops to one) removes the party from
                // the store entirely, so there'd be nothing left to
                // query afterward.
                let before_members = self
                    .social
                    .party(party)
                    .map(|p| p.members.clone())
                    .unwrap_or_default();
                match self.social.request_leave_party(party, player) {
                    Ok(()) => {
                        self.player_parties.remove(&player);
                        let still_exists = self.social.party(party).is_some();
                        let to: Vec<PlayerId> = before_members
                            .into_iter()
                            .filter(|m| *m != player && still_exists)
                            .collect();
                        if !still_exists {
                            // Disbanded: nobody is in this party anymore
                            // (see this module's doc comment for why
                            // only this leave arm has to clean up more
                            // than its own entry).
                            self.player_parties.retain(|_, p| *p != party);
                        }
                        let out = if to.is_empty() {
                            Vec::new()
                        } else {
                            vec![Outgoing {
                                to,
                                notice: Notice::PartyLeft { party, player },
                            }]
                        };
                        (Response::Ok, out)
                    }
                    Err(e) => (
                        Response::Refused {
                            reason: e.to_string(),
                        },
                        Vec::new(),
                    ),
                }
            }
            Request::CreateGuild { name } => {
                let now_epoch = self.now_epoch();
                match self.social.request_create_guild(
                    &mut self.economy,
                    player,
                    name.clone(),
                    GUILD_CHARTER_COST_SHARDS,
                    now_epoch,
                ) {
                    Ok(guild) => (Response::GuildCreated { guild }, Vec::new()),
                    Err(e) => (
                        Response::Refused {
                            reason: e.to_string(),
                        },
                        Vec::new(),
                    ),
                }
            }
            Request::InviteToGuild { guild, target } => {
                match self.social.request_guild_invite(*guild, player, *target) {
                    Ok(()) => {
                        let to = self
                            .social
                            .guild(*guild)
                            .map(|g| g.members.iter().map(|(p, _)| *p).collect())
                            .unwrap_or_default();
                        (
                            Response::Ok,
                            vec![Outgoing {
                                to,
                                notice: Notice::GuildMemberJoined {
                                    guild: *guild,
                                    player: *target,
                                },
                            }],
                        )
                    }
                    Err(e) => (
                        Response::Refused {
                            reason: e.to_string(),
                        },
                        Vec::new(),
                    ),
                }
            }
            Request::KickFromGuild { guild, target } => {
                // Capture the roster before kicking so the kicked player
                // (who isn't a member anymore afterward, and didn't send
                // this request themselves) still hears about it, same
                // reasoning LeaveParty's before_members capture uses.
                let before_members: Vec<PlayerId> = self
                    .social
                    .guild(*guild)
                    .map(|g| g.members.iter().map(|(p, _)| *p).collect())
                    .unwrap_or_default();
                match self.social.request_guild_kick(*guild, player, *target) {
                    Ok(()) => (
                        Response::Ok,
                        vec![Outgoing {
                            to: before_members,
                            notice: Notice::GuildMemberLeft {
                                guild: *guild,
                                player: *target,
                            },
                        }],
                    ),
                    Err(e) => (
                        Response::Refused {
                            reason: e.to_string(),
                        },
                        Vec::new(),
                    ),
                }
            }
            Request::ChangeGuildRank {
                guild,
                target,
                new_rank,
            } => {
                let new_rank = match new_rank {
                    WireGuildRank::Member => GuildRank::Member,
                    WireGuildRank::Officer => GuildRank::Officer,
                    WireGuildRank::Leader => GuildRank::Leader,
                };
                match self
                    .social
                    .request_guild_rank_change(*guild, player, *target, new_rank)
                {
                    Ok(()) => {
                        let to = self
                            .social
                            .guild(*guild)
                            .map(|g| g.members.iter().map(|(p, _)| *p).collect())
                            .unwrap_or_default();
                        let wire_rank = match new_rank {
                            GuildRank::Member => WireGuildRank::Member,
                            GuildRank::Officer => WireGuildRank::Officer,
                            GuildRank::Leader => WireGuildRank::Leader,
                        };
                        (
                            Response::Ok,
                            vec![Outgoing {
                                to,
                                notice: Notice::GuildRankChanged {
                                    guild: *guild,
                                    player: *target,
                                    rank: wire_rank,
                                },
                            }],
                        )
                    }
                    Err(e) => (
                        Response::Refused {
                            reason: e.to_string(),
                        },
                        Vec::new(),
                    ),
                }
            }
            Request::SetPartyLootRule { rule } => {
                let Some(&party) = self.player_parties.get(&player) else {
                    return (
                        Response::Refused {
                            reason: "you're not in a party".into(),
                        },
                        Vec::new(),
                    );
                };
                let rule = loot_rule_of(*rule);
                match self.social.request_set_loot_rule(party, player, rule) {
                    Ok(()) => {
                        let to = self
                            .social
                            .party(party)
                            .map(|p| p.members.clone())
                            .unwrap_or_default();
                        (
                            Response::Ok,
                            vec![Outgoing {
                                to,
                                notice: Notice::PartyLootRuleChanged {
                                    party,
                                    rule: wire_loot_rule_of(rule),
                                },
                            }],
                        )
                    }
                    Err(e) => (
                        Response::Refused {
                            reason: e.to_string(),
                        },
                        Vec::new(),
                    ),
                }
            }
            Request::OpenChest(chest_id) => {
                let Some(player_pos) = self.players.get(&player).map(|p| p.sim.position) else {
                    return (
                        Response::Refused {
                            reason: "the server doesn't know where you are yet".into(),
                        },
                        Vec::new(),
                    );
                };
                let Some(chest) = self.chests.get(chest_id) else {
                    return (
                        Response::Refused {
                            reason: format!("no such chest: {chest_id:?}"),
                        },
                        Vec::new(),
                    );
                };
                if self.chests_opened.contains(chest_id) {
                    return (
                        Response::Refused {
                            reason: "that chest has already been opened".into(),
                        },
                        Vec::new(),
                    );
                }
                if distance(player_pos, chest.pos) > OPEN_CHEST_REACH_CM {
                    return (
                        Response::Refused {
                            reason: "too far from that chest to open it".into(),
                        },
                        Vec::new(),
                    );
                }
                let loot_table_id = chest.loot_table_id.clone();
                let chest_pos = chest.pos;
                self.chests_opened.insert(chest_id.clone());
                let mut out = vec![Outgoing {
                    to: self.audience(ChunkCoord::from_world(chest_pos)),
                    notice: Notice::ChestOpened {
                        chest_id: chest_id.clone(),
                    },
                }];
                if let Some(drop_notice) =
                    self.roll_loot_drop(&loot_table_id, chest_pos, DropSource::ChestOpen)
                {
                    out.push(drop_notice);
                }
                (Response::Ok, out)
            }
            Request::HarvestTarget(target_id) => {
                let Some(player_pos) = self.players.get(&player).map(|p| p.sim.position) else {
                    return (
                        Response::Refused {
                            reason: "the server doesn't know where you are yet".into(),
                        },
                        Vec::new(),
                    );
                };
                let Some(instance) = self.harvest_instances.get(target_id) else {
                    return (
                        Response::Refused {
                            reason: format!("no such harvest target: {target_id:?}"),
                        },
                        Vec::new(),
                    );
                };
                let now_epoch = self.now_epoch();
                if now_epoch < instance.available_at_epoch {
                    return (
                        Response::Refused {
                            reason: "that hasn't respawned yet".into(),
                        },
                        Vec::new(),
                    );
                }
                if distance(player_pos, instance.pos) > HARVEST_REACH_CM {
                    return (
                        Response::Refused {
                            reason: "too far from that to harvest it".into(),
                        },
                        Vec::new(),
                    );
                }
                let pos = instance.pos;
                let catalog_id = instance.catalog_id.clone();
                // Resolves the instance's catalog entry — a `ResourceNodeDef`
                // for a node, a `CreatureDef` for a creature — same
                // "a dangling/un-authored id is a content gap, not a
                // load-time error" choice `loot_table_id` elsewhere in
                // this file already makes: an un-authored entry just
                // refuses the harvest rather than panicking.
                let found = match instance.kind {
                    HarvestKind::Node => self
                        .resource_nodes
                        .get(&catalog_id)
                        .map(|d| (d.loot_table_id.clone(), d.respawn_epochs, d.active_phase)),
                    HarvestKind::Creature => self
                        .creatures
                        .get(&catalog_id)
                        .map(|d| (d.loot_table_id.clone(), d.respawn_epochs, d.active_phase)),
                };
                let Some((loot_table_id, respawn_epochs, active_phase)) = found else {
                    return (
                        Response::Refused {
                            reason: format!("no catalog entry for {catalog_id:?}"),
                        },
                        Vec::new(),
                    );
                };
                // `verdance-realm-system.md` §5: a catalog entry naming
                // `active_phase` refuses a harvest outside that phase —
                // the instance itself is never destroyed/recreated, and
                // its respawn timer is left untouched below, since the
                // attempt never actually happened as far as the target
                // is concerned. A realm with no day/night cycle at all
                // (`light_phase()` returns `None`) never enforces this,
                // so only Verdance-shaped content is ever affected.
                if let Some(required) = active_phase {
                    if self.light_phase().is_some_and(|now| now != required) {
                        return (
                            Response::Refused {
                                reason: "not active in this light phase".into(),
                            },
                            Vec::new(),
                        );
                    }
                }
                if let Some(entry) = self.harvest_instances.get_mut(target_id) {
                    entry.available_at_epoch = now_epoch + respawn_epochs;
                }
                // `gathering-harvesting-system.md` §8's claimed-ground
                // decision: full yield for a claim this player is a
                // member of; outside that (including realms/positions
                // with no claim-cell grid at all — `find_map` falls
                // through to `None`, treated as "no claim system here,
                // full yield"), only `UNCLAIMED_HARVEST_YIELD_FRACTION`
                // of harvests actually resolve their loot roll.
                let full_yield = self
                    .zones
                    .iter()
                    .find_map(|z| {
                        let cell = z.def.cell_at(pos);
                        z.def.contains(cell).then(|| {
                            self.claims.may_dig_or_build(
                                CellId::new(cell[0], cell[1], cell[2]),
                                player,
                                &self.social,
                            )
                        })
                    })
                    .unwrap_or(true);
                let yields_reward = if full_yield {
                    true
                } else {
                    let seed = self.loot_roll_seq;
                    self.loot_roll_seq = self.loot_roll_seq.wrapping_add(1);
                    roll_unit(seed) <= UNCLAIMED_HARVEST_YIELD_FRACTION
                };
                let mut out = vec![Outgoing {
                    to: self.audience(ChunkCoord::from_world(pos)),
                    notice: Notice::TargetHarvested {
                        target_id: target_id.clone(),
                    },
                }];
                if yields_reward {
                    if let Some(drop_notice) =
                        self.roll_loot_drop(&loot_table_id, pos, DropSource::Harvested)
                    {
                        out.push(drop_notice);
                    }
                }
                (Response::Ok, out)
            }
            Request::DiscoverFastTravelPoint(name) => {
                let Some(player_pos) = self.players.get(&player).map(|p| p.sim.position) else {
                    return (
                        Response::Refused {
                            reason: "the server doesn't know where you are yet".into(),
                        },
                        Vec::new(),
                    );
                };
                let Some(point) = self.fast_travel_points.get(name) else {
                    return (
                        Response::Refused {
                            reason: format!("no such fast-travel point: {name:?}"),
                        },
                        Vec::new(),
                    );
                };
                if distance(player_pos, point.pos) > FAST_TRAVEL_DISCOVERY_RADIUS_CM {
                    return (
                        Response::Refused {
                            reason: "too far from that point to discover it".into(),
                        },
                        Vec::new(),
                    );
                }
                self.discovered_fast_travel
                    .entry(player)
                    .or_default()
                    .insert(name.clone());
                (Response::Ok, Vec::new())
            }
            Request::HarmSelf { amount } => {
                // A client can only hurt itself; nonsense is ignored (ADR-039).
                self.harm_player(player, *amount);
                (Response::Ok, Vec::new())
            }
            Request::FastTravelTo(name) => {
                let Some(point) = self.fast_travel_points.get(name) else {
                    return (
                        Response::Refused {
                            reason: format!("no such fast-travel point: {name:?}"),
                        },
                        Vec::new(),
                    );
                };
                if !point.is_primary_entry
                    && !self
                        .discovered_fast_travel
                        .get(&player)
                        .is_some_and(|d| d.contains(name))
                {
                    return (
                        Response::Refused {
                            reason: "you haven't discovered that point yet".into(),
                        },
                        Vec::new(),
                    );
                }
                let Some(mut p) = self.players.get(&player).copied() else {
                    return (
                        Response::Refused {
                            reason: "the server doesn't know where you are yet".into(),
                        },
                        Vec::new(),
                    );
                };
                let before = p.chunk;
                let dest = point.pos;
                p.state = MoveState {
                    pos: dest,
                    vel: [0.0, 0.0, 0.0],
                    yaw: p.state.yaw,
                    flags: 0,
                };
                p.sim = character_from(&p.state);
                p.chunk = ChunkCoord::from_world(dest);
                let now = p.chunk;
                self.players.insert(player, p);
                let out = self.entered(player, Some(before), now);
                (Response::FastTraveled { pos: dest }, out)
            }
        }
    }


    fn tick(&mut self, dt: Duration) {
        let dt = dt.as_secs_f32();
        self.clock += f64::from(dt);
        for p in self.players.values_mut() {
            p.budget = (p.budget + dt).min(1.0);
        }
        self.move_bots(dt);
        self.respawn_due_npcs();
        self.think(dt);
        self.tick_vitals(dt);
        self.maybe_reshape_land();
    }

    fn player_moved(
        &mut self,
        player: PlayerId,
        report: &MoveReport,
    ) -> Result<Vec<Outgoing>, MoveState> {
        let state = &report.state;
        let next_frame = report.first_frame.wrapping_add(report.inputs.len() as u32);
        // Just fell: wherever they say they are is where they are, for a moment.
        if self.fell_until.get(&player).is_some_and(|until| *until > self.clock) {
            self.players.remove(&player);
        }
        let Some(mut p) = self.players.get(&player).copied() else {
            // The first move places the player. (Checking it against the
            // realm's spawn points waits for the gateway.)
            if !movement::finite(state) {
                return Err(MoveState::default());
            }
            let now = ChunkCoord::from_world(state.pos);
            self.players.insert(
                player,
                Player {
                    state: *state,
                    chunk: now,
                    accepted_at: self.clock,
                    sim: character_from(state),
                    next_frame,
                    budget: 0.0,
                },
            );
            self.player_arrived(player);
            let mut out = self.entered(player, None, now);
            out.extend(self.update_npc_aggro(player));
            return Ok(out);
        };
        let before = p.chunk;

        let replayed = match &self.physics {
            Some(world) => Self::replay(
                world,
                &self.def.character,
                &self.def.movement,
                &mut p,
                report,
                self.verbose,
            ),
            None => false,
        };
        let verdict = if replayed {
            // The server moved the character itself: the report must be
            // close to where it got to.
            if movement::finite(state)
                && distance(state.pos, p.sim.position) <= self.def.movement.tolerance_cm
            {
                Ok(*state)
            } else {
                Err(p.sim)
            }
        } else if self
            .def
            .movement
            .allows(&p.state, state, (self.clock - p.accepted_at) as f32)
        {
            // No input to replay (or a gap in it): as before collision,
            // accept a plausible move and carry on from there.
            p.sim = character_from(state);
            p.next_frame = next_frame;
            Ok(*state)
        } else {
            Err(p.sim)
        };

        match verdict {
            Ok(accepted) => {
                p.state = accepted;
                p.accepted_at = self.clock;
                p.chunk = ChunkCoord::from_world(accepted.pos);
                self.players.insert(player, p);
                let mut out = self.entered(player, Some(before), p.chunk);
                out.extend(self.update_npc_aggro(player));
                Ok(out)
            }
            Err(sim) => {
                self.corrections += 1;
                if self.verbose {
                    eprintln!(
                        "nexus_server: corrected player {player} ({}): reported {:?} {}, simulated {:?} {:?} v {:?}, frame {}",
                        if replayed { "replayed" } else { "implausible" },
                        state.pos,
                        if state.flags & MOVE_AIRBORNE != 0 { "airborne" } else { "grounded" },
                        sim.position,
                        sim.mode,
                        sim.velocity,
                        p.next_frame,
                    );
                }
                p.state = MoveState {
                    pos: sim.position,
                    vel: sim.velocity,
                    yaw: p.state.yaw,
                    flags: if sim.mode != MoveMode::Walking {
                        MOVE_AIRBORNE
                    } else {
                        0
                    },
                };
                p.chunk = ChunkCoord::from_world(sim.position);
                self.players.insert(player, p);
                Err(p.state)
            }
        }
    }

    fn snapshots(&mut self) -> (Vec<ViewerSnapshots>, Vec<Outgoing>) {
        let mut ids: Vec<_> = self.players.keys().copied().collect();
        ids.sort_unstable();
        let mut notices = std::mem::take(&mut self.pending);

        // Built once, not per-viewer: every spawned NPC, sorted by
        // instance id (`CombatStore::instances()` makes no ordering
        // promise of its own — `NexusNetNpc`'s doc comment on the FFI
        // side promises instance-id order, so this is where that's
        // actually made true). Closes `combat-npc-encounter-system.md`
        // §6's push side: NPC existence/position was never broadcast to
        // any client before this (ADR-029/ADR-030 both named it and
        // deliberately left it alone).
        let mut all_npcs: Vec<_> = self
            .combat
            .instances()
            .map(|n| {
                let max_health = self.combat.enemies().get(n.enemy_id).map_or(1.0, |d| d.max_health);
                (
                    n.chunk,
                    NpcSnapshot {
                        instance: n.instance_id,
                        enemy_id: n.enemy_id,
                        pos: n.pos,
                        health_fraction: (n.health / max_health).clamp(0.0, 1.0),
                    },
                )
            })
            .collect();
        all_npcs.sort_by_key(|(_, n)| n.instance);

        let snapshots = ids
            .iter()
            .map(|viewer| {
                let at = self.players[viewer].chunk;
                let seen: Vec<_> = ids
                    .iter()
                    .filter(|id| *id != viewer)
                    .filter_map(|id| {
                        let p = &self.players[id];
                        p.chunk.within(at, self.radius).then_some(PlayerSnapshot {
                            player: *id,
                            state: p.state,
                            look: self.looks.get(id).map_or(0, |(h, _)| *h),
                        })
                    })
                    .collect();
                // Each look a viewer hasn't had yet, once per hash.
                let sent = self.looks_sent.entry(*viewer).or_default();
                for p in &seen {
                    if p.look != 0 && sent.insert(p.look) {
                        notices.push(Outgoing {
                            to: vec![*viewer],
                            notice: Notice::Look {
                                hash: p.look,
                                block: self.looks[&p.player].1.clone(),
                            },
                        });
                    }
                }
                let npcs: Vec<_> = all_npcs
                    .iter()
                    .filter(|(chunk, _)| chunk.within(at, self.radius))
                    .map(|(_, n)| *n)
                    .collect();
                (*viewer, seen, npcs)
            })
            .collect();
        (snapshots, notices)
    }

    fn player_left(&mut self, player: PlayerId) {
        self.players.remove(&player);
        self.looks.remove(&player);
        self.looks_sent.remove(&player);
        self.synced.remove(&player);
        self.last_edit.remove(&player);
        // Closes a limitation ADR-029 named but didn't fix: without
        // this, an NPC aggroed on a player who disconnects without
        // moving again stayed aggroed on them forever (nothing else
        // ever clears `npc_targets` for a target that's merely gone,
        // only for one that's been killed — see `ResolveHit`'s kill
        // handling). No `NpcLostAggro` notice goes out for it: this
        // method, like `tick()`, has no way to carry outgoing notices
        // (`fn player_left(&mut self, _: PlayerId)` returns nothing) —
        // the same pre-existing gap ADR-029's own doc comment already
        // named for `tick()`, just reached from a different direction.
        self.npc_targets.retain(|_, target| *target != player);
        self.vitals.remove(&player);
        self.fell_until.remove(&player);
    }
}

/// Where a realm's edit logs go by default: `realm-data/<realm>` beside
/// the server executable.
pub fn default_data_dir(realm: &str) -> PathBuf {
    let base = std::env::current_exe()
        .ok()
        .and_then(|p| p.parent().map(Path::to_path_buf))
        .unwrap_or_default();
    base.join("realm-data").join(realm)
}

#[cfg(test)]
mod tests {
    use super::*;
    use nexus_social::SocialError;

    fn realm() -> RealmState {
        RealmState::new(RealmDef::builtin("Regolith")).with_interest_radius(2)
    }

    fn cell(x: i32) -> CellRef {
        CellRef {
            zone: "Regolith.DigSite".into(),
            cell: [x, 1, 0],
        }
    }

    fn claim(r: &mut RealmState, p: PlayerId, c: CellRef) -> (Response, Vec<Outgoing>) {
        r.handle(p, &Request::ClaimCell(c))
    }

    /// Credits `p` enough Shards for `stakes` claim attempts — test setup
    /// standing in for the quest-reward/vendor-sellback faucets that
    /// don't exist yet.
    fn fund(r: &mut RealmState, p: PlayerId, stakes: u64) {
        r.credit_shards(p, CLAIM_STAKE_COST_SHARDS * stakes, Reason::QuestReward)
            .unwrap();
    }

    const NEAR: [f32; 3] = [0.0, 0.0, 0.0];
    const FAR: [f32; 3] = [100_000.0, 0.0, 0.0];

    fn state(pos: [f32; 3]) -> MoveState {
        MoveState {
            pos,
            ..Default::default()
        }
    }

    /// A report with no input (the plausibility check).
    fn bare(pos: [f32; 3]) -> MoveReport<'static> {
        MoveReport {
            state: state(pos),
            first_frame: 0,
            inputs: &[],
        }
    }

    /// Puts `p` at `pos`, wherever they were: a test teleport that keeps
    /// their old chunk, so coming into range is still worked out.
    fn put(r: &mut RealmState, p: PlayerId, pos: [f32; 3]) -> Vec<Outgoing> {
        if let Some(x) = r.players.get_mut(&p) {
            x.state.pos = pos;
        }
        r.player_moved(p, &bare(pos)).expect("placed")
    }

    #[test]
    fn the_regolith_file_loads() {
        let def = RealmDef::builtin("Regolith");
        assert_eq!(def.realm, "Regolith");
        assert_eq!(def.zones.len(), 1);
        assert_eq!(def.zones[0].cell_centre([0, 0, 0]), [-2400.0, -2400.0, 0.0]);
        assert!(RealmDef::builtin("Nowhere").zones.is_empty());
    }

    #[test]
    fn cell_at_is_cell_centre_s_inverse() {
        let def = &RealmDef::builtin("Regolith").zones[0];
        for cell in [[0, 0, 0], [2, 2, 0], [3, 0, 0]] {
            assert_eq!(def.cell_at(def.cell_centre(cell)), cell);
        }
        // World origin (the zone's own test fixture position) falls in
        // cell [2, 2, 0]: origin_cm is [-3200, -3200, -800], cell_cm 1600.
        assert_eq!(def.cell_at([0.0, 0.0, 0.0]), [2, 2, 0]);
    }

    #[test]
    fn first_claim_wins() {
        let mut r = realm();
        fund(&mut r, 1, 1);
        fund(&mut r, 2, 1);
        assert_eq!(
            claim(&mut r, 1, cell(2)).0,
            Response::ClaimCell(ClaimOutcome::Granted)
        );
        assert_eq!(
            claim(&mut r, 1, cell(2)).0,
            Response::ClaimCell(ClaimOutcome::AlreadyYours)
        );
        assert_eq!(
            claim(&mut r, 2, cell(2)).0,
            Response::ClaimCell(ClaimOutcome::ClaimedByOther {
                owner: WireClaimOwner::Player(1)
            })
        );
        assert_eq!(
            claim(&mut r, 2, cell(3)).0,
            Response::ClaimCell(ClaimOutcome::Granted)
        );
        assert_eq!(r.claim_count(), 2);
        // The second attempt on an already-owned cell (AlreadyYours) and
        // the refused attempt on someone else's cell never charged.
        assert_eq!(r.shard_balance(1), 0);
        assert_eq!(r.shard_balance(2), 0);
    }

    #[test]
    fn claiming_without_enough_shards_is_refused_and_nothing_is_staked() {
        let mut r = realm();
        assert_eq!(
            claim(&mut r, 1, cell(2)).0,
            Response::Refused {
                reason: format!("claiming costs {CLAIM_STAKE_COST_SHARDS} Shards; you have 0")
            }
        );
        assert_eq!(r.claim_count(), 0);
        assert!(r.owner(&cell(2)).is_none());
    }

    #[test]
    fn get_balance_reflects_credits_and_claim_spending() {
        let mut r = realm();
        assert_eq!(r.handle(1, &Request::GetBalance).0, Response::Balance(0));
        fund(&mut r, 1, 1);
        assert_eq!(
            r.handle(1, &Request::GetBalance).0,
            Response::Balance(CLAIM_STAKE_COST_SHARDS)
        );
        claim(&mut r, 1, cell(2));
        assert_eq!(r.handle(1, &Request::GetBalance).0, Response::Balance(0));
    }

    /// A one-node tree, free of a level or Shard gate, for progression
    /// tests that don't care about those checks (covered already by
    /// `nexus_progression`'s own unit tests).
    fn one_free_node() -> SkillTreeTable {
        use nexus_progression::{NodeEffect, SkillNodeDef};
        SkillTreeTable::build(vec![SkillNodeDef {
            node_id: 1,
            tree_id: "Combat".to_string(),
            tier: 0,
            prerequisites: vec![],
            min_level: None,
            skill_point_cost: 0,
            shard_cost: None,
            effect: NodeEffect::PassiveTrait {
                trait_id: "iron_grip".to_string(),
            },
        }])
        .unwrap()
    }

    #[test]
    fn unlocking_a_free_node_succeeds_and_a_second_attempt_is_refused() {
        let mut r = realm().with_skill_tree(one_free_node());
        assert_eq!(r.handle(1, &Request::UnlockNode(1)).0, Response::Ok);
        assert!(matches!(
            r.handle(1, &Request::UnlockNode(1)).0,
            Response::Refused { .. }
        ));
        assert!(matches!(
            r.handle(1, &Request::UnlockNode(999)).0,
            Response::Refused { .. }
        ));
    }

    /// A single quest with a `KillCount` objective and a Shard+XP reward —
    /// enough to drive accept/turn-in through the server without needing
    /// real content (quest/skill-tree data is a content-authoring job,
    /// not this crate's — see this module's doc comment).
    fn one_quest() -> QuestTable {
        use nexus_quests::{ObjectiveDef, QuestDef, QuestGiverRef, RepeatRule, RewardBundle};
        QuestTable::build(vec![QuestDef {
            quest_id: 1,
            giver: QuestGiverRef::Board("concourse_board".to_string()),
            realm_scope: None,
            prerequisites: vec![],
            min_level: None,
            objectives: vec![ObjectiveDef::KillCount {
                target: "wolf".to_string(),
                count: 1,
            }],
            rewards: RewardBundle {
                xp: 500,
                shards: Some(15),
                items: vec![],
                bonus_skill_points: 0,
                sets_flags: vec![],
            },
            repeatable: RepeatRule::Once,
            party_shareable: false,
        }])
        .unwrap()
    }

    #[test]
    fn accepting_a_quest_then_turning_it_in_before_objectives_are_met_is_refused() {
        let mut r = realm().with_quests(one_quest(), LevelTable::new(1).with_threshold(1_000));
        assert_eq!(r.handle(1, &Request::AcceptQuest(1)).0, Response::Ok);
        assert!(matches!(
            r.handle(1, &Request::TurnInQuest(1)).0,
            Response::Refused { .. }
        ));
        // Re-accepting while already active is refused too.
        assert!(matches!(
            r.handle(1, &Request::AcceptQuest(1)).0,
            Response::Refused { .. }
        ));
    }

    #[test]
    fn a_zero_target_quest_turns_in_right_after_accept() {
        // This quest's objective needs a real kill-resolution join point
        // (`nexus_quests::QuestStore::report_kill_progress`, combat doc
        // §5) that nothing in `nexus_server` calls yet — combat isn't
        // wired in this pass. A `KillCount` with `count: 0` is already
        // satisfied the moment it's accepted (0 progress >= a 0 target),
        // so that's what this test turns in, to exercise the reward
        // settlement (XP, Shards, level-up) through the server's own
        // request/response path without needing progress reporting.
        use nexus_quests::{ObjectiveDef, QuestDef, QuestGiverRef, RepeatRule, RewardBundle};
        let table = QuestTable::build(vec![QuestDef {
            quest_id: 2,
            giver: QuestGiverRef::Board("concourse_board".to_string()),
            realm_scope: None,
            prerequisites: vec![],
            min_level: None,
            objectives: vec![ObjectiveDef::KillCount {
                target: "none".to_string(),
                count: 0,
            }],
            rewards: RewardBundle {
                xp: 500,
                shards: Some(15),
                items: vec![],
                bonus_skill_points: 0,
                sets_flags: vec![],
            },
            repeatable: RepeatRule::Once,
            party_shareable: false,
        }])
        .unwrap();
        let mut r = realm().with_quests(table, LevelTable::new(1).with_threshold(200));

        assert_eq!(r.handle(7, &Request::AcceptQuest(2)).0, Response::Ok);
        assert_eq!(
            r.handle(7, &Request::TurnInQuest(2)).0,
            Response::QuestTurnedIn {
                xp: 500,
                shards: Some(15),
                levels_gained: 1, // 500 xp crosses the 200 threshold
            }
        );
        assert_eq!(r.shard_balance(7), 15);
    }

    fn unarmored() -> nexus_combat::ArmorStatBlock {
        nexus_combat::ArmorStatBlock {
            physical_resist_slash: 0.0,
            physical_resist_pierce: 0.0,
            physical_resist_blunt: 0.0,
            elemental_resist_fire: 0.0,
            elemental_resist_frost: 0.0,
            elemental_resist_shock: 0.0,
            elemental_resist_arcane: 0.0,
            elemental_resist_radiation: 0.0,
            env_protection_cold: 0.0,
            env_protection_heat: 0.0,
            env_protection_vacuum: 0.0,
            env_protection_toxin: 0.0,
            env_protection_radiation: 0.0,
            encumbrance: 0.0,
            mobility_mult: 1.0,
            stealth_mult: 1.0,
        }
    }

    /// A single unarmored grunt, 50 health, for combat tests that don't
    /// care about armor mitigation (covered already by `nexus_combat`'s
    /// own unit tests).
    fn one_enemy() -> EnemyTable {
        EnemyTable::build(vec![nexus_combat::EnemyDef {
            enemy_id: 1,
            archetype: nexus_combat::EnemyArchetype::Grunt,
            tier: 1,
            max_health: 50.0,
            armor: unarmored(),
            behavior: nexus_combat::BehaviorTier::Aggro,
            aggro_range_cm: 1_000.0,
            flees_below_health: None,
            loot_table_id: "wolf_common".to_string(),
            xp_award: 25,
            quest_kill_tags: Vec::new(),
            visual_asset: None,
            ai: None,
        }])
        .expect("one enemy, no duplicates")
    }

    /// 1000cm from `NEAR` on the x axis — far enough that a short-range
    /// weapon misses, close enough that a longer one lands.
    const MID_RANGE: [f32; 3] = [1_000.0, 0.0, 0.0];

    #[test]
    fn a_hit_in_range_damages_the_target_and_an_out_of_range_hit_is_refused() {
        let mut r = realm().with_enemies(one_enemy());
        put(&mut r, 1, NEAR);
        let target = r
            .spawn_npc(1, ChunkCoord::from_world(MID_RANGE), MID_RANGE)
            .expect("enemy 1 exists");

        // Out of range: the attacker is at NEAR, the target 1000cm away,
        // but a 500cm weapon can't reach that far — the server computed
        // the distance itself from its own known positions, rather than
        // trusting a client-supplied one.
        assert_eq!(
            r.handle(
                1,
                &Request::ResolveHit {
                    target,
                    damage: 10.0,
                    range_cm: 500.0,
                    damage_type: WireDamageType::Slash,
                }
            )
            .0,
            Response::Refused {
                reason: CombatError::HitOutOfRange.to_string()
            }
        );

        let (resp, out) = r.handle(
            1,
            &Request::ResolveHit {
                target,
                damage: 20.0,
                range_cm: 1_500.0,
                damage_type: WireDamageType::Slash,
            },
        );
        assert_eq!(
            resp,
            Response::HitResolved {
                damage_dealt: 20.0,
                target_health_remaining: 30.0,
                kill: None,
            }
        );
        // Not lethal: no despawn notice goes out.
        assert!(out.is_empty());
    }

    /// `update_npc_aggro` (ADR-029): a player walking into and back out
    /// of an NPC's `aggro_range_cm` aggroes and de-aggroes it, driven
    /// purely by the player's own moves (no AI tick loop exists yet).
    #[test]
    fn moving_into_an_npcs_detection_radius_aggroes_it_and_moving_back_out_deaggroes_it() {
        let mut r = realm().with_enemies(one_enemy());
        let npc = r
            .spawn_npc(1, ChunkCoord::from_world(NEAR), NEAR)
            .expect("enemy 1 exists");

        // Placed far away first: outside the 1000cm aggro_range_cm, so
        // no aggro notice yet.
        let out = put(&mut r, 1, FAR);
        assert!(!out
            .iter()
            .any(|o| matches!(o.notice, Notice::NpcAggroed { .. })));

        // Walks to 500cm from the NPC — inside its aggro_range_cm.
        let out = put(&mut r, 1, [500.0, 0.0, 0.0]);
        assert!(out.iter().any(|o| matches!(
            o.notice,
            Notice::NpcAggroed { instance, enemy_id: 1, target: 1 } if instance == npc
        )));

        // A second move while still in range doesn't re-fire the notice
        // (already aggroed on this exact player).
        let out = put(&mut r, 1, [600.0, 0.0, 0.0]);
        assert!(!out
            .iter()
            .any(|o| matches!(o.notice, Notice::NpcAggroed { .. })));

        // Walks back out of range: the same move de-aggroes it. (A long
        // tick first, so the implausibly large jump back to FAR is
        // accepted rather than refused as a teleport.)
        r.tick(Duration::from_secs(1_000));
        let out = put(&mut r, 1, FAR);
        assert!(out.iter().any(|o| matches!(
            o.notice,
            Notice::NpcLostAggro { instance, enemy_id: 1 } if instance == npc
        )));
    }

    /// The farming loop this PR's respawn timer exists for: aggro the
    /// enemy, kill it, wait out the respawn delay, and confirm a
    /// fresh instance has taken its place and can be aggroed again —
    /// not just a one-shot kill. Also exercises the `npc_targets`
    /// cleanup this PR added: a stale aggro entry for the dead instance
    /// would otherwise never clear.
    #[test]
    fn a_killed_npc_respawns_and_can_be_farmed_again() {
        let mut r = realm().with_enemies(one_enemy());
        let first = r
            .spawn_npc(1, ChunkCoord::from_world(NEAR), NEAR)
            .expect("enemy 1 exists");

        // Aggro it.
        put(&mut r, 1, FAR);
        let out = put(&mut r, 1, [500.0, 0.0, 0.0]);
        assert!(out.iter().any(|o| matches!(
            o.notice,
            Notice::NpcAggroed { instance, .. } if instance == first
        )));

        // Kill it.
        let (resp, out) = r.handle(
            1,
            &Request::ResolveHit {
                target: first,
                damage: 999.0,
                range_cm: 1_500.0,
                damage_type: WireDamageType::Slash,
            },
        );
        assert!(matches!(resp, Response::HitResolved { kill: Some(_), .. }));
        assert!(out
            .iter()
            .any(|o| matches!(o.notice, Notice::NpcKilled { instance, .. } if instance == first)));
        assert_eq!(r.npc_instance_count(), 0, "the dead instance is gone");

        // Not respawned yet — still gone a moment after the kill.
        r.tick(Duration::from_millis(1));
        assert_eq!(r.npc_instance_count(), 0);

        // Wait out the respawn timer: a fresh instance should appear.
        // Worst case: the delay is jittered in [NPC_RESPAWN_SECONDS_MIN,
        // NPC_RESPAWN_SECONDS_MAX), so wait out the max to be sure.
        r.tick(Duration::from_secs_f64(NPC_RESPAWN_SECONDS_MAX));
        assert_eq!(
            r.npc_instance_count(),
            1,
            "a fresh instance should have respawned"
        );

        // The respawned instance can be aggroed again, same as the
        // original — this is what makes it actually farmable. (A long
        // tick first, so the big jump back to FAR is accepted rather
        // than refused as a teleport, same as the de-aggro test above.)
        r.tick(Duration::from_secs(1_000));
        put(&mut r, 1, FAR);
        let out = put(&mut r, 1, [500.0, 0.0, 0.0]);
        assert!(out
            .iter()
            .any(|o| matches!(o.notice, Notice::NpcAggroed { enemy_id: 1, .. })));
    }

    #[test]
    fn a_lethal_hit_pays_out_xp_and_notifies_nearby_players() {
        let mut r = realm().with_enemies(one_enemy());
        put(&mut r, 1, NEAR);
        put(&mut r, 2, NEAR); // near enough to hear the kill
        let target = r
            .spawn_npc(1, ChunkCoord::from_world(NEAR), NEAR)
            .expect("enemy 1 exists");

        let (resp, out) = r.handle(
            1,
            &Request::ResolveHit {
                target,
                damage: 999.0,
                range_cm: 500.0,
                damage_type: WireDamageType::Slash,
            },
        );
        assert_eq!(
            resp,
            Response::HitResolved {
                damage_dealt: 999.0,
                target_health_remaining: 0.0,
                kill: Some(KillOutcome {
                    enemy_id: 1,
                    xp_awarded: 25,
                    levels_gained: 0,
                    loot_table_id: "wolf_common".to_string(),
                    loot_owner: WireClaimOwner::Player(1),
                }),
            }
        );
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].to, vec![1, 2]);
        assert_eq!(
            out[0].notice,
            Notice::NpcKilled {
                instance: target,
                enemy_id: 1,
            }
        );

        // Already dead: a second hit finds no such instance.
        assert_eq!(
            r.handle(
                1,
                &Request::ResolveHit {
                    target,
                    damage: 10.0,
                    range_cm: 500.0,
                    damage_type: WireDamageType::Slash,
                }
            )
            .0,
            Response::Refused {
                reason: CombatError::NpcNotFound(target).to_string()
            }
        );
    }

    #[test]
    fn a_free_for_all_party_still_lets_each_killer_keep_their_own_loot() {
        let mut r = realm().with_enemies(one_enemy());
        put(&mut r, 1, NEAR);
        put(&mut r, 2, NEAR);
        let Response::PartyCreated { .. } = r.handle(1, &Request::CreateParty).0 else {
            panic!("expected PartyCreated");
        };
        r.handle(1, &Request::InviteToParty { target: 2 });

        for killer in [1u64, 2] {
            let target = r
                .spawn_npc(1, ChunkCoord::from_world(NEAR), NEAR)
                .expect("enemy 1 exists");
            let (resp, _) = r.handle(
                killer,
                &Request::ResolveHit {
                    target,
                    damage: 999.0,
                    range_cm: 500.0,
                    damage_type: WireDamageType::Slash,
                },
            );
            let Response::HitResolved {
                kill: Some(outcome),
                ..
            } = resp
            else {
                panic!("expected a lethal HitResolved, got {resp:?}");
            };
            assert_eq!(outcome.loot_owner, WireClaimOwner::Player(killer));
        }
    }

    #[test]
    fn only_the_leader_can_change_the_partys_loot_rule() {
        let mut r = realm();
        r.handle(1, &Request::CreateParty);
        r.handle(1, &Request::InviteToParty { target: 2 });

        assert_eq!(
            r.handle(
                2,
                &Request::SetPartyLootRule {
                    rule: WireLootRule::LeaderDecides
                }
            )
            .0,
            Response::Refused {
                reason: "only the party leader can do this".into()
            }
        );

        // Not in a party at all.
        assert_eq!(
            r.handle(
                3,
                &Request::SetPartyLootRule {
                    rule: WireLootRule::RoundRobin
                }
            )
            .0,
            Response::Refused {
                reason: "you're not in a party".into()
            }
        );

        let (resp, out) = r.handle(
            1,
            &Request::SetPartyLootRule {
                rule: WireLootRule::RoundRobin,
            },
        );
        assert_eq!(resp, Response::Ok);
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].to, vec![1, 2]);
        assert_eq!(
            out[0].notice,
            Notice::PartyLootRuleChanged {
                party: 1,
                rule: WireLootRule::RoundRobin,
            }
        );
    }

    #[test]
    fn round_robin_attribution_rotates_through_the_party_regardless_of_who_lands_the_kill() {
        let mut r = realm().with_enemies(one_enemy());
        put(&mut r, 1, NEAR);
        put(&mut r, 2, NEAR);
        put(&mut r, 3, NEAR);
        r.handle(1, &Request::CreateParty);
        r.handle(1, &Request::InviteToParty { target: 2 });
        r.handle(1, &Request::InviteToParty { target: 3 });
        assert_eq!(
            r.handle(
                1,
                &Request::SetPartyLootRule {
                    rule: WireLootRule::RoundRobin
                }
            )
            .0,
            Response::Ok
        );

        // Four kills, all landed by the same player: round-robin still
        // rotates through the party's own member order [1, 2, 3, 1, ...],
        // since the rule cares who the party is, not who swung.
        let expect = [1u64, 2, 3, 1];
        for want in expect {
            let target = r
                .spawn_npc(1, ChunkCoord::from_world(NEAR), NEAR)
                .expect("enemy 1 exists");
            let (resp, _) = r.handle(
                1,
                &Request::ResolveHit {
                    target,
                    damage: 999.0,
                    range_cm: 500.0,
                    damage_type: WireDamageType::Slash,
                },
            );
            let Response::HitResolved {
                kill: Some(outcome),
                ..
            } = resp
            else {
                panic!("expected a lethal HitResolved, got {resp:?}");
            };
            assert_eq!(outcome.loot_owner, WireClaimOwner::Player(want));
        }
    }

    #[test]
    fn leader_decides_always_attributes_loot_to_the_leader() {
        let mut r = realm().with_enemies(one_enemy());
        put(&mut r, 1, NEAR);
        put(&mut r, 2, NEAR);
        r.handle(1, &Request::CreateParty);
        r.handle(1, &Request::InviteToParty { target: 2 });
        assert_eq!(
            r.handle(
                1,
                &Request::SetPartyLootRule {
                    rule: WireLootRule::LeaderDecides
                }
            )
            .0,
            Response::Ok
        );

        let target = r
            .spawn_npc(1, ChunkCoord::from_world(NEAR), NEAR)
            .expect("enemy 1 exists");
        let (resp, _) = r.handle(
            2,
            &Request::ResolveHit {
                target,
                damage: 999.0,
                range_cm: 500.0,
                damage_type: WireDamageType::Slash,
            },
        );
        let Response::HitResolved {
            kill: Some(outcome),
            ..
        } = resp
        else {
            panic!("expected a lethal HitResolved, got {resp:?}");
        };
        assert_eq!(outcome.loot_owner, WireClaimOwner::Player(1));
    }

    /// A `party_shareable` quest whose single objective needs two "wolf"
    /// kills — enough for a party-shared fan-out test to tell "the
    /// reporter got shared to again" apart from "the other member got
    /// shared to once", which a 1-kill-target quest can't distinguish.
    fn shareable_wolf_quest() -> QuestTable {
        use nexus_quests::{ObjectiveDef, QuestDef, QuestGiverRef, RepeatRule, RewardBundle};
        QuestTable::build(vec![QuestDef {
            quest_id: 1,
            giver: QuestGiverRef::Board("concourse_board".to_string()),
            realm_scope: None,
            prerequisites: vec![],
            min_level: None,
            objectives: vec![ObjectiveDef::KillCount {
                target: "wolf".to_string(),
                count: 2,
            }],
            rewards: RewardBundle {
                xp: 10,
                shards: None,
                items: vec![],
                bonus_skill_points: 0,
                sets_flags: vec![],
            },
            repeatable: RepeatRule::Once,
            party_shareable: true,
        }])
        .unwrap()
    }

    /// Same as [`one_enemy`], but tagged so a kill actually feeds
    /// [`shareable_wolf_quest`]'s objective.
    fn one_wolf_tagged_enemy() -> EnemyTable {
        EnemyTable::build(vec![nexus_combat::EnemyDef {
            enemy_id: 1,
            archetype: nexus_combat::EnemyArchetype::Grunt,
            tier: 1,
            max_health: 50.0,
            armor: unarmored(),
            behavior: nexus_combat::BehaviorTier::Aggro,
            aggro_range_cm: 1_000.0,
            flees_below_health: None,
            loot_table_id: "wolf_common".to_string(),
            xp_award: 25,
            quest_kill_tags: vec!["wolf".to_string()],
            visual_asset: None,
            ai: None,
        }])
        .expect("one enemy, no duplicates")
    }

    #[test]
    fn a_shareable_quest_kill_fans_progress_out_to_the_rest_of_the_party_without_double_counting_the_killer(
    ) {
        let mut r = realm()
            .with_quests(
                shareable_wolf_quest(),
                LevelTable::new(1).with_threshold(1_000),
            )
            .with_enemies(one_wolf_tagged_enemy());
        put(&mut r, 1, NEAR);
        put(&mut r, 2, NEAR);
        r.handle(1, &Request::CreateParty);
        r.handle(1, &Request::InviteToParty { target: 2 });
        assert_eq!(r.handle(1, &Request::AcceptQuest(1)).0, Response::Ok);
        assert_eq!(r.handle(2, &Request::AcceptQuest(1)).0, Response::Ok);

        // Player 1 lands the first kill; player 2 never attacks at all.
        let target = r
            .spawn_npc(1, ChunkCoord::from_world(NEAR), NEAR)
            .expect("enemy 1 exists");
        let (resp, _) = r.handle(
            1,
            &Request::ResolveHit {
                target,
                damage: 999.0,
                range_cm: 500.0,
                damage_type: WireDamageType::Slash,
            },
        );
        assert!(matches!(resp, Response::HitResolved { kill: Some(_), .. }));

        // After just one kill (1/2 for everyone in the party), neither
        // player can turn in yet. If the killer had been shared to as
        // well as reported to directly, they'd already be at 2/2 here —
        // this is the double-counting check.
        assert!(matches!(
            r.handle(1, &Request::TurnInQuest(1)).0,
            Response::Refused { .. }
        ));
        // Player 2 never swung a weapon, but the kill's shared progress
        // should still have reached them — also 1/2, also not yet
        // enough to turn in.
        assert!(matches!(
            r.handle(2, &Request::TurnInQuest(1)).0,
            Response::Refused { .. }
        ));

        // A second kill by player 1 brings both to 2/2.
        let target = r
            .spawn_npc(1, ChunkCoord::from_world(NEAR), NEAR)
            .expect("enemy 1 exists");
        let (resp, _) = r.handle(
            1,
            &Request::ResolveHit {
                target,
                damage: 999.0,
                range_cm: 500.0,
                damage_type: WireDamageType::Slash,
            },
        );
        assert!(matches!(resp, Response::HitResolved { kill: Some(_), .. }));

        assert!(matches!(
            r.handle(1, &Request::TurnInQuest(1)).0,
            Response::QuestTurnedIn { .. }
        ));
        // Player 2's own turn-in now succeeds too, from shared progress
        // alone — they never landed a single hit.
        assert!(matches!(
            r.handle(2, &Request::TurnInQuest(1)).0,
            Response::QuestTurnedIn { .. }
        ));
    }

    #[test]
    fn a_non_shareable_quest_kill_does_not_advance_other_party_members() {
        let mut r = realm()
            .with_quests(one_quest(), LevelTable::new(1).with_threshold(1_000))
            .with_enemies(one_wolf_tagged_enemy());
        put(&mut r, 1, NEAR);
        put(&mut r, 2, NEAR);
        r.handle(1, &Request::CreateParty);
        r.handle(1, &Request::InviteToParty { target: 2 });
        assert_eq!(r.handle(1, &Request::AcceptQuest(1)).0, Response::Ok);
        assert_eq!(r.handle(2, &Request::AcceptQuest(1)).0, Response::Ok);

        // one_quest()'s objective needs only 1 "wolf" kill, but isn't
        // party_shareable — player 1's kill should settle only their own
        // progress.
        let target = r
            .spawn_npc(1, ChunkCoord::from_world(NEAR), NEAR)
            .expect("enemy 1 exists");
        let (resp, _) = r.handle(
            1,
            &Request::ResolveHit {
                target,
                damage: 999.0,
                range_cm: 500.0,
                damage_type: WireDamageType::Slash,
            },
        );
        assert!(matches!(resp, Response::HitResolved { kill: Some(_), .. }));

        assert!(matches!(
            r.handle(1, &Request::TurnInQuest(1)).0,
            Response::QuestTurnedIn { .. }
        ));
        // Player 2 never attacked and the quest doesn't share — still
        // not active enough to turn in.
        assert!(matches!(
            r.handle(2, &Request::TurnInQuest(1)).0,
            Response::Refused { .. }
        ));
    }

    #[test]
    fn resolving_a_hit_against_an_unknown_target_is_refused() {
        let mut r = realm().with_enemies(one_enemy());
        put(&mut r, 1, NEAR);
        assert_eq!(
            r.handle(
                1,
                &Request::ResolveHit {
                    target: 999,
                    damage: 10.0,
                    range_cm: 500.0,
                    damage_type: WireDamageType::Slash,
                }
            )
            .0,
            Response::Refused {
                reason: CombatError::NpcNotFound(999).to_string()
            }
        );
    }

    #[test]
    fn moving_an_item_within_a_lazily_created_bag_succeeds_and_an_occupied_slot_is_refused() {
        let mut r = realm();
        put(&mut r, 1, NEAR);
        // The bag doesn't exist until something needs it; an empty-slot
        // move is just refused like any other empty-slot move.
        assert_eq!(
            r.handle(
                1,
                &Request::MoveItem {
                    from_slot: 0,
                    to_slot: 1
                }
            )
            .0,
            Response::Refused {
                reason: InventoryError::SlotEmpty(0).to_string()
            }
        );

        let drop = r.spawn_world_item(555, 1, NEAR);
        assert_eq!(
            r.handle(
                1,
                &Request::PickupItem {
                    drop,
                    destination_slot: 0
                }
            )
            .0,
            Response::ItemPickedUp {
                item_instance_id: 555,
                stack_count: 1,
            }
        );
        assert_eq!(
            r.handle(
                1,
                &Request::MoveItem {
                    from_slot: 0,
                    to_slot: 5
                }
            )
            .0,
            Response::Ok
        );

        // Put a second item in slot 0, then refuse moving slot 5's item
        // onto it.
        let drop2 = r.spawn_world_item(556, 1, NEAR);
        r.handle(
            1,
            &Request::PickupItem {
                drop: drop2,
                destination_slot: 0,
            },
        );
        assert_eq!(
            r.handle(
                1,
                &Request::MoveItem {
                    from_slot: 5,
                    to_slot: 0
                }
            )
            .0,
            Response::Refused {
                reason: InventoryError::SlotOccupied(0).to_string()
            }
        );
    }

    #[test]
    fn depositing_to_bank_then_withdrawing_round_trips_an_item_and_lazily_creates_the_bank() {
        let mut r = realm();
        put(&mut r, 1, NEAR);
        let drop = r.spawn_world_item(555, 1, NEAR);
        assert_eq!(
            r.handle(
                1,
                &Request::PickupItem {
                    drop,
                    destination_slot: 0
                }
            )
            .0,
            Response::ItemPickedUp {
                item_instance_id: 555,
                stack_count: 1,
            }
        );

        // The bank doesn't exist until something needs it, same as the
        // bag — depositing from an empty bag slot is just refused.
        assert_eq!(
            r.handle(
                1,
                &Request::DepositToBank {
                    from_slot: 9,
                    to_slot: 0
                }
            )
            .0,
            Response::Refused {
                reason: InventoryError::SlotEmpty(9).to_string()
            }
        );

        assert_eq!(
            r.handle(
                1,
                &Request::DepositToBank {
                    from_slot: 0,
                    to_slot: 0
                }
            )
            .0,
            Response::Ok
        );
        // Gone from the bag now that it's in the bank.
        assert_eq!(
            r.handle(
                1,
                &Request::MoveItem {
                    from_slot: 0,
                    to_slot: 1
                }
            )
            .0,
            Response::Refused {
                reason: InventoryError::SlotEmpty(0).to_string()
            }
        );

        assert_eq!(
            r.handle(
                1,
                &Request::WithdrawFromBank {
                    from_slot: 0,
                    to_slot: 2
                }
            )
            .0,
            Response::Ok
        );
        // Back in the bag, so an ordinary bag-internal move on it works.
        assert_eq!(
            r.handle(
                1,
                &Request::MoveItem {
                    from_slot: 2,
                    to_slot: 3
                }
            )
            .0,
            Response::Ok
        );
    }

    #[test]
    fn depositing_onto_an_occupied_non_stacking_bank_slot_is_refused_without_losing_the_item() {
        let mut r = realm();
        put(&mut r, 1, NEAR);
        let drop_a = r.spawn_world_item(1, 1, NEAR);
        r.handle(
            1,
            &Request::PickupItem {
                drop: drop_a,
                destination_slot: 0,
            },
        );
        let drop_b = r.spawn_world_item(2, 1, NEAR);
        r.handle(
            1,
            &Request::PickupItem {
                drop: drop_b,
                destination_slot: 1,
            },
        );
        // Different item_instance_id, so DEFAULT_STACK_POLICY's merge
        // branch doesn't apply — and since the policy is stackable, a
        // mismatched occupant is `StackNotCompatible`, not plain
        // `SlotOccupied` (that's only what a non-stackable policy would
        // report, see `request_transfer_item`'s own doc comment).
        assert_eq!(
            r.handle(
                1,
                &Request::DepositToBank {
                    from_slot: 0,
                    to_slot: 5
                }
            )
            .0,
            Response::Ok
        );
        assert_eq!(
            r.handle(
                1,
                &Request::DepositToBank {
                    from_slot: 1,
                    to_slot: 5
                }
            )
            .0,
            Response::Refused {
                reason: InventoryError::StackNotCompatible.to_string()
            }
        );
        // The refused deposit must have left item 2 right where it was —
        // in the bag, not lost.
        assert_eq!(
            r.handle(
                1,
                &Request::MoveItem {
                    from_slot: 1,
                    to_slot: 9
                }
            )
            .0,
            Response::Ok
        );
    }

    #[test]
    fn picking_up_a_drop_out_of_reach_is_refused_and_an_unknown_drop_is_refused() {
        let mut r = realm();
        put(&mut r, 1, NEAR);
        let far_drop = r.spawn_world_item(1, 1, FAR);
        assert_eq!(
            r.handle(
                1,
                &Request::PickupItem {
                    drop: far_drop,
                    destination_slot: 0
                }
            )
            .0,
            Response::Refused {
                reason: "too far from that drop to pick it up".into()
            }
        );

        assert_eq!(
            r.handle(
                1,
                &Request::PickupItem {
                    drop: 999,
                    destination_slot: 0
                }
            )
            .0,
            Response::Refused {
                reason: InventoryError::ContainerNotFound(999).to_string()
            }
        );
    }

    #[test]
    fn dropping_an_item_spawns_a_world_drop_and_notifies_nearby_players() {
        let mut r = realm();
        put(&mut r, 1, NEAR);
        put(&mut r, 2, NEAR); // near enough to hear the drop
        let world = r.spawn_world_item(3, 1, NEAR);
        r.handle(
            1,
            &Request::PickupItem {
                drop: world,
                destination_slot: 0,
            },
        );

        let (resp, out) = r.handle(1, &Request::DropItem { slot: 0 });
        let Response::ItemDropped { drop } = resp else {
            panic!("expected ItemDropped, got {resp:?}");
        };
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].to, vec![1, 2]);
        assert_eq!(
            out[0].notice,
            Notice::WorldItemDropped {
                drop,
                item_instance_id: 3,
                stack_count: 1,
                pos: NEAR,
            }
        );

        // It can be picked back up from where it landed.
        assert_eq!(
            r.handle(
                1,
                &Request::PickupItem {
                    drop,
                    destination_slot: 0
                }
            )
            .0,
            Response::ItemPickedUp {
                item_instance_id: 3,
                stack_count: 1,
            }
        );
    }

    #[test]
    fn unknown_zones_and_cells_are_refused() {
        let mut r = realm();
        let other = CellRef {
            zone: "Concourse.Plaza".into(),
            cell: [0; 3],
        };
        assert!(matches!(
            claim(&mut r, 1, other).0,
            Response::Refused { .. }
        ));
        assert!(matches!(
            claim(&mut r, 1, cell(4)).0,
            Response::Refused { .. }
        ));
        assert!(matches!(
            claim(&mut r, 1, cell(-1)).0,
            Response::Refused { .. }
        ));
        assert_eq!(r.claim_count(), 0);
    }

    #[test]
    fn only_nearby_players_hear_a_claim() {
        let mut r = realm();
        fund(&mut r, 1, 1);
        put(&mut r, 1, NEAR);
        put(&mut r, 2, NEAR);
        put(&mut r, 3, FAR);
        // Player 4 never said where they are.
        let (_, out) = claim(&mut r, 1, cell(0));
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].to, vec![1, 2]);
    }

    #[test]
    fn coming_into_range_brings_the_claims_already_there() {
        let mut r = realm();
        fund(&mut r, 1, 3);
        put(&mut r, 1, NEAR);
        claim(&mut r, 1, cell(0));
        claim(&mut r, 1, cell(1));
        assert!(put(&mut r, 2, FAR).is_empty());
        let arrived = put(&mut r, 2, NEAR);
        assert_eq!(arrived.len(), 2);
        assert!(arrived.iter().all(|o| o.to == vec![2]));
        // Moving within range brings nothing new; leaving and coming back does.
        assert!(put(&mut r, 2, [1600.0, 0.0, 0.0]).is_empty());
        put(&mut r, 2, FAR);
        assert_eq!(put(&mut r, 2, NEAR).len(), 2);
        r.player_left(2);
        let (_, out) = claim(&mut r, 1, cell(2));
        assert_eq!(out[0].to, vec![1]);
    }

    #[test]
    fn claiming_for_a_party_requires_membership_and_is_shared_not_personal() {
        let mut r = realm();
        fund(&mut r, 1, 2);
        let (resp, _) = r.handle(1, &Request::CreateParty);
        let Response::PartyCreated { party } = resp else {
            panic!("expected PartyCreated, got {resp:?}");
        };
        r.handle(1, &Request::InviteToParty { target: 2 });

        // A non-member can't stake on the party's behalf.
        assert_eq!(
            r.handle(
                3,
                &Request::ClaimCellFor {
                    cell: cell(0),
                    group: WireClaimGroup::Party(party)
                }
            )
            .0,
            Response::Refused {
                reason: format!("you're not a member of party {party}")
            }
        );

        // A member can, and the cell is reported owned by the party, not them.
        let (resp, out) = r.handle(
            1,
            &Request::ClaimCellFor {
                cell: cell(0),
                group: WireClaimGroup::Party(party),
            },
        );
        assert_eq!(resp, Response::ClaimCell(ClaimOutcome::Granted));
        assert_eq!(out.len(), 1);
        assert_eq!(
            out[0].notice,
            Notice::CellClaimed {
                cell: cell(0),
                owner: WireClaimOwner::Party(party)
            }
        );

        // A fellow member sees "AlreadyYours" when restaking for the same
        // party (an exact-owner match, not mere membership)...
        assert_eq!(
            r.handle(
                2,
                &Request::ClaimCellFor {
                    cell: cell(0),
                    group: WireClaimGroup::Party(party)
                }
            )
            .0,
            Response::ClaimCell(ClaimOutcome::AlreadyYours)
        );
        // ...but staking the same cell for themselves individually still
        // reports it as somebody (the party) else's.
        assert_eq!(
            r.handle(2, &Request::ClaimCell(cell(0))).0,
            Response::ClaimCell(ClaimOutcome::ClaimedByOther {
                owner: WireClaimOwner::Party(party)
            })
        );

        // The cost came out of the acting member's own wallet, not a
        // shared party purse (`nexus_claims`'s owner/payer split).
        assert_eq!(
            r.handle(1, &Request::GetBalance).0,
            Response::Balance(CLAIM_STAKE_COST_SHARDS)
        );
    }

    #[test]
    fn claiming_for_a_guild_requires_membership() {
        let mut r = realm();
        fund(&mut r, 1, 1);
        r.credit_shards(1, GUILD_CHARTER_COST_SHARDS, Reason::QuestReward)
            .unwrap();
        let (resp, _) = r.handle(
            1,
            &Request::CreateGuild {
                name: "Orion".into(),
            },
        );
        let Response::GuildCreated { guild } = resp else {
            panic!("expected GuildCreated, got {resp:?}");
        };

        assert_eq!(
            r.handle(
                2,
                &Request::ClaimCellFor {
                    cell: cell(2),
                    group: WireClaimGroup::Guild(guild)
                }
            )
            .0,
            Response::Refused {
                reason: format!("you're not a member of guild {guild}")
            }
        );

        let (resp, _) = r.handle(
            1,
            &Request::ClaimCellFor {
                cell: cell(2),
                group: WireClaimGroup::Guild(guild),
            },
        );
        assert_eq!(resp, Response::ClaimCell(ClaimOutcome::Granted));
    }

    #[test]
    fn a_group_owned_claim_is_revealed_on_approach_with_its_group_owner() {
        let mut r = realm();
        fund(&mut r, 1, 1);
        put(&mut r, 1, NEAR);
        let (resp, _) = r.handle(1, &Request::CreateParty);
        let Response::PartyCreated { party } = resp else {
            panic!("expected PartyCreated, got {resp:?}");
        };
        r.handle(
            1,
            &Request::ClaimCellFor {
                cell: cell(0),
                group: WireClaimGroup::Party(party),
            },
        );

        assert!(put(&mut r, 2, FAR).is_empty());
        let arrived = put(&mut r, 2, NEAR);
        assert_eq!(arrived.len(), 1);
        assert_eq!(
            arrived[0].notice,
            Notice::CellClaimed {
                cell: cell(0),
                owner: WireClaimOwner::Party(party)
            }
        );
    }

    #[test]
    fn implausible_moves_are_rejected_with_the_real_position() {
        let mut r = realm();
        assert!(r.player_moved(1, &bare(NEAR)).is_ok());
        r.tick(Duration::from_millis(33));
        assert!(r.player_moved(1, &bare([20.0, 0.0, 0.0])).is_ok());
        r.tick(Duration::from_millis(33));
        assert_eq!(
            r.player_moved(1, &bare([5000.0, 0.0, 0.0]))
                .map_err(|s| s.pos),
            Err([20.0, 0.0, 0.0])
        );
        assert_eq!(r.position(1), Some([20.0, 0.0, 0.0]));
        assert!(r.player_moved(2, &bare([f32::NAN; 3])).is_err());
        assert_eq!(r.position(2), None);
    }

    #[test]
    fn players_see_only_the_others_near_them() {
        let mut r = realm();
        put(&mut r, 1, NEAR);
        put(&mut r, 2, [1600.0, 0.0, 0.0]);
        put(&mut r, 3, FAR);
        let snaps: HashMap<_, Vec<PlayerId>> = r
            .snapshots()
            .0
            .into_iter()
            .map(|(v, s, _)| (v, s.iter().map(|p| p.player).collect()))
            .collect();
        assert_eq!(snaps[&1], vec![2]);
        assert_eq!(snaps[&2], vec![1]);
        assert!(snaps[&3].is_empty());
        r.player_left(2);
        assert!(r.snapshots().0.iter().all(|(v, s, _)| *v != 2 && s.is_empty()));
    }

    /// `snapshots()`'s NPC half: closes `combat-npc-encounter-system.md`
    /// §6's push side (NPC existence/position was never broadcast to any
    /// client before this). Same AOI-filtering shape as the player half
    /// above, plus the health-fraction conversion.
    #[test]
    fn players_see_only_the_npcs_near_them_with_a_correct_health_fraction() {
        let mut r = realm().with_enemies(one_enemy());
        put(&mut r, 1, NEAR);
        put(&mut r, 2, FAR);
        let near_npc = r
            .spawn_npc(1, ChunkCoord::from_world(NEAR), NEAR)
            .expect("enemy 1 exists");
        let far_npc = r
            .spawn_npc(1, ChunkCoord::from_world(FAR), FAR)
            .expect("enemy 1 exists");

        let seen_by_1 = r
            .snapshots()
            .0
            .into_iter()
            .find(|(v, _, _)| *v == 1)
            .unwrap()
            .2;
        assert_eq!(seen_by_1.len(), 1, "{seen_by_1:?}");
        assert_eq!(seen_by_1[0].instance, near_npc);
        assert_eq!(seen_by_1[0].enemy_id, 1);
        assert_eq!(seen_by_1[0].pos, NEAR);
        // one_enemy()'s max_health is 50.0: full health -> fraction 1.0.
        assert_eq!(seen_by_1[0].health_fraction, 1.0);

        // Damage it, short of a kill, and confirm the fraction drops —
        // the client never sees raw health, only this.
        let (resp, _) = r.handle(
            1,
            &Request::ResolveHit {
                target: near_npc,
                damage: 25.0,
                range_cm: 1_500.0,
                damage_type: WireDamageType::Slash,
            },
        );
        assert!(matches!(resp, Response::HitResolved { kill: None, .. }), "{resp:?}");
        let seen_by_1 = r
            .snapshots()
            .0
            .into_iter()
            .find(|(v, _, _)| *v == 1)
            .unwrap()
            .2;
        assert_eq!(seen_by_1[0].health_fraction, 0.5);

        // Player 2 stands right where far_npc was spawned: sees that
        // one (same AOI radius the player-visibility half of this
        // chokepoint already enforces) but not the one next to player 1,
        // far across the map.
        let seen_by_2 = r
            .snapshots()
            .0
            .into_iter()
            .find(|(v, _, _)| *v == 2)
            .unwrap()
            .2;
        assert_eq!(seen_by_2.len(), 1, "{seen_by_2:?}");
        assert_eq!(seen_by_2[0].instance, far_npc);
    }

    #[test]
    fn looks_go_to_each_viewer_once_per_hash() {
        let mut r = realm();
        put(&mut r, 1, NEAR);
        put(&mut r, 2, NEAR);
        put(&mut r, 3, FAR);
        let set = |r: &mut RealmState, p, b: &[u8]| r.handle(p, &Request::SetLook(b.to_vec())).0;
        assert_eq!(set(&mut r, 2, b"red suit"), Response::Ok);
        assert_eq!(set(&mut r, 3, b"red suit"), Response::Ok);
        assert!(matches!(
            set(&mut r, 1, &[0; MAX_LOOK_BYTES + 1]),
            Response::Refused { .. }
        ));
        let hash = look_hash(b"red suit");
        // Only the looks: arrivals' health notices come with snapshots too.
        let looks = |n: Vec<Outgoing>| -> Vec<Outgoing> {
            n.into_iter().filter(|o| matches!(o.notice, Notice::Look { .. })).collect()
        };

        let (snaps, notices) = r.snapshots();
        let notices = looks(notices);
        let to_1: Vec<_> = snaps.iter().find(|(v, _, _)| *v == 1).unwrap().1.clone();
        assert_eq!(to_1[0].look, hash);
        // Viewer 1 gets the block once; 2 sees 1, who has no look; 3 sees nobody.
        assert_eq!(
            notices,
            vec![Outgoing {
                to: vec![1],
                notice: Notice::Look {
                    hash,
                    block: b"red suit".to_vec()
                }
            }]
        );
        assert!(looks(r.snapshots().1).is_empty(), "sent again");

        // 3 walks over: same hash as 2's, and 1 has it already.
        put(&mut r, 3, NEAR);
        let notices = looks(r.snapshots().1);
        assert_eq!(notices.iter().filter(|o| o.to == vec![1]).count(), 0);
        // But 2 hasn't seen that look before (it's their own).
        assert_eq!(notices.iter().filter(|o| o.to == vec![2]).count(), 1);
        r.player_left(2);
        assert_eq!(r.look(2), None);
    }

    #[test]
    fn bots_walk_where_players_can_see_them() {
        let mut r = realm().with_bots(2, NEAR);
        put(&mut r, 1, NEAR);
        let seen = |r: &mut RealmState| {
            r.snapshots()
                .0
                .into_iter()
                .find(|(v, _, _)| *v == 1)
                .unwrap()
                .1
        };
        let before = seen(&mut r);
        assert_eq!(before.len(), 2);
        assert_eq!(before[0].player, FIRST_BOT_ID - 1);
        r.tick(Duration::from_secs(1));
        let after = seen(&mut r);
        let moved = (0..3)
            .map(|i| after[0].state.pos[i] - before[0].state.pos[i])
            .map(|d| d * d)
            .sum::<f32>()
            .sqrt();
        assert!((250.0..=310.0).contains(&moved), "{moved}");
    }

    #[test]
    fn creating_a_party_then_inviting_notifies_every_current_member() {
        let mut r = realm();
        let (resp, out) = r.handle(1, &Request::CreateParty);
        let Response::PartyCreated { party } = resp else {
            panic!("expected PartyCreated, got {resp:?}");
        };
        assert!(out.is_empty(), "no one else to notify yet");

        // Inviting without first creating/being in a party is refused.
        assert_eq!(
            r.handle(2, &Request::InviteToParty { target: 3 }).0,
            Response::Refused {
                reason: "you're not in a party".into()
            }
        );

        let (resp, out) = r.handle(1, &Request::InviteToParty { target: 2 });
        assert_eq!(resp, Response::Ok);
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].to, vec![1, 2]);
        assert_eq!(out[0].notice, Notice::PartyJoined { party, player: 2 });

        // Someone already in a party can't create or join another.
        assert_eq!(
            r.handle(2, &Request::CreateParty).0,
            Response::Refused {
                reason: SocialError::AlreadyInAParty(2).to_string()
            }
        );
    }

    #[test]
    fn leaving_down_to_one_member_disbands_the_party_and_notifies_nobody() {
        let mut r = realm();
        r.handle(1, &Request::CreateParty);
        r.handle(1, &Request::InviteToParty { target: 2 });

        let (resp, out) = r.handle(2, &Request::LeaveParty);
        assert_eq!(resp, Response::Ok);
        // The party disbanded (down to one member) — nobody's left to tell.
        assert!(out.is_empty());

        // Both players are free to start fresh parties now.
        assert!(matches!(
            r.handle(1, &Request::CreateParty).0,
            Response::PartyCreated { .. }
        ));
        assert!(matches!(
            r.handle(2, &Request::CreateParty).0,
            Response::PartyCreated { .. }
        ));
    }

    #[test]
    fn leaving_a_larger_party_notifies_the_members_left_behind() {
        let mut r = realm();
        let (resp, _) = r.handle(1, &Request::CreateParty);
        let Response::PartyCreated { party } = resp else {
            panic!("expected PartyCreated, got {resp:?}");
        };
        r.handle(1, &Request::InviteToParty { target: 2 });
        r.handle(1, &Request::InviteToParty { target: 3 });

        let (resp, out) = r.handle(2, &Request::LeaveParty);
        assert_eq!(resp, Response::Ok);
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].to, vec![1, 3]);
        assert_eq!(out[0].notice, Notice::PartyLeft { party, player: 2 });

        // Player 2 left for good — a second leave finds no party.
        assert_eq!(
            r.handle(2, &Request::LeaveParty).0,
            Response::Refused {
                reason: "you're not in a party".into()
            }
        );
    }

    #[test]
    fn creating_a_guild_spends_the_charter_and_a_second_guild_by_the_same_founder_still_succeeds() {
        let mut r = realm();
        assert_eq!(
            r.handle(
                1,
                &Request::CreateGuild {
                    name: "Orion".into()
                }
            )
            .0,
            Response::Refused {
                reason: format!("insufficient balance: have 0, need {GUILD_CHARTER_COST_SHARDS}")
            }
        );

        r.credit_shards(1, GUILD_CHARTER_COST_SHARDS * 2, Reason::QuestReward)
            .unwrap();
        let (resp, out) = r.handle(
            1,
            &Request::CreateGuild {
                name: "Orion".into(),
            },
        );
        let Response::GuildCreated { guild } = resp else {
            panic!("expected GuildCreated, got {resp:?}");
        };
        assert!(out.is_empty(), "no one else to notify yet");
        assert_eq!(
            r.handle(1, &Request::GetBalance).0,
            Response::Balance(GUILD_CHARTER_COST_SHARDS)
        );

        // Nothing stops the same founder from also chartering a second
        // guild — `nexus_social` enforces no "one guild at a time" cap
        // the way it does for parties.
        let (resp2, _) = r.handle(
            1,
            &Request::CreateGuild {
                name: "Lyra".into(),
            },
        );
        assert!(matches!(resp2, Response::GuildCreated { .. }));
        let _ = guild;
    }

    #[test]
    fn inviting_requires_officer_and_refuses_an_existing_member() {
        let mut r = realm();
        r.credit_shards(1, GUILD_CHARTER_COST_SHARDS, Reason::QuestReward)
            .unwrap();
        let (resp, _) = r.handle(
            1,
            &Request::CreateGuild {
                name: "Orion".into(),
            },
        );
        let Response::GuildCreated { guild } = resp else {
            panic!("expected GuildCreated, got {resp:?}");
        };

        // A plain Member (not yet anyone, since player 2 isn't in the
        // guild at all) can't invite.
        assert_eq!(
            r.handle(2, &Request::InviteToGuild { guild, target: 3 }).0,
            Response::Refused {
                reason: SocialError::NotInGuild(2, guild).to_string()
            }
        );

        // The founder (Leader) can invite; everyone in the guild,
        // including the new member, is notified.
        let (resp, out) = r.handle(1, &Request::InviteToGuild { guild, target: 2 });
        assert_eq!(resp, Response::Ok);
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].to, vec![1, 2]);
        assert_eq!(
            out[0].notice,
            Notice::GuildMemberJoined { guild, player: 2 }
        );

        // Inviting someone already a member is refused.
        assert_eq!(
            r.handle(1, &Request::InviteToGuild { guild, target: 2 }).0,
            Response::Refused {
                reason: SocialError::AlreadyInGuild(2, guild).to_string()
            }
        );

        // Player 2 (a plain Member) still can't invite — needs Officer+.
        assert_eq!(
            r.handle(2, &Request::InviteToGuild { guild, target: 3 }).0,
            Response::Refused {
                reason: SocialError::RankTooLow {
                    have: GuildRank::Member,
                    need: GuildRank::Officer
                }
                .to_string()
            }
        );
    }

    #[test]
    fn kicking_notifies_the_kicked_player_and_the_remaining_members() {
        let mut r = realm();
        r.credit_shards(1, GUILD_CHARTER_COST_SHARDS, Reason::QuestReward)
            .unwrap();
        let (resp, _) = r.handle(
            1,
            &Request::CreateGuild {
                name: "Orion".into(),
            },
        );
        let Response::GuildCreated { guild } = resp else {
            panic!("expected GuildCreated, got {resp:?}");
        };
        r.handle(1, &Request::InviteToGuild { guild, target: 2 });
        r.handle(1, &Request::InviteToGuild { guild, target: 3 });

        let (resp, out) = r.handle(1, &Request::KickFromGuild { guild, target: 2 });
        assert_eq!(resp, Response::Ok);
        assert_eq!(out.len(), 1);
        // Unlike LeaveParty, the kicked player gets no response of their
        // own, so they're included in the notify list alongside whoever
        // is left.
        assert_eq!(out[0].to, vec![1, 2, 3]);
        assert_eq!(out[0].notice, Notice::GuildMemberLeft { guild, player: 2 });

        // Gone for good — a second kick finds no member.
        assert_eq!(
            r.handle(1, &Request::KickFromGuild { guild, target: 2 }).0,
            Response::Refused {
                reason: SocialError::NotInGuild(2, guild).to_string()
            }
        );
    }

    #[test]
    fn changing_rank_is_gated_by_the_stricter_of_current_and_new_rank() {
        let mut r = realm();
        r.credit_shards(1, GUILD_CHARTER_COST_SHARDS, Reason::QuestReward)
            .unwrap();
        let (resp, _) = r.handle(
            1,
            &Request::CreateGuild {
                name: "Orion".into(),
            },
        );
        let Response::GuildCreated { guild } = resp else {
            panic!("expected GuildCreated, got {resp:?}");
        };
        r.handle(1, &Request::InviteToGuild { guild, target: 2 });
        r.handle(1, &Request::InviteToGuild { guild, target: 3 });

        // Promoting a plain Member to Officer needs at least Officer —
        // another plain Member can't do it.
        assert_eq!(
            r.handle(
                2,
                &Request::ChangeGuildRank {
                    guild,
                    target: 3,
                    new_rank: WireGuildRank::Officer,
                }
            )
            .0,
            Response::Refused {
                reason: SocialError::RankTooLow {
                    have: GuildRank::Member,
                    need: GuildRank::Officer,
                }
                .to_string()
            }
        );

        // The Leader can promote; everyone in the guild is notified.
        let (resp, out) = r.handle(
            1,
            &Request::ChangeGuildRank {
                guild,
                target: 2,
                new_rank: WireGuildRank::Officer,
            },
        );
        assert_eq!(resp, Response::Ok);
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].to, vec![1, 2, 3]);
        assert_eq!(
            out[0].notice,
            Notice::GuildRankChanged {
                guild,
                player: 2,
                rank: WireGuildRank::Officer,
            }
        );

        // Within the Officer tier, that same now-Officer may demote
        // another Officer-or-below member (bar is the stricter of
        // current and new rank, floored at Officer — demoting an
        // Officer to Member keeps the bar at Officer, not Leader).
        let (resp, _) = r.handle(
            2,
            &Request::ChangeGuildRank {
                guild,
                target: 2,
                new_rank: WireGuildRank::Member,
            },
        );
        assert_eq!(resp, Response::Ok);

        // But promoting someone all the way to Leader needs an actual
        // Leader — an Officer (even player 1, before this last change)
        // can't do it once no longer ranked Leader-worthy for the
        // target's new rank.
        assert_eq!(
            r.handle(
                2,
                &Request::ChangeGuildRank {
                    guild,
                    target: 3,
                    new_rank: WireGuildRank::Leader,
                }
            )
            .0,
            Response::Refused {
                reason: SocialError::RankTooLow {
                    have: GuildRank::Member,
                    need: GuildRank::Leader,
                }
                .to_string()
            }
        );
    }

    #[test]
    fn paying_upkeep_extends_an_existing_claim_and_an_unclaimed_cell_is_refused() {
        let mut r = realm();
        fund(&mut r, 1, 1);
        claim(&mut r, 1, cell(2));

        // Anyone may pay a claim's upkeep, not only its owner (see this
        // module's doc comment — `nexus_claims` itself doesn't gate it).
        fund(&mut r, 2, 1);
        let (resp, out) = r.handle(2, &Request::PayClaimUpkeep(cell(2)));
        let expected = r.now_epoch() + CLAIM_UPKEEP_PERIOD_EPOCHS;
        assert_eq!(
            resp,
            Response::UpkeepPaid {
                paid_through_epoch: expected
            }
        );
        assert!(out.is_empty(), "upkeep isn't announced to anyone");
        assert_eq!(
            r.claims
                .claim(cell_id_of(&cell(2)))
                .unwrap()
                .upkeep_paid_through_epoch,
            expected
        );

        // A cell nobody has staked has no upkeep to pay.
        assert_eq!(
            r.handle(1, &Request::PayClaimUpkeep(cell(9))).0,
            Response::Refused {
                reason: ClaimError::NotClaimed(cell_id_of(&cell(9))).to_string()
            }
        );
    }

    #[test]
    fn releasing_a_claim_frees_it_and_notifies_nearby_players_but_only_a_member_may() {
        let mut r = realm();
        fund(&mut r, 1, 1);
        claim(&mut r, 1, cell(2));
        put(&mut r, 1, NEAR);
        put(&mut r, 2, NEAR);

        // Not a member of the owning player: refused.
        assert_eq!(
            r.handle(2, &Request::ReleaseClaim(cell(2))).0,
            Response::Refused {
                reason: ClaimError::NotAuthorized(2).to_string()
            }
        );

        let (resp, out) = r.handle(1, &Request::ReleaseClaim(cell(2)));
        assert_eq!(resp, Response::Ok);
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].to, vec![1, 2]);
        assert_eq!(out[0].notice, Notice::ClaimReleased { cell: cell(2) });
        assert!(r.claims.claim(cell_id_of(&cell(2))).is_none());

        // Already released: a second release finds nothing to release.
        assert_eq!(
            r.handle(1, &Request::ReleaseClaim(cell(2))).0,
            Response::Refused {
                reason: ClaimError::NotClaimed(cell_id_of(&cell(2))).to_string()
            }
        );
    }

    fn one_ore_recipe() -> nexus_worldgen::OreVeinRecipe {
        nexus_worldgen::OreVeinRecipe {
            ore_id: 7,
            scale: 4.0,
            octaves: 2,
            noise_cutoff: -1.0, // every cell in bounds qualifies
            richness_range: (0.5, 1.0),
        }
    }

    fn one_ore_table() -> OreTable {
        OreTable::build(vec![nexus_claims::OreDef {
            ore_id: 7,
            name: "test-ore".to_string(),
            yield_per_tier: vec![10, 20],
            capstone_gated: false,
        }])
        .expect("one ore, no duplicates")
    }

    fn rare_only_weights() -> TierWeights {
        TierWeights::new(vec![(nexus_equipment::ItemRarityTier::Rare, 1.0)]).unwrap()
    }

    fn barrel_mod(mod_id: u32, tier: nexus_equipment::ItemRarityTier) -> WeaponModDef {
        WeaponModDef {
            mod_id,
            slot_type: ModSlotType::Barrel,
            compatible_classes: vec![nexus_equipment::WeaponClass::RangedFirearm],
            stat_deltas: vec![(
                nexus_equipment::WeaponStatField::Range,
                nexus_equipment::Modifier::Flat(100.0),
            )],
            tier,
        }
    }

    fn plating_mod(mod_id: u32, tier: nexus_equipment::ItemRarityTier) -> ArmorModDef {
        ArmorModDef {
            mod_id,
            slot_type: ModSlotType::Plating,
            compatible_weight_classes: vec![nexus_equipment::ArmorWeightClass::Heavy],
            stat_deltas: vec![(
                nexus_equipment::ArmorStatField::PhysicalResistBlunt,
                nexus_equipment::Modifier::Flat(0.05),
            )],
            tier,
        }
    }

    #[test]
    fn spawning_a_rolled_weapon_item_attaches_tier_and_mods_and_survives_pickup() {
        use nexus_equipment::ItemRarityTier as EqTier;
        let mut r = realm();
        put(&mut r, 1, NEAR);
        let bag = r.bag_of(1);

        let candidates = vec![
            barrel_mod(1, EqTier::Rare),
            barrel_mod(2, EqTier::Rare),
            barrel_mod(3, EqTier::Rare),
        ];
        let drop = r
            .spawn_rolled_weapon_item(
                9001,
                1,
                NEAR,
                ItemRollSpec {
                    seed: 42,
                    weights: &rare_only_weights(),
                    slot_type: ModSlotType::Barrel,
                },
                &candidates,
                DropSource::ChestOpen,
            )
            .unwrap();

        let (resp, _) = r.handle(
            1,
            &Request::PickupItem {
                drop,
                destination_slot: 0,
            },
        );
        assert_eq!(
            resp,
            Response::ItemPickedUp {
                item_instance_id: 9001,
                stack_count: 1,
            }
        );
        let rolled = r
            .inventory
            .container(bag)
            .unwrap()
            .slot(0)
            .unwrap()
            .as_ref()
            .unwrap()
            .rolled
            .clone()
            .expect("a weapon rolled via spawn_rolled_weapon_item must carry its roll");
        assert_eq!(rolled.tier, ItemRarityTier::Rare); // Rare = 2 affixes
        assert_eq!(rolled.mod_ids.len(), 2);
    }

    #[test]
    fn spawning_a_rolled_armor_item_attaches_tier_and_mods() {
        use nexus_equipment::ItemRarityTier as EqTier;
        let mut r = realm();
        let candidates = vec![plating_mod(10, EqTier::Rare), plating_mod(11, EqTier::Rare)];
        let drop = r
            .spawn_rolled_armor_item(
                9002,
                1,
                NEAR,
                ItemRollSpec {
                    seed: 7,
                    weights: &rare_only_weights(),
                    slot_type: ModSlotType::Plating,
                },
                &candidates,
                DropSource::ChestOpen,
            )
            .unwrap();
        let container = r.inventory.container(drop).unwrap();
        let rolled = container.slot(0).unwrap().as_ref().unwrap().rolled.clone();
        assert_eq!(rolled.unwrap().tier, ItemRarityTier::Rare);
    }

    #[test]
    fn spawning_a_rolled_item_refuses_an_undersized_mod_pool() {
        use nexus_equipment::ItemRarityTier as EqTier;
        let mut r = realm();
        // Rare needs 2 distinct candidates; only one is supplied.
        let candidates = vec![barrel_mod(1, EqTier::Rare)];
        let err = r
            .spawn_rolled_weapon_item(
                9003,
                1,
                NEAR,
                ItemRollSpec {
                    seed: 1,
                    weights: &rare_only_weights(),
                    slot_type: ModSlotType::Barrel,
                },
                &candidates,
                DropSource::ChestOpen,
            )
            .unwrap_err();
        assert!(matches!(err, ItemizationError::NotEnoughCandidates { .. }));
    }

    /// A loot table with one entry under `"wolf_common"` — the id
    /// `one_enemy()`'s `EnemyDef` already carries — rolling Rare-tier
    /// weapon mods from a single-candidate `Barrel` pool, at a given
    /// drop chance.
    fn wolf_loot_table(drop_chance: f32) -> LootTable {
        LootTable::build(vec![(
            "wolf_common".to_string(),
            LootTableEntry {
                drop_chance,
                item_instance_id: 9001,
                weights: rare_only_weights(),
                kind: LootItemKind::Weapon {
                    slot_type: ModSlotType::Barrel,
                    candidates: vec![
                        barrel_mod(1, nexus_equipment::ItemRarityTier::Rare),
                        barrel_mod(2, nexus_equipment::ItemRarityTier::Rare),
                    ],
                },
            },
        )])
        .expect("one loot table, no duplicates")
    }

    #[test]
    fn a_lethal_hit_against_a_guaranteed_loot_table_drops_a_rolled_item() {
        let mut r = realm()
            .with_enemies(one_enemy())
            .with_loot_tables(wolf_loot_table(1.0));
        put(&mut r, 1, NEAR);
        let target = r
            .spawn_npc(1, ChunkCoord::from_world(NEAR), NEAR)
            .expect("enemy 1 exists");

        let (_, out) = r.handle(
            1,
            &Request::ResolveHit {
                target,
                damage: 999.0,
                range_cm: 500.0,
                damage_type: WireDamageType::Slash,
            },
        );
        assert_eq!(
            out.len(),
            2,
            "expected an NpcKilled notice and a loot drop: {out:?}"
        );
        assert_eq!(
            out[0].notice,
            Notice::NpcKilled {
                instance: target,
                enemy_id: 1,
            }
        );
        let Notice::WorldItemDropped {
            drop,
            item_instance_id,
            stack_count,
            pos,
        } = &out[1].notice
        else {
            panic!(
                "expected a WorldItemDropped notice, got {:?}",
                out[1].notice
            );
        };
        assert_eq!(*item_instance_id, 9001);
        assert_eq!(*stack_count, 1);
        assert_eq!(*pos, NEAR);

        // The drop is real and pickupable, with a rolled result attached.
        let (resp, _) = r.handle(
            1,
            &Request::PickupItem {
                drop: *drop,
                destination_slot: 0,
            },
        );
        assert_eq!(
            resp,
            Response::ItemPickedUp {
                item_instance_id: 9001,
                stack_count: 1,
            }
        );
        let bag = r.bag_of(1);
        let rolled = r
            .inventory
            .container(bag)
            .unwrap()
            .slot(0)
            .unwrap()
            .as_ref()
            .unwrap()
            .rolled
            .clone()
            .expect("the picked-up stack carries its roll");
        assert_eq!(rolled.tier, ItemRarityTier::Rare);
        assert_eq!(rolled.mod_ids.len(), 2);
    }

    #[test]
    fn a_lethal_hit_against_a_zero_chance_loot_table_drops_nothing() {
        let mut r = realm()
            .with_enemies(one_enemy())
            .with_loot_tables(wolf_loot_table(0.0));
        put(&mut r, 1, NEAR);
        let target = r
            .spawn_npc(1, ChunkCoord::from_world(NEAR), NEAR)
            .expect("enemy 1 exists");

        let (_, out) = r.handle(
            1,
            &Request::ResolveHit {
                target,
                damage: 999.0,
                range_cm: 500.0,
                damage_type: WireDamageType::Slash,
            },
        );
        // Only the despawn notice — the coin flip always misses at 0.0,
        // same as before this feature existed.
        assert_eq!(out.len(), 1);
        assert_eq!(
            out[0].notice,
            Notice::NpcKilled {
                instance: target,
                enemy_id: 1,
            }
        );
    }

    #[test]
    fn a_lethal_hit_with_no_matching_loot_table_drops_nothing() {
        // `one_enemy()`'s `loot_table_id` is "wolf_common", but no loot
        // table is installed at all here — a realm with no loot content
        // authored, same as the regression this guards: existing
        // behavior (no drop, one notice) is unchanged for every realm
        // until loot content is installed.
        let mut r = realm().with_enemies(one_enemy());
        put(&mut r, 1, NEAR);
        let target = r
            .spawn_npc(1, ChunkCoord::from_world(NEAR), NEAR)
            .expect("enemy 1 exists");

        let (_, out) = r.handle(
            1,
            &Request::ResolveHit {
                target,
                damage: 999.0,
                range_cm: 500.0,
                damage_type: WireDamageType::Slash,
            },
        );
        assert_eq!(out.len(), 1);
    }

    /// A chest placed at `pos`, rolling the same `wolf_common` loot table
    /// (and, via it, the same `kind`/candidates) as [`wolf_loot_table`] —
    /// reusing that table's content rather than a second, parallel one,
    /// since a chest and a kill roll through the identical
    /// `roll_loot_drop`.
    fn wolf_chest(chest_id: &str, pos: [f32; 3]) -> ChestTable {
        ChestTable::build(vec![(
            chest_id.to_string(),
            ChestDef {
                pos,
                loot_table_id: "wolf_common".to_string(),
            },
        )])
        .expect("one chest, no duplicates")
    }

    #[test]
    fn opening_a_chest_in_reach_drops_a_rolled_item_and_cant_be_opened_twice() {
        let mut r = realm()
            .with_loot_tables(wolf_loot_table(1.0))
            .with_chests(wolf_chest("regolith_crate_1", NEAR));
        put(&mut r, 1, NEAR);

        let (resp, out) = r.handle(1, &Request::OpenChest("regolith_crate_1".to_string()));
        assert_eq!(resp, Response::Ok);
        assert_eq!(
            out.len(),
            2,
            "expected a ChestOpened notice and a loot drop: {out:?}"
        );
        assert_eq!(
            out[0].notice,
            Notice::ChestOpened {
                chest_id: "regolith_crate_1".to_string(),
            }
        );
        let Notice::WorldItemDropped {
            drop,
            item_instance_id,
            stack_count,
            pos,
        } = &out[1].notice
        else {
            panic!(
                "expected a WorldItemDropped notice, got {:?}",
                out[1].notice
            );
        };
        assert_eq!(*item_instance_id, 9001);
        assert_eq!(*stack_count, 1);
        assert_eq!(*pos, NEAR);

        // The drop is real and pickupable, with a rolled result attached —
        // identical downstream behavior to a kill's drop.
        let (resp, _) = r.handle(
            1,
            &Request::PickupItem {
                drop: *drop,
                destination_slot: 0,
            },
        );
        assert_eq!(
            resp,
            Response::ItemPickedUp {
                item_instance_id: 9001,
                stack_count: 1,
            }
        );

        // Opening the same chest again is refused — it only opens once.
        let (resp, out) = r.handle(1, &Request::OpenChest("regolith_crate_1".to_string()));
        assert_eq!(
            resp,
            Response::Refused {
                reason: "that chest has already been opened".into(),
            }
        );
        assert!(out.is_empty());
    }

    #[test]
    fn opening_an_unknown_chest_is_refused() {
        let mut r = realm().with_chests(wolf_chest("regolith_crate_1", NEAR));
        put(&mut r, 1, NEAR);
        let (resp, out) = r.handle(1, &Request::OpenChest("no_such_chest".to_string()));
        assert_eq!(
            resp,
            Response::Refused {
                reason: "no such chest: \"no_such_chest\"".into(),
            }
        );
        assert!(out.is_empty());
    }

    #[test]
    fn opening_a_chest_out_of_reach_is_refused() {
        let mut r = realm()
            .with_loot_tables(wolf_loot_table(1.0))
            .with_chests(wolf_chest("regolith_crate_1", FAR));
        put(&mut r, 1, NEAR);
        let (resp, out) = r.handle(1, &Request::OpenChest("regolith_crate_1".to_string()));
        assert_eq!(
            resp,
            Response::Refused {
                reason: "too far from that chest to open it".into(),
            }
        );
        assert!(out.is_empty());
    }

    #[test]
    fn opening_a_chest_with_no_matching_loot_table_drops_nothing_but_still_opens() {
        // The chest's own `loot_table_id` ("wolf_common") doesn't resolve
        // to anything if no loot table is installed — same regression
        // `a_lethal_hit_with_no_matching_loot_table_drops_nothing` guards
        // for kills: the chest still opens (it's real, placed content),
        // it just has nothing to award yet.
        let mut r = realm().with_chests(wolf_chest("regolith_crate_1", NEAR));
        put(&mut r, 1, NEAR);
        let (resp, out) = r.handle(1, &Request::OpenChest("regolith_crate_1".to_string()));
        assert_eq!(resp, Response::Ok);
        assert_eq!(out.len(), 1, "only the ChestOpened notice: {out:?}");
        assert_eq!(
            out[0].notice,
            Notice::ChestOpened {
                chest_id: "regolith_crate_1".to_string(),
            }
        );
    }

    /// A dig centered on world origin, which `cell_at_is_cell_centre_s_inverse`
    /// confirms falls in cell `[2, 2, 0]` of the Regolith dig site.
    fn dig_at_world_origin() -> TerrainEdit {
        TerrainEdit {
            zone: "Regolith.DigSite".into(),
            center: [3200.0, 3200.0, 800.0], // world origin, relative to zone origin_cm
            radius: 150.0,
            add: false,
        }
    }

    /// The cell `dig_at_world_origin` lands in, as a wire `CellRef` (so
    /// `claim()`'s normal staking path can be used, rather than reaching
    /// into `ClaimStore` directly).
    fn dig_cell() -> CellRef {
        CellRef {
            zone: "Regolith.DigSite".into(),
            cell: [2, 2, 0],
        }
    }

    /// Guarantees `dig_at_world_origin`'s spot has solid material to
    /// remove — a freshly generated zone has no particular guarantee
    /// of that at an arbitrary point — by building there first, then
    /// advancing the clock past [`MAX_EDITS_PER_S`]'s cooldown so the
    /// real dig the test cares about isn't itself refused as "too soon".
    fn ensure_solid_at_dig_site(r: &mut RealmState, player: PlayerId) {
        let build = TerrainEdit {
            add: true,
            ..dig_at_world_origin()
        };
        let (resp, _) = r.handle(player, &Request::EditTerrain(build));
        assert_eq!(resp, Response::Ok, "setup build should always succeed");
        r.tick(Duration::from_millis(100));
    }

    #[test]
    fn a_dig_on_an_owned_claim_yields_the_full_amount() {
        let mut r = realm().with_ore_table(one_ore_table());
        r.claims.register_deposit(
            CellId::new(2, 2, 0),
            nexus_claims::OreDeposit {
                ore_id: 7,
                richness: 1.0,
            },
        );
        fund(&mut r, 1, 1);
        let (resp, _) = claim(&mut r, 1, dig_cell());
        assert_eq!(resp, Response::ClaimCell(ClaimOutcome::Granted));
        put(&mut r, 1, NEAR);
        ensure_solid_at_dig_site(&mut r, 1);
        let (ok, out) = r.handle(1, &Request::EditTerrain(dig_at_world_origin()));
        assert_eq!(ok, Response::Ok);
        assert_eq!(out.len(), 2, "terrain-edit notice plus a yield drop");
        let Notice::WorldItemDropped {
            item_instance_id,
            stack_count,
            ..
        } = &out[1].notice
        else {
            panic!(
                "expected a WorldItemDropped notice, got {:?}",
                out[1].notice
            );
        };
        assert_eq!(*item_instance_id, 7);
        // Hand-tool tier (index 0) base yield is 10, full richness: no
        // reduction, since the digger is a member of the cell's owner.
        assert_eq!(*stack_count, 10);
    }

    #[test]
    fn a_dig_on_unclaimed_ground_yields_a_quarter_the_amount() {
        let mut r = realm().with_ore_table(one_ore_table());
        r.claims.register_deposit(
            CellId::new(2, 2, 0),
            nexus_claims::OreDeposit {
                ore_id: 7,
                richness: 1.0,
            },
        );
        put(&mut r, 1, NEAR);
        ensure_solid_at_dig_site(&mut r, 1);
        let (ok, out) = r.handle(1, &Request::EditTerrain(dig_at_world_origin()));
        assert_eq!(ok, Response::Ok);
        assert_eq!(out.len(), 2);
        let Notice::WorldItemDropped { stack_count, .. } = &out[1].notice else {
            panic!(
                "expected a WorldItemDropped notice, got {:?}",
                out[1].notice
            );
        };
        // Mining doc §11, decided 28 Dec 2026: unclaimed ground never
        // refuses a dig, it just yields UNCLAIMED_DIG_YIELD_FRACTION of
        // the full amount — round(10 * 0.25) = 3, round-half-away-from-
        // zero matching `compute_dig_yield`'s own rounding.
        assert_eq!(*stack_count, 3);
        // The dropped item is really pickupable through the existing
        // chokepoint, not a one-off delivery path.
        let drop = r.world_item_positions.keys().next().copied().unwrap();
        assert_eq!(
            r.handle(
                1,
                &Request::PickupItem {
                    drop,
                    destination_slot: 0,
                },
            )
            .0,
            Response::ItemPickedUp {
                item_instance_id: 7,
                stack_count: 3,
            }
        );
    }

    #[test]
    fn a_dig_with_no_deposit_yields_nothing() {
        let mut r = realm(); // no ore table, no deposits registered
        put(&mut r, 1, NEAR);
        ensure_solid_at_dig_site(&mut r, 1);
        let (ok, out) = r.handle(1, &Request::EditTerrain(dig_at_world_origin()));
        assert_eq!(ok, Response::Ok);
        assert_eq!(out.len(), 1, "no deposit at this cell, no yield drop");
    }

    /// One `ResourceNodeDef` under `"glowvine"` whose loot resolves
    /// against `wolf_loot_table`'s `"wolf_common"` entry — `respawn_epochs`
    /// is `0` so a test harvesting the same instance twice in the same
    /// tick never gets refused as "hasn't respawned yet".
    fn one_resource_node_table() -> harvest::ResourceNodeTable {
        harvest::ResourceNodeTable::build(vec![(
            "glowvine".to_string(),
            harvest::ResourceNodeDef {
                loot_table_id: "wolf_common".to_string(),
                respawn_epochs: 0,
                tool_tier: None,
                active_phase: None,
            },
        )])
        .expect("one node, no duplicates")
    }

    fn insert_harvest_node(r: &mut RealmState, target_id: &str, pos: [f32; 3]) {
        r.harvest_instances.insert(
            target_id.to_string(),
            harvest::HarvestInstance {
                kind: harvest::HarvestKind::Node,
                catalog_id: "glowvine".to_string(),
                pos,
                available_at_epoch: 0,
            },
        );
    }

    #[test]
    fn a_harvest_on_an_owned_claim_always_yields() {
        let mut r = realm()
            .with_resource_nodes(one_resource_node_table())
            .with_loot_tables(wolf_loot_table(1.0));
        fund(&mut r, 1, 1);
        let (resp, _) = claim(&mut r, 1, dig_cell());
        assert_eq!(resp, Response::ClaimCell(ClaimOutcome::Granted));
        put(&mut r, 1, NEAR);
        insert_harvest_node(&mut r, "node_test", NEAR);
        let (resp, out) = r.handle(1, &Request::HarvestTarget("node_test".to_string()));
        assert_eq!(resp, Response::Ok);
        assert_eq!(
            out.len(),
            2,
            "TargetHarvested notice plus a guaranteed drop"
        );
        assert!(matches!(out[1].notice, Notice::WorldItemDropped { .. }));
    }

    #[test]
    fn a_harvest_on_unclaimed_ground_only_sometimes_yields() {
        let mut r = realm()
            .with_resource_nodes(one_resource_node_table())
            .with_loot_tables(wolf_loot_table(1.0));
        put(&mut r, 1, NEAR);
        // NEAR falls inside Regolith.DigSite's claim grid (cell [2, 2,
        // 0], same as the dig-yield tests above) but nobody has staked
        // it here, so `gathering-harvesting-system.md` §8's
        // reduced-yield policy applies: roll a fresh, distinct instance
        // 400 times and expect roughly a quarter — generous bounds to
        // avoid flakiness, same style as itemization's own spread test.
        let trials = 400;
        let mut hits = 0;
        for i in 0..trials {
            let target_id = format!("node_{i}");
            insert_harvest_node(&mut r, &target_id, NEAR);
            let (resp, out) = r.handle(1, &Request::HarvestTarget(target_id));
            assert_eq!(resp, Response::Ok);
            if out
                .iter()
                .any(|o| matches!(o.notice, Notice::WorldItemDropped { .. }))
            {
                hits += 1;
            }
        }
        assert!(
            hits > 60 && hits < 140,
            "expected roughly 100 of {trials} unclaimed harvests to yield, got {hits}"
        );
    }

    #[test]
    fn a_harvest_outside_every_zones_claim_grid_always_yields() {
        let mut r = realm()
            .with_resource_nodes(one_resource_node_table())
            .with_loot_tables(wolf_loot_table(1.0));
        put(&mut r, 1, FAR);
        // FAR falls outside Regolith.DigSite's claim-cell bounds
        // entirely, so no zone's grid covers it — §8's policy only
        // applies where a claim concept actually exists at the harvest
        // position; elsewhere, full yield always.
        insert_harvest_node(&mut r, "node_far", FAR);
        let (resp, out) = r.handle(1, &Request::HarvestTarget("node_far".to_string()));
        assert_eq!(resp, Response::Ok);
        assert_eq!(
            out.len(),
            2,
            "TargetHarvested notice plus a guaranteed drop"
        );
        assert!(matches!(out[1].notice, Notice::WorldItemDropped { .. }));
    }

    #[test]
    fn verdance_builtin_realm_has_no_zones_and_glide_enabled() {
        let def = RealmDef::builtin("Verdance");
        assert_eq!(def.realm, "Verdance");
        assert!(
            def.zones.is_empty(),
            "§9 step 3: floating islands ship with zero zones for v1, mirroring Cinderreach"
        );
        assert!(
            def.character.glide_enabled,
            "Verdance is the one realm whose character can glide"
        );
        assert!(def.character.glide_descent_rate > 0.0);
        assert!(def.character.glide_max_speed > 0.0);
        // No day/night cycle configured yet — §9 step 3's own doc
        // comment on the `builtin` match arm explains why.
        assert_eq!(def.day_length_epochs, 0);
        assert_eq!(RealmState::new(def).light_phase(), None);
    }

    #[test]
    fn verdance_has_no_builtin_collision_mesh() {
        // No sandbox/diggable terrain exists for Verdance yet (§9 step
        // 3: zero zones, islands-first) — unlike Regolith/Concourse,
        // there's no `.collision.json` to load, same as Cinderreach.
        assert!(builtin_collision("Verdance").is_none());
    }

    /// A realm whose `day_length_epochs` is set, so `light_phase()` is
    /// `Some` — `verdance-realm-system.md` §5. Regolith's own realm file
    /// never sets this (defaults to `0`), so a direct `RealmDef` tweak is
    /// needed rather than `RealmDef::builtin` alone.
    fn realm_with_day_length(epochs: u64) -> RealmState {
        let mut def = RealmDef::builtin("Regolith");
        def.day_length_epochs = epochs;
        RealmState::new(def).with_interest_radius(2)
    }

    #[test]
    fn light_phase_is_none_without_a_day_length_configured() {
        // Every launch realm but Verdance: day_length_epochs defaults to
        // 0, so the gate described below never fires for them at all.
        let r = realm();
        assert_eq!(r.light_phase(), None);
    }

    #[test]
    fn light_phase_alternates_day_and_night_over_the_cycle() {
        let mut r = realm_with_day_length(10);
        assert_eq!(r.light_phase(), Some(harvest::LightPhase::Day));
        r.tick(Duration::from_secs_f64(CLAIM_EPOCH_SECONDS * 5.0));
        assert_eq!(r.light_phase(), Some(harvest::LightPhase::Night));
        r.tick(Duration::from_secs_f64(CLAIM_EPOCH_SECONDS * 5.0));
        assert_eq!(
            r.light_phase(),
            Some(harvest::LightPhase::Day),
            "a full cycle returns to Day"
        );
    }

    fn one_resource_node_table_with_phase(
        active_phase: Option<harvest::LightPhase>,
    ) -> harvest::ResourceNodeTable {
        harvest::ResourceNodeTable::build(vec![(
            "glowvine".to_string(),
            harvest::ResourceNodeDef {
                loot_table_id: "wolf_common".to_string(),
                respawn_epochs: 0,
                tool_tier: None,
                active_phase,
            },
        )])
        .expect("one node, no duplicates")
    }

    #[test]
    fn active_phase_gating_refuses_a_harvest_in_the_wrong_phase() {
        let mut r = realm_with_day_length(10)
            .with_resource_nodes(one_resource_node_table_with_phase(Some(
                harvest::LightPhase::Night,
            )))
            .with_loot_tables(wolf_loot_table(1.0));
        put(&mut r, 1, FAR);
        insert_harvest_node(&mut r, "node_test", FAR);

        // Day (epoch 0): the node only activates at Night, so it refuses.
        assert_eq!(r.light_phase(), Some(harvest::LightPhase::Day));
        let (resp, out) = r.handle(1, &Request::HarvestTarget("node_test".to_string()));
        assert_eq!(
            resp,
            Response::Refused {
                reason: "not active in this light phase".into()
            }
        );
        assert!(out.is_empty());

        // Advance to Night: the same instance, untouched by the refused
        // attempt above (its respawn timer never ran), now yields.
        r.tick(Duration::from_secs_f64(CLAIM_EPOCH_SECONDS * 5.0));
        assert_eq!(r.light_phase(), Some(harvest::LightPhase::Night));
        let (resp, out) = r.handle(1, &Request::HarvestTarget("node_test".to_string()));
        assert_eq!(resp, Response::Ok);
        assert_eq!(
            out.len(),
            2,
            "TargetHarvested notice plus a guaranteed drop"
        );
        assert!(matches!(out[1].notice, Notice::WorldItemDropped { .. }));
    }

    #[test]
    fn active_phase_gating_never_fires_on_a_realm_with_no_day_night_cycle() {
        // day_length_epochs left at its default (0): light_phase() is
        // None, so a node naming an active_phase is never blocked by it —
        // only a realm that actually configures a cycle enforces this.
        let mut r = realm()
            .with_resource_nodes(one_resource_node_table_with_phase(Some(
                harvest::LightPhase::Night,
            )))
            .with_loot_tables(wolf_loot_table(1.0));
        assert_eq!(r.light_phase(), None);
        put(&mut r, 1, FAR);
        insert_harvest_node(&mut r, "node_test", FAR);
        let (resp, out) = r.handle(1, &Request::HarvestTarget("node_test".to_string()));
        assert_eq!(resp, Response::Ok);
        assert_eq!(
            out.len(),
            2,
            "TargetHarvested notice plus a guaranteed drop"
        );
    }

    #[test]
    fn populate_ore_deposits_registers_every_generated_cell() {
        let mut r = realm().with_ore_table(one_ore_table());
        let bounds = nexus_worldgen::CellBounds {
            min: [0, 0, 0],
            max: [2, 2, 0],
        };
        let recipes = vec![one_ore_recipe()];
        let n = r
            .populate_ore_deposits(42, &bounds, &recipes)
            .expect("valid recipe and bounds");
        // 3x3x1 cells, one recipe covering every cell (cutoff -1.0).
        assert_eq!(n, 9);
        // A registered cell now yields real ore through the pass-through
        // accessor — nothing special about which cell, so just check one.
        assert!(r.compute_dig_yield(CellId::new(1, 1, 0), 0).is_some());
        // Outside the populated bounds: no deposit was ever registered there.
        assert!(r.compute_dig_yield(CellId::new(50, 50, 0), 0).is_none());
    }

    #[test]
    fn populate_ore_deposits_rejects_a_bad_recipe() {
        let mut r = realm();
        let bounds = nexus_worldgen::CellBounds {
            min: [0, 0, 0],
            max: [1, 1, 0],
        };
        let bad = nexus_worldgen::OreVeinRecipe {
            scale: -1.0,
            ..one_ore_recipe()
        };
        assert!(r.populate_ore_deposits(1, &bounds, &[bad]).is_err());
    }

    /// Regolith's real, shipped `--worldgen-file` content (mining doc §5's
    /// starter ore set: Regolith Silica, Iron-Nickel Ore, Helium-3 —
    /// deliberately excluding the capstone-tier exotic, which §5/§11 say
    /// is meant to be Trial-Chamber/Relic-gated, never a plain dig drop).
    /// End-to-end coverage for the gap this module's `OreGenDef::ore_defs`
    /// field closes: previously nothing installed a realm's `OreTable`
    /// outside test fixtures, so even a real `--worldgen-file` placing
    /// real deposits would resolve to silent no-op digs forever
    /// (`ClaimStore::compute_dig_yield` returns `None` for a deposit whose
    /// `ore_id` has no matching `OreDef`).
    #[test]
    fn regoliths_shipped_worldgen_file_parses_and_installs_a_working_ore_table() {
        let text = include_str!("../realms/Regolith.worldgen.json");
        let wg = WorldgenDef::from_json(text).expect("ships as valid JSON");
        assert!(
            wg.npcs.is_none(),
            "Regolith's dig site has no NPCs (mining doc §7: no combat threat underground)"
        );
        let ore = wg.ore.expect("Regolith's worldgen file has an ore section");
        assert_eq!(ore.ore_defs.len(), 3, "silica, iron-nickel, helium-3");
        // Bounds match the real Regolith.DigSite zone's 4x4x1 claim-cell
        // grid (`realms/Regolith.json`'s `cells: [4, 4, 1]`).
        assert_eq!(
            ore.bounds,
            nexus_worldgen::CellBounds {
                min: [0, 0, 0],
                max: [3, 3, 0]
            }
        );

        let mut r = realm()
            .with_ore_table(OreTable::build(ore.ore_defs.clone()).expect("no duplicate ore_id"));
        let n = r
            .populate_ore_deposits(wg.seed, &ore.bounds, &ore.recipes)
            .expect("valid recipe and bounds");
        assert!(n > 0, "the real recipe set places at least one deposit");

        // Every placed deposit resolves to a real, nonzero yield — the
        // actual end-to-end guarantee this content pass exists for: a
        // dig against generated ground produces a real item, not nothing.
        let mut ore_ids_seen = std::collections::HashSet::new();
        for x in ore.bounds.min[0]..=ore.bounds.max[0] {
            for y in ore.bounds.min[1]..=ore.bounds.max[1] {
                if let Some((ore_id, amount)) = r.compute_dig_yield(CellId::new(x, y, 0), 0) {
                    assert!(amount > 0, "cell ({x},{y}) has a deposit but would yield 0");
                    ore_ids_seen.insert(ore_id);
                }
            }
        }
        assert!(
            !ore_ids_seen.is_empty(),
            "the shipped seed should place at least one resolvable deposit"
        );
    }

    #[test]
    fn cinderreachs_shipped_worldgen_file_parses_and_runs_the_ember_rally_content() {
        // End-to-end for the Ember Rally PvE pass (cinderreach-pvp-ruleset.md
        // §5): the shipped file installs real enemies, loot tables and
        // chests, and every one of them actually resolves — not just
        // "the JSON parses."
        let text = include_str!("../realms/Cinderreach.worldgen.json");
        let wg = WorldgenDef::from_json(text).expect("ships as valid JSON");
        assert!(wg.ore.is_none(), "Cinderreach has no mining/dig content");

        let npcs = wg
            .npcs
            .expect("Cinderreach's worldgen file has an npcs section");
        assert_eq!(
            npcs.enemy_defs.len(),
            2,
            "Cinder Wretch (tier 1), Slag Warden (tier 2)"
        );
        let cinder_wretch = npcs
            .enemy_defs
            .iter()
            .find(|e| e.enemy_id == 201)
            .expect("Cinder Wretch is enemy_id 201");
        assert_eq!(
            cinder_wretch.visual_asset.as_deref(),
            Some("quaternius_easy_enemy_pack"),
            "ADR-032: Cinder Wretch's catalogued placeholder model"
        );
        let slag_warden = npcs
            .enemy_defs
            .iter()
            .find(|e| e.enemy_id == 202)
            .expect("Slag Warden is enemy_id 202");
        assert_eq!(
            slag_warden.visual_asset.as_deref(),
            Some("sketchfab_rock_elemental_adam"),
            "ADR-034: Slag Warden's catalogued placeholder model"
        );

        let mut r = realm().with_enemies(
            EnemyTable::build(npcs.enemy_defs.clone()).expect("no duplicate enemy_id"),
        );
        let raw_placements =
            nexus_worldgen::generate_spawn_points(wg.seed, &npcs.bounds, &npcs.recipe)
                .expect("valid recipe and bounds");
        let spawned = r
            .populate_npc_spawns(wg.seed, &npcs.bounds, &npcs.recipe)
            .expect("valid recipe and bounds");
        assert!(
            spawned > 0,
            "the shipped seed/recipe should place real NPCs"
        );
        // Every raw placement actually spawned — if either authored tier
        // (1 or 2) had no matching enemy, `populate_npc_spawns`' own
        // "no enemy at this tier" skip (its doc comment) would silently
        // drop some placements, and this count would fall short.
        assert_eq!(
            spawned,
            raw_placements.len(),
            "both authored tiers (Cinder Wretch@1, Slag Warden@2) should resolve every placement"
        );

        assert_eq!(
            wg.loot_tables.len(),
            2,
            "ember_rally_common, ember_rally_elite"
        );
        assert_eq!(wg.chests.len(), 2, "one chest per loot table");

        // The real behavioral guarantee this pass exists for: every tier
        // each table's own `weights` can roll actually has enough
        // distinct, slot-matching candidates authored for it — checked
        // directly against `nexus_equipment::itemization`'s roll
        // functions, deterministically, rather than depending on which
        // way a coin-flip/tier roll happens to land for a given seed
        // (same reason the existing chest/kill-drop tests always pass
        // `drop_chance: 1.0`, a test-only value, rather than asserting
        // on a real table's authored odds).
        for e in &wg.loot_tables {
            match &e.entry.kind {
                LootItemKind::Weapon {
                    slot_type,
                    candidates,
                } => {
                    for tier in [
                        nexus_equipment::ItemRarityTier::Uncommon,
                        nexus_equipment::ItemRarityTier::Rare,
                    ] {
                        nexus_equipment::itemization::roll_weapon_mods(
                            0, tier, *slot_type, candidates,
                        )
                        .unwrap_or_else(|err| {
                            panic!("{}: not enough {tier:?} candidates: {err}", e.id);
                        });
                    }
                }
                LootItemKind::Armor {
                    slot_type,
                    candidates,
                } => {
                    for tier in [
                        nexus_equipment::ItemRarityTier::Uncommon,
                        nexus_equipment::ItemRarityTier::Rare,
                    ] {
                        nexus_equipment::itemization::roll_armor_mods(
                            0, tier, *slot_type, candidates,
                        )
                        .expect("enough candidates for every weighted tier");
                    }
                }
            }
        }

        r = r.with_loot_tables(
            LootTable::build(
                wg.loot_tables
                    .iter()
                    .cloned()
                    .map(|e| (e.id, e.entry))
                    .collect(),
            )
            .expect("no duplicate loot table id"),
        );
        r = r.with_chests(
            ChestTable::build(wg.chests.iter().cloned().map(|e| (e.id, e.chest)).collect())
                .expect("no duplicate chest id"),
        );

        // Both chests actually open and resolve against the right table
        // (a dropped item, if the coin flip hits, carries the right
        // `item_instance_id`; a miss is still a real, valid outcome for
        // a `drop_chance < 1.0` table, so this doesn't assert a drop
        // happens — only that the plumbing from chest id to the right
        // loot table is wired, same as `opening_a_chest_in_reach_drops_a_rolled_item_and_cant_be_opened_twice`'s
        // real assertions, minus its `drop_chance: 1.0` test-only rigging).
        put(&mut r, 1, NEAR);
        let (resp, out) = r.handle(
            1,
            &Request::OpenChest("cinderreach_ember_chest_1".to_string()),
        );
        assert_eq!(resp, Response::Ok);
        assert_eq!(
            out[0].notice,
            Notice::ChestOpened {
                chest_id: "cinderreach_ember_chest_1".to_string()
            }
        );
        if let Some(Notice::WorldItemDropped {
            item_instance_id, ..
        }) = out
            .iter()
            .map(|o| &o.notice)
            .find(|n| matches!(n, Notice::WorldItemDropped { .. }))
        {
            assert_eq!(*item_instance_id, 60001);
        }

        put(&mut r, 1, [-1500.0, 2000.0, 0.0]);
        let (resp, out) = r.handle(
            1,
            &Request::OpenChest("cinderreach_ember_chest_2".to_string()),
        );
        assert_eq!(resp, Response::Ok);
        assert_eq!(
            out[0].notice,
            Notice::ChestOpened {
                chest_id: "cinderreach_ember_chest_2".to_string()
            }
        );
        if let Some(Notice::WorldItemDropped {
            item_instance_id, ..
        }) = out
            .iter()
            .map(|o| &o.notice)
            .find(|n| matches!(n, Notice::WorldItemDropped { .. }))
        {
            assert_eq!(*item_instance_id, 60002);
        }

        // ADR-035: Cinderreach's arrival portal and first safe-haven
        // outpost.
        assert_eq!(
            wg.fast_travel_points.len(),
            2,
            "Cinderford (primary entry) and Ashfall Outpost"
        );
        let cinderford = wg
            .fast_travel_points
            .iter()
            .find(|e| e.name == "Cinderford")
            .expect("Cinderford is named in the shipped file")
            .point
            .clone();
        assert!(cinderford.is_primary_entry);
        let outpost = wg
            .fast_travel_points
            .iter()
            .find(|e| e.name == "Ashfall Outpost")
            .expect("Ashfall Outpost is named in the shipped file")
            .point
            .clone();
        assert!(!outpost.is_primary_entry);
        assert!(outpost.safe_radius_cm > 0.0, "it's a safe haven");
        assert_eq!(
            outpost.visual_asset.as_deref(),
            Some("quaternius_ultimate_modular_ruins_pack"),
            "ADR-035: Ashfall Outpost's catalogued placeholder structure"
        );

        let fast_travel = FastTravelTable::build(
            wg.fast_travel_points
                .iter()
                .cloned()
                .map(|e| (e.name, e.point))
                .collect(),
        )
        .expect("no duplicate names");
        r = r.with_fast_travel_points(fast_travel);
        put(&mut r, 1, [0.0, 0.0, 0.0]);
        let (resp, _) = r.handle(1, &Request::FastTravelTo("Cinderford".to_string()));
        assert_eq!(resp, Response::FastTraveled { pos: cinderford.pos });
        let (resp, _) = r.handle(1, &Request::FastTravelTo("Ashfall Outpost".to_string()));
        assert!(
            matches!(resp, Response::Refused { .. }),
            "not discovered yet"
        );
        put(&mut r, 1, outpost.pos);
        let (resp, _) = r.handle(
            1,
            &Request::DiscoverFastTravelPoint("Ashfall Outpost".to_string()),
        );
        assert_eq!(resp, Response::Ok);
        let (resp, _) = r.handle(1, &Request::FastTravelTo("Ashfall Outpost".to_string()));
        assert_eq!(resp, Response::FastTraveled { pos: outpost.pos });
    }

    #[test]
    fn populate_npc_spawns_resolves_tiers_to_real_enemies_and_skips_unmatched_tiers() {
        let mut r = realm().with_enemies(one_enemy()); // one enemy at tier 1
        let bounds = nexus_worldgen::AreaBounds {
            min_xy: [0.0, 0.0],
            max_xy: [2_000.0, 2_000.0],
            height: 0.0,
        };
        // Weights a tier (5) with no enemy in the table alongside tier 1,
        // which does have one — placements landing on tier 5 should be
        // silently skipped rather than erroring or spawning nothing.
        let recipe = nexus_worldgen::SpawnTableRecipe {
            tier_weights: vec![(1, 1.0), (5, 1.0)],
            grid_cell_size: 500.0,
            density: 1.0, // every grid cell gets a candidate point
        };
        let spawned = r
            .populate_npc_spawns(7, &bounds, &recipe)
            .expect("valid recipe and bounds");
        assert!(
            spawned > 0,
            "expected at least one tier-1 placement to spawn"
        );
        assert_eq!(r.npc_instance_count(), spawned);
    }

    #[test]
    fn populate_npc_spawns_reaches_every_enemy_sharing_a_tier() {
        // ADR-033: before this, `populate_npc_spawns` always took the
        // lowest-numbered id at a tier, so a second same-tier enemy was
        // unreachable content. With two tier-1 enemies and a big enough
        // area to roll many independent placements, both ids should
        // actually get spawned.
        let two_tier1_enemies = EnemyTable::build(vec![
            nexus_combat::EnemyDef {
                enemy_id: 1,
                archetype: nexus_combat::EnemyArchetype::Grunt,
                tier: 1,
                max_health: 50.0,
                armor: unarmored(),
                behavior: nexus_combat::BehaviorTier::Aggro,
                aggro_range_cm: 1_000.0,
                flees_below_health: None,
                loot_table_id: "wolf_common".to_string(),
                xp_award: 25,
                quest_kill_tags: Vec::new(),
                visual_asset: None,
                ai: None,
            },
            nexus_combat::EnemyDef {
                enemy_id: 2,
                archetype: nexus_combat::EnemyArchetype::Grunt,
                tier: 1,
                max_health: 50.0,
                armor: unarmored(),
                behavior: nexus_combat::BehaviorTier::Aggro,
                aggro_range_cm: 1_000.0,
                flees_below_health: None,
                loot_table_id: "wolf_common".to_string(),
                xp_award: 25,
                quest_kill_tags: Vec::new(),
                visual_asset: None,
                ai: None,
            },
        ])
        .expect("two distinct ids, no duplicates");

        let mut r = realm().with_enemies(two_tier1_enemies);
        let bounds = nexus_worldgen::AreaBounds {
            min_xy: [0.0, 0.0],
            max_xy: [20_000.0, 20_000.0],
            height: 0.0,
        };
        let recipe = nexus_worldgen::SpawnTableRecipe {
            tier_weights: vec![(1, 1.0)],
            grid_cell_size: 500.0,
            density: 1.0, // every grid cell gets a candidate point
        };
        r.populate_npc_spawns(7, &bounds, &recipe)
            .expect("valid recipe and bounds");

        let enemy_ids_seen: std::collections::HashSet<_> =
            r.combat.instances().map(|n| n.enemy_id).collect();
        assert_eq!(
            enemy_ids_seen,
            [1, 2].into_iter().collect(),
            "both same-tier enemies should be reachable, not just the lowest id"
        );
    }

    fn one_fast_travel_point() -> FastTravelTable {
        FastTravelTable::build(vec![(
            "Ashfall Outpost".to_string(),
            FastTravelPointDef {
                pos: NEAR,
                is_primary_entry: false,
                safe_radius_cm: 0.0,
                visual_asset: None,
            },
        )])
        .expect("one point")
    }

    fn two_fast_travel_points() -> FastTravelTable {
        FastTravelTable::build(vec![
            (
                "Cinderford".to_string(),
                FastTravelPointDef {
                    pos: NEAR,
                    is_primary_entry: true,
                    safe_radius_cm: 0.0,
                    visual_asset: None,
                },
            ),
            (
                "Ashfall Outpost".to_string(),
                FastTravelPointDef {
                    pos: FAR,
                    is_primary_entry: false,
                    safe_radius_cm: 0.0,
                    visual_asset: None,
                },
            ),
        ])
        .expect("two distinct names")
    }

    #[test]
    fn discovering_a_fast_travel_point_requires_reach() {
        // ADR-035.
        let mut r = realm().with_fast_travel_points(one_fast_travel_point());
        put(&mut r, 1, FAR);
        let (resp, _) = r.handle(
            1,
            &Request::DiscoverFastTravelPoint("Ashfall Outpost".to_string()),
        );
        assert!(
            matches!(resp, Response::Refused { .. }),
            "too far from the point to discover it"
        );

        put(&mut r, 1, NEAR);
        let (resp, _) = r.handle(
            1,
            &Request::DiscoverFastTravelPoint("Ashfall Outpost".to_string()),
        );
        assert_eq!(resp, Response::Ok);

        // Re-discovering an already-known point is a no-op success, not
        // a refusal (unlike a chest, which opens only once).
        let (resp, _) = r.handle(
            1,
            &Request::DiscoverFastTravelPoint("Ashfall Outpost".to_string()),
        );
        assert_eq!(resp, Response::Ok);
    }

    #[test]
    fn discovering_an_unknown_fast_travel_point_is_refused() {
        let mut r = realm().with_fast_travel_points(one_fast_travel_point());
        put(&mut r, 1, NEAR);
        let (resp, _) = r.handle(
            1,
            &Request::DiscoverFastTravelPoint("Nowhere".to_string()),
        );
        assert!(matches!(resp, Response::Refused { .. }));
    }

    #[test]
    fn fast_traveling_to_the_primary_entry_needs_no_prior_discovery() {
        // ADR-035: a realm's primary entry is always a valid
        // destination, from anywhere, with no discovery step.
        let mut r = realm().with_fast_travel_points(two_fast_travel_points());
        put(&mut r, 1, FAR);
        let (resp, _) = r.handle(1, &Request::FastTravelTo("Cinderford".to_string()));
        assert_eq!(resp, Response::FastTraveled { pos: NEAR });
    }

    #[test]
    fn fast_traveling_to_a_non_primary_point_requires_prior_discovery() {
        let mut r = realm().with_fast_travel_points(two_fast_travel_points());
        put(&mut r, 1, NEAR);

        let (resp, _) = r.handle(1, &Request::FastTravelTo("Ashfall Outpost".to_string()));
        assert!(
            matches!(resp, Response::Refused { .. }),
            "not discovered yet"
        );

        put(&mut r, 1, FAR);
        let (resp, _) = r.handle(
            1,
            &Request::DiscoverFastTravelPoint("Ashfall Outpost".to_string()),
        );
        assert_eq!(resp, Response::Ok);

        let (resp, _) = r.handle(1, &Request::FastTravelTo("Ashfall Outpost".to_string()));
        assert_eq!(resp, Response::FastTraveled { pos: FAR });
    }

    #[test]
    fn fast_traveling_to_an_unknown_point_is_refused() {
        let mut r = realm().with_fast_travel_points(two_fast_travel_points());
        put(&mut r, 1, NEAR);
        let (resp, _) = r.handle(1, &Request::FastTravelTo("Nowhere".to_string()));
        assert!(matches!(resp, Response::Refused { .. }));
    }

    #[test]
    fn populate_npc_spawns_skips_placements_inside_a_safe_haven_radius() {
        // ADR-035: an outpost's safe_radius_cm should keep hostile NPCs
        // from ever spawning near it.
        const OUTPOST: [f32; 3] = [10_000.0, 10_000.0, 0.0];
        let safe_point = FastTravelTable::build(vec![(
            "Ashfall Outpost".to_string(),
            FastTravelPointDef {
                pos: OUTPOST,
                is_primary_entry: false,
                safe_radius_cm: 3_000.0,
                visual_asset: None,
            },
        )])
        .expect("one point");

        let mut r = realm()
            .with_enemies(one_enemy())
            .with_fast_travel_points(safe_point);
        let bounds = nexus_worldgen::AreaBounds {
            min_xy: [0.0, 0.0],
            max_xy: [20_000.0, 20_000.0],
            height: 0.0,
        };
        let recipe = nexus_worldgen::SpawnTableRecipe {
            tier_weights: vec![(1, 1.0)],
            grid_cell_size: 500.0,
            density: 1.0,
        };
        r.populate_npc_spawns(7, &bounds, &recipe)
            .expect("valid recipe and bounds");

        assert!(
            r.combat.instances().count() > 0,
            "the recipe should still spawn plenty of NPCs outside the safe zone"
        );
        for npc in r.combat.instances() {
            assert!(
                distance(npc.pos, OUTPOST) > 3_000.0,
                "no NPC should spawn inside the outpost's safe radius, got {:?}",
                npc.pos
            );
        }
    }

    #[test]
    fn populate_npc_spawns_rejects_a_bad_recipe() {
        let mut r = realm().with_enemies(one_enemy());
        let bounds = nexus_worldgen::AreaBounds {
            min_xy: [0.0, 0.0],
            max_xy: [100.0, 100.0],
            height: 0.0,
        };
        let bad = nexus_worldgen::SpawnTableRecipe {
            tier_weights: Vec::new(),
            grid_cell_size: 500.0,
            density: 0.5,
        };
        assert!(r.populate_npc_spawns(1, &bounds, &bad).is_err());
    }

    #[test]
    fn worldgen_def_loads_both_sections() {
        let json = r#"{
            "seed": 42,
            "ore": {
                "bounds": { "min": [0, 0, 0], "max": [2, 2, 0] },
                "recipes": [
                    { "ore_id": 7, "scale": 4.0, "octaves": 2, "noise_cutoff": -1.0, "richness_range": [0.5, 1.0] }
                ]
            },
            "npcs": {
                "bounds": { "min_xy": [0.0, 0.0], "max_xy": [2000.0, 2000.0], "height": 0.0 },
                "recipe": { "tier_weights": [[1, 1.0]], "grid_cell_size": 500.0, "density": 1.0 }
            }
        }"#;
        let def = WorldgenDef::from_json(json).expect("valid worldgen file");
        assert_eq!(def.seed, 42);
        let ore = def.ore.expect("ore section present");
        assert_eq!(ore.bounds.max, [2, 2, 0]);
        assert_eq!(ore.recipes.len(), 1);
        let npcs = def.npcs.expect("npcs section present");
        assert_eq!(npcs.bounds.max_xy, [2000.0, 2000.0]);
        assert_eq!(npcs.recipe.tier_weights, vec![(1, 1.0)]);
    }

    #[test]
    fn worldgen_def_with_neither_section_is_a_deliberate_no_op() {
        // Mirrors a realm with no --worldgen-file at all: a bare `{}` (or
        // one naming only a seed) is valid and generates nothing, not an
        // error — authoring content is optional, not required.
        let def = WorldgenDef::from_json("{}").expect("empty worldgen file is valid");
        assert_eq!(def, WorldgenDef::default());
        assert!(def.ore.is_none());
        assert!(def.npcs.is_none());
    }

    #[test]
    fn concourses_shipped_worldgen_file_parses_as_a_deliberate_no_op() {
        // Unlike Regolith's/Cinderreach's own shipped files, Concourse's
        // is deliberately empty beyond its seed — the social hub has no
        // ore to place and no hostile NPCs to spawn (this module's own
        // `WorldgenDef` doc comment explains why in full). This test
        // exists so a future edit can't silently slip real ore/npc/loot/
        // chest content into that file without a test noticing the
        // deliberate choice it would be overturning.
        let text = include_str!("../realms/Concourse.worldgen.json");
        let wg = WorldgenDef::from_json(text).expect("ships as valid JSON");
        assert_eq!(
            wg.seed, 1337,
            "matches Concourse.CreatorPlot's own zone seed"
        );
        assert!(wg.ore.is_none());
        assert!(wg.npcs.is_none());
        assert!(wg.loot_tables.is_empty());
        assert!(wg.chests.is_empty());
    }

    #[test]
    fn worldgen_def_rejects_malformed_json() {
        assert!(WorldgenDef::from_json("{ not json").is_err());
    }

    #[test]
    fn worldgen_def_feeds_straight_into_populate_ore_deposits_and_npc_spawns() {
        // End-to-end: a WorldgenDef loaded from JSON drives the exact same
        // chokepoints `nexus_server --worldgen-file` calls at startup.
        let json = r#"{
            "seed": 7,
            "ore": {
                "bounds": { "min": [0, 0, 0], "max": [1, 1, 0] },
                "recipes": [
                    { "ore_id": 7, "scale": 4.0, "octaves": 2, "noise_cutoff": -1.0, "richness_range": [0.5, 1.0] }
                ]
            },
            "npcs": {
                "bounds": { "min_xy": [0.0, 0.0], "max_xy": [2000.0, 2000.0], "height": 0.0 },
                "recipe": { "tier_weights": [[1, 1.0]], "grid_cell_size": 500.0, "density": 1.0 }
            }
        }"#;
        let def = WorldgenDef::from_json(json).expect("valid worldgen file");
        let mut r = realm()
            .with_ore_table(one_ore_table())
            .with_enemies(one_enemy());
        let ore = def.ore.expect("ore section present");
        let ore_n = r
            .populate_ore_deposits(def.seed, &ore.bounds, &ore.recipes)
            .expect("valid recipe and bounds");
        assert_eq!(ore_n, 4); // 2x2x1 cells, cutoff -1.0 covers every cell
        let npcs = def.npcs.expect("npcs section present");
        let npc_n = r
            .populate_npc_spawns(def.seed, &npcs.bounds, &npcs.recipe)
            .expect("valid recipe and bounds");
        assert!(npc_n > 0);
        assert_eq!(r.npc_instance_count(), npc_n);
    }

    /// `builtin_skill_tree` is the shipped global tree, not a test
    /// fixture — this confirms it actually parses/validates (PR #81) and
    /// has real content across every v1 tree the design doc names, not
    /// just one or two placeholder nodes.
    #[test]
    fn builtin_skill_tree_parses_and_covers_every_v1_tree() {
        let tree = builtin_skill_tree();
        assert_eq!(tree.len(), 36); // 4 trees x 3 tiers x 3 nodes
        for id in [1000u32, 1100, 1200, 1300] {
            assert!(
                tree.get(id).is_some(),
                "expected a tier-0 starter node at {id}"
            );
        }
        // A capstone from each design-doc category (design doc §2's
        // table): level-gated-free (1020), hybrid (1021), pure
        // currency-gated with no level requirement at all (1320).
        let level_gated_free = tree.get(1020).expect("node 1020 exists");
        assert_eq!(level_gated_free.shard_cost, None);
        assert!(level_gated_free.min_level.is_some());
        let hybrid = tree.get(1021).expect("node 1021 exists");
        assert!(hybrid.shard_cost.is_some() && hybrid.min_level.is_some());
        let currency_gated = tree.get(1320).expect("node 1320 exists");
        assert_eq!(currency_gated.min_level, None);
        assert!(currency_gated.shard_cost.is_some());
    }

    /// The architectural point of PR #81: there is exactly one skill
    /// tree, not a per-realm one — two `RealmState`s for two completely
    /// different realms, each independently loaded with
    /// `builtin_skill_tree()` (exactly as `main.rs`'s real startup path
    /// does for every `--realm`, unconditionally), must agree on every
    /// node. A starter node unlocks identically in both, and a node from
    /// one tree is equally absent from a bare, test-fixture realm that
    /// never installed the table at all — proving the two real realms'
    /// agreement isn't just "every table happens to accept any id."
    #[test]
    fn every_realm_loads_the_identical_global_skill_tree() {
        let mut regolith =
            RealmState::new(RealmDef::builtin("Regolith")).with_skill_tree(builtin_skill_tree());
        let mut concourse =
            RealmState::new(RealmDef::builtin("Concourse")).with_skill_tree(builtin_skill_tree());
        for (player, r) in [(1, &mut regolith), (2, &mut concourse)] {
            assert_eq!(
                r.handle(player, &Request::UnlockNode(1000)).0,
                Response::Ok,
                "the Combat tree's tier-0 starter node must unlock the same way in every realm"
            );
        }
        // A realm that never installed the global tree at all (a bare
        // fixture, same as every other content table's "empty by
        // default" precedent) has nothing to unlock — confirms the
        // agreement above is the tree's content, not a fluke of
        // `handle`'s error handling.
        let mut bare = realm();
        assert!(matches!(
            bare.handle(3, &Request::UnlockNode(1000)).0,
            Response::Refused { .. }
        ));
    }
}
#[cfg(test)]
mod sim_tests {
    use super::*;
    use nexus_net::InputFrame;

    const DT: f32 = 1.0 / 30.0;

    /// Regolith's zone and character on a 100 m floor with its top at z = 0.
    fn realm() -> RealmState {
        let world = CollisionWorld::from_json(
            r#"{"realm":"Regolith","shapes":[
            {"actor":"Floor","box":{"centre":[0,0,-1000],"half":[10000,10000,50]}}]}"#,
        )
        .unwrap();
        RealmState::new(RealmDef::builtin("Regolith")).with_collision(world)
    }

    /// A client running the same mover, as the game does.
    struct Client {
        id: PlayerId,
        sim: CharacterState,
        frames: Vec<InputFrame>,
        params: MoveParams,
    }

    impl Client {
        fn at(r: &mut RealmState, id: PlayerId, pos: [f32; 3]) -> Self {
            let state = MoveState {
                pos,
                flags: MOVE_AIRBORNE,
                ..Default::default()
            };
            let report = MoveReport {
                state,
                first_frame: 0,
                inputs: &[],
            };
            r.player_moved(id, &report).unwrap();
            Self {
                id,
                sim: character_from(&state),
                frames: Vec::new(),
                params: r.def().character,
            }
        }

        /// One frame of input, then a report carrying the last few frames.
        fn frame(
            &mut self,
            r: &mut RealmState,
            dir: [f32; 2],
            jump: bool,
            lie: f32,
        ) -> Result<Vec<Outgoing>, [f32; 3]> {
            r.tick(Duration::from_secs_f32(DT));
            let f = InputFrame::new(dir, DT, jump);
            let world = r.physics.as_ref().unwrap();
            let input = MoveInput {
                direction: f.direction(),
                jump,
                glide_held: false,
            };
            self.sim = nexus_physics::step(world, &self.params, &self.sim, &input, DT);
            self.frames.push(f);
            let first = self.frames.len().saturating_sub(4);
            let mut pos = self.sim.position;
            pos[0] += lie;
            let report = MoveReport {
                state: MoveState {
                    pos,
                    vel: self.sim.velocity,
                    yaw: 0.0,
                    flags: if self.sim.mode != MoveMode::Walking {
                        MOVE_AIRBORNE
                    } else {
                        0
                    },
                },
                first_frame: first as u32,
                inputs: &self.frames[first..],
            };
            let out = r.player_moved(self.id, &report);
            if let Err(state) = out {
                // The game takes on the server's state; so does this client.
                self.sim = character_from(&state);
                assert_eq!(self.sim, r.players[&self.id].sim);
            }
            out.map_err(|s| s.pos)
        }
    }

    #[test]
    fn an_honest_client_is_never_corrected() {
        let mut r = realm();
        // Dropped in mid-air over the zone; lands on the terrain, walks,
        // jumps, turns.
        let mut c = Client::at(&mut r, 1, [-1000.0, -1000.0, 300.0]);
        for i in 0..300 {
            let dir = if i < 150 { [1.0, 0.0] } else { [0.6, -0.8] };
            assert!(c.frame(&mut r, dir, i % 70 == 0, 0.0).is_ok(), "frame {i}");
        }
        assert_eq!(r.correction_count(), 0);
        let walked = distance(r.simulated_position(1).unwrap(), [-1000.0, -1000.0, 300.0]);
        assert!(walked > 1000.0, "{walked}");
        assert_eq!(r.simulated_position(1), Some(c.sim.position));
    }

    #[test]
    fn a_client_far_from_the_simulation_is_put_back() {
        let mut r = realm();
        let mut c = Client::at(&mut r, 1, [-1000.0, -1000.0, 300.0]);
        for _ in 0..60 {
            c.frame(&mut r, [1.0, 0.0], false, 0.0).unwrap();
        }
        // Small differences pass; a big one is corrected to the server's.
        assert!(c.frame(&mut r, [1.0, 0.0], false, 20.0).is_ok());
        let out = c.frame(&mut r, [1.0, 0.0], false, 200.0).map(|_| ());
        assert_eq!(out, Err(r.simulated_position(1).unwrap()));
        assert_eq!(r.correction_count(), 1);
        assert_eq!(r.position(1), r.simulated_position(1));
        // Then carries on without trouble.
        for _ in 0..30 {
            assert!(c.frame(&mut r, [1.0, 0.0], false, 0.0).is_ok());
        }
        assert_eq!(r.correction_count(), 1);
    }

    #[test]
    fn input_is_limited_to_the_time_that_passed() {
        let mut r = realm();
        let mut c = Client::at(&mut r, 1, [-1000.0, -1000.0, 300.0]);
        for _ in 0..60 {
            c.frame(&mut r, [0.0, 0.0], false, 0.0).unwrap();
        }
        let start = r.simulated_position(1).unwrap();
        // 64 frames of 0.1 s in one tick: 6.4 s of walking claimed.
        r.tick(Duration::from_secs_f32(DT));
        let frames = vec![InputFrame::new([1.0, 0.0], 0.1, false); MAX_INPUT_FRAMES_TEST];
        let report = MoveReport {
            state: MoveState {
                pos: [start[0] + 3000.0, start[1], start[2]],
                ..Default::default()
            },
            first_frame: 60,
            inputs: &frames,
        };
        assert!(r.player_moved(1, &report).is_err());
        let went = r.simulated_position(1).unwrap()[0] - start[0];
        assert!(went < 600.0 * (DT + 0.25 + 0.1), "{went}");
    }

    const MAX_INPUT_FRAMES_TEST: usize = nexus_net::MAX_INPUT_FRAMES;

    #[test]
    fn edits_reach_everyone_holding_the_zone_and_change_the_ground() {
        let mut r = realm();
        let mut c = Client::at(&mut r, 1, [0.0, 0.0, 300.0]);
        for _ in 0..60 {
            c.frame(&mut r, [0.0, 0.0], false, 0.0).unwrap();
        }
        let ground = r.simulated_position(1).unwrap()[2];
        bare_place(&mut r, 2, [0.0, 0.0, ground]);
        bare_place(&mut r, 3, [0.0, 0.0, ground]);
        // 2 holds the zone, 3 doesn't.
        let (ok, out) = r.handle(2, &Request::SyncZone("Regolith.DigSite".into()));
        assert_eq!(ok, Response::Ok);
        assert!(
            matches!(&out[0].notice, Notice::ZoneEdits { from: 0, edits, .. } if edits.is_empty())
        );

        // Dig a hole under player 1.
        let dig = TerrainEdit {
            zone: "Regolith.DigSite".into(),
            center: [3200.0, 3200.0, ground + 800.0 - 90.0],
            radius: 300.0,
            add: false,
        };
        let (ok, out) = r.handle(1, &Request::EditTerrain(dig.clone()));
        assert_eq!(ok, Response::Ok);
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].to, vec![1, 2]);
        assert_eq!(
            out[0].notice,
            Notice::TerrainEdited {
                index: 0,
                edit: dig.clone()
            }
        );
        assert_eq!(r.edit_count("Regolith.DigSite"), Some(1));
        // Too soon after the last.
        assert!(matches!(
            r.handle(1, &Request::EditTerrain(dig.clone())).0,
            Response::Refused { .. }
        ));
        // The ground has gone: player 1 falls.
        for _ in 0..30 {
            c.frame(&mut r, [0.0, 0.0], false, 0.0).unwrap();
        }
        assert!(r.simulated_position(1).unwrap()[2] < ground - 100.0);
        assert_eq!(r.correction_count(), 0);

        // A late joiner gets the log.
        let (_, out) = r.handle(3, &Request::SyncZone("Regolith.DigSite".into()));
        assert!(
            matches!(&out[0].notice, Notice::ZoneEdits { from: 0, edits, .. } if edits.len() == 1)
        );
    }

    fn bare_place(r: &mut RealmState, p: PlayerId, pos: [f32; 3]) {
        let report = MoveReport {
            state: MoveState {
                pos,
                ..Default::default()
            },
            first_frame: 0,
            inputs: &[],
        };
        r.player_moved(p, &report).unwrap();
    }

    #[test]
    fn edits_out_of_bounds_or_reach_are_refused() {
        let mut r = realm();
        bare_place(&mut r, 1, [0.0, 0.0, 100.0]);
        let edit = |center, radius| {
            Request::EditTerrain(TerrainEdit {
                zone: "Regolith.DigSite".into(),
                center,
                radius,
                add: true,
            })
        };
        let refused = |r: &mut RealmState, req: &Request| {
            matches!(r.handle(1, req).0, Response::Refused { .. })
        };
        assert!(
            refused(&mut r, &edit([100.0, 100.0, 800.0], 150.0)),
            "out of reach"
        );
        assert!(
            refused(&mut r, &edit([3200.0, 3200.0, 5000.0], 150.0)),
            "outside the zone"
        );
        assert!(
            refused(&mut r, &edit([3200.0, 3200.0, 800.0], 5000.0)),
            "too big"
        );
        assert!(refused(&mut r, &edit([f32::NAN, 0.0, 0.0], 150.0)));
        assert!(refused(
            &mut r,
            &Request::SyncZone("Concourse.CreatorPlot".into())
        ));
        // Someone the server hasn't placed can't edit.
        assert!(matches!(
            r.handle(9, &edit([3200.0, 3200.0, 800.0], 150.0)).0,
            Response::Refused { .. }
        ));
        assert_eq!(r.edit_count("Regolith.DigSite"), Some(0));
    }

    #[test]
    fn long_logs_are_sent_in_parts() {
        let mut r = realm();
        bare_place(&mut r, 1, [0.0, 0.0, 100.0]);
        for i in 0..(ZONE_EDITS_PER_NOTICE + 5) {
            r.tick(Duration::from_millis(60));
            let x = 2000.0 + (i % 40) as f32 * 60.0;
            let y = 2000.0 + (i / 40) as f32 * 60.0;
            let req = Request::EditTerrain(TerrainEdit {
                zone: "Regolith.DigSite".into(),
                center: [x, y, 1200.0 - (i % 3) as f32 * 100.0],
                radius: 100.0,
                add: i % 2 == 0,
            });
            r.handle(1, &req);
        }
        let n = r.edit_count("Regolith.DigSite").unwrap();
        assert!(n > ZONE_EDITS_PER_NOTICE, "{n}");
        let (_, out) = r.handle(1, &Request::SyncZone("Regolith.DigSite".into()));
        let parts: Vec<_> = out
            .iter()
            .map(|o| match &o.notice {
                Notice::ZoneEdits { from, edits, .. } => (*from as usize, edits.len()),
                other => panic!("{other:?}"),
            })
            .collect();
        assert_eq!(
            parts,
            vec![
                (0, ZONE_EDITS_PER_NOTICE),
                (ZONE_EDITS_PER_NOTICE, n - ZONE_EDITS_PER_NOTICE)
            ]
        );
    }

    #[test]
    fn edits_are_saved_and_loaded() {
        let dir = std::env::temp_dir().join(format!("nexus_server_realm_{}", std::process::id()));
        std::fs::remove_dir_all(&dir).ok();
        let mut r = realm().with_data_dir(&dir);
        bare_place(&mut r, 1, [0.0, 0.0, 100.0]);
        let dig = TerrainEdit {
            zone: "Regolith.DigSite".into(),
            center: [3200.0, 3200.0, 800.0],
            radius: 300.0,
            add: false,
        };
        assert_eq!(r.handle(1, &Request::EditTerrain(dig)).0, Response::Ok);
        assert!(r.save().is_empty());
        let again = realm().with_data_dir(&dir);
        assert_eq!(again.edit_count("Regolith.DigSite"), Some(1));
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn bots_stand_on_the_ground() {
        let mut r = realm().with_bots(2, [0.0, 0.0, 0.0]);
        for _ in 0..90 {
            r.tick(Duration::from_secs_f32(DT));
        }
        let a = r.position(FIRST_BOT_ID).unwrap();
        for _ in 0..30 {
            r.tick(Duration::from_secs_f32(DT));
        }
        let b = r.position(FIRST_BOT_ID).unwrap();
        let p = r.players[&FIRST_BOT_ID];
        assert_eq!(p.sim.mode, MoveMode::Walking, "{a:?}");
        let pace = distance(a, b);
        assert!((200.0..=320.0).contains(&pace), "{pace}");
    }

    #[test]
    fn both_launch_realms_build() {
        for realm in ["Regolith", "Concourse"] {
            let def = RealmDef::builtin(realm);
            assert_eq!(def.zones.len(), 1, "{realm}");
            let r = RealmState::new(def).with_collision(builtin_collision(realm).unwrap());
            assert!(r.simulates());
            assert_eq!(r.zones.len(), 1);
        }
        assert_eq!(RealmDef::builtin("Regolith").zones[0].seed, 1969);
        assert_eq!(RealmDef::builtin("Regolith").character.gravity_z, -166.6);
    }
}
