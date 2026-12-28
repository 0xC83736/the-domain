//! Its own hash-chained audit trail, same reasoning as every other
//! chokepoint crate's chain: "which cell was staked, released or
//! lapsed, by whom, and what upkeep was paid" is a different question
//! from the Shard, skill-point, quest-progress, combat, inventory or
//! social chains, even though staking a claim also touches the Shard
//! ledger (as its own, separate transaction).

use crate::def::CellId;
use nexus_social::GroupRef;
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};

pub const GENESIS_HASH: [u8; 32] = [0u8; 32];

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub enum ClaimEventKind {
    Staked {
        cell: CellId,
        owner: GroupRef,
        cost: u64,
    },
    UpkeepPaid {
        cell: CellId,
        paid_through_epoch: u64,
    },
    Released {
        cell: CellId,
    },
    Lapsed {
        cell: CellId,
    },
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct ClaimEvent {
    pub seq: u64,
    pub prev_hash: [u8; 32],
    pub kind: ClaimEventKind,
    pub hash: [u8; 32],
}

impl ClaimEvent {
    fn hash_of(seq: u64, prev_hash: &[u8; 32], kind: &ClaimEventKind) -> [u8; 32] {
        let encoded = bincode::serde::encode_to_vec(kind, bincode::config::standard())
            .expect("ClaimEventKind always encodes");
        let mut hasher = Sha256::new();
        hasher.update(seq.to_le_bytes());
        hasher.update(prev_hash);
        hasher.update(&encoded);
        hasher.finalize().into()
    }

    pub fn is_intact(&self) -> bool {
        Self::hash_of(self.seq, &self.prev_hash, &self.kind) == self.hash
    }
}

#[derive(Debug, Default)]
pub struct ClaimChain {
    entries: Vec<ClaimEvent>,
}

impl ClaimChain {
    pub fn new() -> Self {
        Self::default()
    }

    fn last_hash(&self) -> [u8; 32] {
        self.entries.last().map(|e| e.hash).unwrap_or(GENESIS_HASH)
    }

    pub fn append(&mut self, kind: ClaimEventKind) -> &ClaimEvent {
        let seq = self.entries.len() as u64;
        let prev_hash = self.last_hash();
        let hash = ClaimEvent::hash_of(seq, &prev_hash, &kind);
        self.entries.push(ClaimEvent {
            seq,
            prev_hash,
            kind,
            hash,
        });
        self.entries.last().unwrap()
    }

    pub fn history(&self) -> &[ClaimEvent] {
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
        let mut chain = ClaimChain::new();
        chain.append(ClaimEventKind::Staked {
            cell: CellId::new(1, 2, 3),
            owner: GroupRef::Player(1),
            cost: 500,
        });
        chain.append(ClaimEventKind::UpkeepPaid {
            cell: CellId::new(1, 2, 3),
            paid_through_epoch: 10,
        });
        assert_eq!(chain.verify_chain(), Ok(()));
        assert_eq!(chain.history().len(), 2);
        assert_eq!(chain.history()[1].prev_hash, chain.history()[0].hash);
    }

    #[test]
    fn tampering_with_an_entry_breaks_verification() {
        let mut chain = ClaimChain::new();
        chain.append(ClaimEventKind::Staked {
            cell: CellId::new(1, 2, 3),
            owner: GroupRef::Player(1),
            cost: 500,
        });
        chain.entries[0].kind = ClaimEventKind::Staked {
            cell: CellId::new(9, 9, 9),
            owner: GroupRef::Player(1),
            cost: 500,
        };
        assert_eq!(chain.verify_chain(), Err(0));
    }
}
