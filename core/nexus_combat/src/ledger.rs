//! Combat gets its own hash-chained audit trail, same reasoning ADR-018
//! and ADR-019 gave for keeping the skill-point and quest chains separate
//! from the Shard ledger: this chain answers "what damage/kill events
//! happened," a different question from any of the other three chains.
//! The Shard, XP and quest-progress side effects of a kill are still
//! recorded in *their own* chains via the calls `resolve_kill` makes into
//! `nexus_quests`/`nexus_progression`; this chain records the combat-level
//! fact that caused them (design doc §4 step 5, §5 step 5).

use crate::{EnemyId, NpcInstanceId};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};

pub type PlayerId = u64;

pub const GENESIS_HASH: [u8; 32] = [0u8; 32];

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub enum CombatEventKind {
    Damage {
        amount: f32,
        target_health_remaining: f32,
    },
    /// Combines the enemy killed, the XP awarded and levels crossed into
    /// one entry — design doc §5 step 5, "append one combined entry."
    Kill {
        enemy_id: EnemyId,
        xp_awarded: u64,
        levels_gained: u32,
    },
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct CombatEventPayload {
    pub attacker: PlayerId,
    pub target: NpcInstanceId,
    pub kind: CombatEventKind,
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct CombatEvent {
    pub seq: u64,
    pub prev_hash: [u8; 32],
    pub payload: CombatEventPayload,
    pub hash: [u8; 32],
}

impl CombatEvent {
    fn hash_of(seq: u64, prev_hash: &[u8; 32], payload: &CombatEventPayload) -> [u8; 32] {
        let encoded = bincode::serde::encode_to_vec(payload, bincode::config::standard())
            .expect("CombatEventPayload always encodes");
        let mut hasher = Sha256::new();
        hasher.update(seq.to_le_bytes());
        hasher.update(prev_hash);
        hasher.update(&encoded);
        hasher.finalize().into()
    }

    pub fn is_intact(&self) -> bool {
        Self::hash_of(self.seq, &self.prev_hash, &self.payload) == self.hash
    }

    pub fn damage(
        attacker: PlayerId,
        target: NpcInstanceId,
        amount: f32,
        target_health_remaining: f32,
    ) -> CombatEventPayload {
        CombatEventPayload {
            attacker,
            target,
            kind: CombatEventKind::Damage {
                amount,
                target_health_remaining,
            },
        }
    }

    pub fn kill(
        attacker: PlayerId,
        target: NpcInstanceId,
        enemy_id: EnemyId,
        xp_awarded: u64,
        levels_gained: u32,
    ) -> CombatEventPayload {
        CombatEventPayload {
            attacker,
            target,
            kind: CombatEventKind::Kill {
                enemy_id,
                xp_awarded,
                levels_gained,
            },
        }
    }
}

#[derive(Debug, Default)]
pub struct CombatChain {
    entries: Vec<CombatEvent>,
}

impl CombatChain {
    pub fn new() -> Self {
        Self::default()
    }

    fn last_hash(&self) -> [u8; 32] {
        self.entries.last().map(|e| e.hash).unwrap_or(GENESIS_HASH)
    }

    pub fn append(&mut self, payload: CombatEventPayload) -> &CombatEvent {
        let seq = self.entries.len() as u64;
        let prev_hash = self.last_hash();
        let hash = CombatEvent::hash_of(seq, &prev_hash, &payload);
        self.entries.push(CombatEvent {
            seq,
            prev_hash,
            payload,
            hash,
        });
        self.entries.last().unwrap()
    }

    pub fn history(&self) -> &[CombatEvent] {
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
        let mut chain = CombatChain::new();
        chain.append(CombatEvent::damage(1, 100, 10.0, 40.0));
        chain.append(CombatEvent::kill(1, 100, 7, 25, 0));
        assert_eq!(chain.verify_chain(), Ok(()));
        assert_eq!(chain.history().len(), 2);
        assert_eq!(chain.history()[1].prev_hash, chain.history()[0].hash);
    }

    #[test]
    fn tampering_with_a_payload_breaks_verification() {
        let mut chain = CombatChain::new();
        chain.append(CombatEvent::damage(1, 100, 10.0, 40.0));
        chain.entries[0].payload.attacker = 999;
        assert_eq!(chain.verify_chain(), Err(0));
    }
}
