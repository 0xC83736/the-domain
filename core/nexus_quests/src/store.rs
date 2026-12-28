//! The player-facing quest log and its three chokepoints
//! (`request_accept_quest`, `report_objective_progress`,
//! `request_turn_in`) — design doc §3.

use crate::def::{ObjectiveDef, QuestDef, QuestTable, RepeatRule};
use crate::ledger::{QuestChain, QuestEvent};
use crate::leveling::{apply_xp_gain, LevelTable};
use crate::QuestId;
use nexus_economy::{Ledger, Reason};
use nexus_progression::{NodeBitset, ProgressionStore};
use std::collections::HashMap;

pub type PlayerId = u64;

#[derive(Debug, thiserror::Error, PartialEq, Eq)]
pub enum QuestError {
    #[error("quest {0} doesn't exist in this table")]
    QuestNotFound(QuestId),
    #[error("quest {0} is already active for this player")]
    AlreadyActive(QuestId),
    #[error("quest {0} was already completed and isn't repeatable")]
    AlreadyCompleted(QuestId),
    #[error("quest {0} was already turned in this epoch")]
    OnCooldown(QuestId),
    #[error("quest {quest} needs prerequisite {prereq} first")]
    MissingPrerequisite { quest: QuestId, prereq: QuestId },
    #[error("needs level {need}, player is level {have}")]
    LevelTooLow { have: u32, need: u32 },
    #[error("quest {quest} is scoped to realm {expected:?}, player is in {got:?}")]
    WrongRealm {
        quest: QuestId,
        expected: String,
        got: Option<String>,
    },
    #[error("quest {0} isn't active for this player")]
    NotActive(QuestId),
    #[error("objective {index} of quest {quest} isn't finished yet")]
    ObjectivesIncomplete { quest: QuestId, index: usize },
    #[error(transparent)]
    Economy(#[from] nexus_economy::EconomyError),
}

/// In-progress counters for one active quest. Only objective progress —
/// once a quest completes it moves out of here into the `completed`
/// bitset, so this never grows unbounded (design doc §3).
#[derive(Debug, Clone, Default)]
pub struct ActiveQuestState {
    progress: Vec<u32>,
}

impl ActiveQuestState {
    fn new(objective_count: usize) -> Self {
        Self {
            progress: vec![0; objective_count],
        }
    }
}

#[derive(Debug, Default)]
struct PlayerQuestState {
    active: HashMap<QuestId, ActiveQuestState>,
    /// One bit per `quest_id` — same flat-cost reasoning as
    /// `nexus_progression`'s `UnlockedNodesComponent`.
    completed: NodeBitset,
    /// Backing store for `QuestFlag(id)` (`multiplayer-architecture.md`
    /// §8's `FastTravel` gate enum).
    flags: NodeBitset,
    /// Which epoch a `Daily` quest last paid out in — compared for
    /// equality only; the caller decides what an epoch means (design
    /// doc §7 leaves the reset cadence open).
    last_completed_epoch: HashMap<QuestId, u64>,
}

/// All quest state for every player, plus the validated quest table and
/// the level table `apply_xp_gain` resolves against.
#[derive(Debug)]
pub struct QuestStore {
    quests: QuestTable,
    level_table: LevelTable,
    players: HashMap<PlayerId, PlayerQuestState>,
    chain: QuestChain,
}

impl QuestStore {
    pub fn new(quests: QuestTable, level_table: LevelTable) -> Self {
        Self {
            quests,
            level_table,
            players: HashMap::new(),
            chain: QuestChain::new(),
        }
    }

    pub fn quests(&self) -> &QuestTable {
        &self.quests
    }

    /// Lets a caller outside this crate (namely `nexus_combat::resolve_kill`)
    /// call [`crate::apply_xp_gain`] with the same level table this store
    /// already resolves quest-reward XP against — one level curve, not a
    /// second copy per XP source.
    pub fn level_table(&self) -> &LevelTable {
        &self.level_table
    }

