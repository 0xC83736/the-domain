//! Its own hash-chained audit trail, same reasoning as every other
//! chokepoint crate's chain (ADR-017 through ADR-023): "who joined,
//! left or was promoted in which group, and when a guild spent Shards
//! on its charter" is a different question from the Shard, skill-point,
//! quest-progress, combat or inventory chains.

use crate::def::LootRule;
use crate::{GuildId, PartyId, PlayerId};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};

pub const GENESIS_HASH: [u8; 32] = [0u8; 32];

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub enum SocialEventKind {
    PartyCreated {
        party: PartyId,
        leader: PlayerId,
    },
    PartyJoined {
        party: PartyId,
        player: PlayerId,
    },
    PartyLeft {
        party: PartyId,
        player: PlayerId,
    },
    PartyDisbanded {
        party: PartyId,
    },
    GuildCreated {
        guild: GuildId,
        founder: PlayerId,
        charter_cost: u64,
    },
    GuildMemberInvited {
        guild: GuildId,
        player: PlayerId,
    },
    GuildMemberKicked {
        guild: GuildId,
        player: PlayerId,
    },
    GuildRankChanged {
        guild: GuildId,
        player: PlayerId,
    },
    LootRuleChanged {
        party: PartyId,
        rule: LootRule,
    },
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct SocialEvent {
    pub seq: u64,
    pub prev_hash: [u8; 32],
    pub kind: SocialEventKind,
    pub hash: [u8; 32],
}

impl SocialEvent {
    fn hash_of(seq: u64, prev_hash: &[u8; 32], kind: &SocialEventKind) -> [u8; 32] {
        let encoded = bincode::serde::encode_to_vec(kind, bincode::config::standard())
            .expect("SocialEventKind always encodes");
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
pub struct SocialChain {
    entries: Vec<SocialEvent>,
}

impl SocialChain {
    pub fn new() -> Self {
        Self::default()
    }

    fn last_hash(&self) -> [u8; 32] {
        self.entries.last().map(|e| e.hash).unwrap_or(GENESIS_HASH)
    }

    pub fn append(&mut self, kind: SocialEventKind) -> &SocialEvent {
        let seq = self.entries.len() as u64;
        let prev_hash = self.last_hash();
        let hash = SocialEvent::hash_of(seq, &prev_hash, &kind);
        self.entries.push(SocialEvent {
            seq,
            prev_hash,
            kind,
            hash,
        });
        self.entries.last().unwrap()
    }

    pub fn history(&self) -> &[SocialEvent] {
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
        let mut chain = SocialChain::new();
        chain.append(SocialEventKind::PartyCreated {
            party: 1,
            leader: 10,
        });
        chain.append(SocialEventKind::PartyJoined {
            party: 1,
            player: 11,
        });
        assert_eq!(chain.verify_chain(), Ok(()));
        assert_eq!(chain.history().len(), 2);
        assert_eq!(chain.history()[1].prev_hash, chain.history()[0].hash);
    }

    #[test]
    fn tampering_with_an_entry_breaks_verification() {
        let mut chain = SocialChain::new();
        chain.append(SocialEventKind::PartyCreated {
            party: 1,
            leader: 10,
        });
        chain.entries[0].kind = SocialEventKind::PartyCreated {
            party: 999,
            leader: 10,
        };
        assert_eq!(chain.verify_chain(), Err(0));
    }
}
