//! Quest data: `QuestDef` is a table entry, never code (design doc §1) —
//! adding a quest, a mining contract or a daily is a data change.

use crate::QuestId;
use std::collections::HashMap;

/// Who hands out a quest. An enum over a named NPC and a generic board
/// rather than two quest systems — the content decision (does a realm
/// ship a board at launch) stays open; this is the one data shape either
/// way (design doc §3, "Quest givers and the board").
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum QuestGiverRef {
    NamedNpc(String),
    Board(String),
}

/// One tracked objective. `target_count` is what
/// [`crate::store::ActiveQuestState`] compares its progress counter
/// against to decide an objective is complete.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum ObjectiveDef {
    KillCount {
        target: String,
        count: u32,
    },
    DeliverItem {
        item_def_id: String,
        count: u32,
        destination: String,
    },
    ReachLocation {
        point_id: String,
    },
    InteractWith {
        entity_or_prop_id: String,
    },
    /// Directly covers mining/crafting contracts (design doc §3) — no
    /// special-cased quest type, just this objective kind.
    SubmitCraft {
        recipe_id: String,
        count: u32,
    },
}

impl ObjectiveDef {
    /// How many progress ticks this objective needs before it counts as
    /// complete. `ReachLocation`/`InteractWith` are one-shot (reaching or
    /// interacting either has or hasn't happened); the others carry their
    /// own count.
    pub fn target_count(&self) -> u32 {
        match self {
            ObjectiveDef::KillCount { count, .. } => *count,
            ObjectiveDef::DeliverItem { count, .. } => *count,
            ObjectiveDef::ReachLocation { .. } => 1,
            ObjectiveDef::InteractWith { .. } => 1,
            ObjectiveDef::SubmitCraft { count, .. } => *count,
        }
    }
}

/// What completing a quest grants. `standing` is deliberately absent:
/// the economy design doc marks per-realm Standing as "optional scope,
/// not required for v1," and `nexus_economy` as built has no Standing
/// ledger to credit — adding a field here that silently went nowhere
/// would be worse than leaving it out until that system exists (see
/// ADR-019's "Alternatives considered").
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct RewardBundle {
    pub xp: u64,
    pub shards: Option<u64>,
    pub items: Vec<String>,
    pub bonus_skill_points: u32,
    /// What this quest contributes to `QuestFlag(id)` gates
    /// (`multiplayer-architecture.md` §8's `FastTravel` gate enum) —
    /// this crate is what actually sets and clears these bits.
    pub sets_flags: Vec<QuestId>,
}

/// How often a quest can be turned in again. `Daily`'s "which day is it"
/// is left to the caller as an opaque `epoch: u64` (design doc §7 flags
/// the reset cadence — wall-clock vs. per-player rolling — as an open
/// decision); this crate only compares epochs for equality, so either
/// policy can supply one without this crate caring which.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum RepeatRule {
    Once,
    Daily,
    Unlimited,
}

/// One quest, in full. `prerequisites` deliberately mirrors
/// `nexus_progression::SkillNodeDef::prerequisites` — quest availability
/// and skill-node availability are the same graph-walk, parameterized
/// over which bitset it reads, not two implementations (design doc §3).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct QuestDef {
    pub quest_id: QuestId,
    pub giver: QuestGiverRef,
    /// `None` = available in any realm; `Some(realm)` = only while the
    /// caller reports being in that realm.
    pub realm_scope: Option<String>,
    pub prerequisites: Vec<QuestId>,
    pub min_level: Option<u32>,
    pub objectives: Vec<ObjectiveDef>,
    pub rewards: RewardBundle,
    pub repeatable: RepeatRule,
    /// When true, [`crate::store::QuestStore::report_objective_progress`]
    /// is also called for every other party member within AOI of the
    /// triggering event, not just whoever triggered it — resolves
    /// §7's "party/shared quests" open decision. A member still needs
    /// their own `request_accept_quest` to have anything happen on
    /// their own call; this never implies acceptance (ADR-024).
    pub party_shareable: bool,
}

#[derive(Debug, PartialEq, Eq, thiserror::Error)]
pub enum QuestTableError {
    #[error("quest {0} is listed twice in the same table")]
    DuplicateQuest(QuestId),
    #[error("quest {quest}'s prerequisite {prereq} doesn't exist in this table")]
    UnknownPrerequisite { quest: QuestId, prereq: QuestId },
    #[error("quest {0} lists itself as its own prerequisite")]
    SelfPrerequisite(QuestId),
    #[error("a prerequisite cycle includes quest {0}")]
    Cycle(QuestId),
    #[error("quest {0} has no objectives")]
    NoObjectives(QuestId),
}

