//! `ClaimStore`'s chokepoints. Claim staking, upkeep and release follow
//! the same request/validate/mutate shape as every other system; dig
//! legality (`may_dig_or_build`) and yield (`compute_dig_yield`) are
//! pure, read-only predicates a caller consults before actually editing
//! the SVO in `nexus_world` — that edit itself, and delivering the
//! resulting item stack through `nexus_inventory`, stay the caller's
//! job (§3, §9; ADR-025).

use crate::def::{CellId, ClaimComponent, ClaimError, OreDeposit, OreId, OreTable};
use crate::ledger::{ClaimChain, ClaimEventKind};
use nexus_economy::Ledger;
use nexus_social::{GroupRef, PlayerId, SocialStore};
use std::collections::HashMap;

/// The doc's own example figure for how long an unpaid claim survives
/// before lapsing (§4: "a grace period before an unpaid claim lapses
/// back into the unclaimed pool") — a tuning constant, not architecture.
pub const DEFAULT_UPKEEP_GRACE_EPOCHS: u64 = 7;

#[derive(Debug, Default)]
pub struct ClaimStore {
    claims: HashMap<CellId, ClaimComponent>,
    /// Authored at realm-generation time (§5: "ore distribution is
    /// generated, not hand-placed" by `nexus_worldgen`'s noise pass) —
    /// this crate only reads it, through [`Self::register_deposit`]
    /// standing in for that generator call until it exists.
    deposits: HashMap<CellId, OreDeposit>,
    ore_table: OreTable,
    chain: ClaimChain,
    upkeep_grace_epochs: u64,
}

impl ClaimStore {
    pub fn new(ore_table: OreTable) -> Self {
        Self {
            claims: HashMap::new(),
            deposits: HashMap::new(),
            ore_table,
            chain: ClaimChain::new(),
            upkeep_grace_epochs: DEFAULT_UPKEEP_GRACE_EPOCHS,
        }
    }

    pub fn claim(&self, cell: CellId) -> Option<&ClaimComponent> {
        self.claims.get(&cell)
    }

    /// How many cells currently have a claim recorded — including ones
    /// past their upkeep grace period that nothing has lapsed yet, so
    /// this can over-count relative to "cells a new stake would succeed
    /// on" until a chokepoint call walks and lapses them.
    pub fn len(&self) -> usize {
        self.claims.len()
    }

    pub fn is_empty(&self) -> bool {
        self.claims.is_empty()
    }

    /// Every claim currently recorded, cell and component together — a
    /// caller resolving area-of-interest (telling a player about claims
    /// they've just come in range of, say) needs to walk all of them,
    /// not look one up by a cell it already knows.
    pub fn iter(&self) -> impl Iterator<Item = (CellId, &ClaimComponent)> {
        self.claims
            .iter()
            .map(|(&cell, component)| (cell, component))
    }

    pub fn ore_table(&self) -> &OreTable {
        &self.ore_table
    }

    pub fn history(&self) -> &[crate::ledger::ClaimEvent] {
        self.chain.history()
    }

    pub fn verify_chain(&self) -> Result<(), u64> {
        self.chain.verify_chain()
    }

    /// Stands in for `nexus_worldgen`'s noise pass (§5) — a real
    /// deployment calls this once per cell at realm-generation time,
    /// not per-player, so it's deliberately not a chokepoint (nothing
    /// here is gated behind ownership or cost).
    pub fn register_deposit(&mut self, cell: CellId, deposit: OreDeposit) {
        self.deposits.insert(cell, deposit);
    }

    // ---------------------------------------------------------------
    // Chokepoints (§4)
    // ---------------------------------------------------------------

