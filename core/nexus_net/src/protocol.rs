//! Messages between game clients and realm servers, and how they are framed.
//!
//! Every message is bitcode-encoded (ADR-008). A request carries a client
//! chosen [`RequestId`] so the client can match the response; the request's
//! own variant says which system handles it, so one send path serves every
//! system.

use bitcode::{Decode, Encode};

/// Bumped whenever a message changes shape. Part of [`PROTOCOL_ID`], so a
/// client and server built from different protocol versions refuse each
/// other at the handshake instead of misreading messages.
pub const PROTOCOL_VERSION: u64 = 22;

/// netcode protocol id: "NXDM" and the protocol version.
pub const PROTOCOL_ID: u64 = 0x4E58_444D_0000_0000 | PROTOCOL_VERSION;

/// Requests, responses and notices: reliable and ordered.
pub const CHANNEL_RELIABLE: u8 = 0;
/// Moves and snapshots, where a late packet is simply dropped
/// (unreliable).
pub const CHANNEL_SNAPSHOTS: u8 = 2;

/// A player, as named by their connect ticket.
pub type PlayerId = u64;

/// A skill-tree node id (`nexus_progression::NodeId`, kept as a plain
/// `u32` here rather than a dependency on that crate — same reasoning
/// `nexus_quests::QuestId` gives for staying leaf-crate-local).
pub type NodeId = u32;

/// A quest id (`nexus_quests::QuestId`), likewise kept local rather than
/// pulling that crate into the wire layer.
pub type QuestId = u32;

/// An NPC table entry's id (`nexus_combat::EnemyId`), likewise kept local.
pub type EnemyId = u32;

/// One spawned NPC's id (`nexus_combat::NpcInstanceId`), likewise kept
/// local.
pub type NpcInstanceId = u64;

/// A hit's damage type (`nexus_equipment::DamageType`, as seen through
/// `nexus_combat`), mirrored here rather than depending on either crate
/// from the wire layer — a plain enum, not a newtype, because resist
/// lookup needs to match on which kind of damage this is, not just carry
/// an opaque id.
#[derive(Encode, Decode, Clone, Copy, Debug, PartialEq, Eq)]
pub enum DamageType {
    Slash,
    Pierce,
    Blunt,
    Fire,
    Frost,
    Shock,
    Arcane,
    Radiation,
    /// Ignores armor entirely — resolves to zero resist whatever the
    /// target wears.
    True,
}

/// A container id (`nexus_inventory::ContainerId`), likewise kept local
/// rather than pulling that crate into the wire layer. Identifies a
/// player's own bag (never sent — the server always resolves "your bag"
/// from the sender) or a world-loot drop (sent, since a client has to
/// name which drop it's picking up).
pub type ContainerId = u64;

/// An item instance id (`nexus_inventory::ItemInstanceId`), likewise
/// kept local. Opaque here, same as in `nexus_inventory` itself: no
/// itemization catalog exists yet to look anything up in (ADR-023).
pub type ItemInstanceId = u64;

/// A party id (`nexus_social::PartyId`), likewise kept local rather than
/// pulling that crate into the wire layer. Never sent for "my own
/// party" (the server always resolves that from the sender), only in
/// [`Response::PartyCreated`] and party notices.
pub type PartyId = u64;

/// A guild id (`nexus_social::GuildId`), likewise kept local rather than
/// pulling that crate into the wire layer. Always sent explicitly, unlike
/// a party id — a player can belong to only one party at a time (so "my
/// party" is resolvable from the sender alone), but guild membership
/// isn't tracked that way server-side, and a player could in principle
/// act for a guild they're not mid-session "in."
pub type GuildId = u64;

/// A guild member's authorization tier (`nexus_social::GuildRank`),
/// mirrored here rather than depending on that crate from the wire
/// layer — same reasoning as [`DamageType`]. Ordering matters (a rank
/// change needs to compare tiers), so this stays a plain enum rather
/// than an opaque id.
#[derive(Encode, Decode, Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum GuildRank {
    Member,
    Officer,
    Leader,
}

/// How a party's loot-attribution decision is made
/// (`nexus_social::LootRule`), mirrored here rather than depending on
/// that crate from the wire layer — same reasoning as [`GuildRank`].
#[derive(Encode, Decode, Clone, Copy, Debug, PartialEq, Eq)]
pub enum LootRule {
    FreeForAll,
    RoundRobin,
    LeaderDecides,
}

/// Day or night, a realm's light-cycle phase — `verdance-realm-system.md`
/// §5. A wire-level mirror of `nexus_server`'s own `harvest::LightPhase`,
/// translated at the `nexus_server` boundary, same reasoning as
/// [`LootRule`]/[`ClaimOwner`]: this crate has no dependency on
/// `nexus_server`, so the wire type can't just be that crate's own.
#[derive(Encode, Decode, Clone, Copy, Debug, PartialEq, Eq)]
pub enum LightPhase {
    Day,
    Night,
}

/// Chosen by the client, unique per connection; echoed in the response.
pub type RequestId = u32;

/// A claim cell: one octree node at the claim depth of a sandbox zone,
/// named by the zone's persistence id ("Regolith.DigSite") and its integer
/// cell coordinates within the zone.
#[derive(Encode, Decode, Clone, Debug, PartialEq, Eq, Hash)]
pub struct CellRef {
    pub zone: String,
    pub cell: [i32; 3],
}

