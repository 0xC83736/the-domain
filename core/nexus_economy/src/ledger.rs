//! The hash-chained transaction log and the one chokepoint —
//! [`Ledger::apply`] — every Shard balance change goes through.
//!
//! Design-doc §7 draws the line between two things people call
//! "blockchain": the data structure (a hash-chained, tamper-evident log)
//! and decentralized consensus. The server here is already the trusted
//! authority, so only the first is worth adopting. Each [`Transaction`]
//! hashes its sequence number, its predecessor's hash and its own payload,
//! so editing any past entry breaks every hash after it, and a wallet's
//! balance is always a value that could be re-derived by replaying the
//! chain from genesis rather than a number trusted on its own
//! ([`Ledger::replay_balance`] does exactly that, for audits and tests).

use crate::wallet::WalletComponent;
use crate::{EconomyError, PlayerId};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::collections::HashMap;

/// Why Shards moved. Kept small and closed so telemetry (design doc §8,
/// "live-ops tuning dashboard") can group by reason without free-text
/// parsing; a system with a reason this list doesn't cover should extend
/// it rather than reach for [`Reason::Other`].
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum Reason {
    /// A quest, activity or milestone reward (a faucet).
    QuestReward,
    /// Selling loot back to an NPC vendor (a faucet).
    VendorSellback,
    /// A crafting byproduct sold off (a faucet).
    CraftingByproduct,
    /// Buying from an NPC vendor (a sink).
    VendorPurchase,
    /// The Exchange's up-front, non-refundable listing fee (a sink).
    ExchangeListingFee,
    /// The Exchange's cut of a completed sale, deducted from proceeds (a
    /// sink, on the seller's side of the same settlement).
    ExchangeSaleFee,
    /// Buyer paying seller through the Exchange (a transfer, net of fees
    /// recorded separately as `ExchangeSaleFee`).
    ExchangeSettlement,
    /// A direct, two-phase-commit player-to-player trade.
    PlayerTrade,
    /// Gear repair cost (a sink).
    Repair,
    /// A `FastTravelPointDef`'s per-point `shard_cost` (a sink).
    FastTravel,
    /// Refunding skill points spent on a node (a sink on the player, per
    /// the skills design doc — Shards already spent on a currency-gated
    /// node are *not* refunded by a respec, only this cost is debited).
    Respec,
    /// A `shard_cost` skill-tree node ("hire a trainer") — the skills
    /// design doc's §1/§5 naming for this sink, kept distinct from
    /// `Respec` since the two move money in opposite directions on the
    /// same node.
    SkillTraining,
    /// A cosmetic-only purchase (a sink).
    CosmeticPurchase,
    /// Staking a mining claim cell (`nexus_claims`, mining doc §4) — a
    /// sink, promoted out of `Other("claim_stake")` once a second caller
    /// (the realm server's own claim handling) needed the same reason.
    ClaimStake,
    /// Extending a claim's upkeep-paid-through epoch (`nexus_claims`,
    /// mining doc §4's "land/property-tax backlog") — a recurring sink.
    ClaimUpkeep,
    /// Anything not covered above; carries a short free-text tag so new
    /// callers aren't blocked on a crate release, at the cost of losing
    /// exact grouping in telemetry until it's promoted to its own variant.
    Other(String),
}

/// One ledger entry. `from: None` mints Shards from nothing (a faucet);
/// `to: None` burns them (a sink); both `Some` is a transfer between two
/// wallets. Exactly one of "from had the amount debited" / "to had it
/// credited" is skipped when the matching side is `None` — there is no
/// third "both None" case, [`Ledger::apply`] refuses it.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct TransactionPayload {
    pub from: Option<PlayerId>,
    pub to: Option<PlayerId>,
    pub amount: u64,
    pub reason: Reason,
}

/// A genesis hash of all zero bytes — the `prev_hash` of the very first
/// transaction on a fresh ledger.
pub const GENESIS_HASH: [u8; 32] = [0u8; 32];

/// One hash-chained ledger entry.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct Transaction {
    pub seq: u64,
    pub prev_hash: [u8; 32],
    pub payload: TransactionPayload,
    pub hash: [u8; 32],
}