/// A validated, static table of every quest the server knows about —
/// built once, never mutated per-player.
#[derive(Debug, Default)]
pub struct QuestTable {
    quests: HashMap<QuestId, QuestDef>,
}

impl QuestTable {
    pub fn build(quests: Vec<QuestDef>) -> Result<Self, QuestTableError> {
        let mut table = HashMap::with_capacity(quests.len());
        for q in quests {
            if q.objectives.is_empty() {
                return Err(QuestTableError::NoObjectives(q.quest_id));
            }
            if q.prerequisites.contains(&q.quest_id) {
                return Err(QuestTableError::SelfPrerequisite(q.quest_id));
            }
            if table.contains_key(&q.quest_id) {
                return Err(QuestTableError::DuplicateQuest(q.quest_id));
            }
            table.insert(q.quest_id, q);
        }
        for q in table.values() {
            for &prereq in &q.prerequisites {
                if !table.contains_key(&prereq) {
                    return Err(QuestTableError::UnknownPrerequisite {
                        quest: q.quest_id,
                        prereq,
                    });
                }
            }
        }
        let built = Self { quests: table };
        built.check_acyclic()?;
        Ok(built)
    }

    fn check_acyclic(&self) -> Result<(), QuestTableError> {
        #[derive(Clone, Copy, PartialEq, Eq)]
        enum Mark {
            Visiting,
            Done,
        }
        let mut marks: HashMap<QuestId, Mark> = HashMap::new();

        fn visit(
            id: QuestId,
            quests: &HashMap<QuestId, QuestDef>,
            marks: &mut HashMap<QuestId, Mark>,
        ) -> Result<(), QuestTableError> {
            match marks.get(&id) {
                Some(Mark::Done) => return Ok(()),
                Some(Mark::Visiting) => return Err(QuestTableError::Cycle(id)),
                None => {}
            }
            marks.insert(id, Mark::Visiting);
            if let Some(q) = quests.get(&id) {
                for &prereq in &q.prerequisites {
                    visit(prereq, quests, marks)?;
                }
            }
            marks.insert(id, Mark::Done);
            Ok(())
        }

        for &id in self.quests.keys() {
            visit(id, &self.quests, &mut marks)?;
        }
        Ok(())
    }

    pub fn get(&self, quest: QuestId) -> Option<&QuestDef> {
        self.quests.get(&quest)
    }

    pub fn len(&self) -> usize {
        self.quests.len()
    }

    pub fn is_empty(&self) -> bool {
        self.quests.is_empty()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn quest(id: QuestId, prereqs: &[QuestId]) -> QuestDef {
        QuestDef {
            quest_id: id,
            giver: QuestGiverRef::Board("concourse_board".to_string()),
            realm_scope: None,
            prerequisites: prereqs.to_vec(),
            min_level: None,
            objectives: vec![ObjectiveDef::ReachLocation {
                point_id: "shrine".to_string(),
            }],
            rewards: RewardBundle {
                xp: 10,
                shards: None,
                items: vec![],
                bonus_skill_points: 0,
                sets_flags: vec![],
            },
            repeatable: RepeatRule::Once,
            party_shareable: false,
        }
    }

    #[test]
    fn a_valid_dag_builds() {
        let table = QuestTable::build(vec![quest(1, &[]), quest(2, &[1])]).unwrap();
        assert_eq!(table.len(), 2);
    }

    #[test]
    fn duplicate_unknown_self_and_cycle_prerequisites_are_all_rejected() {
        assert_eq!(
            QuestTable::build(vec![quest(1, &[]), quest(1, &[])]).unwrap_err(),
            QuestTableError::DuplicateQuest(1)
        );
        assert_eq!(
            QuestTable::build(vec![quest(1, &[99])]).unwrap_err(),
            QuestTableError::UnknownPrerequisite {
                quest: 1,
                prereq: 99
            }
        );
        assert_eq!(
            QuestTable::build(vec![quest(1, &[1])]).unwrap_err(),
            QuestTableError::SelfPrerequisite(1)
        );
        assert!(matches!(
            QuestTable::build(vec![quest(1, &[2]), quest(2, &[1])]).unwrap_err(),
            QuestTableError::Cycle(_)
        ));
    }

    #[test]
    fn a_quest_with_no_objectives_is_rejected() {
        let mut q = quest(1, &[]);
        q.objectives.clear();
        assert_eq!(
            QuestTable::build(vec![q]).unwrap_err(),
            QuestTableError::NoObjectives(1)
        );
    }

    #[test]
    fn objective_target_counts_match_their_kind() {
        assert_eq!(
            ObjectiveDef::KillCount {
                target: "wolf".into(),
                count: 5
            }
            .target_count(),
            5
        );
        assert_eq!(
            ObjectiveDef::ReachLocation {
                point_id: "x".into()
            }
            .target_count(),
            1
        );
    }
}