    pub fn history(&self) -> &[QuestEvent] {
        self.chain.history()
    }

    /// The kill-resolution join point (combat doc §5) calls this instead
    /// of `report_objective_progress`: a kill doesn't know which quest or
    /// objective index it's feeding, only the target's tag(s). Walks the
    /// player's *active* quests for `KillCount` objectives whose `target`
    /// matches `target_tag` and increments each one — same progress-ticks
    /// aren't-chain-logged behavior as `report_objective_progress`, same
    /// saturating-at-target behavior too. A target tag matching no active
    /// objective (or no active quests at all) is a quiet no-op, not an
    /// error — most kills don't feed any quest.
    ///
    /// Returns every `(quest, objective_index)` pair this call actually
    /// touched for `player` — a kill doesn't otherwise expose which
    /// quest/objective it fed, and a caller that wants to fan the same
    /// progress out to a party (`nexus_social::SocialStore::share_objective_progress`)
    /// needs exactly that pair to do it, rather than re-deriving it by
    /// re-walking the quest table itself.
    pub fn report_kill_progress(
        &mut self,
        player: PlayerId,
        target_tag: &str,
        delta: u32,
    ) -> Vec<(QuestId, usize)> {
        let active_ids: Vec<QuestId> = match self.players.get(&player) {
            Some(state) => state.active.keys().copied().collect(),
            None => return Vec::new(),
        };

        let mut increments: Vec<(QuestId, usize, u32)> = Vec::new();
        for quest_id in active_ids {
            if let Some(def) = self.quests.get(quest_id) {
                for (index, obj) in def.objectives.iter().enumerate() {
                    if let ObjectiveDef::KillCount { target, .. } = obj {
                        if target == target_tag {
                            increments.push((quest_id, index, obj.target_count()));
                        }
                    }
                }
            }
        }

        if increments.is_empty() {
            return Vec::new();
        }
        let mut touched = Vec::with_capacity(increments.len());
        if let Some(state) = self.players.get_mut(&player) {
            for (quest_id, index, cap) in increments {
                if let Some(active) = state.active.get_mut(&quest_id) {
                    if let Some(slot) = active.progress.get_mut(index) {
                        *slot = (*slot + delta).min(cap);
                    }
                }
                touched.push((quest_id, index));
            }
        }
        touched
    }

    pub fn is_flag_set(&self, player: PlayerId, flag: QuestId) -> bool {
        self.players
            .get(&player)
            .map(|p| p.flags.is_set(flag))
            .unwrap_or(false)
    }

    pub fn is_completed(&self, player: PlayerId, quest: QuestId) -> bool {
        self.players
            .get(&player)
            .map(|p| p.completed.is_set(quest))
            .unwrap_or(false)
    }

    fn def(&self, quest: QuestId) -> Result<&QuestDef, QuestError> {
        self.quests
            .get(quest)
            .ok_or(QuestError::QuestNotFound(quest))
    }

    /// Public read of a quest's definition — lets a caller (e.g.
    /// `nexus_social`'s party-share loop) check `party_shareable` before
    /// deciding whether to fan a progress report out to a whole party,
    /// without this crate needing to know parties exist (ADR-024).
    pub fn quest_def(&self, quest: QuestId) -> Result<&QuestDef, QuestError> {
        self.def(quest)
    }

