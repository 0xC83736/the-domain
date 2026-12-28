//! Inventory gets its own hash-chained audit trail, same reasoning
//! ADR-018/019/020 gave for keeping each chokepoint crate's chain
//! separate: this chain answers "what moved, where, and who picked up
//! or dropped what" — a different question from the Shard, skill-point,
//! quest-progress or combat chains, even though a pickup often follows
//! a kill the combat chain already recorded.

use crate::{ContainerId, ItemInstanceId, PlayerId};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};

pub const GENESIS_HASH: [u8; 32] = [0u8; 32];

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub enum InventoryEventKind {
    Moved {
        container: ContainerId,
        from_slot: u16,
        to_slot: u16,
    },
    Transferred {
        from_container: ContainerId,
        from_slot: u16,
        to_container: ContainerId,
        to_slot: u16,
    },
    Expanded {
        container: ContainerId,
        new_capacity: u32,
    },
    WorldItemSpawned {
        container: ContainerId,
        item_instance_id: ItemInstanceId,
    },
    PickedUp {
        container: ContainerId,
        player: PlayerId,
        item_instance_id: ItemInstanceId,
    },
    Dropped {
        container: ContainerId,
        item_instance_id: ItemInstanceId,
    },
    /// A caller outside this crate (`nexus_server`'s equip chokepoints,
    /// ADR-026) took a slot's item for a reason this crate doesn't
    /// track itself — equipping it is the only caller today, but this
    /// event only says the item left the slot, not why.
    TakenOut {
        container: ContainerId,
        slot: u16,
        item_instance_id: ItemInstanceId,
    },
    /// The reverse of [`InventoryEventKind::TakenOut`] — a caller handed
    /// an item back into an empty slot it already held outside this
    /// crate (unequipping, same ADR-026 caller).
    GivenIn {
        container: ContainerId,
        slot: u16,
        item_instance_id: ItemInstanceId,
    },
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct InventoryEvent {
    pub seq: u64,
    pub prev_hash: [u8; 32],
    pub kind: InventoryEventKind,
    pub hash: [u8; 32],
}

impl InventoryEvent {
    fn hash_of(seq: u64, prev_hash: &[u8; 32], kind: &InventoryEventKind) -> [u8; 32] {
        let encoded = bincode::serde::encode_to_vec(kind, bincode::config::standard())
            .expect("InventoryEventKind always encodes");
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
pub struct InventoryChain {
    entries: Vec<InventoryEvent>,
}

impl InventoryChain {
    pub fn new() -> Self {
        Self::default()
    }

    fn last_hash(&self) -> [u8; 32] {
        self.entries.last().map(|e| e.hash).unwrap_or(GENESIS_HASH)
    }

    pub fn append(&mut self, kind: InventoryEventKind) -> &InventoryEvent {
        let seq = self.entries.len() as u64;
        let prev_hash = self.last_hash();
        let hash = InventoryEvent::hash_of(seq, &prev_hash, &kind);
        self.entries.push(InventoryEvent {
            seq,
            prev_hash,
            kind,
            hash,
        });
        self.entries.last().unwrap()
    }

    pub fn history(&self) -> &[InventoryEvent] {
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
        let mut chain = InventoryChain::new();
        chain.append(InventoryEventKind::Moved {
            container: 1,
            from_slot: 0,
            to_slot: 1,
        });
        chain.append(InventoryEventKind::Expanded {
            container: 1,
            new_capacity: 60,
        });
        assert_eq!(chain.verify_chain(), Ok(()));
        assert_eq!(chain.history().len(), 2);
        assert_eq!(chain.history()[1].prev_hash, chain.history()[0].hash);
    }

    #[test]
    fn tampering_with_an_entry_breaks_verification() {
        let mut chain = InventoryChain::new();
        chain.append(InventoryEventKind::Moved {
            container: 1,
            from_slot: 0,
            to_slot: 1,
        });
        chain.entries[0].kind = InventoryEventKind::Moved {
            container: 999,
            from_slot: 0,
            to_slot: 1,
        };
        assert_eq!(chain.verify_chain(), Err(0));
    }
}
