//! A player's Shard balance.

use crate::PlayerId;

/// A player's wallet. Shards are a single global number per player, never
/// per-realm — every realm's vendors, quest rewards, crafting and the
/// Exchange read and write the same balance (economy-system design doc §2).
///
/// Never construct or mutate one directly: [`crate::Ledger::apply`] is the
/// only way a balance changes, so every faucet and sink in the game ends up
/// going through the same check-and-log entry point.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct WalletComponent {
    pub player_id: PlayerId,
    pub shard_balance: u64,
    /// Running total of every Shard this wallet has ever received, kept for
    /// telemetry and never decremented. Useful for "how much has this
    /// player earned" reporting independent of what they've since spent.
    pub lifetime_earned: u64,
    /// Running total of every Shard this wallet has ever spent or lost.
    pub lifetime_spent: u64,
}

impl WalletComponent {
    /// A brand-new wallet, as returned the first time a player is seen —
    /// there is no separate "open an account" step, a wallet simply starts
    /// at zero the first time a transaction touches that player id.
    pub fn new(player_id: PlayerId) -> Self {
        Self {
            player_id,
            shard_balance: 0,
            lifetime_earned: 0,
            lifetime_spent: 0,
        }
    }

    pub(crate) fn credit(&mut self, amount: u64) {
        self.shard_balance = self.shard_balance.saturating_add(amount);
        self.lifetime_earned = self.lifetime_earned.saturating_add(amount);
    }

    /// Fails if `amount` exceeds the current balance; leaves the wallet
    /// untouched on failure, so a caller never has to roll back a partial
    /// debit of a multi-party transfer.
    pub(crate) fn try_debit(&mut self, amount: u64) -> Result<(), crate::EconomyError> {
        if amount > self.shard_balance {
            return Err(crate::EconomyError::InsufficientBalance {
                have: self.shard_balance,
                need: amount,
            });
        }
        self.shard_balance -= amount;
        self.lifetime_spent = self.lifetime_spent.saturating_add(amount);
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn new_wallet_is_zeroed() {
        let w = WalletComponent::new(7);
        assert_eq!(w.player_id, 7);
        assert_eq!(w.shard_balance, 0);
        assert_eq!(w.lifetime_earned, 0);
        assert_eq!(w.lifetime_spent, 0);
    }

    #[test]
    fn credit_raises_balance_and_lifetime_earned() {
        let mut w = WalletComponent::new(1);
        w.credit(100);
        w.credit(50);
        assert_eq!(w.shard_balance, 150);
        assert_eq!(w.lifetime_earned, 150);
        assert_eq!(w.lifetime_spent, 0);
    }

    #[test]
    fn debit_within_balance_succeeds() {
        let mut w = WalletComponent::new(1);
        w.credit(100);
        w.try_debit(40).unwrap();
        assert_eq!(w.shard_balance, 60);
        assert_eq!(w.lifetime_spent, 40);
    }

    #[test]
    fn debit_past_balance_is_refused_and_leaves_wallet_untouched() {
        let mut w = WalletComponent::new(1);
        w.credit(10);
        let err = w.try_debit(11).unwrap_err();
        assert_eq!(
            err,
            crate::EconomyError::InsufficientBalance { have: 10, need: 11 }
        );
        assert_eq!(w.shard_balance, 10);
        assert_eq!(w.lifetime_spent, 0);
    }
}
