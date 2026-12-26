//! [`ProgressionStore`]: the per-player state plus the single entry
//! points — `request_unlock_node` and `request_respec_node` — everything
//! else is meant to call instead of touching a bit or a skill-point count
//! directly (design doc §4).

use crate::progression::{PlayerProgressionComponent, ProgressionChain, ProgressionReason};
use crate::tree::SkillTreeTable;
use crate::{bitset::NodeBitset, NodeId, UnlockError};
use nexus_economy::{Ledger, PlayerId, Reason};
use std::collections::HashMap;

struct PlayerState {
    progression: PlayerProgressionComponent,
    unlocked: NodeBitset,
}

/// Owns the static tree definitions, every player's progression/unlocked
/// state, and the audit chain behind it. One instance per realm server (or
/// per whatever persistence tier eventually owns this — see the roadmap
/// note in the crate root docs); there is no cross-player shared mutable
/// state here beyond the read-only `tree`.
pub struct ProgressionStore {
    tree: SkillTreeTable,
    players: HashMap<PlayerId, PlayerState>,
    chain: ProgressionChain,
}

impl ProgressionStore {
    pub fn new(tree: SkillTreeTable) -> Self {
        Self {
            tree,
            players: HashMap::new(),
            chain: ProgressionChain::new(),
        }
    }

    pub fn tree(&self) -> &SkillTreeTable {
        &self.tree
    }

    fn player_mut(&mut self, player: PlayerId) -> &mut PlayerState {
        self.players.entry(player).or_insert_with(|| PlayerState {
            progression: PlayerProgressionComponent::new(player),
            unlocked: NodeBitset::new(),
        })
    }

    pub fn progression(&self, player: PlayerId) -> PlayerProgressionComponent {
        self.players
            .get(&player)
            .map(|s| s.progression)
            .unwrap_or_else(|| PlayerProgressionComponent::new(player))
    }

    pub fn is_unlocked(&self, player: PlayerId, node: NodeId) -> bool {
        self.players
            .get(&player)
            .is_some_and(|s| s.unlocked.is_set(node))
    }

    pub fn history(&self) -> &[crate::progression::ProgressionEvent] {
        self.chain.history()
    }

    /// Adds raw XP with no level resolution of its own — the level-table
    /// lookup and the skill-point award that follows crossing a threshold
    /// are `nexus_quests::apply_xp_gain`'s job (it owns the level table
    /// and calls back into [`Self::grant_level`] once it knows the new
    /// level), not this crate's. Returns the player's new XP total.
    /// Not logged to the skill-point chain — that chain's replay guarantee
    /// is scoped to skill points, not XP; see ADR-018.
    pub fn credit_xp(&mut self, player: PlayerId, amount: u64) -> u64 {
        let state = self.player_mut(player);
        state.progression.xp = state.progression.xp.saturating_add(amount);
        state.progression.xp
    }

    /// A level-up (or a milestone quest's bonus) awarding skill points.
    /// `new_level` must not go backwards — levels are assumed monotonic,
    /// matching "an existing/assumed gameplay system" driving XP per the
    /// design doc §4.
    pub fn grant_level(
        &mut self,
        player: PlayerId,
        new_level: u32,
        skill_points_awarded: u32,
    ) -> Result<(), UnlockError> {
        let state = self.player_mut(player);
        if new_level < state.progression.level {
            return Err(UnlockError::LevelWentBackwards {
                have: state.progression.level,
                requested: new_level,
            });
        }
        state.progression.level = new_level;
        state.progression.skill_points_total += skill_points_awarded;
        self.chain.append(
            player,
            skill_points_awarded as i64,
            ProgressionReason::LevelGrant { level: new_level },
        );
        Ok(())
    }