    /// Stakes `cell` for `owner`, spending `cost` Shards from `payer`'s
    /// wallet. `owner` and `payer` are deliberately separate: `owner`
    /// can be a party or guild (§14's "Collaborative claims"), but
    /// Shard cost is always paid by an individual wallet — the same
    /// "upkeep stays per-player-paid even on a shared claim" line
    /// `nexus_social`'s ADR-024 draws for guild Shard pooling (§1 of
    /// that doc), applied here to the stake cost too.
    pub fn request_claim_cell(
        &mut self,
        ledger: &mut Ledger,
        cell: CellId,
        owner: GroupRef,
        payer: PlayerId,
        cost: u64,
        now_epoch: u64,
    ) -> Result<(), ClaimError> {
        if let Some(existing) = self.claims.get(&cell) {
            if now_epoch <= existing.upkeep_paid_through_epoch + self.upkeep_grace_epochs {
                return Err(ClaimError::AlreadyClaimed(cell));
            }
            // Past its grace period: treat staking over it as reclaiming
            // lapsed ground, recording the lapse first so the chain
            // shows the full story rather than silently overwriting.
            self.chain.append(ClaimEventKind::Lapsed { cell });
        }
        ledger.apply(Some(payer), None, cost, nexus_economy::Reason::ClaimStake)?;
        self.claims.insert(
            cell,
            ClaimComponent {
                cell,
                owner,
                staked_at_epoch: now_epoch,
                upkeep_paid_through_epoch: now_epoch,
            },
        );
        self.chain
            .append(ClaimEventKind::Staked { cell, owner, cost });
        Ok(())
    }

    /// Extends `cell`'s paid-through epoch — the recurring sink §4
    /// calls "the land/property-tax backlog idea" from the economy doc.
    pub fn request_pay_upkeep(
        &mut self,
        ledger: &mut Ledger,
        cell: CellId,
        payer: PlayerId,
        cost: u64,
        extend_to_epoch: u64,
    ) -> Result<(), ClaimError> {
        let claim = self.claims.get(&cell).ok_or(ClaimError::NotClaimed(cell))?;
        let extend_to_epoch = extend_to_epoch.max(claim.upkeep_paid_through_epoch);
        ledger.apply(Some(payer), None, cost, nexus_economy::Reason::ClaimUpkeep)?;
        self.claims
            .get_mut(&cell)
            .unwrap()
            .upkeep_paid_through_epoch = extend_to_epoch;
        self.chain.append(ClaimEventKind::UpkeepPaid {
            cell,
            paid_through_epoch: extend_to_epoch,
        });
        Ok(())
    }

    /// Voluntarily gives up a claim — only a member of the owning group
    /// may do this (checked against `social`), same authorization shape
    /// `may_dig_or_build` uses.
    pub fn request_release_claim(
        &mut self,
        cell: CellId,
        acting_player: PlayerId,
        social: &SocialStore,
    ) -> Result<(), ClaimError> {
        let claim = self.claims.get(&cell).ok_or(ClaimError::NotClaimed(cell))?;
        if !social.is_member_of(claim.owner, acting_player) {
            return Err(ClaimError::NotAuthorized(acting_player));
        }
        self.claims.remove(&cell);
        self.chain.append(ClaimEventKind::Released { cell });
        Ok(())
    }

    /// Checks (and, if past grace, applies) a lapse without anyone
    /// paying upkeep — the mechanism that actually empties a stale
    /// claim back into the unclaimed pool (§4), separate from
    /// `request_claim_cell`'s own lapse-on-reclaim path above so a
    /// background sweep (or the next dig attempt) can trigger it even
    /// when nobody ever tries to reclaim that cell.
    pub fn check_and_lapse(&mut self, cell: CellId, now_epoch: u64) -> bool {
        let Some(claim) = self.claims.get(&cell) else {
            return false;
        };
        if now_epoch <= claim.upkeep_paid_through_epoch + self.upkeep_grace_epochs {
            return false;
        }
        self.claims.remove(&cell);
        self.chain.append(ClaimEventKind::Lapsed { cell });
        true
    }

    // ---------------------------------------------------------------
    // Dig/build legality & yield (§3, §5) — pure, read-only
    // ---------------------------------------------------------------