/// What a client asks the realm server to do.
#[derive(Encode, Decode, Clone, Debug, PartialEq)]
pub enum Request {
    /// Stake a claim on a cell for yourself. Costs Shards (`nexus_economy`,
    /// `nexus_claims` ADR-025); refused as [`Response::Refused`] if the
    /// player can't afford it.
    ClaimCell(CellRef),
    /// Stake a claim on a cell for a party or guild instead of
    /// yourself — same cost and refusal conditions as [`Request::ClaimCell`],
    /// paid from the sender's own wallet either way (`nexus_claims`
    /// keeps "owner" and "payer" separate on purpose: a claim can be
    /// shared, but Shard cost is always an individual spend). Refused
    /// if the sender isn't a member of the named party or guild.
    ClaimCellFor { cell: CellRef, group: ClaimGroup },
    /// Sets how this player looks to others: an avatar appearance block,
    /// at most [`MAX_LOOK_BYTES`]. The server doesn't read it; the game
    /// encodes and decodes it (ADR-011).
    SetLook(Vec<u8>),
    /// Dig or build in a sandbox zone (ADR-012). The server applies it in
    /// its order and tells everyone in the realm with
    /// [`Notice::TerrainEdited`], the sender included; clients change their
    /// terrain only when that arrives.
    EditTerrain(TerrainEdit),
    /// Send me a sandbox zone's whole edit log ([`Notice::ZoneEdits`]), so
    /// my copy of the zone matches the server's.
    SyncZone(String),
    /// My current Shard balance ([`Response::Balance`], ADR-017).
    GetBalance,
    /// Unlocks a skill-tree node, spending skill points and (if the node
    /// has one) Shards (`nexus_progression`, ADR-018). Refused as
    /// [`Response::Refused`] if a prerequisite, level, skill-point or
    /// Shard check fails.
    UnlockNode(NodeId),
    /// Starts a quest (`nexus_quests`, ADR-019). Refused as
    /// [`Response::Refused`] if it's already active/completed/on
    /// cooldown, a prerequisite or level gate isn't met, or it's scoped
    /// to a different realm than this one.
    AcceptQuest(QuestId),
    /// Turns in a quest whose objectives are all complete, settling its
    /// XP, Shard reward and any level-up in one call
    /// ([`Response::QuestTurnedIn`]). Refused if the quest isn't active
    /// for this player or its objectives aren't finished yet.
    TurnInQuest(QuestId),
    /// Resolves a hit against a spawned NPC instance (`nexus_combat`,
    /// ADR-020): mitigates `damage` through the target's armor, subtracts
    /// health, and — if lethal — settles the kill's XP and quest
    /// progress, answered as [`Response::HitResolved`]. The attacker's
    /// position is the server's own last-accepted position for this
    /// player, never anything carried in this request — same reasoning
    /// [`Request::EditTerrain`] reads the player's position from the
    /// realm rather than trusting a client-supplied one — and the
    /// target's position likewise comes from the server's own NPC
    /// instance, not this request.
    ///
    /// `damage`/`range_cm`/`damage_type` describe the weapon's hit,
    /// taken from the client as-is: there is no `EquipmentComponent`
    /// store yet (`nexus_equipment`, ADR-021) for the server to resolve
    /// a player's actually-equipped weapon stats itself, so this is a
    /// trust-the-client placeholder, same as `HitContext`'s own doc
    /// comment already flags for hit validation in general. Replacing it
    /// with the server's own resolved weapon stats is a data-source swap
    /// once that store exists, not a reshape of this request.
    ResolveHit {
        target: NpcInstanceId,
        damage: f32,
        range_cm: f32,
        damage_type: DamageType,
    },
    /// Reorders two slots within the sender's own bag (`nexus_inventory`,
    /// ADR-023). Refused if `from_slot` is empty or `to_slot` is already
    /// occupied — merging a stack onto an occupied slot is
    /// `DepositToBank`/`WithdrawFromBank`'s job, not a same-container
    /// move's.
    MoveItem { from_slot: u16, to_slot: u16 },
    /// Claims a world-loot drop into a slot in the sender's own bag.
    /// Refused if `drop` isn't a known drop, is too far from the
    /// sender's own (server-known) position to reach, or `destination_slot`
    /// is already occupied.
    PickupItem {
        drop: ContainerId,
        destination_slot: u16,
    },
    /// Drops the item in bag slot `slot` onto the ground at the sender's
    /// own (server-known) position, answered as
    /// [`Response::ItemDropped`] and announced to nearby players as
    /// [`Notice::WorldItemDropped`]. Refused if `slot` is empty.
    DropItem { slot: u16 },
    /// Moves the item in the sender's own bag slot `from_slot` into their
    /// own bank slot `to_slot` (`nexus_inventory::request_transfer_item`,
    /// ADR-023) — the bag↔bank half `MoveItem`'s own doc comment named as
    /// not yet exposed. Answered as [`Response::Ok`]. Refused if
    /// `from_slot` is empty, or `to_slot` is occupied by a stack that
    /// doesn't merge with it (same refusal shape as `MoveItem`). Creates
    /// the sender's bank, at a flat placeholder capacity, the first time
    /// either this or `WithdrawFromBank` is used.
    DepositToBank { from_slot: u16, to_slot: u16 },
    /// The reverse of [`Request::DepositToBank`]: bank slot `from_slot`
    /// into bag slot `to_slot`.
    WithdrawFromBank { from_slot: u16, to_slot: u16 },
    /// Creates a new party with the sender as its sole member and
    /// leader (`nexus_social`, ADR-024), answered as
    /// [`Response::PartyCreated`]. Refused if the sender is already in
    /// a party.
    CreateParty,
    /// Invites `target` into the sender's own current party. Refused if
    /// the sender isn't in a party, `target` is already in one, or the
    /// party is already at its member cap. Announced to the party's
    /// members (the new member included) as [`Notice::PartyJoined`].
    InviteToParty { target: PlayerId },
    /// Leaves the sender's own current party. If this drops membership
    /// to one, the party disbands too (`nexus_social`'s own rule, not a
    /// second request). Announced to any members left behind as
    /// [`Notice::PartyLeft`]. Refused if the sender isn't in a party.
    LeaveParty,
    /// Extends a claim's paid-through epoch by a server-chosen period,
    /// spending a server-chosen Shard cost (`nexus_claims`, ADR-025),
    /// answered as [`Response::UpkeepPaid`]. Refused if the cell isn't
    /// in a known zone, or isn't currently claimed. Any player may pay
    /// a claim's upkeep, not only its owner — `nexus_claims` itself
    /// doesn't gate this chokepoint on ownership.
    PayClaimUpkeep(CellRef),
    /// Voluntarily gives up a claim, answered as [`Response::Ok`] and
    /// announced to nearby players as [`Notice::ClaimReleased`].
    /// Refused if the cell isn't in a known zone, isn't currently
    /// claimed, or the sender isn't a member of its owning player,
    /// party or guild.
    ReleaseClaim(CellRef),
    /// Founds a new guild named `name` with the sender as its sole
    /// member and `Leader` (`nexus_social`, ADR-024), spending a
    /// server-chosen Shard charter cost, answered as
    /// [`Response::GuildCreated`]. Refused if the sender can't afford
    /// the charter.
    CreateGuild { name: String },
    /// Adds `target` to `guild` as a plain `Member` — there is no
    /// separate accept step, same as `InviteToParty`. Refused unless
    /// the sender is at least `Officer` in `guild`, or if `target` is
    /// already a member. Announced to the whole guild (the new member
    /// included) as [`Notice::GuildMemberJoined`].
    InviteToGuild { guild: GuildId, target: PlayerId },
    /// Removes `target` from `guild`. Refused unless the sender is at
    /// least `Officer`, or if `target` isn't a member. Announced to
    /// `target` and the guild's remaining members as
    /// [`Notice::GuildMemberLeft`].
    KickFromGuild { guild: GuildId, target: PlayerId },
    /// Sets `target`'s rank in `guild` to `new_rank`. Refused unless the
    /// sender holds at least the stricter of `target`'s current rank and
    /// `new_rank` (and at least `Officer` regardless) — so demoting an
    /// Officer, or promoting to Officer or above, always needs a
    /// Leader. Announced to the whole guild as
    /// [`Notice::GuildRankChanged`].
    ChangeGuildRank {
        guild: GuildId,
        target: PlayerId,
        new_rank: GuildRank,
    },
    /// Sets the sender's own current party's loot-attribution rule
    /// (`nexus_social`, §2/§5), answered as [`Response::Ok`]. Refused
    /// unless the sender is that party's leader, or if the sender
    /// isn't in a party at all. Announced to the whole party as
    /// [`Notice::PartyLootRuleChanged`].
    SetPartyLootRule { rule: LootRule },
    /// Opens a placed chest, rolling its loot table the same way a kill
    /// does (`nexus_server::chest`/`nexus_server::loot`), answered as
    /// [`Response::Ok`] either way (a roll that drops nothing is still
    /// a successful open, same as a kill against an empty table).
    /// Whatever it drops is announced as
    /// [`Notice::WorldItemDropped`], same notice a kill or `DropItem`
    /// produces; the chest itself is announced emptied to nearby
    /// players as [`Notice::ChestOpened`], whether or not anything
    /// dropped. Refused if `chest_id` doesn't name a known chest, the
    /// chest was already opened (a chest opens once, ever — no respawn
    /// timer exists), or the sender is too far from its placed
    /// position to reach it.
    OpenChest(String),
    /// Harvests a placed flora node or creature named `target_id`
    /// (`gathering-harvesting-system.md` §3), rolling its loot table the
    /// same way a kill or a chest does (`nexus_server::harvest`/
    /// `nexus_server::loot`), answered as [`Response::Ok`] either way (a
    /// roll that drops nothing is still a successful harvest, same as
    /// `OpenChest` against an empty table). Whatever it drops is
    /// announced as [`Notice::WorldItemDropped`]; the target itself is
    /// announced depleted to nearby players as
    /// [`Notice::TargetHarvested`], whether or not anything dropped.
    /// Refused if `target_id` doesn't name a known harvest instance, it
    /// hasn't respawned since its last harvest yet, or the sender is too
    /// far from its placed position to reach it.
    HarvestTarget(String),
    /// Marks a named fast-travel point in the sender's realm as
    /// discovered (`nexus_server::fast_travel`, ADR-035), answered as
    /// [`Response::Ok`]. Refused if the name isn't a known point in this
    /// realm, or the sender is too far from its placed position to
    /// reach it. Already-discovered is **not** a refusal (unlike
    /// [`Request::OpenChest`]'s one-shot chest) — re-discovering a point
    /// you already know about is simply a no-op success, since there's
    /// no scarce resource a second discovery would double-spend.
    DiscoverFastTravelPoint(String),
    /// Travels the sender instantly to a named fast-travel point in
    /// their own realm, answered as [`Response::FastTraveled`] with
    /// their new position (so the client can place them there without
    /// waiting on a snapshot). Refused if the name isn't a known point
    /// in this realm, or — unless that point is the realm's primary
    /// entry, always a valid destination — the sender hasn't
    /// discovered it yet via [`Request::DiscoverFastTravelPoint`].
    FastTravelTo(String),
    /// The sender was hurt by something only their own client simulates
    /// (a lava burn, an eruption's bomb): `amount` health, taken off the
    /// server's count (ADR-039). Always answered [`Response::Ok`]; a
    /// negative, non-finite or absurd amount is ignored, since a client
    /// can only ever hurt itself this way.
    HarmSelf { amount: f32 },
}

