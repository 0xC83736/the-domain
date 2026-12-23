//! # nexus_server
//!
//! The headless realm server (ADR-008): one process per realm shard,
//! authoritative for that realm, no Unreal Engine. It holds the realm's
//! mining claims, in memory, and decides who hears about each change
//! (area of interest, ADR-009). The ECS world, terrain edits and the
//! persistence tier move in behind the same `Realm` interface later.

use nexus_net::{CellRef, ClaimOutcome, Notice, Outgoing, PlayerId, Realm, Request, Response};
use nexus_world::ChunkCoord;
use serde::Deserialize;
use std::collections::HashMap;

/// A sandbox zone as the server sees it: where its claim cells are.
#[derive(Clone, Debug, Deserialize, PartialEq)]
pub struct ZoneDef {
    /// The zone's persistence id ("Regolith.DigSite").
    pub id: String,
    /// World position (cm) of the zone's minimum corner.
    pub origin_cm: [f32; 3],
    /// Edge length of one claim cell (one sandbox chunk), in cm.
    pub cell_cm: f32,
    /// How many cells the zone has along each axis.
    pub cells: [i32; 3],
}

impl ZoneDef {
    pub fn contains(&self, cell: [i32; 3]) -> bool {
        (0..3).all(|i| (0..self.cells[i]).contains(&cell[i]))
    }

    /// World position (cm) of a cell's centre.
    pub fn cell_centre(&self, cell: [i32; 3]) -> [f32; 3] {
        let c = |i: usize| self.origin_cm[i] + (cell[i] as f32 + 0.5) * self.cell_cm;
        [c(0), c(1), c(2)]
    }
}

/// What the server needs to know about a realm's layout. The launch
/// realms' files live in `core/nexus_server/realms/` and are built in; the
/// UE test `TheDomain.Net.RealmFiles` checks them against the levels.
#[derive(Clone, Debug, Deserialize, PartialEq)]
pub struct RealmDef {
    pub realm: String,
    pub zones: Vec<ZoneDef>,
}

impl RealmDef {
    pub fn from_json(text: &str) -> Result<Self, String> {
        serde_json::from_str(text).map_err(|e| e.to_string())
    }

    /// The built-in definition of a launch realm, or a realm with no
    /// sandbox zones if we have none.
    pub fn builtin(realm: &str) -> Self {
        let text = match realm {
            "Regolith" => Some(include_str!("../realms/Regolith.json")),
            _ => None,
        };
        text.and_then(|t| Self::from_json(t).ok())
            .unwrap_or_else(|| Self {
                realm: realm.to_owned(),
                zones: Vec::new(),
            })
    }
}

/// How far players hear about changes by default: 8 realm chunks (128 m)
/// in every direction.
pub const DEFAULT_INTEREST_RADIUS: u32 = 8;

/// A realm's claims, and where its players are.
pub struct ClaimRealm {
    def: RealmDef,
    claims: HashMap<CellRef, PlayerId>,
    /// Each player's realm chunk, once they've reported a position.
    players: HashMap<PlayerId, ChunkCoord>,
    radius: u32,
}

impl ClaimRealm {
    pub fn new(def: RealmDef) -> Self {
        Self {
            def,
            claims: HashMap::new(),
            players: HashMap::new(),
            radius: DEFAULT_INTEREST_RADIUS,
        }
    }

    /// Sets how far (in realm chunks) players hear about changes.
    pub fn with_interest_radius(mut self, radius: u32) -> Self {
        self.radius = radius;
        self
    }

    pub fn def(&self) -> &RealmDef {
        &self.def
    }

    pub fn owner(&self, cell: &CellRef) -> Option<PlayerId> {
        self.claims.get(cell).copied()
    }

    pub fn claim_count(&self) -> usize {
        self.claims.len()
    }

    /// The realm chunk a claim cell's centre is in (None for unknown zones).
    fn chunk_of(&self, cell: &CellRef) -> Option<ChunkCoord> {
        let zone = self.def.zones.iter().find(|z| z.id == cell.zone)?;
        Some(ChunkCoord::from_world(zone.cell_centre(cell.cell)))
    }

    /// Players near enough to `at` to hear about it.
    fn audience(&self, at: ChunkCoord) -> Vec<PlayerId> {
        let mut to: Vec<_> = self
            .players
            .iter()
            .filter(|(_, c)| c.within(at, self.radius))
            .map(|(p, _)| *p)
            .collect();
        to.sort_unstable();
        to
    }
}

impl Realm for ClaimRealm {
    fn realm_id(&self) -> &str {
        &self.def.realm
    }

