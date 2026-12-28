//! Skill tree data: a tree is a table of node definitions, never code —
//! adding a talent or a whole tree is meant to be a data change (design
//! doc §1/§3), so [`SkillTreeTable`] is built once from a `Vec` of
//! [`SkillNodeDef`] and never grown node-by-node at runtime.

use crate::NodeId;
use serde::Deserialize;
use std::collections::HashMap;

/// What a node actually does once unlocked. Kept as light tags rather
/// than inline gameplay numbers — the real stat/ability tables live
/// wherever the combat/crafting/economy systems that consume these ids
/// define them; this crate only needs to know *that* a node grants one of
/// these, for pushing to the client and for other systems to query.
#[derive(Clone, Debug, PartialEq, Eq, Deserialize)]
pub enum NodeEffect {
    StatModifier {
        stat: String,
        magnitude: i32,
    },
    PassiveTrait {
        trait_id: String,
    },
    /// Binds an active ability to the hotbar.
    UnlockAbility {
        ability_id: String,
    },
    /// A crafting tie-in (the economy/crafting design docs' recipe ids).
    UnlockRecipe {
        recipe_id: String,
    },
    /// An economy tie-in — cheaper Exchange fees or vendor prices.
    VendorDiscount {
        pct: u8,
    },
}

/// One node in a skill tree. Every node shares this one shape regardless
/// of which of `min_level`/`skill_point_cost`/`shard_cost` are actually
/// used — a pure level-gate, a pure currency-gate ("hire a trainer") and a
/// hybrid capstone are all just this struct with different fields filled
/// in, not three separate node kinds (design doc §2).
#[derive(Clone, Debug, PartialEq, Eq, Deserialize)]
pub struct SkillNodeDef {
    pub node_id: NodeId,
    pub tree_id: String,
    pub tier: u8,
    /// Every one of these must already be unlocked before this node can
    /// be. A DAG edge list, not a tree-structural parent — a node can
    /// have more than one prerequisite.
    pub prerequisites: Vec<NodeId>,
    pub min_level: Option<u32>,
    pub skill_point_cost: u32,
    /// `None` = not purchasable with Shards at all; `Some(0)` is
    /// deliberately not special-cased as "free" — a node that wants to be
    /// free of a Shard gate simply sets this to `None`.
    pub shard_cost: Option<u64>,
    pub effect: NodeEffect,
}

#[derive(Debug, PartialEq, Eq, thiserror::Error)]
pub enum TreeError {
    #[error("node {0} is listed twice in the same table")]
    DuplicateNode(NodeId),
    #[error("node {node}'s prerequisite {prereq} doesn't exist in this table")]
    UnknownPrerequisite { node: NodeId, prereq: NodeId },
    #[error("node {0} lists itself as its own prerequisite")]
    SelfPrerequisite(NodeId),
    #[error("a prerequisite cycle includes node {0}")]
    Cycle(NodeId),
}

/// A validated, static table of every node across every tree the server
/// knows about. Built once (at startup, or hot-reloaded in editor per the
/// design doc) from data, never mutated per-player — per-player state
/// lives in [`crate::progression::PlayerState`] instead.
#[derive(Debug, Default)]
pub struct SkillTreeTable {
    nodes: HashMap<NodeId, SkillNodeDef>,
}

impl SkillTreeTable {
    /// Validates the whole set before accepting any of it: every
    /// prerequisite must name a node that's also in this call, no node
    /// may name itself, no duplicate ids, and no prerequisite cycle (which
    /// would make every node in it permanently unlockable by nothing).
    pub fn build(nodes: Vec<SkillNodeDef>) -> Result<Self, TreeError> {
        let mut table = HashMap::with_capacity(nodes.len());
        for node in nodes {
            if node.prerequisites.contains(&node.node_id) {
                return Err(TreeError::SelfPrerequisite(node.node_id));
            }
            if table.contains_key(&node.node_id) {
                return Err(TreeError::DuplicateNode(node.node_id));
            }
            table.insert(node.node_id, node);
        }
        for node in table.values() {
            for &prereq in &node.prerequisites {
                if !table.contains_key(&prereq) {
                    return Err(TreeError::UnknownPrerequisite {
                        node: node.node_id,
                        prereq,
                    });
                }
            }
        }
        let built = Self { nodes: table };
        built.check_acyclic()?;
        Ok(built)
    }