/// One sphere edit to a sandbox zone, named by its persistence id
/// ("Regolith.DigSite"). `center` is relative to the zone's minimum corner,
/// in cm, as the zone's own edit log stores it.
#[derive(Encode, Decode, Clone, Debug, PartialEq)]
pub struct TerrainEdit {
    pub zone: String,
    pub center: [f32; 3],
    pub radius: f32,
    /// Build (true) or dig (false).
    pub add: bool,
}

/// An edit in a zone's log, without the zone's name.
#[derive(Encode, Decode, Clone, Copy, Debug, PartialEq)]
pub struct ZoneEdit {
    pub center: [f32; 3],
    pub radius: f32,
    pub add: bool,
}

/// Most edits one [`Notice::ZoneEdits`] carries; longer logs come in parts.
pub const ZONE_EDITS_PER_NOTICE: usize = 1024;

/// The largest appearance block a player may set.
pub const MAX_LOOK_BYTES: usize = 256;

/// Names an appearance block in snapshots, so clients fetch each look once
/// and cache it (FNV-1a, 64-bit; never 0, which means "no look").
pub fn look_hash(block: &[u8]) -> u64 {
    let h = block.iter().fold(0xcbf2_9ce4_8422_2325u64, |h, b| {
        (h ^ u64::from(*b)).wrapping_mul(0x0100_0000_01b3)
    });
    h.max(1)
}