    fn handle(&mut self, player: PlayerId, request: &Request) -> (Response, Vec<Outgoing>) {
        match request {
            Request::ClaimCell(cell) => {
                let Some(zone) = self.def.zones.iter().find(|z| z.id == cell.zone) else {
                    let reason = format!("{} has no sandbox zone {}", self.def.realm, cell.zone);
                    return (Response::Refused { reason }, Vec::new());
                };
                if !zone.contains(cell.cell) {
                    let reason = format!("{} has no cell {:?}", cell.zone, cell.cell);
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
                        let at = self.chunk_of(cell).unwrap_or_default();
                        let notice = Notice::CellClaimed {
                            cell: cell.clone(),
                            owner: player,
                        };
                        (
                            Response::ClaimCell(ClaimOutcome::Granted),
                            vec![Outgoing {
                                to: self.audience(at),
                                notice,
                            }],
                        )
                    }
                }
            }
        }
    }

    fn player_moved(&mut self, player: PlayerId, pos: [f32; 3]) -> Vec<Outgoing> {
        let now = ChunkCoord::from_world(pos);
        let before = self.players.insert(player, now);
        if before == Some(now) {
            return Vec::new();
        }
        // Everything that just came into range: a full snapshot on entering
        // interest. (Claims don't change hands yet, so deltas are only grants.)
        let radius = self.radius;
        let mut entered: Vec<Outgoing> = self
            .claims
            .iter()
            .filter_map(|(cell, owner)| {
                let at = self.chunk_of(cell)?;
                let was_near = before.is_some_and(|b| b.within(at, radius));
                (now.within(at, radius) && !was_near).then(|| Outgoing {
                    to: vec![player],
                    notice: Notice::CellClaimed {
                        cell: cell.clone(),
                        owner: *owner,
                    },
                })
            })
            .collect();
        entered.sort_by_key(|o| match &o.notice {
            Notice::CellClaimed { cell, .. } => (cell.zone.clone(), cell.cell),
        });
        entered
    }

    fn player_left(&mut self, player: PlayerId) {
        self.players.remove(&player);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn realm() -> ClaimRealm {
        ClaimRealm::new(RealmDef::builtin("Regolith")).with_interest_radius(2)
    }

    fn cell(x: i32) -> CellRef {
        CellRef {
            zone: "Regolith.DigSite".into(),
            cell: [x, 1, 0],
        }
    }

    fn claim(r: &mut ClaimRealm, p: PlayerId, c: CellRef) -> (Response, Vec<Outgoing>) {
        r.handle(p, &Request::ClaimCell(c))
    }

    const NEAR: [f32; 3] = [0.0, 0.0, 0.0];
    const FAR: [f32; 3] = [100_000.0, 0.0, 0.0];

    #[test]
    fn the_regolith_file_loads() {
        let def = RealmDef::builtin("Regolith");
        assert_eq!(def.realm, "Regolith");
        assert_eq!(def.zones.len(), 1);
        assert_eq!(def.zones[0].cell_centre([0, 0, 0]), [-2400.0, -2400.0, 0.0]);
        assert!(RealmDef::builtin("Nowhere").zones.is_empty());
    }

    #[test]
    fn first_claim_wins() {
        let mut r = realm();
        assert_eq!(
            claim(&mut r, 1, cell(2)).0,
            Response::ClaimCell(ClaimOutcome::Granted)
        );
        assert_eq!(
            claim(&mut r, 1, cell(2)).0,
            Response::ClaimCell(ClaimOutcome::AlreadyYours)
        );
        assert_eq!(
            claim(&mut r, 2, cell(2)).0,
            Response::ClaimCell(ClaimOutcome::ClaimedByOther { owner: 1 })
        );
        assert_eq!(
            claim(&mut r, 2, cell(3)).0,
            Response::ClaimCell(ClaimOutcome::Granted)
        );
        assert_eq!(r.claim_count(), 2);
    }

    #[test]
    fn unknown_zones_and_cells_are_refused() {
        let mut r = realm();
        let other = CellRef {
            zone: "Concourse.Plaza".into(),
            cell: [0; 3],
        };
        assert!(matches!(
            claim(&mut r, 1, other).0,
            Response::Refused { .. }
        ));
        assert!(matches!(
            claim(&mut r, 1, cell(4)).0,
            Response::Refused { .. }
        ));
        assert!(matches!(
            claim(&mut r, 1, cell(-1)).0,
            Response::Refused { .. }
        ));
        assert_eq!(r.claim_count(), 0);
    }

    #[test]
    fn only_nearby_players_hear_a_claim() {
        let mut r = realm();
        r.player_moved(1, NEAR);
        r.player_moved(2, NEAR);
        r.player_moved(3, FAR);
        // Player 4 never said where they are.
        let (_, out) = claim(&mut r, 1, cell(0));
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].to, vec![1, 2]);
    }

    #[test]
    fn coming_into_range_brings_the_claims_already_there() {
        let mut r = realm();
        r.player_moved(1, NEAR);
        claim(&mut r, 1, cell(0));
        claim(&mut r, 1, cell(1));
        assert!(r.player_moved(2, FAR).is_empty());
        let arrived = r.player_moved(2, NEAR);
        assert_eq!(arrived.len(), 2);
        assert!(arrived.iter().all(|o| o.to == vec![2]));
        // Moving within range brings nothing new; leaving and coming back does.
        assert!(r.player_moved(2, [1600.0, 0.0, 0.0]).is_empty());
        r.player_moved(2, FAR);
        assert_eq!(r.player_moved(2, NEAR).len(), 2);
        r.player_left(2);
        let (_, out) = claim(&mut r, 1, cell(2));
        assert_eq!(out[0].to, vec![1]);
    }
}
