//! # nexus_economy
//!
//! The Shards wallet and the hash-chained transaction ledger behind it
//! (ADR-017, economy-system design doc §2 and §7).
//!
//! Shards are a single global currency, one balance per player id, not a
//! per-realm wallet — every realm's vendors, quest rewards, crafting and
//! the Exchange read and write the same number. [`Ledger::apply`] is the
//! one entry point every faucet, sink and transfer in the game is meant to
//! call: it does the balance check, the debit/credit and the log-append as
//! one operation, so nothing outside this crate mutates a
//! [`WalletComponent`]'s balance directly.
//!
//! This crate scaffolds the wallet and ledger only — the Exchange
//! (listings, escrow, P2P trade), Relics and the Hall of Legends described
//! in the design doc build on `apply_transaction`'s shape but are each
//! their own later slice of work, not part of this one. `nexus_progression`
//! and `nexus_quests` depend on this crate for their Shard-gated nodes and
//! rewards; this crate depends on neither of them, nor on `nexus_net` or
//! `nexus_ecs` — the networking/FFI and entity-component glue is each
//! higher layer's job, not this one's.
//!
//! Units are whole Shards (`u64`): there is no fractional currency.

mod ledger;
mod wallet;

pub use ledger::{Ledger, Reason, Transaction, TransactionPayload, GENESIS_HASH};
pub use wallet::WalletComponent;

/// A player's id. Kept as a bare `u64` rather than depending on
/// `nexus_net::PlayerId` so this crate stays dependency-free — the two
/// types share a representation and whichever layer glues a realm server
/// to both crates converts between them for free.
pub type PlayerId = u64;

/// Everything that can go wrong applying a transaction. Every variant is a
/// refusal of the *whole* transaction — [`Ledger::apply`] never partially
/// applies one.
#[derive(Clone, Copy, Debug, PartialEq, Eq, thiserror::Error)]
pub enum EconomyError {
    /// The payer's balance is lower than the amount requested.
    #[error("insufficient balance: have {have}, need {need}")]
    InsufficientBalance { have: u64, need: u64 },
    /// `amount` was zero — nothing for a transaction to move.
    #[error("a transaction must move a nonzero amount")]
    ZeroAmount,
    /// Neither `from` nor `to` was given — nothing for a transaction to
    /// name as its payer or recipient.
    #[error("a transaction needs at least one party")]
    NoParties,
    /// `from` and `to` were the same player — not a transfer, and faucets
    /// and sinks already cover "this player's balance changes" on their
    /// own without naming the same id twice.
    #[error("a transaction's payer and recipient must differ")]
    SameAccount,
    /// [`Ledger::verify_chain`] found a break at this sequence number —
    /// its stored hash doesn't match its recomputed one, or its
    /// `prev_hash` doesn't match its predecessor's stored hash.
    #[error("the ledger's hash chain is broken at entry {seq}")]
    ChainBroken { seq: u64 },
}

#[cfg(test)]
mod tests {
    use super::*;

    /// An end-to-end smoke test standing in for the systems that don't
    /// exist yet: a quest reward credits a player, they spend some at a
    /// vendor, and the stored balance, the replayed balance and the chain
    /// all agree throughout — the three guarantees `nexus_quests` and
    /// `nexus_progression` will lean on once they call into this crate.
    #[test]
    fn quest_reward_then_vendor_purchase_keeps_everything_consistent() {
        let mut ledger = Ledger::new();
        const PLAYER: PlayerId = 42;

        ledger
            .apply(None, Some(PLAYER), 250, Reason::QuestReward)
            .unwrap();
        ledger
            .apply(Some(PLAYER), None, 90, Reason::VendorPurchase)
            .unwrap();

        assert_eq!(ledger.balance(PLAYER), 160);
        assert_eq!(ledger.replay_balance(PLAYER), 160);
        ledger.verify_chain().unwrap();
        assert_eq!(ledger.wallet(PLAYER).lifetime_earned, 250);
        assert_eq!(ledger.wallet(PLAYER).lifetime_spent, 90);
    }
}