/// The realm server's answer to a [`Request`].
#[derive(Encode, Decode, Clone, Debug, PartialEq)]
pub enum Response {
    ClaimCell(ClaimOutcome),
    /// Done, nothing more to say (SetLook).
    Ok,
    /// The request was well-formed but this server can't serve it
    /// (e.g. no such zone in this realm, or not enough Shards for a
    /// ClaimCell stake).
    Refused {
        reason: String,
    },
    /// Answers GetBalance: this player's current Shard balance.
    Balance(u64),
    /// Answers TurnInQuest: the XP and Shards it paid out, and how many
    /// levels that XP crossed (0 if none).
    QuestTurnedIn {
        xp: u64,
        shards: Option<u64>,
        levels_gained: u32,
    },
    /// Answers ResolveHit: the damage actually dealt (after armor
    /// mitigation) and the target's remaining health, plus what the kill
    /// paid out if this hit was lethal.
    HitResolved {
        damage_dealt: f32,
        target_health_remaining: f32,
        kill: Option<KillOutcome>,
    },
    /// Answers PickupItem: what was actually picked up (so the client
    /// can render it without waiting on anything else).
    ItemPickedUp {
        item_instance_id: ItemInstanceId,
        stack_count: u32,
    },
    /// Answers DropItem: the id of the new world-loot container, so the
    /// dropper can refer back to their own drop (e.g. to cancel showing
    /// a "pick it back up" prompt once it despawns).
    ItemDropped {
        drop: ContainerId,
    },
    /// Answers CreateParty: the new party's id.
    PartyCreated {
        party: PartyId,
    },
    /// Answers PayClaimUpkeep: the claim's new paid-through epoch.
    UpkeepPaid {
        paid_through_epoch: u64,
    },
    /// Answers CreateGuild: the new guild's id.
    GuildCreated {
        guild: GuildId,
    },
    /// Answers FastTravelTo: where the sender now is, so the client can
    /// place them there without waiting on a snapshot.
    FastTraveled {
        pos: [f32; 3],
    },
}

/// What a lethal [`Request::ResolveHit`] paid out — mirrors
/// `nexus_combat::KillReceipt` without its `target` field (the request
/// already named the target, so the response doesn't repeat it).
#[derive(Encode, Decode, Clone, Debug, PartialEq)]
pub struct KillOutcome {
    pub enemy_id: EnemyId,
    pub xp_awarded: u64,
    pub levels_gained: u32,
    pub loot_table_id: String,
    /// Who the loot roll should actually go to — `nexus_social`'s
    /// `loot_attribution_target` decision, reusing [`ClaimOwner`]'s
    /// shape rather than a new type for the same "player, party, or
    /// guild" concept. Solo kills (no party, or a `FreeForAll` party)
    /// are always `ClaimOwner::Player(the attacker)`.
    pub loot_owner: ClaimOwner,
}

#[derive(Encode, Decode, Clone, Copy, Debug, PartialEq, Eq)]
pub enum ClaimOutcome {
    Granted,
    /// This exact owner — the player themselves, or the party/guild a
    /// `ClaimCellFor` named — already holds this cell.
    AlreadyYours,
    /// Somebody else holds it.
    ClaimedByOther {
        owner: ClaimOwner,
    },
}

/// Who holds a claim cell (`nexus_social::GroupRef`, mirrored here
/// rather than depending on that crate from the wire layer — same
/// reasoning as [`GuildRank`]). Unlike [`ClaimGroup`], this can name a
/// lone player: an individual `ClaimCell` stake is still the common
/// case, and the response/notice need to report it either way.
#[derive(Encode, Decode, Clone, Copy, Debug, PartialEq, Eq)]
pub enum ClaimOwner {
    Player(PlayerId),
    Party(PartyId),
    Guild(GuildId),
}

/// Who to stake a claim for, from [`Request::ClaimCellFor`] — like
/// [`ClaimOwner`] minus `Player`: staking for yourself is plain
/// `Request::ClaimCell`, which needs no owner argument at all.
#[derive(Encode, Decode, Clone, Copy, Debug, PartialEq, Eq)]
pub enum ClaimGroup {
    Party(PartyId),
    Guild(GuildId),
}

