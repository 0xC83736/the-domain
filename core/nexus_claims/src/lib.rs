//! `nexus_claims` — the seventh chokepoint crate (ADR-025). Implements
//! `mining-building-system.md`'s claim ownership (§4) and ore-yield
//! model (§5) — the two pieces that doc's §10 flags as waiting on
//! `nexus_economy`. The core SVO/marching-cubes/dig-build mechanics
//! (§2, §3) are **not** this crate's job: they're already built inside
//! `nexus_world` (Phase 2, ADR-006). This crate is the ownership gate
//! and yield table a (not-yet-built) voxel-edit chokepoint would
//! consult before touching that engine-side system.
//!
//! Deliberately **not** built here (see ADR-025):
//! - Any actual voxel editing, remeshing or networking — all engine-
//!   side, all already built, all untouched.
//! - Build-prop placement/footprint caps (§6) — shares item-def
//!   plumbing with avatar clothing (per §10), a separate slice.
//! - Claim beacons/fast-travel, Hall of Builders, blueprint sharing
//!   (§14) — content/UX features layered on top of ownership, not
//!   architecture this crate needs to provide.
//! - Standing-gated claim discounts (§4) — the optional per-realm
//!   currency isn't built in `nexus_economy` either.
//! - Actually wiring `nexus_worldgen`'s noise pass into
//!   [`store::ClaimStore::register_deposit`] — that generator doesn't
//!   populate ore tables today; this crate's deposit map is ready for
//!   it to call.

mod def;
mod ledger;
mod store;

pub use def::{
    CellId, ClaimComponent, ClaimError, OreDef, OreDeposit, OreId, OreTable, OreTableError,
};
pub use ledger::{ClaimChain, ClaimEvent, ClaimEventKind};
pub use store::{ClaimStore, DEFAULT_UPKEEP_GRACE_EPOCHS};

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_fresh_store_has_no_claims() {
        let table = OreTable::build(vec![]).unwrap();
        let store = ClaimStore::new(table);
        assert!(store.claim(CellId::new(0, 0, 0)).is_none());
        assert_eq!(store.history().len(), 0);
    }
}