    /// "Outside an owned claim, digging/building is either disabled or
    /// yields are heavily reduced" (§4) — this is that gate. Unclaimed
    /// ground (or ground claimed by someone else) is `false` here. §11's
    /// open decision (decided 28 Dec 2026: reduced-yield, not locked or
    /// fully open) is the caller's policy built on top of this `false` —
    /// `nexus_server::RealmState::dig_yield_drop` never refuses a dig for
    /// a `false` here, it just scores it at `UNCLAIMED_DIG_YIELD_FRACTION`
    /// instead of full yield. This crate still only answers "is the
    /// digger a member of this cell's owner," never the policy question.
    pub fn may_dig_or_build(&self, cell: CellId, player: PlayerId, social: &SocialStore) -> bool {
        self.claims
            .get(&cell)
            .map(|c| social.is_member_of(c.owner, player))
            .unwrap_or(false)
    }

    /// Server-side yield for a dig at `cell` with the given tool tier
    /// (§3, §13) — `None` when the cell has no registered deposit.
    /// Returns an opaque `(OreId, amount)` pair; delivering it as an
    /// item stack through `nexus_inventory::spawn_world_item` (or
    /// directly into a bag) is the caller's job, same "return data, let
    /// the caller deliver it" split `nexus_combat`'s loot-by-id uses.
    pub fn compute_dig_yield(&self, cell: CellId, tool_tier: usize) -> Option<(OreId, u32)> {
        let deposit = self.deposits.get(&cell)?;
        let def = self.ore_table.get(deposit.ore_id)?;
        let base = def
            .yield_per_tier
            .get(tool_tier)
            .or_else(|| def.yield_per_tier.last())
            .copied()
            .unwrap_or(0);
        let amount = ((base as f32) * deposit.richness).round().max(0.0) as u32;
        Some((deposit.ore_id, amount))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::def::{OreDef, OreTable};
    use nexus_economy::{Ledger, Reason};

    fn ledger() -> Ledger {
        let mut l = Ledger::new();
        l.apply(None, Some(1), 10_000, Reason::Other("seed".to_string()))
            .unwrap();
        l.apply(None, Some(2), 10_000, Reason::Other("seed".to_string()))
            .unwrap();
        l
    }

    fn ore_table() -> OreTable {
        OreTable::build(vec![
            OreDef {
                ore_id: 1,
                name: "Iron-Nickel Ore".to_string(),
                yield_per_tier: vec![2, 5, 10],
                capstone_gated: false,
            },
            OreDef {
                ore_id: 2,
                name: "Helium-3".to_string(),
                yield_per_tier: vec![1, 2],
                capstone_gated: false,
            },
        ])
        .unwrap()
    }

    #[test]
    fn staking_an_unclaimed_cell_spends_shards_and_records_ownership() {
        let mut store = ClaimStore::new(ore_table());
        let mut l = ledger();
        let cell = CellId::new(1, 2, 3);
        store
            .request_claim_cell(&mut l, cell, GroupRef::Player(1), 1, 200, 0)
            .unwrap();
        assert_eq!(l.balance(1), 9_800);
        assert_eq!(store.claim(cell).unwrap().owner, GroupRef::Player(1));
    }

    #[test]
    fn staking_an_already_claimed_cell_within_grace_is_refused() {
        let mut store = ClaimStore::new(ore_table());
        let mut l = ledger();
        let cell = CellId::new(1, 2, 3);
        store
            .request_claim_cell(&mut l, cell, GroupRef::Player(1), 1, 200, 0)
            .unwrap();
        assert_eq!(
            store.request_claim_cell(&mut l, cell, GroupRef::Player(1), 1, 200, 1),
            Err(ClaimError::AlreadyClaimed(cell))
        );
    }

    #[test]
    fn a_lapsed_claim_can_be_restaked() {
        let mut store = ClaimStore::new(ore_table());
        let mut l = ledger();
        let cell = CellId::new(1, 2, 3);
        store
            .request_claim_cell(&mut l, cell, GroupRef::Player(1), 1, 200, 0)
            .unwrap();
        // Past grace (DEFAULT_UPKEEP_GRACE_EPOCHS = 7) with no upkeep paid.
        store
            .request_claim_cell(&mut l, cell, GroupRef::Player(2), 2, 200, 100)
            .unwrap();
        assert_eq!(store.claim(cell).unwrap().owner, GroupRef::Player(2));
    }

    #[test]
    fn paying_upkeep_extends_the_paid_through_epoch() {
        let mut store = ClaimStore::new(ore_table());
        let mut l = ledger();
        let cell = CellId::new(1, 2, 3);
        store
            .request_claim_cell(&mut l, cell, GroupRef::Player(1), 1, 200, 0)
            .unwrap();
        store.request_pay_upkeep(&mut l, cell, 1, 50, 10).unwrap();
        assert_eq!(store.claim(cell).unwrap().upkeep_paid_through_epoch, 10);
    }

    #[test]
    fn check_and_lapse_only_fires_past_the_grace_period() {
        let mut store = ClaimStore::new(ore_table());
        let mut l = ledger();
        let cell = CellId::new(1, 2, 3);
        store
            .request_claim_cell(&mut l, cell, GroupRef::Player(1), 1, 200, 0)
            .unwrap();
        assert!(!store.check_and_lapse(cell, 5));
        assert!(store.claim(cell).is_some());
        assert!(store.check_and_lapse(cell, 100));
        assert!(store.claim(cell).is_none());
    }

    #[test]
    fn may_dig_or_build_checks_group_membership() {
        let mut social = nexus_social::SocialStore::new();
        let party_id = social.request_create_party(1).unwrap();
        social.request_invite_to_party(party_id, 2).unwrap();

        let mut store = ClaimStore::new(ore_table());
        let mut l = ledger();
        let cell = CellId::new(1, 2, 3);
        store
            .request_claim_cell(&mut l, cell, GroupRef::Party(party_id), 1, 200, 0)
            .unwrap();

        assert!(store.may_dig_or_build(cell, 2, &social));
        assert!(!store.may_dig_or_build(cell, 99, &social));
        assert!(!store.may_dig_or_build(CellId::new(9, 9, 9), 1, &social));
    }

    #[test]
    fn only_a_group_member_may_release_a_claim() {
        let social = nexus_social::SocialStore::new();
        let mut store = ClaimStore::new(ore_table());
        let mut l = ledger();
        let cell = CellId::new(1, 2, 3);
        store
            .request_claim_cell(&mut l, cell, GroupRef::Player(1), 1, 200, 0)
            .unwrap();
        assert_eq!(
            store.request_release_claim(cell, 2, &social),
            Err(ClaimError::NotAuthorized(2))
        );
        store.request_release_claim(cell, 1, &social).unwrap();
        assert!(store.claim(cell).is_none());
    }

    #[test]
    fn dig_yield_scales_with_tool_tier_and_vein_richness() {
        let mut store = ClaimStore::new(ore_table());
        let cell = CellId::new(1, 2, 3);
        store.register_deposit(
            cell,
            OreDeposit {
                ore_id: 1,
                richness: 2.0,
            },
        );
        assert_eq!(store.compute_dig_yield(cell, 0), Some((1, 4)));
        assert_eq!(store.compute_dig_yield(cell, 1), Some((1, 10)));
        // Tier beyond the table clamps to the last entry.
        assert_eq!(store.compute_dig_yield(cell, 99), Some((1, 20)));
        assert_eq!(store.compute_dig_yield(CellId::new(0, 0, 0), 0), None);
    }

    #[test]
    fn every_chokepoint_call_appends_to_one_verifiable_chain() {
        let mut store = ClaimStore::new(ore_table());
        let mut l = ledger();
        let cell = CellId::new(1, 2, 3);
        store
            .request_claim_cell(&mut l, cell, GroupRef::Player(1), 1, 200, 0)
            .unwrap();
        store.request_pay_upkeep(&mut l, cell, 1, 50, 10).unwrap();
        let social = nexus_social::SocialStore::new();
        store.request_release_claim(cell, 1, &social).unwrap();
        assert_eq!(store.history().len(), 3);
        assert_eq!(store.verify_chain(), Ok(()));
    }
}