/// Something that changed in the realm, pushed to the clients that need it.
#[derive(Encode, Decode, Clone, Debug, PartialEq)]
pub enum Notice {
    CellClaimed {
        cell: CellRef,
        owner: ClaimOwner,
    },
    /// The appearance block a snapshot's `look` hash names. Sent to each
    /// player once per hash, before or with the first snapshot that uses it.
    Look {
        hash: u64,
        block: Vec<u8>,
    },
    /// The server applied a terrain edit; it is edit number `index` (from
    /// 0) of the zone's log.
    TerrainEdited {
        index: u32,
        edit: TerrainEdit,
    },
    /// Part of a zone's edit log, from edit number `from`. `from == 0`
    /// starts over: rebuild the zone's terrain, then apply these.
    ZoneEdits {
        zone: String,
        from: u32,
        edits: Vec<ZoneEdit>,
    },
    /// An NPC instance died, sent to everyone near enough to have seen
    /// it (same audience reasoning as [`Notice::CellClaimed`]) — a
    /// non-lethal hit isn't broadcast: NPC health isn't synced to
    /// observers yet (no snapshot entry for NPCs), only a kill's final
    /// despawn.
    NpcKilled {
        instance: NpcInstanceId,
        enemy_id: EnemyId,
    },
    /// A world-loot drop appeared at `pos` (`DropItem`, a kill's loot
    /// roll, or a chest's), sent to everyone near enough to see it.
    WorldItemDropped {
        drop: ContainerId,
        item_instance_id: ItemInstanceId,
        stack_count: u32,
        pos: [f32; 3],
    },
    /// A world-loot drop is gone (picked up), sent to everyone who could
    /// have seen it, so their client despawns it even if they weren't
    /// the one who picked it up.
    WorldItemRemoved {
        drop: ContainerId,
    },
    /// `player` joined `party` (via `InviteToParty`), sent to every
    /// member of that party, the new member included.
    PartyJoined {
        party: PartyId,
        player: PlayerId,
    },
    /// `player` left `party` (via `LeaveParty`), sent to whichever
    /// members are left; not sent at all if the party disbanded (no one
    /// left to tell — the leaver already has their own response).
    PartyLeft {
        party: PartyId,
        player: PlayerId,
    },
    /// A claim was voluntarily released (`ReleaseClaim`), sent to
    /// everyone near enough to have seen it claimed, so their client
    /// shows the cell as free again.
    ClaimReleased {
        cell: CellRef,
    },
    /// `player` joined `guild` (via `InviteToGuild`), sent to every
    /// member of that guild, the new member included.
    GuildMemberJoined {
        guild: GuildId,
        player: PlayerId,
    },
    /// `player` left `guild` (via `KickFromGuild`), sent to `player`
    /// themselves and to whichever members remain.
    GuildMemberLeft {
        guild: GuildId,
        player: PlayerId,
    },
    /// `player`'s rank in `guild` changed to `rank` (via
    /// `ChangeGuildRank`), sent to every member of that guild.
    GuildRankChanged {
        guild: GuildId,
        player: PlayerId,
        rank: GuildRank,
    },
    /// `party`'s loot-attribution rule changed to `rule` (via
    /// `SetPartyLootRule`), sent to every member of that party.
    PartyLootRuleChanged {
        party: PartyId,
        rule: LootRule,
    },
    /// `chest_id` was opened (via `OpenChest`), sent to everyone near
    /// enough to have seen it, so their client shows it emptied —
    /// whether or not the open actually dropped anything (a separate
    /// [`Notice::WorldItemDropped`] carries that, if there was one).
    ChestOpened {
        chest_id: String,
    },
    /// `target_id` was harvested (via `HarvestTarget`), sent to everyone
    /// near enough to have seen it, so their client shows it
    /// depleted/fled — whether or not the harvest actually dropped
    /// anything (a separate [`Notice::WorldItemDropped`] carries that,
    /// if there was one). Same "announced emptied regardless" shape as
    /// [`Notice::ChestOpened`].
    TargetHarvested {
        target_id: String,
    },
    /// This realm's light-cycle phase changed — `verdance-realm-system.md`
    /// §5. Broadcast realm-wide (cheap: it fires at most twice per
    /// `day_length_epochs`, never per-tick), purely presentational —
    /// which targets are actually harvestable in the new phase is still
    /// resolved authoritatively per-`HarvestTarget` request, never
    /// something a client computes or declares for itself.
    LightPhaseChanged {
        phase: LightPhase,
    },
    /// An NPC instance detected `target` and aggroed onto them
    /// (`stealth-detection-system.md` §5's `resolve_detection_check`,
    /// via `nexus_server`'s wiring at ADR-029), sent to everyone near
    /// enough to have seen it — same audience reasoning as
    /// [`Notice::NpcKilled`]. Purely presentational: the server's own
    /// per-instance aggro bookkeeping is already authoritative the
    /// moment it decides this, the same way `ResolveHit`'s damage
    /// resolution is authoritative before any notice goes out.
    NpcAggroed {
        instance: NpcInstanceId,
        enemy_id: EnemyId,
        target: PlayerId,
    },
    /// The opposite of [`Notice::NpcAggroed`]: the instance lost its
    /// target (moved out of detection range — ADR-029's current
    /// limitation: only re-checked when the target player moves, not on
    /// every tick or every other nearby player's move) and returned to
    /// its idle/patrol state. Sent to the same audience.
    NpcLostAggro {
        instance: NpcInstanceId,
        enemy_id: EnemyId,
    },
    /// An NPC struck `target` for `damage` health (ADR-039), sent to
    /// everyone near it so they can play the attack. The target also gets
    /// a [`Notice::PlayerHealth`] with the result.
    NpcAttacked {
        instance: NpcInstanceId,
        enemy_id: EnemyId,
        target: PlayerId,
        damage: f32,
    },
    /// The recipient's own health, as the server counts it (ADR-039): sent
    /// when they arrive and whenever it changes (hits at once, healing a
    /// few times a second).
    PlayerHealth { health: f32, max_health: f32 },
    /// The recipient's health ran out: their client puts them back where
    /// they came in, and the server takes their next move as where they
    /// now are. Health is already full again.
    PlayerFell,
}

/// [`MoveState::flags`]: the character is in the air (jumping or falling).
pub const MOVE_AIRBORNE: u8 = 1;

/// Where a player's character is and how it's moving: what a client
/// reports for its own player, and what snapshots carry for the others.
#[derive(Encode, Decode, Clone, Copy, Debug, Default, PartialEq)]
pub struct MoveState {
    /// World position, cm.
    pub pos: [f32; 3],
    /// Velocity, cm/s (drives remote players' animation).
    pub vel: [f32; 3],
    /// Facing, degrees.
    pub yaw: f32,
    /// `MOVE_*` bits.
    pub flags: u8,
}