    /// Chokepoint 1: can `player` start `quest` right now. Nothing else
    /// is permitted to insert into `active` (design doc §3).
    pub fn request_accept_quest(
        &mut self,
        player: PlayerId,
        quest: QuestId,
        player_level: u32,
        current_realm: Option<&str>,
        epoch: u64,
    ) -> Result<(), QuestError> {
        let def = self.def(quest)?.clone();
        let state = self.players.entry(player).or_default();

        if state.active.contains_key(&quest) {
            return Err(QuestError::AlreadyActive(quest));
        }
        match def.repeatable {
            RepeatRule::Once => {
                if state.completed.is_set(quest) {
                    return Err(QuestError::AlreadyCompleted(quest));
                }
            }
            RepeatRule::Daily => {
                if state.last_completed_epoch.get(&quest) == Some(&epoch) {
                    return Err(QuestError::OnCooldown(quest));
                }
            }
            RepeatRule::Unlimited => {}
        }
        for &prereq in &def.prerequisites {
            if !state.completed.is_set(prereq) {
                return Err(QuestError::MissingPrerequisite { quest, prereq });
            }
        }
        if let Some(need) = def.min_level {
            if player_level < need {
                return Err(QuestError::LevelTooLow {
                    have: player_level,
                    need,
                });
            }
        }
        if let Some(expected) = &def.realm_scope {
            if current_realm != Some(expected.as_str()) {
                return Err(QuestError::WrongRealm {
                    quest,
                    expected: expected.clone(),
                    got: current_realm.map(str::to_string),
                });
            }
        }

        state
            .active
            .insert(quest, ActiveQuestState::new(def.objectives.len()));
        self.chain.append(QuestEvent::accepted(player, quest));
        Ok(())
    }

    /// Chokepoint 2: increments one objective's counter. Only ever
    /// called by the gameplay system that owns the underlying event
    /// (combat, crafting, interaction) — never client-callable (design
    /// doc §4) — so a malicious caller already had to get past whatever
    /// gates that system itself enforces.
    pub fn report_objective_progress(
        &mut self,
        player: PlayerId,
        quest: QuestId,
        objective_index: usize,
        delta: u32,
    ) -> Result<(), QuestError> {
        let def = self.def(quest)?;
        let target = def
            .objectives
            .get(objective_index)
            .map(ObjectiveDef::target_count)
            .unwrap_or(0);
        let state = self
            .players
            .get_mut(&player)
            .ok_or(QuestError::NotActive(quest))?;
        let active = state
            .active
            .get_mut(&quest)
            .ok_or(QuestError::NotActive(quest))?;
        if let Some(slot) = active.progress.get_mut(objective_index) {
            *slot = (*slot + delta).min(target);
        }
        Ok(())
    }

