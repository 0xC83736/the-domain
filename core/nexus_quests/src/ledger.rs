//! Quests get their own hash-chained audit trail, separate from
//! `nexus_economy`'s Shard ledger and `nexus_progression`'s skill-point
//! chain — same reasoning as ADR-018 gave for keeping those two apart:
//! different units, different questions a replay answers. This chain
//! answers "what did this player accept/turn in, and when" rather than
//! "what is this player's balance" — Shard and skill-point movements
//! caused by a turn-in are still recorded in *their own* chains via the
//! `apply`/`grant_level` calls `request_turn_in` makes; this chain
//! records the quest-level fact that caused them.

use crate::QuestId;
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};

pub type PlayerId = u64;

pub const GENESIS_HASH: [u8; 32] = [0u8; 32];

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq, Eq)]
pub enum QuestEventKind {
    Accepted,
    /// Combines the XP grant, the Shard payout (if any) and the
    /// levels-gained count into one entry — design doc §3's
    /// `request_turn_in` step 5, "append one combined entry."
    TurnedIn {
        xp: u64,
        shards: Option<u64>,
        levels_gained: u32,
    },
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq, Eq)]
pub struct QuestEventPayload {
    pub player: PlayerId,
    pub quest: QuestId,
    pub kind: QuestEventKind,
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq, Eq)]
pub struct QuestEvent {
    pub seq: u64,
    pub prev_hash: [u8; 32],
    pub payload: QuestEventPayload,
    pub hash: [u8; 32],
}

impl QuestEvent {
    fn hash_of(seq: u64, prev_hash: &[u8; 32], payload: &QuestEventPayload) -> [u8; 32] {
        let encoded = bincode::serde::encode_to_vec(payload, bincode::config::standard())
            .expect("QuestEventPayload always encodes");
        let mut hasher = Sha256::new();
        hasher.update(seq.to_le_bytes());
        hasher.update(prev_hash);
        hasher.update(&encoded);
        hasher.finalize().into()
    }

    pub fn is_intact(&self) -> bool {
        Self::hash_of(self.seq, &self.prev_hash, &self.payload) == self.hash
    }

    pub fn accepted(player: PlayerId, quest: QuestId) -> QuestEventPayload {
        QuestEventPayload {
            player,
            quest,
            kind: QuestEventKind::Accepted,
        }
    }

    pub fn turned_in(
        player: PlayerId,
        quest: QuestId,
        xp: u64,
        shards: Option<u64>,
        levels_gained: u32,
    ) -> QuestEventPayload {
        QuestEventPayload {
            player,
            quest,
            kind: QuestEventKind::TurnedIn {
                xp,
                shards,
                levels_gained,
            },
        }
    }
}

#[derive(Debug, Default)]
pub struct QuestChain {
    entries: Vec<QuestEvent>,
}

impl QuestChain {
    pub fn new() -> Self {
        Self::default()
    }

    fn last_hash(&self) -> [u8; 32] {
        self.entries.last().map(|e| e.hash).unwrap_or(GENESIS_HASH)
    }

    pub fn append(&mut self, payload: QuestEventPayload) -> &QuestEvent {
        let seq = self.entries.len() as u64;
        let prev_hash = self.last_hash();
        let hash = QuestEvent::hash_of(seq, &prev_hash, &payload);
        self.entries.push(QuestEvent {
            seq,
            prev_hash,
            payload,
            hash,
        });
        self.entries.last().unwrap()
    }

    pub fn history(&self) -> &[QuestEvent] {
        &self.entries
    }

    pub fn verify_chain(&self) -> Result<(), u64> {
        let mut prev = GENESIS_HASH;
        for entry in &self.entries {
            if entry.prev_hash != prev || !entry.is_intact() {
                return Err(entry.seq);
            }
            prev = entry.hash;
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn appended_events_link_and_verify() {
        let mut chain = QuestChain::new();
        chain.append(QuestEvent::accepted(1, 10));
        chain.append(QuestEvent::turned_in(1, 10, 50, Some(20), 1));
        assert_eq!(chain.verify_chain(), Ok(()));
        assert_eq!(chain.history().len(), 2);
        assert_eq!(chain.history()[1].prev_hash, chain.history()[0].hash);
    }

    #[test]
    fn tampering_with_a_payload_breaks_verification() {
        let mut chain = QuestChain::new();
        chain.append(QuestEvent::accepted(1, 10));
        chain.entries[0].payload.quest = 999;
        assert_eq!(chain.verify_chain(), Err(0));
    }
}