    /// The single entry point for unlocking a node: checks the node
    /// exists and isn't already unlocked, that every prerequisite is
    /// unlocked, the level gate (if any), the skill-point budget (if any
    /// is spent), and — if the node has a `shard_cost` — settles it
    /// through `economy` before this call commits anything of its own.
    /// Nothing is written (no bit set, no skill points deducted, no chain
    /// entry) unless every check, Shard debit included, succeeds.
    pub fn request_unlock_node(
        &mut self,
        economy: &mut Ledger,
        player: PlayerId,
        node: NodeId,
    ) -> Result<(), UnlockError> {
        let def = self
            .tree
            .get(node)
            .ok_or(UnlockError::NodeNotFound(node))?
            .clone();
        if self.is_unlocked(player, node) {
            return Err(UnlockError::AlreadyUnlocked(node));
        }
        for &prereq in &def.prerequisites {
            if !self.is_unlocked(player, prereq) {
                return Err(UnlockError::MissingPrerequisite(prereq));
            }
        }
        let progression = self.progression(player);
        if let Some(min_level) = def.min_level {
            if progression.level < min_level {
                return Err(UnlockError::LevelTooLow {
                    have: progression.level,
                    need: min_level,
                });
            }
        }
        if progression.skill_points_available() < def.skill_point_cost {
            return Err(UnlockError::InsufficientSkillPoints {
                have: progression.skill_points_available(),
                need: def.skill_point_cost,
            });
        }
        // The Shard debit is the last check and the only one with an
        // external side effect: if it fails, nothing above has mutated
        // anything in this store yet.
        if let Some(shard_cost) = def.shard_cost {
            economy.apply(Some(player), None, shard_cost, Reason::SkillTraining)?;
        }

        let state = self.player_mut(player);
        state.unlocked.set(node);
        state.progression.skill_points_spent += def.skill_point_cost;
        self.chain.append(
            player,
            -(def.skill_point_cost as i64),
            ProgressionReason::NodeUnlock { node_id: node },
        );
        Ok(())
    }