    /// Chokepoint 3: settles XP, Shards, flags and the completed bit in
    /// one call. The only place any of those four things changes.
    pub fn request_turn_in(
        &mut self,
        economy: &mut Ledger,
        progression: &mut ProgressionStore,
        player: PlayerId,
        quest: QuestId,
        epoch: u64,
    ) -> Result<&QuestEvent, QuestError> {
        let def = self.def(quest)?.clone();
        {
            let state = self
                .players
                .get(&player)
                .ok_or(QuestError::NotActive(quest))?;
            let active = state
                .active
                .get(&quest)
                .ok_or(QuestError::NotActive(quest))?;
            for (index, obj) in def.objectives.iter().enumerate() {
                let have = active.progress.get(index).copied().unwrap_or(0);
                if have < obj.target_count() {
                    return Err(QuestError::ObjectivesIncomplete { quest, index });
                }
            }
        }

        let xp_outcome = apply_xp_gain(progression, &self.level_table, player, def.rewards.xp);

        if let Some(shards) = def.rewards.shards {
            economy.apply(None, Some(player), shards, Reason::QuestReward)?;
        }

        let state = self.players.entry(player).or_default();
        state.active.remove(&quest);
        match def.repeatable {
            RepeatRule::Once => {
                state.completed.set(quest);
            }
            RepeatRule::Daily => {
                state.last_completed_epoch.insert(quest, epoch);
            }
            RepeatRule::Unlimited => {}
        }
        for &flag in &def.rewards.sets_flags {
            state.flags.set(flag);
        }

        let event = QuestEvent::turned_in(
            player,
            quest,
            def.rewards.xp,
            def.rewards.shards,
            xp_outcome.levels_gained,
        );
        Ok(self.chain.append(event))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::def::{QuestGiverRef, RewardBundle};
    use nexus_progression::SkillTreeTable;

    fn simple_quest(id: QuestId, prereqs: &[QuestId]) -> QuestDef {
        QuestDef {
            quest_id: id,
            giver: QuestGiverRef::Board("concourse_board".to_string()),
            realm_scope: None,
            prerequisites: prereqs.to_vec(),
            min_level: None,
            objectives: vec![ObjectiveDef::KillCount {
                target: "wolf".to_string(),
                count: 3,
            }],
            rewards: RewardBundle {
                xp: 50,
                shards: Some(20),
                items: vec![],
                bonus_skill_points: 0,
                sets_flags: vec![],
            },
            repeatable: RepeatRule::Once,
            party_shareable: false,
        }
    }

    fn harness(defs: Vec<QuestDef>) -> (QuestStore, Ledger, ProgressionStore) {
        let store = QuestStore::new(
            QuestTable::build(defs).unwrap(),
            LevelTable::new(1).with_threshold(1000),
        );
        (
            store,
            Ledger::new(),
            ProgressionStore::new(SkillTreeTable::build(vec![]).unwrap()),
        )
    }

    #[test]
    fn full_accept_progress_turn_in_cycle_settles_xp_shards_and_completion() {
        let (mut quests, mut economy, mut progression) = harness(vec![simple_quest(1, &[])]);
        quests.request_accept_quest(1, 1, 1, None, 0).unwrap();
        quests.report_objective_progress(1, 1, 0, 3).unwrap();
        quests
            .request_turn_in(&mut economy, &mut progression, 1, 1, 0)
            .unwrap();

        assert!(quests.is_completed(1, 1));
        assert_eq!(economy.balance(1), 20);
        assert_eq!(progression.progression(1).xp, 50);
        assert_eq!(quests.history().len(), 2);
    }

    #[test]
    fn turning_in_before_objectives_are_complete_is_refused() {
        let (mut quests, mut economy, mut progression) = harness(vec![simple_quest(1, &[])]);
        quests.request_accept_quest(1, 1, 1, None, 0).unwrap();
        quests.report_objective_progress(1, 1, 0, 1).unwrap();
        let err = quests
            .request_turn_in(&mut economy, &mut progression, 1, 1, 0)
            .unwrap_err();
        assert_eq!(err, QuestError::ObjectivesIncomplete { quest: 1, index: 0 });
        assert_eq!(economy.balance(1), 0);
    }

    #[test]
    fn a_once_quest_cannot_be_re_accepted_after_completion() {
        let (mut quests, mut economy, mut progression) = harness(vec![simple_quest(1, &[])]);
        quests.request_accept_quest(1, 1, 1, None, 0).unwrap();
        quests.report_objective_progress(1, 1, 0, 3).unwrap();
        quests
            .request_turn_in(&mut economy, &mut progression, 1, 1, 0)
            .unwrap();
        assert_eq!(
            quests.request_accept_quest(1, 1, 1, None, 0).unwrap_err(),
            QuestError::AlreadyCompleted(1)
        );
    }

    #[test]
    fn a_missing_prerequisite_blocks_accept() {
        let (mut quests, _economy, _progression) =
            harness(vec![simple_quest(1, &[]), simple_quest(2, &[1])]);
        assert_eq!(
            quests.request_accept_quest(1, 2, 1, None, 0).unwrap_err(),
            QuestError::MissingPrerequisite {
                quest: 2,
                prereq: 1
            }
        );
    }

    #[test]
    fn a_realm_scoped_quest_is_refused_outside_its_realm() {
        let mut def = simple_quest(1, &[]);
        def.realm_scope = Some("regolith".to_string());
        let (mut quests, _economy, _progression) = harness(vec![def]);
        assert_eq!(
            quests
                .request_accept_quest(1, 1, 1, Some("concourse"), 0)
                .unwrap_err(),
            QuestError::WrongRealm {
                quest: 1,
                expected: "regolith".to_string(),
                got: Some("concourse".to_string())
            }
        );
        assert!(quests
            .request_accept_quest(1, 1, 1, Some("regolith"), 0)
            .is_ok());
    }

    #[test]
    fn a_daily_quest_can_be_re_accepted_in_a_new_epoch_but_not_the_same_one() {
        let mut def = simple_quest(1, &[]);
        def.repeatable = RepeatRule::Daily;
        let (mut quests, mut economy, mut progression) = harness(vec![def]);

        quests.request_accept_quest(1, 1, 1, None, 0).unwrap();
        quests.report_objective_progress(1, 1, 0, 3).unwrap();
        quests
            .request_turn_in(&mut economy, &mut progression, 1, 1, 0)
            .unwrap();

        assert_eq!(
            quests.request_accept_quest(1, 1, 1, None, 0).unwrap_err(),
            QuestError::OnCooldown(1)
        );
        assert!(quests.request_accept_quest(1, 1, 1, None, 1).is_ok());
    }

    #[test]
    fn turn_in_sets_quest_flags_for_fast_travel_gates() {
        let mut def = simple_quest(1, &[]);
        def.rewards.sets_flags = vec![77];
        let (mut quests, mut economy, mut progression) = harness(vec![def]);
        quests.request_accept_quest(1, 1, 1, None, 0).unwrap();
        quests.report_objective_progress(1, 1, 0, 3).unwrap();
        quests
            .request_turn_in(&mut economy, &mut progression, 1, 1, 0)
            .unwrap();
        assert!(quests.is_flag_set(1, 77));
    }

    #[test]
    fn progress_cannot_be_reported_against_a_quest_that_was_never_accepted() {
        let (mut quests, _e, _p) = harness(vec![simple_quest(1, &[])]);
        assert_eq!(
            quests.report_objective_progress(1, 1, 0, 1).unwrap_err(),
            QuestError::NotActive(1)
        );
    }

    #[test]
    fn report_kill_progress_advances_only_matching_active_kill_count_objectives() {
        let (mut quests, mut economy, mut progression) = harness(vec![simple_quest(1, &[])]); // simple_quest's objective targets "wolf"
        quests.request_accept_quest(1, 1, 1, None, 0).unwrap();

        // A kill tagged "boar" matches nothing active — quiet no-op.
        quests.report_kill_progress(1, "boar", 1);
        quests
            .request_turn_in(&mut economy, &mut progression, 1, 1, 0)
            .unwrap_err();

        // Three "wolf" kills satisfy the objective without ever calling
        // report_objective_progress by quest/objective index directly.
        quests.report_kill_progress(1, "wolf", 3);
        quests
            .request_turn_in(&mut economy, &mut progression, 1, 1, 0)
            .unwrap();
        assert!(quests.is_completed(1, 1));
    }

    #[test]
    fn report_kill_progress_returns_the_touched_quest_and_objective() {
        let (mut quests, _e, _p) = harness(vec![simple_quest(1, &[])]); // objective targets "wolf"
        quests.request_accept_quest(1, 1, 1, None, 0).unwrap();

        // A tag matching nothing active returns an empty list.
        assert_eq!(quests.report_kill_progress(1, "boar", 1), Vec::new());

        // A matching kill reports exactly the (quest, objective_index)
        // it incremented — what a caller like nexus_social's quest-sharing
        // fan-out needs to re-apply the same progress to party members.
        assert_eq!(quests.report_kill_progress(1, "wolf", 1), vec![(1, 0)]);
    }

    #[test]
    fn report_kill_progress_for_a_player_with_no_active_quests_is_a_quiet_no_op() {
        let (mut quests, _e, _p) = harness(vec![simple_quest(1, &[])]);
        quests.report_kill_progress(42, "wolf", 1); // player 42 never accepted anything
    }
}
