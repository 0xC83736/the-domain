//! A player's level/XP/skill-point state, and the hash-chained audit log
//! of every grant and spend — the same shape as `nexus_economy::Ledger`,
//! kept as its own chain rather than folding into the Shards chain,
//! because skill points and Shards are different units: a shard-gated
//! node's Shard cost settles through `nexus_economy` (so Shard supply
//! stays auditable from one place), but the skill-point grant/spend side
//! of the same unlock is a different quantity moving between a different
//! pair of accounts (the tree's supply vs. the player), and conflating the
//! two into one chain would make "replay this chain" ambiguous about
//! which unit a given entry's `amount` was in.

use crate::NodeId;
use nexus_economy::PlayerId;
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};

/// A player's level, XP and skill-point budget. `skill_points_total -
/// skill_points_spent` is how many a `request_unlock_node` call can still
/// draw on; nothing here is mutated except through
/// [`crate::ProgressionStore::grant_level`] and
/// [`crate::ProgressionStore::request_unlock_node`]/`request_respec_node`.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct PlayerProgressionComponent {
    pub player_id: PlayerId,
    pub level: u32,
    pub xp: u64,
    pub skill_points_total: u32,
    pub skill_points_spent: u32,
}

impl PlayerProgressionComponent {
    pub fn new(player_id: PlayerId) -> Self {
        Self {
            player_id,
            level: 1,
            xp: 0,
            skill_points_total: 0,
            skill_points_spent: 0,
        }
    }

    pub fn skill_points_available(&self) -> u32 {
        self.skill_points_total - self.skill_points_spent
    }
}

/// Why skill points moved — the progression-chain analogue of
/// `nexus_economy::Reason`, closed for the same telemetry reason.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum ProgressionReason {
    /// A level-up (or a milestone quest's bonus) awarding skill points.
    LevelGrant { level: u32 },
    /// A node unlock spending skill points (and, separately, settling any
    /// Shard cost through `nexus_economy`).
    NodeUnlock { node_id: NodeId },
    /// A respec refunding the skill points spent on a node (not its Shard
    /// cost, which a respec never refunds — see the design doc §5).
    NodeRespec { node_id: NodeId },
}

/// One entry in the progression audit chain: `delta` is signed because a
/// grant adds skill points and a spend/refund subtracts/adds them back —
/// unlike Shards there is no separate "from/to account", a player's
/// skill-point budget is the only account in play.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct ProgressionEvent {
    pub seq: u64,
    pub prev_hash: [u8; 32],
    pub player_id: PlayerId,
    pub delta: i64,
    pub reason: ProgressionReason,
    pub hash: [u8; 32],
}

pub const GENESIS_HASH: [u8; 32] = [0u8; 32];

impl ProgressionEvent {
    fn hash_of(
        seq: u64,
        prev_hash: &[u8; 32],
        player_id: PlayerId,
        delta: i64,
        reason: &ProgressionReason,
    ) -> [u8; 32] {
        let mut bytes = seq.to_le_bytes().to_vec();
        bytes.extend_from_slice(prev_hash);
        bytes.extend_from_slice(&player_id.to_le_bytes());
        bytes.extend_from_slice(&delta.to_le_bytes());
        bytes.extend_from_slice(
            &bincode::serde::encode_to_vec(reason, bincode::config::standard())
                .expect("ProgressionReason always encodes"),
        );
        let digest = Sha256::digest(&bytes);
        let mut out = [0u8; 32];
        out.copy_from_slice(&digest);
        out
    }

    pub fn is_intact(&self) -> bool {
        Self::hash_of(
            self.seq,
            &self.prev_hash,
            self.player_id,
            self.delta,
            &self.reason,
        ) == self.hash
    }
}

/// The append-only chain backing every [`PlayerProgressionComponent`]
/// mutation. Kept private to the crate: [`crate::ProgressionStore`] is the
/// only thing that appends to it, from inside its own single entry
/// points, the same discipline `nexus_economy::Ledger` enforces for
/// Shards.
#[derive(Debug, Default)]
pub struct ProgressionChain {
    entries: Vec<ProgressionEvent>,
}

impl ProgressionChain {
    pub fn new() -> Self {
        Self::default()
    }

    fn last_hash(&self) -> [u8; 32] {
        self.entries.last().map(|e| e.hash).unwrap_or(GENESIS_HASH)
    }

    pub(crate) fn append(
        &mut self,
        player_id: PlayerId,
        delta: i64,
        reason: ProgressionReason,
    ) -> &ProgressionEvent {
        let seq = self.entries.len() as u64;
        let prev_hash = self.last_hash();
        let hash = ProgressionEvent::hash_of(seq, &prev_hash, player_id, delta, &reason);
        self.entries.push(ProgressionEvent {
            seq,
            prev_hash,
            player_id,
            delta,
            reason,
            hash,
        });
        self.entries.last().expect("just pushed")
    }

    pub fn history(&self) -> &[ProgressionEvent] {
        &self.entries
    }

    pub fn verify_chain(&self) -> Result<(), u64> {
        let mut prev = GENESIS_HASH;
        for e in &self.entries {
            if e.prev_hash != prev || !e.is_intact() {
                return Err(e.seq);
            }
            prev = e.hash;
        }
        Ok(())
    }

    /// Replays every grant/spend for one player to recompute their
    /// skill-point budget from the chain alone — the audit check mirroring
    /// `nexus_economy::Ledger::replay_balance`.
    pub fn replay_totals(&self, player: PlayerId) -> (u32, u32) {
        let (mut total, mut spent): (i64, i64) = (0, 0);
        for e in &self.entries {
            if e.player_id != player {
                continue;
            }
            match e.reason {
                ProgressionReason::LevelGrant { .. } => total += e.delta,
                ProgressionReason::NodeUnlock { .. } => spent += -e.delta,
                ProgressionReason::NodeRespec { .. } => spent += -e.delta,
            }
        }
        (total.max(0) as u32, spent.max(0) as u32)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn fresh_component_starts_at_level_one_with_no_points() {
        let p = PlayerProgressionComponent::new(1);
        assert_eq!(p.level, 1);
        assert_eq!(p.skill_points_available(), 0);
    }

    #[test]
    fn chain_links_and_verifies() {
        let mut chain = ProgressionChain::new();
        chain.append(1, 3, ProgressionReason::LevelGrant { level: 2 });
        chain.append(1, -1, ProgressionReason::NodeUnlock { node_id: 10 });
        assert_eq!(chain.history().len(), 2);
        assert_eq!(chain.history()[1].prev_hash, chain.history()[0].hash);
        chain.verify_chain().unwrap();
    }

    #[test]
    fn tampering_breaks_verification() {
        let mut chain = ProgressionChain::new();
        chain.append(1, 3, ProgressionReason::LevelGrant { level: 2 });
        chain.entries[0].delta = 999;
        assert_eq!(chain.verify_chain(), Err(0));
    }

    #[test]
    fn replay_totals_matches_grants_and_spends() {
        let mut chain = ProgressionChain::new();
        chain.append(1, 5, ProgressionReason::LevelGrant { level: 2 });
        chain.append(1, -2, ProgressionReason::NodeUnlock { node_id: 10 });
        chain.append(1, 1, ProgressionReason::NodeRespec { node_id: 10 });
        // 5 granted; spent 2 then refunded 1 back -> net spent 1.
        assert_eq!(chain.replay_totals(1), (5, 1));
    }
}
