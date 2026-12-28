//! Party and guild data shapes. `party-guild-social-system.md` §1's
//! core claim is that these are "two social-grouping shapes, not one"
//! — different lifetimes (ephemeral/session-scoped vs.
//! persistent/cross-session) sharing one `GroupRef` concept everywhere
//! else in the project that needs to point at "a player or a group."

use crate::{GuildId, PartyId, PlayerId};
use serde::{Deserialize, Serialize};

/// Points at either an individual or a group — the one extra ownership
/// variant every other crate's `OwnerComponent`-shaped type will want
/// once it has a claim, a bank, or anything else a group can hold
/// (§1, §5). Not itself used by any other crate yet — `nexus_world`'s
/// claim ownership and `nexus_inventory`'s guild bank are both
/// deliberately deferred extensions, not done in this slice (ADR-024).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum GroupRef {
    Player(PlayerId),
    Party(PartyId),
    Guild(GuildId),
}

/// Who gets credit when `resolve_kill` (`nexus_combat`) attributes loot
/// to a party instead of the player who landed the kill. Gating who
/// that loot resolution picks is this crate's job; actually spawning
/// the item is `nexus_inventory::spawn_world_item`'s, unchanged.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum LootRule {
    FreeForAll,
    RoundRobin,
    LeaderDecides,
}

/// A small, ephemeral, session-scoped group (§2). No persistence layer
/// entry — it lives only in `SocialStore`'s in-memory map and
/// disappears (not archived) when membership drops to one or zero.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct PartyComponent {
    pub party_id: PartyId,
    pub leader_id: PlayerId,
    pub members: Vec<PlayerId>,
    pub loot_rule: LootRule,
}

/// Authorization tiers for guild-owned claim edits and roster
/// management (§3) — ordered so `rank >= GuildRank::Officer` reads
/// naturally at a call site, mirroring how every other `request_*`
/// chokepoint in the project already runs a level/Standing/prerequisite
/// gate check inline rather than through a separate permissions crate.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Serialize, Deserialize)]
pub enum GuildRank {
    Member,
    Officer,
    Leader,
}

/// A large, persistent, named group that exists across sessions (§3).
/// Lives in `SocialStore` here exactly the way a real deployment would
/// put it in the persistence tier beside wallets and quest logs
/// (`multiplayer-architecture.md` §9) — this crate doesn't model that
/// tier itself, same as every other chokepoint crate so far.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct GuildComponent {
    pub guild_id: GuildId,
    pub name: String,
    pub members: Vec<(PlayerId, GuildRank)>,
    pub created_at_epoch: u64,
}

#[derive(Debug, PartialEq, Eq, thiserror::Error)]
pub enum SocialError {
    #[error("party {0} doesn't exist")]
    NoSuchParty(PartyId),
    #[error("guild {0} doesn't exist")]
    NoSuchGuild(GuildId),
    #[error("player {0} is already in a party")]
    AlreadyInAParty(PlayerId),
    #[error("player {0} is not a member of party {1}")]
    NotInParty(PlayerId, PartyId),
    #[error("player {0} is not a member of guild {1}")]
    NotInGuild(PlayerId, GuildId),
    #[error("player {0} is already a member of guild {1}")]
    AlreadyInGuild(PlayerId, GuildId),
    #[error("rank {have:?} can't do this, needs at least {need:?}")]
    RankTooLow { have: GuildRank, need: GuildRank },
    #[error("only the party leader can do this")]
    NotLeader,
    #[error(transparent)]
    Economy(#[from] nexus_economy::EconomyError),
}
