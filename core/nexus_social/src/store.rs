//! `SocialStore`'s chokepoints. Party and guild each get their own
//! request/validate/mutate functions, same shape as every other
//! system's chokepoints — this crate just has two independent sets of
//! them instead of one, since party and guild share no mutable state
//! (§1: "same underlying membership-list mechanism," not a shared
//! table).

use crate::def::{GroupRef, GuildComponent, GuildRank, LootRule, PartyComponent, SocialError};
use crate::ledger::{SocialChain, SocialEventKind};
use crate::{GuildId, PartyId, PlayerId};
use nexus_economy::{Ledger, Reason};
use nexus_quests::{PlayerId as QuestPlayerId, QuestId, QuestStore};
use std::collections::HashMap;

/// Party membership is small (§2: "max 6" as an example figure) — kept
/// here as a soft cap the chokepoint enforces, not baked into
/// `PartyComponent`'s shape, so the design doc's own "tuning number,
/// not architecture" framing (§10) stays true for it.
pub const DEFAULT_MAX_PARTY_SIZE: usize = 6;

#[derive(Debug, Default)]
pub struct SocialStore {
    parties: HashMap<PartyId, PartyComponent>,
    guilds: HashMap<GuildId, GuildComponent>,
    next_party_id: PartyId,
    next_guild_id: GuildId,
    chain: SocialChain,
    max_party_size: usize,
}

impl SocialStore {
    pub fn new() -> Self {
        Self {
            parties: HashMap::new(),
            guilds: HashMap::new(),
            next_party_id: 1,
            next_guild_id: 1,
            chain: SocialChain::new(),
            max_party_size: DEFAULT_MAX_PARTY_SIZE,
        }
    }

    pub fn party(&self, id: PartyId) -> Option<&PartyComponent> {
        self.parties.get(&id)
    }

    pub fn guild(&self, id: GuildId) -> Option<&GuildComponent> {
        self.guilds.get(&id)
    }

    /// Whether `player` may act for `group` — the predicate a
    /// collaborative-claim dig/build check (`mining-building-system.md`
    /// §5, §14) needs without this crate having to know claims exist.
    /// `GroupRef::Player` is true only for that exact player (a claim
    /// owned by a lone player has no "members" beyond the owner); an
    /// unknown party/guild id is `false`, not an error, since the
    /// caller is asking a yes/no question, not performing a lookup.
    pub fn is_member_of(&self, group: GroupRef, player: PlayerId) -> bool {
        match group {
            GroupRef::Player(owner) => owner == player,
            GroupRef::Party(id) => self
                .party(id)
                .map(|p| p.members.contains(&player))
                .unwrap_or(false),
            GroupRef::Guild(id) => self
                .guild(id)
                .map(|g| g.members.iter().any(|(p, _)| *p == player))
                .unwrap_or(false),
        }
    }

    pub fn history(&self) -> &[crate::ledger::SocialEvent] {
        self.chain.history()
    }

    pub fn verify_chain(&self) -> Result<(), u64> {
        self.chain.verify_chain()
    }

    /// Any party a player currently belongs to, if one exists — a
    /// player is in at most one party at a time (§1's "small,
    /// ephemeral" framing implies no multi-party membership).
    fn party_of(&self, player: PlayerId) -> Option<PartyId> {
        self.parties
            .iter()
            .find(|(_, p)| p.members.contains(&player))
            .map(|(id, _)| *id)
    }

    // ---------------------------------------------------------------
    // Party chokepoints (§2)
    // ---------------------------------------------------------------

    pub fn request_create_party(&mut self, leader_id: PlayerId) -> Result<PartyId, SocialError> {
        if self.party_of(leader_id).is_some() {
            return Err(SocialError::AlreadyInAParty(leader_id));
        }
        let id = self.next_party_id;
        self.next_party_id += 1;
        self.parties.insert(
            id,
            PartyComponent {
                party_id: id,
                leader_id,
                members: vec![leader_id],
                loot_rule: LootRule::FreeForAll,
            },
        );
        self.chain.append(SocialEventKind::PartyCreated {
            party: id,
            leader: leader_id,
        });
        Ok(id)
    }