    /// Refunds the skill points spent on `node` (never its Shard cost —
    /// design doc §5) for a flat `respec_shard_cost`, settled through
    /// `economy`. Refused if any other currently-unlocked node names
    /// `node` as a prerequisite: clearing a bit out from under a
    /// dependent would leave that dependent's own prerequisite check
    /// permanently unsatisfiable, so a caller must respec the dependents
    /// first (the design doc flags this cascade as an implementation
    /// choice; this crate picks "block, don't auto-cascade").
    pub fn request_respec_node(
        &mut self,
        economy: &mut Ledger,
        player: PlayerId,
        node: NodeId,
        respec_shard_cost: u64,
    ) -> Result<(), UnlockError> {
        let def = self
            .tree
            .get(node)
            .ok_or(UnlockError::NodeNotFound(node))?
            .clone();
        if !self.is_unlocked(player, node) {
            return Err(UnlockError::NotUnlocked(node));
        }
        let unlocked = &self.players.get(&player).expect("just checked").unlocked;
        let dependents: Vec<NodeId> = self.tree.dependents_of(node, unlocked).collect();
        if !dependents.is_empty() {
            return Err(UnlockError::HasDependents(dependents));
        }

        if respec_shard_cost > 0 {
            economy.apply(Some(player), None, respec_shard_cost, Reason::Respec)?;
        }

        let state = self.player_mut(player);
        state.unlocked.clear(node);
        state.progression.skill_points_spent -= def.skill_point_cost;
        self.chain.append(
            player,
            def.skill_point_cost as i64,
            ProgressionReason::NodeRespec { node_id: node },
        );
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::tree::{NodeEffect, SkillNodeDef};

    fn ability_node(
        id: NodeId,
        min_level: Option<u32>,
        sp: u32,
        shards: Option<u64>,
    ) -> SkillNodeDef {
        SkillNodeDef {
            node_id: id,
            tree_id: "Combat".to_string(),
            tier: 0,
            prerequisites: vec![],
            min_level,
            skill_point_cost: sp,
            shard_cost: shards,
            effect: NodeEffect::UnlockAbility {
                ability_id: "riposte".to_string(),
            },
        }
    }

    fn store_with(nodes: Vec<SkillNodeDef>) -> ProgressionStore {
        ProgressionStore::new(SkillTreeTable::build(nodes).unwrap())
    }

    #[test]
    fn credit_xp_accumulates_and_never_touches_level_or_points() {
        let mut store = ProgressionStore::new(SkillTreeTable::build(vec![]).unwrap());
        assert_eq!(store.credit_xp(1, 40), 40);
        assert_eq!(store.credit_xp(1, 10), 50);
        let p = store.progression(1);
        assert_eq!(p.xp, 50);
        assert_eq!(p.level, 1);
        assert_eq!(p.skill_points_available(), 0);
    }

    #[test]
    fn level_gated_free_node_needs_only_level_and_points() {
        let mut store = store_with(vec![ability_node(1, Some(5), 1, None)]);
        let mut economy = Ledger::new();
        const PLAYER: PlayerId = 1;

        let err = store
            .request_unlock_node(&mut economy, PLAYER, 1)
            .unwrap_err();
        assert_eq!(err, UnlockError::LevelTooLow { have: 1, need: 5 });

        store.grant_level(PLAYER, 5, 2).unwrap();
        store.request_unlock_node(&mut economy, PLAYER, 1).unwrap();
        assert!(store.is_unlocked(PLAYER, 1));
        assert_eq!(store.progression(PLAYER).skill_points_available(), 1);
    }

    #[test]
    fn currency_gated_node_spends_shards_through_economy() {
        let mut store = store_with(vec![ability_node(1, None, 0, Some(100))]);
        let mut economy = Ledger::new();
        const PLAYER: PlayerId = 1;

        let err = store
            .request_unlock_node(&mut economy, PLAYER, 1)
            .unwrap_err();
        assert!(matches!(err, UnlockError::Economy(_)));
        assert!(!store.is_unlocked(PLAYER, 1));

        economy
            .apply(None, Some(PLAYER), 100, nexus_economy::Reason::QuestReward)
            .unwrap();
        store.request_unlock_node(&mut economy, PLAYER, 1).unwrap();
        assert!(store.is_unlocked(PLAYER, 1));
        assert_eq!(economy.balance(PLAYER), 0);
    }

    #[test]
    fn missing_prerequisite_is_refused() {
        let mut store = store_with(vec![
            ability_node(1, None, 1, None),
            SkillNodeDef {
                prerequisites: vec![1],
                ..ability_node(2, None, 1, None)
            },
        ]);
        let mut economy = Ledger::new();
        let err = store.request_unlock_node(&mut economy, 1, 2).unwrap_err();
        assert_eq!(err, UnlockError::MissingPrerequisite(1));
    }

    #[test]
    fn already_unlocked_and_unknown_node_are_refused() {
        let mut store = store_with(vec![ability_node(1, None, 1, None)]);
        let mut economy = Ledger::new();
        store.grant_level(1, 1, 5).unwrap();
        store.request_unlock_node(&mut economy, 1, 1).unwrap();
        assert_eq!(
            store.request_unlock_node(&mut economy, 1, 1).unwrap_err(),
            UnlockError::AlreadyUnlocked(1)
        );
        assert_eq!(
            store.request_unlock_node(&mut economy, 1, 999).unwrap_err(),
            UnlockError::NodeNotFound(999)
        );
    }

    #[test]
    fn insufficient_skill_points_refuses_and_charges_nothing() {
        let mut store = store_with(vec![ability_node(1, None, 3, None)]);
        let mut economy = Ledger::new();
        store.grant_level(1, 1, 2).unwrap();
        let err = store.request_unlock_node(&mut economy, 1, 1).unwrap_err();
        assert_eq!(
            err,
            UnlockError::InsufficientSkillPoints { have: 2, need: 3 }
        );
        assert!(!store.is_unlocked(1, 1));
    }

    #[test]
    fn respec_refunds_skill_points_but_not_shard_cost() {
        let mut store = store_with(vec![ability_node(1, None, 2, Some(50))]);
        let mut economy = Ledger::new();
        const PLAYER: PlayerId = 1;
        store.grant_level(PLAYER, 1, 2).unwrap();
        economy
            .apply(None, Some(PLAYER), 50, nexus_economy::Reason::QuestReward)
            .unwrap();
        store.request_unlock_node(&mut economy, PLAYER, 1).unwrap();
        assert_eq!(economy.balance(PLAYER), 0);
        assert_eq!(store.progression(PLAYER).skill_points_available(), 0);

        // Respec needs 10 more Shards to pay for the respec itself.
        economy
            .apply(None, Some(PLAYER), 10, nexus_economy::Reason::QuestReward)
            .unwrap();
        store
            .request_respec_node(&mut economy, PLAYER, 1, 10)
            .unwrap();
        assert!(!store.is_unlocked(PLAYER, 1));
        assert_eq!(store.progression(PLAYER).skill_points_available(), 2);
        // The original 50-Shard training cost was never refunded.
        assert_eq!(economy.balance(PLAYER), 0);
    }

    #[test]
    fn respec_is_blocked_while_a_dependent_is_still_unlocked() {
        let mut store = store_with(vec![
            ability_node(1, None, 1, None),
            SkillNodeDef {
                prerequisites: vec![1],
                ..ability_node(2, None, 1, None)
            },
        ]);
        let mut economy = Ledger::new();
        const PLAYER: PlayerId = 1;
        store.grant_level(PLAYER, 1, 2).unwrap();
        store.request_unlock_node(&mut economy, PLAYER, 1).unwrap();
        store.request_unlock_node(&mut economy, PLAYER, 2).unwrap();

        let err = store
            .request_respec_node(&mut economy, PLAYER, 1, 0)
            .unwrap_err();
        assert_eq!(err, UnlockError::HasDependents(vec![2]));
    }
}