impl Transaction {
    fn hash_of(seq: u64, prev_hash: &[u8; 32], payload: &TransactionPayload) -> [u8; 32] {
        // Deterministic byte encoding to hash: bincode's wire format is
        // stable for a fixed set of types across a run, which is all a
        // same-process chain needs. (A cross-version-stable encoding would
        // matter for the "external anchoring" idea in design-doc §7, which
        // is explicitly future/optional scope.)
        let mut bytes = seq.to_le_bytes().to_vec();
        bytes.extend_from_slice(prev_hash);
        bytes.extend_from_slice(
            &bincode::serde::encode_to_vec(payload, bincode::config::standard())
                .expect("TransactionPayload always encodes"),
        );
        let digest = Sha256::digest(&bytes);
        let mut out = [0u8; 32];
        out.copy_from_slice(&digest);
        out
    }

    /// Recomputes this entry's hash from its own fields and compares it
    /// against the stored one — `false` means this entry (or its
    /// predecessor's hash) was tampered with after the fact.
    pub fn is_intact(&self) -> bool {
        Self::hash_of(self.seq, &self.prev_hash, &self.payload) == self.hash
    }
}

/// Every player's wallet plus the append-only chain of every transaction
/// that produced those balances. `Ledger::apply` is the single entry
/// point: nothing else in this crate, or any crate built on it, is meant
/// to touch a `WalletComponent`'s balance directly.
#[derive(Debug, Default)]
pub struct Ledger {
    wallets: HashMap<PlayerId, WalletComponent>,
    chain: Vec<Transaction>,
}

impl Ledger {
    pub fn new() -> Self {
        Self {
            wallets: HashMap::new(),
            chain: Vec::new(),
        }
    }

    /// A player's wallet, or a fresh zero-balance one if this player has
    /// never had a transaction — read-only; there is no public way to
    /// insert or mutate a wallet except through [`Self::apply`].
    pub fn wallet(&self, player: PlayerId) -> WalletComponent {
        self.wallets
            .get(&player)
            .copied()
            .unwrap_or_else(|| WalletComponent::new(player))
    }

    pub fn balance(&self, player: PlayerId) -> u64 {
        self.wallet(player).shard_balance
    }

    fn last_hash(&self) -> [u8; 32] {
        self.chain.last().map(|t| t.hash).unwrap_or(GENESIS_HASH)
    }

    /// The one entry point for every faucet, sink and transfer in the
    /// game: balance-check, the debit/credit, and the log-append all
    /// happen as one operation, so a failed check never leaves a partial
    /// mutation behind and a successful one can never skip the log.
    ///
    /// Returns the newly appended [`Transaction`] (its `seq` and `hash`
    /// are what a caller building on this, such as the Hall of Legends'
    /// `TransactionPayload` variant lookup, would key on).
    pub fn apply(
        &mut self,
        from: Option<PlayerId>,
        to: Option<PlayerId>,
        amount: u64,
        reason: Reason,
    ) -> Result<&Transaction, EconomyError> {
        if amount == 0 {
            return Err(EconomyError::ZeroAmount);
        }
        if from.is_none() && to.is_none() {
            return Err(EconomyError::NoParties);
        }
        if from.is_some() && from == to {
            return Err(EconomyError::SameAccount);
        }

        // Check (and stage) the debit before crediting anything, so a
        // refused debit never leaves the recipient credited.
        let mut debited = from.map(|p| self.wallet(p));
        if let Some(w) = debited.as_mut() {
            w.try_debit(amount)?;
        }
        let mut credited = to.map(|p| self.wallet(p));
        if let Some(w) = credited.as_mut() {
            w.credit(amount);
        }

        let seq = self.chain.len() as u64;
        let prev_hash = self.last_hash();
        let payload = TransactionPayload {
            from,
            to,
            amount,
            reason,
        };
        let hash = Transaction::hash_of(seq, &prev_hash, &payload);
        let transaction = Transaction {
            seq,
            prev_hash,
            payload,
            hash,
        };

        // Nothing can fail from here on, so only now do the wallets and
        // the log actually get written.
        if let (Some(player), Some(w)) = (from, debited) {
            self.wallets.insert(player, w);
        }
        if let (Some(player), Some(w)) = (to, credited) {
            self.wallets.insert(player, w);
        }
        self.chain.push(transaction);
        Ok(self.chain.last().expect("just pushed"))
    }

    /// The full chain, oldest first — for audits, the Hall of Legends and
    /// `nexus_quests`' `request_turn_in` reading back a reward it just
    /// settled.
    pub fn history(&self) -> &[Transaction] {
        &self.chain
    }

    /// Checks every entry's hash against its stored value and each entry's
    /// `prev_hash` against its predecessor — `Ok(())` means the whole
    /// chain is intact from genesis; otherwise names the first bad entry.
    pub fn verify_chain(&self) -> Result<(), EconomyError> {
        let mut prev = GENESIS_HASH;
        for t in &self.chain {
            if t.prev_hash != prev || !t.is_intact() {
                return Err(EconomyError::ChainBroken { seq: t.seq });
            }
            prev = t.hash;
        }
        Ok(())
    }