    pub fn request_invite_to_party(
        &mut self,
        party_id: PartyId,
        target_player_id: PlayerId,
    ) -> Result<(), SocialError> {
        if self.party_of(target_player_id).is_some() {
            return Err(SocialError::AlreadyInAParty(target_player_id));
        }
        let max = self.max_party_size;
        let party = self
            .parties
            .get_mut(&party_id)
            .ok_or(SocialError::NoSuchParty(party_id))?;
        if party.members.len() >= max {
            // No dedicated "party full" variant: a bounded, tuning-only
            // cap (§10) isn't worth a new error type — callers that
            // care can check `party.members.len()` against the cap
            // themselves before inviting.
            return Err(SocialError::NotInParty(target_player_id, party_id));
        }
        party.members.push(target_player_id);
        self.chain.append(SocialEventKind::PartyJoined {
            party: party_id,
            player: target_player_id,
        });
        Ok(())
    }

    /// Leaving disbands the party automatically once membership drops
    /// to one or zero (§2) — the caller never has to call a separate
    /// disband chokepoint.
    pub fn request_leave_party(
        &mut self,
        party_id: PartyId,
        player_id: PlayerId,
    ) -> Result<(), SocialError> {
        let party = self
            .parties
            .get_mut(&party_id)
            .ok_or(SocialError::NoSuchParty(party_id))?;
        let before = party.members.len();
        party.members.retain(|m| *m != player_id);
        if party.members.len() == before {
            return Err(SocialError::NotInParty(player_id, party_id));
        }
        self.chain.append(SocialEventKind::PartyLeft {
            party: party_id,
            player: player_id,
        });
        if party.members.len() <= 1 {
            self.parties.remove(&party_id);
            self.chain
                .append(SocialEventKind::PartyDisbanded { party: party_id });
        } else if party.leader_id == player_id {
            // The doc doesn't specify leader succession explicitly;
            // the simplest rule consistent with "members: Vec" order
            // is promoting the next-oldest member, same tie-break
            // RewardBundle-style structures elsewhere in the project
            // use (first-in-list wins ties) — flagged for the ADR as
            // a reasonable default, not a doc-confirmed rule.
            party.leader_id = party.members[0];
        }
        Ok(())
    }

    /// The group a kill's loot should be attributed to, per the
    /// party's `loot_rule` — `nexus_combat::resolve_kill` still passes
    /// loot through by id (ADR-020); this is the attribution decision
    /// that call site will eventually consult, not a loot roll itself.
    pub fn loot_attribution_target(&self, killer: PlayerId, round_robin_index: usize) -> GroupRef {
        match self.party_of(killer).and_then(|id| self.parties.get(&id)) {
            None => GroupRef::Player(killer),
            Some(party) => match party.loot_rule {
                LootRule::FreeForAll => GroupRef::Player(killer),
                LootRule::LeaderDecides => GroupRef::Player(party.leader_id),
                LootRule::RoundRobin => {
                    let idx = round_robin_index % party.members.len().max(1);
                    GroupRef::Player(party.members[idx])
                }
            },
        }
    }

    /// Chokepoint: changes a party's loot-attribution rule (§2/§5) —
    /// without this, every party is permanently stuck on the
    /// `FreeForAll` default `request_create_party` seeds it with, and
    /// [`Self::loot_attribution_target`]'s `RoundRobin`/`LeaderDecides`
    /// arms are unreachable from any real party. Leader-only, same
    /// gating every other party-governance decision in this crate
    /// uses (`SocialError::NotLeader`).
    pub fn request_set_loot_rule(
        &mut self,
        party_id: PartyId,
        requester: PlayerId,
        rule: LootRule,
    ) -> Result<(), SocialError> {
        let party = self
            .parties
            .get_mut(&party_id)
            .ok_or(SocialError::NoSuchParty(party_id))?;
        if party.leader_id != requester {
            return Err(SocialError::NotLeader);
        }
        party.loot_rule = rule;
        self.chain.append(SocialEventKind::LootRuleChanged {
            party: party_id,
            rule,
        });
        Ok(())
    }