/// One frame of the player's input, for the server to move their
/// character with (ADR-012): the direction they asked to move in, how long
/// the frame was, and whether jump was pressed.
#[derive(Encode, Decode, Clone, Copy, Debug, Default, PartialEq)]
pub struct InputFrame {
    /// World XY, length up to 1, in 1/32767ths.
    pub dir: [i16; 2],
    /// Seconds.
    pub dt: f32,
    pub jump: bool,
}

impl InputFrame {
    pub fn new(dir: [f32; 2], dt: f32, jump: bool) -> Self {
        let q = |v: f32| (v.clamp(-1.0, 1.0) * 32767.0).round() as i16;
        Self {
            dir: [q(dir[0]), q(dir[1])],
            dt,
            jump,
        }
    }

    pub fn direction(&self) -> [f32; 2] {
        self.dir.map(|v| f32::from(v) / 32767.0)
    }
}

/// Most input frames one move carries.
pub const MAX_INPUT_FRAMES: usize = 64;

/// One other player in a [`ServerMessage::Snapshot`].
#[derive(Encode, Decode, Clone, Copy, Debug, PartialEq)]
pub struct PlayerSnapshot {
    pub player: PlayerId,
    pub state: MoveState,
    /// Their [`look_hash`], or 0 if they haven't set a look.
    pub look: u64,
}

/// One NPC near this player, in a [`ServerMessage::Snapshot`] —
/// closes `combat-npc-encounter-system.md` §6's "push NPC positions/
/// health-bar-visible-fraction for rendering" push side (nothing had
/// ever broadcast NPC existence to clients before this; ADR-029 and
/// ADR-030 both named it as a pre-existing gap they deliberately
/// didn't widen).
///
/// Unlike [`PlayerSnapshot`], a client has no reason to interpolate
/// this between snapshots: no NPC AI tick loop exists yet
/// (`combat-npc-encounter-system.md` §3), so a spawned NPC's `pos`
/// never changes on its own — it only ever appears, holds still, and
/// eventually disappears (on death) or jumps straight to a new spot
/// (on respawn, ADR-030). Smoothing a value that's either constant or
/// an intentional teleport would be smoothing noise, not motion.
#[derive(Encode, Decode, Clone, Copy, Debug, PartialEq)]
pub struct NpcSnapshot {
    pub instance: NpcInstanceId,
    pub enemy_id: EnemyId,
    pub pos: [f32; 3],
    /// Current health over max health, already clamped to `0.0..=1.0`
    /// server-side — the client never computes or sees raw health
    /// numbers, only this fraction, matching every other "client only
    /// displays a server-pushed value" boundary in this project.
    pub health_fraction: f32,
}

#[derive(Encode, Decode, Clone, Debug, PartialEq)]
pub enum ClientMessage {
    Request {
        id: RequestId,
        request: Request,
    },
    /// The player's own movement, every frame or so, on
    /// [`CHANNEL_SNAPSHOTS`] (ADR-010). `seq` counts up per move; `epoch`
    /// is the last [`ServerMessage::Correction`]'s, so the server can ignore
    /// moves made before the client heard of a correction. `inputs` are the
    /// player's most recent input frames, numbered from `first_frame`; they
    /// overlap the previous moves' so a lost packet loses no input
    /// (ADR-012).
    Move {
        epoch: u16,
        seq: u32,
        state: MoveState,
        first_frame: u32,
        inputs: Vec<InputFrame>,
    },
}

#[derive(Encode, Decode, Clone, Debug, PartialEq)]
pub enum ServerMessage {
    /// First message on every connection: who the server took you for, and
    /// which realm you are in.
    Welcome {
        player: PlayerId,
        realm: String,
        /// The seed the realm's generated land is built from (ADR-039);
        /// 0 for a realm whose land is not generated.
        layout_seed: u32,
    },
    Response {
        id: RequestId,
        response: Response,
    },
    Notice(Notice),
    /// Reliable. The server rejected move `seq`: the player's character is
    /// in `state` (position, velocity, and whether it is in the air; its
    /// yaw means nothing). Moves now carry `epoch`.
    Correction {
        epoch: u16,
        seq: u32,
        state: MoveState,
    },
    /// Unreliable, every server tick: the other players and NPCs near
    /// this one, at server time `time` (seconds). Anyone/anything not
    /// listed is out of range.
    Snapshot {
        time: f64,
        players: Vec<PlayerSnapshot>,
        npcs: Vec<NpcSnapshot>,
    },
}

pub fn encode<T: Encode + ?Sized>(message: &T) -> Vec<u8> {
    bitcode::encode(message)
}

