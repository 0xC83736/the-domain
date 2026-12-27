//! `nexus_social` — the sixth chokepoint crate (ADR-024). Implements
//! `party-guild-social-system.md`'s Party (§2) and Guild (§3) shapes,
//! plus the quest-sharing extension (§4) this crate adds to
//! `nexus_quests` rather than owning a second progress-tracking system.
//!
//! Deliberately **not** built in this slice (see ADR-024):
//! - Collaborative claims / `GroupRef` claim ownership (§5) — mining
//!   claims aren't a built crate yet (`nexus_world` roadmap entry is
//!   still "Designed, unbuilt"), so there's nothing to extend.
//! - Guild bank (§5) — would reuse `nexus_inventory::Container`
//!   verbatim per the doc, but needs `GuildRank`-gated deposit/withdraw
//!   wiring on top of it; left for a follow-up slice once claims (above)
//!   make the rest of §5 buildable together.
//! - Chat channel-scoping (§7) — `chat` is named as an existing
//!   reliable-channel RPC in `multiplayer-architecture.md` §3, but
//!   nothing in the current `nexus_net` crate implements an RPC surface
//!   as literal code yet (networking slice 4 part 2, instances, is
//!   still the next slice) — nothing to scope a channel on top of.
//! - Hall of Builders guild entries (§6) — depends on the Hall of
//!   Legends pattern this project hasn't built in `nexus_economy` either.

mod def;
mod ledger;
mod store;

pub use def::{GroupRef, GuildComponent, GuildRank, LootRule, PartyComponent, SocialError};
pub use ledger::{SocialChain, SocialEvent, SocialEventKind};
pub use store::{SocialStore, DEFAULT_MAX_PARTY_SIZE};

/// Independently `u64` here, same as every other leaf crate's own
/// `PlayerId` in this project (`nexus_economy`, `nexus_progression`,
/// `nexus_quests`, `nexus_combat`, `nexus_inventory`) — same identifier
/// space, deliberately not imported from any of them.
pub type PlayerId = u64;
pub type PartyId = u64;
pub type GuildId = u64;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_fresh_store_has_no_parties_or_guilds() {
        let store = SocialStore::new();
        assert!(store.party(1).is_none());
        assert!(store.guild(1).is_none());
        assert_eq!(store.history().len(), 0);
    }
}