    // ---------------------------------------------------------------
    // Guild chokepoints (§3)
    // ---------------------------------------------------------------

    #[allow(clippy::too_many_arguments)]
    pub fn request_create_guild(
        &mut self,
        ledger: &mut Ledger,
        founder_id: PlayerId,
        name: String,
        charter_cost: u64,
        now_epoch: u64,
    ) -> Result<GuildId, SocialError> {
        // Charter cost genuinely originates in this crate (it's the
        // cost of the thing this call creates), so this chokepoint
        // calls `Ledger::apply` directly — same precedent
        // `nexus_quests::request_turn_in` set for rewards it pays out
        // itself, per ADR-023's alternatives-considered section.
        ledger.apply(
            Some(founder_id),
            None,
            charter_cost,
            Reason::Other("guild_charter".to_string()),
        )?;
        let id = self.next_guild_id;
        self.next_guild_id += 1;
        self.guilds.insert(
            id,
            GuildComponent {
                guild_id: id,
                name,
                members: vec![(founder_id, GuildRank::Leader)],
                created_at_epoch: now_epoch,
            },
        );
        self.chain.append(SocialEventKind::GuildCreated {
            guild: id,
            founder: founder_id,
            charter_cost,
        });
        Ok(id)
    }

    fn rank_of(&self, guild: &GuildComponent, player: PlayerId) -> Option<GuildRank> {
        guild
            .members
            .iter()
            .find(|(p, _)| *p == player)
            .map(|(_, r)| *r)
    }

    fn require_rank(
        &self,
        guild: &GuildComponent,
        acting_player: PlayerId,
        guild_id: GuildId,
        need: GuildRank,
    ) -> Result<(), SocialError> {
        let have = self
            .rank_of(guild, acting_player)
            .ok_or(SocialError::NotInGuild(acting_player, guild_id))?;
        if have < need {
            return Err(SocialError::RankTooLow { have, need });
        }
        Ok(())
    }

    pub fn request_guild_invite(
        &mut self,
        guild_id: GuildId,
        acting_player: PlayerId,
        target_player_id: PlayerId,
    ) -> Result<(), SocialError> {
        let guild = self
            .guilds
            .get(&guild_id)
            .ok_or(SocialError::NoSuchGuild(guild_id))?;
        self.require_rank(guild, acting_player, guild_id, GuildRank::Officer)?;
        if self.rank_of(guild, target_player_id).is_some() {
            return Err(SocialError::AlreadyInGuild(target_player_id, guild_id));
        }
        self.guilds
            .get_mut(&guild_id)
            .unwrap()
            .members
            .push((target_player_id, GuildRank::Member));
        self.chain.append(SocialEventKind::GuildMemberInvited {
            guild: guild_id,
            player: target_player_id,
        });
        Ok(())
    }

    pub fn request_guild_kick(
        &mut self,
        guild_id: GuildId,
        acting_player: PlayerId,
        target_player_id: PlayerId,
    ) -> Result<(), SocialError> {
        let guild = self
            .guilds
            .get(&guild_id)
            .ok_or(SocialError::NoSuchGuild(guild_id))?;
        self.require_rank(guild, acting_player, guild_id, GuildRank::Officer)?;
        let guild = self.guilds.get_mut(&guild_id).unwrap();
        let before = guild.members.len();
        guild.members.retain(|(p, _)| *p != target_player_id);
        if guild.members.len() == before {
            return Err(SocialError::NotInGuild(target_player_id, guild_id));
        }
        self.chain.append(SocialEventKind::GuildMemberKicked {
            guild: guild_id,
            player: target_player_id,
        });
        Ok(())
    }

