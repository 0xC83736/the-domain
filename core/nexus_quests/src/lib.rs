//! `nexus_quests` — the third chokepoint crate (ADR-019), after
//! `nexus_economy` and `nexus_progression`. Implements
//! `quest-experience-leveling-system.md`:
//!
//! - **XP & leveling** ([`leveling`]) — the concrete `apply_xp_gain` the
//!   progression design doc deferred as "existing/assumed."
//! - **Quest data** ([`def`]) — a validated, static `QuestTable`; quests
//!   are data, never code, same philosophy as `SkillTreeTable`.
//! - **Player quest state and its three chokepoints** ([`store`]) —
//!   `request_accept_quest`, `report_objective_progress` (not
//!   client-callable — only a server gameplay system calls it),
//!   `request_turn_in`.
//! - **Its own hash-chained audit trail** ([`ledger`]), separate from
//!   the economy and skill-point chains.

mod def;
mod ledger;
mod leveling;
mod store;

pub use def::{
    ObjectiveDef, QuestDef, QuestGiverRef, QuestTable, QuestTableError, RepeatRule, RewardBundle,
};
pub use ledger::{QuestChain, QuestEvent, QuestEventKind, QuestEventPayload};
pub use leveling::{apply_xp_gain, LevelTable, LevelUpOutcome};
pub use store::{ActiveQuestState, PlayerId, QuestError, QuestStore};

/// Deliberately a plain `u32`, not re-exported from anywhere else — same
/// reasoning `nexus_economy::PlayerId` and `nexus_progression::NodeId`
/// give for staying leaf-crate-local types rather than reaching into a
/// sibling or into `nexus_net`.
pub type QuestId = u32;

#[cfg(test)]
mod tests {
    use super::*;
    use nexus_economy::Ledger;
    use nexus_progression::{ProgressionStore, SkillTreeTable};

    #[test]
    fn a_quest_chain_turn_in_settles_xp_shards_and_a_level_up_together() {
        let table = QuestTable::build(vec![QuestDef {
            quest_id: 1,
            giver: QuestGiverRef::NamedNpc("depot_foreman".to_string()),
            realm_scope: None,
            prerequisites: vec![],
            min_level: None,
            objectives: vec![ObjectiveDef::SubmitCraft {
                recipe_id: "iron_ingot".to_string(),
                count: 1,
            }],
            rewards: RewardBundle {
                xp: 500,
                shards: Some(15),
                items: vec![],
                bonus_skill_points: 0,
                sets_flags: vec![42],
            },
            repeatable: RepeatRule::Once,
            party_shareable: false,
        }])
        .unwrap();

        let mut quests = QuestStore::new(table, LevelTable::new(1).with_threshold(200));
        let mut economy = Ledger::new();
        let mut progression = ProgressionStore::new(SkillTreeTable::build(vec![]).unwrap());

        quests.request_accept_quest(7, 1, 1, None, 0).unwrap();
        quests.report_objective_progress(7, 1, 0, 1).unwrap();
        quests
            .request_turn_in(&mut economy, &mut progression, 7, 1, 0)
            .unwrap();

        assert!(quests.is_completed(7, 1));
        assert!(quests.is_flag_set(7, 42));
        assert_eq!(economy.balance(7), 15);
        assert_eq!(progression.progression(7).level, 2); // 500 xp crosses the 200 threshold
        assert_eq!(quests.history().len(), 2);
    }
}