    /// Recomputes a player's balance by replaying the chain from genesis,
    /// rather than reading the stored `WalletComponent` — an audit check
    /// that the stored balance and the log actually agree.
    pub fn replay_balance(&self, player: PlayerId) -> u64 {
        let mut balance: u64 = 0;
        for t in &self.chain {
            if t.payload.to == Some(player) {
                balance = balance.saturating_add(t.payload.amount);
            }
            if t.payload.from == Some(player) {
                balance = balance.saturating_sub(t.payload.amount);
            }
        }
        balance
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn faucet_credits_with_no_debit() {
        let mut l = Ledger::new();
        l.apply(None, Some(1), 100, Reason::QuestReward).unwrap();
        assert_eq!(l.balance(1), 100);
    }

    #[test]
    fn sink_debits_with_no_credit() {
        let mut l = Ledger::new();
        l.apply(None, Some(1), 100, Reason::QuestReward).unwrap();
        l.apply(Some(1), None, 30, Reason::Repair).unwrap();
        assert_eq!(l.balance(1), 70);
    }

    #[test]
    fn transfer_moves_between_two_wallets() {
        let mut l = Ledger::new();
        l.apply(None, Some(1), 100, Reason::QuestReward).unwrap();
        l.apply(Some(1), Some(2), 40, Reason::PlayerTrade).unwrap();
        assert_eq!(l.balance(1), 60);
        assert_eq!(l.balance(2), 40);
    }

    #[test]
    fn insufficient_balance_is_refused_and_recipient_stays_uncredited() {
        let mut l = Ledger::new();
        let err = l
            .apply(Some(1), Some(2), 10, Reason::PlayerTrade)
            .unwrap_err();
        assert_eq!(err, EconomyError::InsufficientBalance { have: 0, need: 10 });
        assert_eq!(l.balance(1), 0);
        assert_eq!(l.balance(2), 0);
        assert!(l.history().is_empty());
    }

    #[test]
    fn zero_amount_and_no_party_and_same_account_are_refused() {
        let mut l = Ledger::new();
        assert_eq!(
            l.apply(None, Some(1), 0, Reason::QuestReward).unwrap_err(),
            EconomyError::ZeroAmount
        );
        assert_eq!(
            l.apply(None, None, 10, Reason::QuestReward).unwrap_err(),
            EconomyError::NoParties
        );
        assert_eq!(
            l.apply(Some(1), Some(1), 10, Reason::PlayerTrade)
                .unwrap_err(),
            EconomyError::SameAccount
        );
    }

    #[test]
    fn chain_links_and_verifies() {
        let mut l = Ledger::new();
        l.apply(None, Some(1), 100, Reason::QuestReward).unwrap();
        l.apply(Some(1), Some(2), 40, Reason::PlayerTrade).unwrap();
        l.apply(Some(2), None, 10, Reason::Repair).unwrap();
        assert_eq!(l.history().len(), 3);
        assert_eq!(l.history()[1].prev_hash, l.history()[0].hash);
        assert_eq!(l.history()[2].prev_hash, l.history()[1].hash);
        l.verify_chain().unwrap();
    }

    #[test]
    fn tampering_with_an_entry_breaks_verification() {
        let mut l = Ledger::new();
        l.apply(None, Some(1), 100, Reason::QuestReward).unwrap();
        l.apply(Some(1), Some(2), 40, Reason::PlayerTrade).unwrap();
        l.chain[0].payload.amount = 999; // tamper, bypassing the public API
        assert_eq!(
            l.verify_chain().unwrap_err(),
            EconomyError::ChainBroken { seq: 0 }
        );
    }

    #[test]
    fn replayed_balance_matches_stored_balance() {
        let mut l = Ledger::new();
        l.apply(None, Some(1), 100, Reason::QuestReward).unwrap();
        l.apply(Some(1), Some(2), 40, Reason::ExchangeSettlement)
            .unwrap();
        l.apply(Some(2), None, 5, Reason::ExchangeListingFee)
            .unwrap();
        assert_eq!(l.replay_balance(1), l.balance(1));
        assert_eq!(l.replay_balance(2), l.balance(2));
    }

    #[test]
    fn other_reason_round_trips_through_the_chain_hash() {
        let mut l = Ledger::new();
        l.apply(
            None,
            Some(1),
            5,
            Reason::Other("beta_event_bonus".to_string()),
        )
        .unwrap();
        l.verify_chain().unwrap();
    }
}