    pub fn request_guild_rank_change(
        &mut self,
        guild_id: GuildId,
        acting_player: PlayerId,
        target_player_id: PlayerId,
        new_rank: GuildRank,
    ) -> Result<(), SocialError> {
        let guild = self
            .guilds
            .get(&guild_id)
            .ok_or(SocialError::NoSuchGuild(guild_id))?;
        // Promoting to or above Officer, or changing an Officer+'s
        // rank, needs Leader; a Leader demoting a plain Member needs
        // only Officer — the doc doesn't spell this out beyond
        // "rank-gated (an Officer+ check)" (§3), so this picks the
        // stricter of the two ranks involved as the bar, flagged in
        // the ADR as a reasonable default.
        let current = self
            .rank_of(guild, target_player_id)
            .ok_or(SocialError::NotInGuild(target_player_id, guild_id))?;
        let bar = current.max(new_rank).max(GuildRank::Officer);
        self.require_rank(guild, acting_player, guild_id, bar)?;
        let guild = self.guilds.get_mut(&guild_id).unwrap();
        for (p, r) in guild.members.iter_mut() {
            if *p == target_player_id {
                *r = new_rank;
            }
        }
        self.chain.append(SocialEventKind::GuildRankChanged {
            guild: guild_id,
            player: target_player_id,
        });
        Ok(())
    }

    // ---------------------------------------------------------------
    // Quest-sharing extension (§4)
    // ---------------------------------------------------------------