    fn check_acyclic(&self) -> Result<(), TreeError> {
        #[derive(Clone, Copy, PartialEq, Eq)]
        enum Mark {
            Visiting,
            Done,
        }
        let mut marks: HashMap<NodeId, Mark> = HashMap::new();

        fn visit(
            id: NodeId,
            nodes: &HashMap<NodeId, SkillNodeDef>,
            marks: &mut HashMap<NodeId, Mark>,
        ) -> Result<(), TreeError> {
            match marks.get(&id) {
                Some(Mark::Done) => return Ok(()),
                Some(Mark::Visiting) => return Err(TreeError::Cycle(id)),
                None => {}
            }
            marks.insert(id, Mark::Visiting);
            if let Some(node) = nodes.get(&id) {
                for &prereq in &node.prerequisites {
                    visit(prereq, nodes, marks)?;
                }
            }
            marks.insert(id, Mark::Done);
            Ok(())
        }

        for &id in self.nodes.keys() {
            visit(id, &self.nodes, &mut marks)?;
        }
        Ok(())
    }

    pub fn get(&self, node: NodeId) -> Option<&SkillNodeDef> {
        self.nodes.get(&node)
    }

    pub fn len(&self) -> usize {
        self.nodes.len()
    }

    pub fn is_empty(&self) -> bool {
        self.nodes.is_empty()
    }

    /// Every unlocked node, besides `node`, that lists it as a
    /// prerequisite — what a respec needs to know before clearing a bit
    /// out from under something that depends on it.
    pub fn dependents_of<'a>(
        &'a self,
        node: NodeId,
        unlocked: &'a crate::bitset::NodeBitset,
    ) -> impl Iterator<Item = NodeId> + 'a {
        self.nodes.values().filter_map(move |n| {
            (n.node_id != node && unlocked.is_set(n.node_id) && n.prerequisites.contains(&node))
                .then_some(n.node_id)
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::bitset::NodeBitset;

    fn node(id: NodeId, prereqs: &[NodeId]) -> SkillNodeDef {
        SkillNodeDef {
            node_id: id,
            tree_id: "Combat".to_string(),
            tier: 0,
            prerequisites: prereqs.to_vec(),
            min_level: None,
            skill_point_cost: 1,
            shard_cost: None,
            effect: NodeEffect::PassiveTrait {
                trait_id: "x".to_string(),
            },
        }
    }

    #[test]
    fn a_valid_dag_builds() {
        let table =
            SkillTreeTable::build(vec![node(1, &[]), node(2, &[1]), node(3, &[1, 2])]).unwrap();
        assert_eq!(table.len(), 3);
        assert!(table.get(2).is_some());
    }

    #[test]
    fn duplicate_node_ids_are_rejected() {
        let err = SkillTreeTable::build(vec![node(1, &[]), node(1, &[])]).unwrap_err();
        assert_eq!(err, TreeError::DuplicateNode(1));
    }

    #[test]
    fn a_prerequisite_naming_a_missing_node_is_rejected() {
        let err = SkillTreeTable::build(vec![node(1, &[99])]).unwrap_err();
        assert_eq!(
            err,
            TreeError::UnknownPrerequisite {
                node: 1,
                prereq: 99
            }
        );
    }

    #[test]
    fn a_node_naming_itself_is_rejected() {
        let err = SkillTreeTable::build(vec![node(1, &[1])]).unwrap_err();
        assert_eq!(err, TreeError::SelfPrerequisite(1));
    }

    #[test]
    fn a_longer_cycle_is_rejected() {
        let err =
            SkillTreeTable::build(vec![node(1, &[2]), node(2, &[3]), node(3, &[1])]).unwrap_err();
        assert!(matches!(err, TreeError::Cycle(_)));
    }

    #[test]
    fn dependents_of_finds_only_unlocked_nodes_that_name_it() {
        let table =
            SkillTreeTable::build(vec![node(1, &[]), node(2, &[1]), node(3, &[1])]).unwrap();
        let mut unlocked = NodeBitset::new();
        unlocked.set(1);
        unlocked.set(2);
        // node 3 depends on 1 too, but is not unlocked, so it must not count.
        let dependents: Vec<NodeId> = table.dependents_of(1, &unlocked).collect();
        assert_eq!(dependents, vec![2]);
    }
}
