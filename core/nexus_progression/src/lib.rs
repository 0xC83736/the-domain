//! # nexus_progression
//!
//! Skill trees, player level/skill-point state, and the single entry
//! point — [`ProgressionStore::request_unlock_node`] — every node unlock
//! goes through (ADR-018, skills-progression-system design doc).
//!
//! Composable per-node gating is the core idea: a node can require a
//! minimum level, a skill-point spend, a Shards spend, or any combination
//! — a pure level-gate and a pure currency-gate ("hire a trainer") are
//! both just a [`tree::SkillNodeDef`] with one gate left empty, not two
//! systems bolted together. A node's Shard cost settles through
//! `nexus_economy::Ledger::apply` directly, so Shard supply stays
//! auditable from one place regardless of whether a Shard left the
//! economy through a vendor purchase or a skill unlock.
//!
//! This crate scaffolds the tree/bitset/unlock/respec core only. The
//! Combat/Traversal/Crafting & Engineering/Trade & Influence trees named
//! in the design doc's §3 are *content* (data to author), not more of
//! this crate's own code, and `nexus_quests`' bonus-skill-point rewards
//! are that crate's job to call [`ProgressionStore::grant_level`] (or a
//! sibling entry point) for, once it exists — not built here.
//!
//! [`SkillNodeDef`]/[`NodeEffect`] derive `Deserialize` so that content
//! can actually be authored as data (PR #79): see
//! `nexus_server::builtin_skill_tree` for the one global tree every
//! realm server loads — **not** per-realm content, per this doc's own
//! §1 design goal ("global, not realm-walled"). [`SkillTreeTable`]
//! itself has no notion of "which realm" at all; it's deliberately just
//! a flat, validated node table, with [`SkillNodeDef::tree_id`] the only
//! thing distinguishing Combat from Traversal from the others *within*
//! that one table.

mod bitset;
mod progression;
mod store;
mod tree;

pub use bitset::NodeBitset;
pub use progression::{
    PlayerProgressionComponent, ProgressionChain, ProgressionEvent, ProgressionReason,
};
pub use store::ProgressionStore;
pub use tree::{NodeEffect, SkillNodeDef, SkillTreeTable, TreeError};

/// A node's id. A bare `u32` (not a newtype) to keep the bitset and the
/// wire-friendly FFI surface this will eventually need as plain integers —
/// matches `nexus_economy::PlayerId` being a bare `u64` for the same
/// reason.
pub type NodeId = u32;

/// Everything [`ProgressionStore::request_unlock_node`] and
/// `request_respec_node` can refuse with. Every variant is a refusal of
/// the whole call — nothing is partially applied.
#[derive(Debug, PartialEq, Eq, thiserror::Error)]
pub enum UnlockError {
    #[error("node {0} doesn't exist in this tree")]
    NodeNotFound(NodeId),
    #[error("node {0} is already unlocked")]
    AlreadyUnlocked(NodeId),
    #[error("node {0} isn't unlocked, so it can't be respecced")]
    NotUnlocked(NodeId),
    #[error("prerequisite node {0} isn't unlocked yet")]
    MissingPrerequisite(NodeId),
    #[error("needs level {need}, have {have}")]
    LevelTooLow { have: u32, need: u32 },
    #[error("needs {need} skill points, have {have}")]
    InsufficientSkillPoints { have: u32, need: u32 },
    #[error("a level-up can't move a player from level {have} back to {requested}")]
    LevelWentBackwards { have: u32, requested: u32 },
    #[error("{0:?} still depend on this node — respec them first")]
    HasDependents(Vec<NodeId>),
    #[error(transparent)]
    Economy(#[from] nexus_economy::EconomyError),
}

#[cfg(test)]
mod tests {
    use super::*;
    use nexus_economy::{Ledger, PlayerId, Reason};
    use tree::{NodeEffect, SkillNodeDef};

    /// An end-to-end smoke test for the shape `nexus_quests` and the
    /// skill-tree UI will actually drive: level up, spend a free point on
    /// a level-gated node, then buy a "hire a trainer" node with Shards
    /// earned elsewhere — checking the bitset, the skill-point budget and
    /// the Shard balance all end up consistent together.
    #[test]
    fn a_level_gated_node_then_a_shard_gated_node_both_settle_correctly() {
        let tree = SkillTreeTable::build(vec![
            SkillNodeDef {
                node_id: 1,
                tree_id: "Combat".to_string(),
                tier: 0,
                prerequisites: vec![],
                min_level: Some(2),
                skill_point_cost: 1,
                shard_cost: None,
                effect: NodeEffect::PassiveTrait {
                    trait_id: "iron_grip".to_string(),
                },
            },
            SkillNodeDef {
                node_id: 2,
                tree_id: "Trade & Influence".to_string(),
                tier: 0,
                prerequisites: vec![],
                min_level: None,
                skill_point_cost: 0,
                shard_cost: Some(200),
                effect: NodeEffect::VendorDiscount { pct: 5 },
            },
        ])
        .unwrap();
        let mut store = ProgressionStore::new(tree);
        let mut economy = Ledger::new();
        const PLAYER: PlayerId = 7;

        store.grant_level(PLAYER, 2, 1).unwrap();
        store.request_unlock_node(&mut economy, PLAYER, 1).unwrap();
        assert!(store.is_unlocked(PLAYER, 1));
        assert_eq!(store.progression(PLAYER).skill_points_available(), 0);

        economy
            .apply(None, Some(PLAYER), 200, Reason::QuestReward)
            .unwrap();
        store.request_unlock_node(&mut economy, PLAYER, 2).unwrap();
        assert!(store.is_unlocked(PLAYER, 2));
        assert_eq!(economy.balance(PLAYER), 0);
        economy.verify_chain().unwrap();
    }
}