pub fn decode<'a, T: Decode<'a>>(bytes: &'a [u8]) -> Option<T> {
    bitcode::decode(bytes).ok()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn messages_round_trip() {
        let m = ClientMessage::Request {
            id: 7,
            request: Request::ClaimCell(CellRef {
                zone: "Regolith.DigSite".into(),
                cell: [1, -2, 3],
            }),
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));
        let r = ServerMessage::Response {
            id: 7,
            response: Response::ClaimCell(ClaimOutcome::ClaimedByOther {
                owner: ClaimOwner::Player(9),
            }),
        };
        assert_eq!(decode::<ServerMessage>(&encode(&r)), Some(r));
        let s = ServerMessage::Snapshot {
            time: 12.5,
            players: vec![PlayerSnapshot {
                player: 3,
                state: MoveState {
                    pos: [1.0, 2.0, 3.0],
                    vel: [0.0, 600.0, 0.0],
                    yaw: 90.0,
                    flags: MOVE_AIRBORNE,
                },
                look: 42,
            }],
            npcs: vec![NpcSnapshot {
                instance: 5,
                enemy_id: 1,
                pos: [10.0, 20.0, 30.0],
                health_fraction: 0.5,
            }],
        };
        assert_eq!(decode::<ServerMessage>(&encode(&s)), Some(s));
    }

    #[test]
    fn a_hundred_player_snapshot_fits_a_few_packets() {
        let players = (0..100)
            .map(|i| PlayerSnapshot {
                player: 1000 + i,
                state: MoveState {
                    pos: [i as f32 * 123.4, -5000.0 + i as f32, 96.0],
                    vel: [600.0, 0.0, 0.0],
                    yaw: i as f32,
                    flags: 0,
                },
                look: look_hash(&[i as u8]),
            })
            .collect();
        let bytes = encode(&ServerMessage::Snapshot {
            time: 1.0,
            players,
            npcs: Vec::new(),
        });
        assert!(bytes.len() < 4000, "{} bytes", bytes.len());
    }

    #[test]
    fn input_frames_keep_direction_to_a_thirty_thousandth() {
        let f = InputFrame::new([std::f32::consts::FRAC_1_SQRT_2, -1.0], 1.0 / 60.0, true);
        let d = f.direction();
        assert!((d[0] - std::f32::consts::FRAC_1_SQRT_2).abs() < 2.0e-5);
        assert_eq!(d[1], -1.0);
        let m = ClientMessage::Move {
            epoch: 1,
            seq: 2,
            state: MoveState::default(),
            first_frame: 40,
            inputs: vec![f; 8],
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));
    }

    #[test]
    fn terrain_messages_round_trip() {
        let edit = TerrainEdit {
            zone: "Regolith.DigSite".into(),
            center: [100.0, 200.0, 300.0],
            radius: 150.0,
            add: false,
        };
        let m = ServerMessage::Notice(Notice::TerrainEdited { index: 3, edit });
        assert_eq!(decode::<ServerMessage>(&encode(&m)), Some(m));
        let log = ServerMessage::Notice(Notice::ZoneEdits {
            zone: "Regolith.DigSite".into(),
            from: 0,
            edits: vec![
                ZoneEdit {
                    center: [1.0, 2.0, 3.0],
                    radius: 50.0,
                    add: true,
                };
                ZONE_EDITS_PER_NOTICE
            ],
        });
        let bytes = encode(&log);
        assert!(bytes.len() < 20 * 1024, "{} bytes", bytes.len());
        assert_eq!(decode::<ServerMessage>(&bytes), Some(log));
    }

    #[test]
    fn look_hashes_differ_and_are_never_zero() {
        assert_ne!(look_hash(b"a"), look_hash(b"b"));
        assert_ne!(look_hash(&[]), 0);
        assert_eq!(look_hash(b"same"), look_hash(b"same"));
    }

    #[test]
    fn get_balance_round_trips() {
        let m = ClientMessage::Request {
            id: 3,
            request: Request::GetBalance,
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));
        let r = ServerMessage::Response {
            id: 3,
            response: Response::Balance(150),
        };
        assert_eq!(decode::<ServerMessage>(&encode(&r)), Some(r));
    }

    #[test]
    fn progression_and_quest_requests_round_trip() {
        let m = ClientMessage::Request {
            id: 5,
            request: Request::UnlockNode(42),
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let m = ClientMessage::Request {
            id: 6,
            request: Request::AcceptQuest(7),
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let m = ClientMessage::Request {
            id: 7,
            request: Request::TurnInQuest(7),
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let r = ServerMessage::Response {
            id: 7,
            response: Response::QuestTurnedIn {
                xp: 500,
                shards: Some(15),
                levels_gained: 1,
            },
        };
        assert_eq!(decode::<ServerMessage>(&encode(&r)), Some(r));
    }

    #[test]
    fn resolve_hit_requests_and_responses_round_trip() {
        let m = ClientMessage::Request {
            id: 8,
            request: Request::ResolveHit {
                target: 42,
                damage: 20.0,
                range_cm: 500.0,
                damage_type: DamageType::Slash,
            },
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let r = ServerMessage::Response {
            id: 8,
            response: Response::HitResolved {
                damage_dealt: 10.0,
                target_health_remaining: 0.0,
                kill: Some(KillOutcome {
                    enemy_id: 1,
                    xp_awarded: 25,
                    levels_gained: 0,
                    loot_table_id: "wolf_common".to_string(),
                    loot_owner: ClaimOwner::Player(1),
                }),
            },
        };
        assert_eq!(decode::<ServerMessage>(&encode(&r)), Some(r));

        let n = ServerMessage::Notice(Notice::NpcKilled {
            instance: 42,
            enemy_id: 1,
        });
        assert_eq!(decode::<ServerMessage>(&encode(&n)), Some(n));
    }

    #[test]
    fn inventory_requests_responses_and_notices_round_trip() {
        let m = ClientMessage::Request {
            id: 9,
            request: Request::MoveItem {
                from_slot: 0,
                to_slot: 5,
            },
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let m = ClientMessage::Request {
            id: 10,
            request: Request::PickupItem {
                drop: 42,
                destination_slot: 0,
            },
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let m = ClientMessage::Request {
            id: 11,
            request: Request::DropItem { slot: 3 },
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let m = ClientMessage::Request {
            id: 12,
            request: Request::DepositToBank {
                from_slot: 2,
                to_slot: 0,
            },
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let m = ClientMessage::Request {
            id: 13,
            request: Request::WithdrawFromBank {
                from_slot: 0,
                to_slot: 4,
            },
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let r = ServerMessage::Response {
            id: 10,
            response: Response::ItemPickedUp {
                item_instance_id: 77,
                stack_count: 5,
            },
        };
        assert_eq!(decode::<ServerMessage>(&encode(&r)), Some(r));

        let r = ServerMessage::Response {
            id: 11,
            response: Response::ItemDropped { drop: 42 },
        };
        assert_eq!(decode::<ServerMessage>(&encode(&r)), Some(r));

        let n = ServerMessage::Notice(Notice::WorldItemDropped {
            drop: 42,
            item_instance_id: 77,
            stack_count: 5,
            pos: [1.0, 2.0, 3.0],
        });
        assert_eq!(decode::<ServerMessage>(&encode(&n)), Some(n));

        let n = ServerMessage::Notice(Notice::WorldItemRemoved { drop: 42 });
        assert_eq!(decode::<ServerMessage>(&encode(&n)), Some(n));
    }

    #[test]
    fn chest_requests_and_notices_round_trip() {
        let m = ClientMessage::Request {
            id: 14,
            request: Request::OpenChest("regolith_crate_1".to_string()),
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let n = ServerMessage::Notice(Notice::ChestOpened {
            chest_id: "regolith_crate_1".to_string(),
        });
        assert_eq!(decode::<ServerMessage>(&encode(&n)), Some(n));
    }

    #[test]
    fn harvest_requests_and_notices_round_trip() {
        let m = ClientMessage::Request {
            id: 15,
            request: Request::HarvestTarget("node_0".to_string()),
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let n = ServerMessage::Notice(Notice::TargetHarvested {
            target_id: "node_0".to_string(),
        });
        assert_eq!(decode::<ServerMessage>(&encode(&n)), Some(n));
    }

    #[test]
    fn light_phase_changed_notice_round_trips() {
        for phase in [LightPhase::Day, LightPhase::Night] {
            let n = ServerMessage::Notice(Notice::LightPhaseChanged { phase });
            assert_eq!(decode::<ServerMessage>(&encode(&n)), Some(n));
        }
    }

    #[test]
    fn party_requests_responses_and_notices_round_trip() {
        let m = ClientMessage::Request {
            id: 12,
            request: Request::CreateParty,
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let m = ClientMessage::Request {
            id: 13,
            request: Request::InviteToParty { target: 2 },
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let m = ClientMessage::Request {
            id: 14,
            request: Request::LeaveParty,
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let r = ServerMessage::Response {
            id: 12,
            response: Response::PartyCreated { party: 7 },
        };
        assert_eq!(decode::<ServerMessage>(&encode(&r)), Some(r));

        let n = ServerMessage::Notice(Notice::PartyJoined {
            party: 7,
            player: 2,
        });
        assert_eq!(decode::<ServerMessage>(&encode(&n)), Some(n));

        let n = ServerMessage::Notice(Notice::PartyLeft {
            party: 7,
            player: 2,
        });
        assert_eq!(decode::<ServerMessage>(&encode(&n)), Some(n));
    }

    #[test]
    fn claim_upkeep_and_release_requests_responses_and_notices_round_trip() {
        let cell = CellRef {
            zone: "Regolith.DigSite".into(),
            cell: [1, 2, 3],
        };

        let m = ClientMessage::Request {
            id: 15,
            request: Request::PayClaimUpkeep(cell.clone()),
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let m = ClientMessage::Request {
            id: 16,
            request: Request::ReleaseClaim(cell.clone()),
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let r = ServerMessage::Response {
            id: 15,
            response: Response::UpkeepPaid {
                paid_through_epoch: 14,
            },
        };
        assert_eq!(decode::<ServerMessage>(&encode(&r)), Some(r));

        let n = ServerMessage::Notice(Notice::ClaimReleased { cell });
        assert_eq!(decode::<ServerMessage>(&encode(&n)), Some(n));
    }

    #[test]
    fn guild_requests_responses_and_notices_round_trip() {
        let m = ClientMessage::Request {
            id: 17,
            request: Request::CreateGuild {
                name: "Orion Miners".into(),
            },
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let m = ClientMessage::Request {
            id: 18,
            request: Request::InviteToGuild {
                guild: 7,
                target: 2,
            },
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let m = ClientMessage::Request {
            id: 19,
            request: Request::KickFromGuild {
                guild: 7,
                target: 2,
            },
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let m = ClientMessage::Request {
            id: 20,
            request: Request::ChangeGuildRank {
                guild: 7,
                target: 2,
                new_rank: GuildRank::Officer,
            },
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let r = ServerMessage::Response {
            id: 17,
            response: Response::GuildCreated { guild: 7 },
        };
        assert_eq!(decode::<ServerMessage>(&encode(&r)), Some(r));

        let n = ServerMessage::Notice(Notice::GuildMemberJoined {
            guild: 7,
            player: 2,
        });
        assert_eq!(decode::<ServerMessage>(&encode(&n)), Some(n));

        let n = ServerMessage::Notice(Notice::GuildMemberLeft {
            guild: 7,
            player: 2,
        });
        assert_eq!(decode::<ServerMessage>(&encode(&n)), Some(n));

        let n = ServerMessage::Notice(Notice::GuildRankChanged {
            guild: 7,
            player: 2,
            rank: GuildRank::Officer,
        });
        assert_eq!(decode::<ServerMessage>(&encode(&n)), Some(n));
    }

    #[test]
    fn claim_cell_for_and_group_owned_claims_round_trip() {
        let cell = CellRef {
            zone: "Regolith.DigSite".into(),
            cell: [4, 5, 6],
        };

        let m = ClientMessage::Request {
            id: 21,
            request: Request::ClaimCellFor {
                cell: cell.clone(),
                group: ClaimGroup::Party(7),
            },
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        let m = ClientMessage::Request {
            id: 22,
            request: Request::ClaimCellFor {
                cell: cell.clone(),
                group: ClaimGroup::Guild(8),
            },
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));

        for owner in [
            ClaimOwner::Player(1),
            ClaimOwner::Party(7),
            ClaimOwner::Guild(8),
        ] {
            let r = ServerMessage::Response {
                id: 23,
                response: Response::ClaimCell(ClaimOutcome::ClaimedByOther { owner }),
            };
            assert_eq!(decode::<ServerMessage>(&encode(&r)), Some(r));

            let n = ServerMessage::Notice(Notice::CellClaimed {
                cell: cell.clone(),
                owner,
            });
            assert_eq!(decode::<ServerMessage>(&encode(&n)), Some(n));
        }
    }

    #[test]
    fn garbage_does_not_decode() {
        assert_eq!(decode::<ClientMessage>(&[0xFF, 0xFF, 0xFF]), None);
        assert_eq!(decode::<ClientMessage>(&[]), None);
    }
}
