//! # nexus_server
//!
//! The headless realm server (ADR-008): one process per realm shard,
//! authoritative for that realm, no Unreal Engine. Slice 1 holds just the
//! realm's mining claims, in memory; the ECS world, terrain edits and the
//! persistence tier move in behind the same [`Realm`] interface later.

use nexus_net::{CellRef, ClaimOutcome, Notice, PlayerId, Realm, Request, Response};
use std::collections::HashMap;

/// A realm's claims: who holds which cell of which sandbox zone.
pub struct ClaimRealm {
    realm: String,
    zones: Vec<String>,
    claims: HashMap<CellRef, PlayerId>,
}

impl ClaimRealm {
    /// A realm with the given sandbox zones (persistence ids, e.g.
    /// "Regolith.DigSite"); claims on any other zone are refused.
    pub fn new(realm: impl Into<String>, zones: Vec<String>) -> Self {
        Self {
            realm: realm.into(),
            zones,
            claims: HashMap::new(),
        }
    }

    /// The sandbox zones each launch realm has today.
    pub fn default_zones(realm: &str) -> Vec<String> {
        match realm {
            "Regolith" => vec!["Regolith.DigSite".into()],
            _ => Vec::new(),
        }
    }

    pub fn owner(&self, cell: &CellRef) -> Option<PlayerId> {
        self.claims.get(cell).copied()
    }

    pub fn claim_count(&self) -> usize {
        self.claims.len()
    }
}

impl Realm for ClaimRealm {
    fn realm_id(&self) -> &str {
        &self.realm
    }

    fn handle(&mut self, player: PlayerId, request: &Request) -> (Response, Vec<Notice>) {
        match request {
            Request::ClaimCell(cell) => {
                if !self.zones.contains(&cell.zone) {
                    let reason = format!("{} has no sandbox zone {}", self.realm, cell.zone);
                    return (Response::Refused { reason }, Vec::new());
                }
                match self.claims.get(cell) {
                    Some(&owner) if owner == player => {
                        (Response::ClaimCell(ClaimOutcome::AlreadyYours), Vec::new())
                    }
                    Some(&owner) => (
                        Response::ClaimCell(ClaimOutcome::ClaimedByOther { owner }),
                        Vec::new(),
                    ),
                    None => {
                        self.claims.insert(cell.clone(), player);
                        let notice = Notice::CellClaimed {
                            cell: cell.clone(),
                            owner: player,
                        };
                        (Response::ClaimCell(ClaimOutcome::Granted), vec![notice])
                    }
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn cell(x: i32) -> CellRef {
        CellRef {
            zone: "Regolith.DigSite".into(),
            cell: [x, 0, 0],
        }
    }

    #[test]
    fn first_claim_wins() {
        let mut realm = ClaimRealm::new("Regolith", ClaimRealm::default_zones("Regolith"));
        let (r, n) = realm.handle(1, &Request::ClaimCell(cell(4)));
        assert_eq!(r, Response::ClaimCell(ClaimOutcome::Granted));
        assert_eq!(
            n,
            vec![Notice::CellClaimed {
                cell: cell(4),
                owner: 1
            }]
        );
        assert_eq!(
            realm.handle(1, &Request::ClaimCell(cell(4))).0,
            Response::ClaimCell(ClaimOutcome::AlreadyYours)
        );
        let (r, n) = realm.handle(2, &Request::ClaimCell(cell(4)));
        assert_eq!(
            r,
            Response::ClaimCell(ClaimOutcome::ClaimedByOther { owner: 1 })
        );
        assert!(n.is_empty());
        assert_eq!(
            realm.handle(2, &Request::ClaimCell(cell(5))).0,
            Response::ClaimCell(ClaimOutcome::Granted)
        );
        assert_eq!(realm.claim_count(), 2);
    }

    #[test]
    fn unknown_zones_are_refused() {
        let mut realm = ClaimRealm::new("Regolith", ClaimRealm::default_zones("Regolith"));
        let bad = CellRef {
            zone: "Concourse.Plaza".into(),
            cell: [0; 3],
        };
        assert!(matches!(
            realm.handle(1, &Request::ClaimCell(bad)).0,
            Response::Refused { .. }
        ));
        assert_eq!(realm.claim_count(), 0);
    }
}