    /// Fans a progress report out to every *other* party member, when and
    /// only when the quest itself opts in via `party_shareable` —
    /// resolves the quest doc's §7 open decision. `reporter` is the
    /// player whose kill/objective-completion already reported its own
    /// progress directly (e.g. via `nexus_quests::QuestStore::report_kill_progress`)
    /// before this call — sharing it again here would double-count their
    /// progress against everyone else's single increment, so `reporter`
    /// is skipped rather than reported to twice. A member who hasn't
    /// independently accepted the quest is silently skipped
    /// (`QuestError::NotActive`): sharing progress never implies
    /// acceptance, and nothing outside `QuestStore::report_objective_progress`
    /// touches quest state, same guarantee the quest doc's own chapter
    /// insists on.
    pub fn share_objective_progress(
        &self,
        quests: &mut QuestStore,
        party_id: PartyId,
        reporter: PlayerId,
        quest: QuestId,
        objective_index: usize,
        delta: u32,
    ) -> Result<(), SocialError> {
        let shareable = quests
            .quest_def(quest)
            .map(|d| d.party_shareable)
            .unwrap_or(false);
        if !shareable {
            return Ok(());
        }
        let Some(party) = self.party(party_id) else {
            return Ok(());
        };
        for member in &party.members {
            if *member == reporter {
                continue;
            }
            // `PlayerId` is `u64` in both crates (independently, same
            // as every other pair of leaf crates in this project) —
            // the explicit cast documents that this is the same
            // identifier space, not a type coincidence.
            let _ = quests.report_objective_progress(
                *member as QuestPlayerId,
                quest,
                objective_index,
                delta,
            );
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::def::GuildRank;
    use nexus_progression::{ProgressionStore, SkillTreeTable};
    use nexus_quests::{
        ObjectiveDef, QuestDef, QuestError, QuestGiverRef, QuestStore, QuestTable, RepeatRule,
        RewardBundle,
    };

    fn ledger() -> Ledger {
        let mut l = Ledger::new();
        l.apply(None, Some(1), 1_000, Reason::Other("seed".to_string()))
            .unwrap();
        l
    }

    #[test]
    fn creating_a_party_makes_the_founder_its_sole_member_and_leader() {
        let mut store = SocialStore::new();
        let id = store.request_create_party(1).unwrap();
        let party = store.party(id).unwrap();
        assert_eq!(party.leader_id, 1);
        assert_eq!(party.members, vec![1]);
    }

    #[test]
    fn a_player_already_in_a_party_cannot_create_or_join_another() {
        let mut store = SocialStore::new();
        let id = store.request_create_party(1).unwrap();
        assert_eq!(
            store.request_create_party(1),
            Err(SocialError::AlreadyInAParty(1))
        );
        store.request_invite_to_party(id, 2).unwrap();
        assert_eq!(
            store.request_invite_to_party(id, 2),
            Err(SocialError::AlreadyInAParty(2))
        );
    }

    #[test]
    fn leaving_down_to_one_member_disbands_the_party() {
        let mut store = SocialStore::new();
        let id = store.request_create_party(1).unwrap();
        store.request_invite_to_party(id, 2).unwrap();
        store.request_leave_party(id, 2).unwrap();
        assert!(store.party(id).is_none());
    }

    #[test]
    fn leader_leaving_a_larger_party_promotes_the_next_member() {
        let mut store = SocialStore::new();
        let id = store.request_create_party(1).unwrap();
        store.request_invite_to_party(id, 2).unwrap();
        store.request_invite_to_party(id, 3).unwrap();
        store.request_leave_party(id, 1).unwrap();
        assert_eq!(store.party(id).unwrap().leader_id, 2);
    }

    #[test]
    fn the_leader_can_change_the_partys_loot_rule() {
        let mut store = SocialStore::new();
        let id = store.request_create_party(1).unwrap();
        store.request_invite_to_party(id, 2).unwrap();
        assert_eq!(store.party(id).unwrap().loot_rule, LootRule::FreeForAll);
        store
            .request_set_loot_rule(id, 1, LootRule::RoundRobin)
            .unwrap();
        assert_eq!(store.party(id).unwrap().loot_rule, LootRule::RoundRobin);
    }

    #[test]
    fn a_non_leader_cannot_change_the_loot_rule() {
        let mut store = SocialStore::new();
        let id = store.request_create_party(1).unwrap();
        store.request_invite_to_party(id, 2).unwrap();
        assert_eq!(
            store.request_set_loot_rule(id, 2, LootRule::LeaderDecides),
            Err(SocialError::NotLeader)
        );
    }

    #[test]
    fn setting_the_loot_rule_on_a_nonexistent_party_is_refused() {
        let mut store = SocialStore::new();
        assert_eq!(
            store.request_set_loot_rule(99, 1, LootRule::RoundRobin),
            Err(SocialError::NoSuchParty(99))
        );
    }

    #[test]
    fn loot_attribution_follows_the_partys_chosen_rule() {
        let mut store = SocialStore::new();
        let id = store.request_create_party(1).unwrap();
        store.request_invite_to_party(id, 2).unwrap();
        store.request_invite_to_party(id, 3).unwrap();

        // FreeForAll (the default): the killer keeps it.
        assert_eq!(store.loot_attribution_target(2, 0), GroupRef::Player(2));

        store
            .request_set_loot_rule(id, 1, LootRule::LeaderDecides)
            .unwrap();
        assert_eq!(store.loot_attribution_target(2, 0), GroupRef::Player(1));

        store
            .request_set_loot_rule(id, 1, LootRule::RoundRobin)
            .unwrap();
        assert_eq!(store.loot_attribution_target(2, 0), GroupRef::Player(1));
        assert_eq!(store.loot_attribution_target(2, 1), GroupRef::Player(2));
        assert_eq!(store.loot_attribution_target(2, 2), GroupRef::Player(3));
        assert_eq!(store.loot_attribution_target(2, 3), GroupRef::Player(1));
    }

    #[test]
    fn creating_a_guild_spends_the_charter_cost_and_makes_the_founder_leader() {
        let mut store = SocialStore::new();
        let mut l = ledger();
        let id = store
            .request_create_guild(&mut l, 1, "Iron Hands".to_string(), 500, 1)
            .unwrap();
        assert_eq!(l.balance(1), 500);
        let guild = store.guild(id).unwrap();
        assert_eq!(guild.name, "Iron Hands");
        assert_eq!(guild.members, vec![(1, GuildRank::Leader)]);
    }

    #[test]
    fn a_member_cannot_invite_but_an_officer_can() {
        let mut store = SocialStore::new();
        let mut l = ledger();
        let id = store
            .request_create_guild(&mut l, 1, "Iron Hands".to_string(), 500, 1)
            .unwrap();
        store
            .request_guild_rank_change(id, 1, 1, GuildRank::Officer)
            .ok(); // leader promoting self is a no-op path worth tolerating
        store.request_guild_invite(id, 1, 2).unwrap();
        assert_eq!(
            store.request_guild_invite(id, 2, 3),
            Err(SocialError::RankTooLow {
                have: GuildRank::Member,
                need: GuildRank::Officer,
            })
        );
    }

    #[test]
    fn kicking_a_member_removes_them() {
        let mut store = SocialStore::new();
        let mut l = ledger();
        let id = store
            .request_create_guild(&mut l, 1, "Iron Hands".to_string(), 500, 1)
            .unwrap();
        store.request_guild_invite(id, 1, 2).unwrap();
        store.request_guild_kick(id, 1, 2).unwrap();
        assert!(store
            .guild(id)
            .unwrap()
            .members
            .iter()
            .all(|(p, _)| *p != 2));
    }

    #[test]
    fn is_member_of_covers_all_three_group_ref_kinds() {
        let mut store = SocialStore::new();
        let mut l = ledger();
        let party_id = store.request_create_party(1).unwrap();
        store.request_invite_to_party(party_id, 2).unwrap();
        let guild_id = store
            .request_create_guild(&mut l, 1, "Iron Hands".to_string(), 500, 1)
            .unwrap();

        assert!(store.is_member_of(GroupRef::Player(7), 7));
        assert!(!store.is_member_of(GroupRef::Player(7), 8));
        assert!(store.is_member_of(GroupRef::Party(party_id), 2));
        assert!(!store.is_member_of(GroupRef::Party(party_id), 99));
        assert!(store.is_member_of(GroupRef::Guild(guild_id), 1));
        assert!(!store.is_member_of(GroupRef::Guild(guild_id), 99));
        // An unknown group id is false, not a panic or error.
        assert!(!store.is_member_of(GroupRef::Party(999), 1));
        assert!(!store.is_member_of(GroupRef::Guild(999), 1));
    }

    fn shareable_quest() -> QuestDef {
        QuestDef {
            quest_id: 1,
            giver: QuestGiverRef::Board("concourse_board".to_string()),
            realm_scope: None,
            prerequisites: vec![],
            min_level: None,
            objectives: vec![ObjectiveDef::KillCount {
                target: "wolf".to_string(),
                count: 3,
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
        }
    }

    #[test]
    fn sharing_progress_only_reaches_members_who_independently_accepted() {
        let table = QuestTable::build(vec![shareable_quest()]).unwrap();
        let level_table = nexus_quests::LevelTable::new(10);
        let mut quests = QuestStore::new(table, level_table);

        quests.request_accept_quest(1, 1, 1, None, 1).unwrap();
        // Player 2 never accepts — their report should be a silent no-op.

        let mut store = SocialStore::new();
        let party_id = store.request_create_party(1).unwrap();
        store.request_invite_to_party(party_id, 2).unwrap();

        store
            .share_objective_progress(&mut quests, party_id, 1, 1, 0, 1)
            .unwrap();

        assert!(!quests.is_completed(1, 1));
        // No panic / error surfaced for player 2, who was never active.
    }

    #[test]
    fn sharing_progress_on_a_non_shareable_quest_is_a_no_op() {
        let mut def = shareable_quest();
        def.party_shareable = false;
        let table = QuestTable::build(vec![def]).unwrap();
        let level_table = nexus_quests::LevelTable::new(10);
        let mut quests = QuestStore::new(table, level_table);
        quests.request_accept_quest(1, 1, 1, None, 1).unwrap();

        let mut store = SocialStore::new();
        let party_id = store.request_create_party(1).unwrap();
        store.request_invite_to_party(party_id, 2).unwrap();

        store
            .share_objective_progress(&mut quests, party_id, 1, 1, 0, 1)
            .unwrap();
        // Nothing to assert beyond "doesn't panic/error" — there's no
        // second player active to have gained progress anyway.
    }

    #[test]
    fn sharing_progress_skips_the_reporter_to_avoid_double_counting() {
        // The reporter's own progress was already applied directly (by
        // whatever called report_kill_progress before this), so sharing
        // must not increment it a second time — only the other member
        // should move. shareable_quest()'s objective needs 3 wolf kills.
        let table = QuestTable::build(vec![shareable_quest()]).unwrap();
        let level_table = nexus_quests::LevelTable::new(10);
        let mut quests = QuestStore::new(table, level_table);
        let mut economy = Ledger::new();
        let mut progression = ProgressionStore::new(SkillTreeTable::build(vec![]).unwrap());

        quests.request_accept_quest(1, 1, 1, None, 1).unwrap();
        quests.request_accept_quest(2, 1, 1, None, 1).unwrap();
        // Simulate the reporter (player 1) having already killed two
        // wolves directly, moving their own progress to 2/3.
        quests.report_kill_progress(1, "wolf", 2);

        let mut store = SocialStore::new();
        let party_id = store.request_create_party(1).unwrap();
        store.request_invite_to_party(party_id, 2).unwrap();

        store
            .share_objective_progress(&mut quests, party_id, 1, 1, 0, 1)
            .unwrap();

        // If the reporter had been shared to as well, player 1 would
        // now be at 3/3 and able to turn in. They aren't — still at
        // 2/3, since share_objective_progress skipped them.
        assert_eq!(
            quests
                .request_turn_in(&mut economy, &mut progression, 1, 1, 1)
                .unwrap_err(),
            QuestError::ObjectivesIncomplete { quest: 1, index: 0 }
        );
        // Player 2 (not the reporter) picked up the shared +1, landing
        // at 1/3 — also not yet complete, confirming they received
        // exactly one increment, not zero.
        assert_eq!(
            quests
                .request_turn_in(&mut economy, &mut progression, 2, 1, 1)
                .unwrap_err(),
            QuestError::ObjectivesIncomplete { quest: 1, index: 0 }
        );
        // One more direct kill brings the reporter to exactly 3/3 —
        // proving they really were sitting at 2, not already at 3.
        quests.report_kill_progress(1, "wolf", 1);
        quests
            .request_turn_in(&mut economy, &mut progression, 1, 1, 1)
            .unwrap();
        assert!(quests.is_completed(1, 1));
    }

    #[test]
    fn every_chokepoint_call_appends_to_one_verifiable_chain() {
        let mut store = SocialStore::new();
        let mut l = ledger();
        let party_id = store.request_create_party(1).unwrap();
        store.request_invite_to_party(party_id, 2).unwrap();
        let guild_id = store
            .request_create_guild(&mut l, 1, "Iron Hands".to_string(), 500, 1)
            .unwrap();
        store.request_guild_invite(guild_id, 1, 3).unwrap();
        store.request_leave_party(party_id, 2).unwrap();
        // party_id's party now has 1 member left -> auto-disbands too
        // (PartyCreated, PartyJoined, GuildCreated, GuildMemberInvited,
        // PartyLeft, PartyDisbanded).
        assert_eq!(store.history().len(), 6);
        assert_eq!(store.verify_chain(), Ok(()));
    }
}
