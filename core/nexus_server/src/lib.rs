//! # nexus_server
//!
//! The headless realm server (ADR-008): one process per realm shard,
//! authoritative for that realm, no Unreal Engine. It holds the realm's
//! mining claims, in memory, checks players' moves (ADR-010), and decides
//! who hears about each change and sees whom (area of interest, ADR-009).
//! The ECS world, terrain edits and the persistence tier move in behind the
//! same `Realm` interface later.

pub mod movement;

pub use movement::MoveRules;

use nexus_net::{
    look_hash, CellRef, ClaimOutcome, MoveState, Notice, Outgoing, PlayerId, PlayerSnapshot, Realm,
    Request, Response, MAX_LOOK_BYTES,
};
use nexus_world::ChunkCoord;
use serde::Deserialize;
use std::collections::HashMap;
use std::collections::HashSet;
use std::time::Duration;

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
    /// How fast characters may move here (defaults if left out).
    #[serde(default)]
    pub movement: MoveRules,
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
                movement: MoveRules::default(),
            })
    }
}

/// How far players hear about changes by default: 8 realm chunks (128 m)
/// in every direction.
pub const DEFAULT_INTEREST_RADIUS: u32 = 8;

/// A player the realm has seen move.
#[derive(Clone, Copy, Debug)]
struct Player {
    state: MoveState,
    chunk: ChunkCoord,
    /// Realm clock when their last move was accepted.
    accepted_at: f64,
}

/// A realm's claims, and where its players are.
pub struct RealmState {
    def: RealmDef,
    claims: HashMap<CellRef, PlayerId>,
    /// Players who have reported a move.
    players: HashMap<PlayerId, Player>,
    radius: u32,
    /// Seconds since the realm started.
    clock: f64,
    /// Development stand-ins walking in circles (`--dev-bots`).
    bots: Vec<Bot>,
    /// Each player's appearance block and its hash (ADR-011).
    looks: HashMap<PlayerId, (u64, Vec<u8>)>,
    /// The look hashes each player has been sent.
    looks_sent: HashMap<PlayerId, HashSet<u64>>,
}

/// A development stand-in for a player: walks a circle at walking pace, so
/// remote players can be seen without a second machine.
#[derive(Clone, Copy, Debug)]
struct Bot {
    id: PlayerId,
    centre: [f32; 3],
    radius: f32,
    phase: f32,
}

/// Bots' player ids count down from here: far from any real player's, and still positive as an int64 in the game.
pub const FIRST_BOT_ID: PlayerId = 9_000_000_000_000_000_000;

impl RealmState {
    pub fn new(def: RealmDef) -> Self {
        Self {
            def,
            claims: HashMap::new(),
            players: HashMap::new(),
            radius: DEFAULT_INTEREST_RADIUS,
            clock: 0.0,
            bots: Vec::new(),
            looks: HashMap::new(),
            looks_sent: HashMap::new(),
        }
    }

    /// Sets how far (in realm chunks) players hear about changes.
    pub fn with_interest_radius(mut self, radius: u32) -> Self {
        self.radius = radius;
        self
    }

    /// Adds `count` development bots walking circles around `centre`
    /// (world cm). They show up in snapshots like players.
    pub fn with_bots(mut self, count: usize, centre: [f32; 3]) -> Self {
        for i in 0..count {
            self.bots.push(Bot {
                id: FIRST_BOT_ID - i as PlayerId,
                centre,
                radius: 400.0 + 250.0 * i as f32,
                phase: i as f32 * 2.1,
            });
        }
        self.move_bots();
        self
    }

    fn move_bots(&mut self) {
        const SPEED: f32 = 300.0; // cm/s
                                  // The server knows no ground: walk at the height of the first real
                                  // player, who is presumably standing on it.
        let ground = self
            .players
            .iter()
            .filter(|(id, _)| !self.bots.iter().any(|b| b.id == **id))
            .min_by_key(|(id, _)| **id)
            .map(|(_, p)| p.state.pos[2]);
        for b in &self.bots {
            let angle = b.phase + self.clock as f32 * SPEED / b.radius;
            let (sin, cos) = angle.sin_cos();
            let state = MoveState {
                pos: [
                    b.centre[0] + b.radius * cos,
                    b.centre[1] + b.radius * sin,
                    ground.unwrap_or(b.centre[2]),
                ],
                vel: [-SPEED * sin, SPEED * cos, 0.0],
                yaw: (angle.to_degrees() + 90.0).rem_euclid(360.0),
                flags: 0,
            };
            self.players.insert(
                b.id,
                Player {
                    state,
                    chunk: ChunkCoord::from_world(state.pos),
                    accepted_at: self.clock,
                },
            );
        }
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

    /// The look hash `player` has set, if any.
    pub fn look(&self, player: PlayerId) -> Option<u64> {
        self.looks.get(&player).map(|(h, _)| *h)
    }

    /// Where the realm last accepted `player` to be.
    pub fn position(&self, player: PlayerId) -> Option<[f32; 3]> {
        self.players.get(&player).map(|p| p.state.pos)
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
            .filter(|(_, p)| p.chunk.within(at, self.radius))
            .map(|(p, _)| *p)
            .collect();
        to.sort_unstable();
        to
    }
}

impl Realm for RealmState {
    fn realm_id(&self) -> &str {
        &self.def.realm
    }

    fn handle(&mut self, player: PlayerId, request: &Request) -> (Response, Vec<Outgoing>) {
        match request {
            Request::SetLook(block) => {
                if block.len() > MAX_LOOK_BYTES {
                    let reason = format!("a look is at most {MAX_LOOK_BYTES} bytes");
                    return (Response::Refused { reason }, Vec::new());
                }
                // Snapshots now name the new hash; viewers get the block
                // with the next one.
                self.looks.insert(player, (look_hash(block), block.clone()));
                (Response::Ok, Vec::new())
            }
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

    fn tick(&mut self, dt: Duration) {
        self.clock += dt.as_secs_f64();
        self.move_bots();
    }

    fn player_moved(
        &mut self,
        player: PlayerId,
        state: &MoveState,
    ) -> Result<Vec<Outgoing>, [f32; 3]> {
        let previous = self.players.get(&player).copied();
        match previous {
            // The first move places the player. (Checking it against the
            // realm's spawn points waits for the gateway.)
            None if !movement::finite(state) => return Err([0.0; 3]),
            Some(p)
                if !self.def.movement.allows(
                    &p.state,
                    state,
                    (self.clock - p.accepted_at) as f32,
                ) =>
            {
                return Err(p.state.pos)
            }
            _ => {}
        }
        let now = ChunkCoord::from_world(state.pos);
        let before = previous.map(|p| p.chunk);
        self.players.insert(
            player,
            Player {
                state: *state,
                chunk: now,
                accepted_at: self.clock,
            },
        );
        if before == Some(now) {
            return Ok(Vec::new());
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
            Notice::Look { .. } => (String::new(), [0; 3]),
        });
        Ok(entered)
    }

    fn snapshots(&mut self) -> (Vec<(PlayerId, Vec<PlayerSnapshot>)>, Vec<Outgoing>) {
        let mut ids: Vec<_> = self.players.keys().copied().collect();
        ids.sort_unstable();
        let mut notices = Vec::new();
        let snapshots = ids
            .iter()
            .map(|viewer| {
                let at = self.players[viewer].chunk;
                let seen: Vec<_> = ids
                    .iter()
                    .filter(|id| *id != viewer)
                    .filter_map(|id| {
                        let p = &self.players[id];
                        p.chunk.within(at, self.radius).then_some(PlayerSnapshot {
                            player: *id,
                            state: p.state,
                            look: self.looks.get(id).map_or(0, |(h, _)| *h),
                        })
                    })
                    .collect();
                // Each look a viewer hasn't had yet, once per hash.
                let sent = self.looks_sent.entry(*viewer).or_default();
                for p in &seen {
                    if p.look != 0 && sent.insert(p.look) {
                        notices.push(Outgoing {
                            to: vec![*viewer],
                            notice: Notice::Look {
                                hash: p.look,
                                block: self.looks[&p.player].1.clone(),
                            },
                        });
                    }
                }
                (*viewer, seen)
            })
            .collect();
        (snapshots, notices)
    }

    fn player_left(&mut self, player: PlayerId) {
        self.players.remove(&player);
        self.looks.remove(&player);
        self.looks_sent.remove(&player);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn realm() -> RealmState {
        RealmState::new(RealmDef::builtin("Regolith")).with_interest_radius(2)
    }

    fn cell(x: i32) -> CellRef {
        CellRef {
            zone: "Regolith.DigSite".into(),
            cell: [x, 1, 0],
        }
    }

    fn claim(r: &mut RealmState, p: PlayerId, c: CellRef) -> (Response, Vec<Outgoing>) {
        r.handle(p, &Request::ClaimCell(c))
    }

    const NEAR: [f32; 3] = [0.0, 0.0, 0.0];
    const FAR: [f32; 3] = [100_000.0, 0.0, 0.0];

    fn state(pos: [f32; 3]) -> MoveState {
        MoveState {
            pos,
            ..Default::default()
        }
    }

    /// Puts `p` at `pos`, wherever they were: a test teleport that keeps
    /// their old chunk, so coming into range is still worked out.
    fn put(r: &mut RealmState, p: PlayerId, pos: [f32; 3]) -> Vec<Outgoing> {
        if let Some(x) = r.players.get_mut(&p) {
            x.state.pos = pos;
        }
        r.player_moved(p, &state(pos)).expect("placed")
    }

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
        put(&mut r, 1, NEAR);
        put(&mut r, 2, NEAR);
        put(&mut r, 3, FAR);
        // Player 4 never said where they are.
        let (_, out) = claim(&mut r, 1, cell(0));
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].to, vec![1, 2]);
    }

    #[test]
    fn coming_into_range_brings_the_claims_already_there() {
        let mut r = realm();
        put(&mut r, 1, NEAR);
        claim(&mut r, 1, cell(0));
        claim(&mut r, 1, cell(1));
        assert!(put(&mut r, 2, FAR).is_empty());
        let arrived = put(&mut r, 2, NEAR);
        assert_eq!(arrived.len(), 2);
        assert!(arrived.iter().all(|o| o.to == vec![2]));
        // Moving within range brings nothing new; leaving and coming back does.
        assert!(put(&mut r, 2, [1600.0, 0.0, 0.0]).is_empty());
        put(&mut r, 2, FAR);
        assert_eq!(put(&mut r, 2, NEAR).len(), 2);
        r.player_left(2);
        let (_, out) = claim(&mut r, 1, cell(2));
        assert_eq!(out[0].to, vec![1]);
    }

    #[test]
    fn implausible_moves_are_rejected_with_the_real_position() {
        let mut r = realm();
        assert!(r.player_moved(1, &state(NEAR)).is_ok());
        r.tick(Duration::from_millis(33));
        assert!(r.player_moved(1, &state([20.0, 0.0, 0.0])).is_ok());
        r.tick(Duration::from_millis(33));
        assert_eq!(
            r.player_moved(1, &state([5000.0, 0.0, 0.0])),
            Err([20.0, 0.0, 0.0])
        );
        assert_eq!(r.position(1), Some([20.0, 0.0, 0.0]));
        assert!(r.player_moved(2, &state([f32::NAN; 3])).is_err());
        assert_eq!(r.position(2), None);
    }

    #[test]
    fn players_see_only_the_others_near_them() {
        let mut r = realm();
        put(&mut r, 1, NEAR);
        put(&mut r, 2, [1600.0, 0.0, 0.0]);
        put(&mut r, 3, FAR);
        let snaps: HashMap<_, Vec<PlayerId>> = r
            .snapshots()
            .0
            .into_iter()
            .map(|(v, s)| (v, s.iter().map(|p| p.player).collect()))
            .collect();
        assert_eq!(snaps[&1], vec![2]);
        assert_eq!(snaps[&2], vec![1]);
        assert!(snaps[&3].is_empty());
        r.player_left(2);
        assert!(r.snapshots().0.iter().all(|(v, s)| *v != 2 && s.is_empty()));
    }

    #[test]
    fn looks_go_to_each_viewer_once_per_hash() {
        let mut r = realm();
        put(&mut r, 1, NEAR);
        put(&mut r, 2, NEAR);
        put(&mut r, 3, FAR);
        let set = |r: &mut RealmState, p, b: &[u8]| r.handle(p, &Request::SetLook(b.to_vec())).0;
        assert_eq!(set(&mut r, 2, b"red suit"), Response::Ok);
        assert_eq!(set(&mut r, 3, b"red suit"), Response::Ok);
        assert!(matches!(
            set(&mut r, 1, &[0; MAX_LOOK_BYTES + 1]),
            Response::Refused { .. }
        ));
        let hash = look_hash(b"red suit");

        let (snaps, notices) = r.snapshots();
        let to_1: Vec<_> = snaps.iter().find(|(v, _)| *v == 1).unwrap().1.clone();
        assert_eq!(to_1[0].look, hash);
        // Viewer 1 gets the block once; 2 sees 1, who has no look; 3 sees nobody.
        assert_eq!(
            notices,
            vec![Outgoing {
                to: vec![1],
                notice: Notice::Look {
                    hash,
                    block: b"red suit".to_vec()
                }
            }]
        );
        assert!(r.snapshots().1.is_empty(), "sent again");

        // 3 walks over: same hash as 2's, and 1 has it already.
        put(&mut r, 3, NEAR);
        let (_, notices) = r.snapshots();
        assert_eq!(notices.iter().filter(|o| o.to == vec![1]).count(), 0);
        // But 2 hasn't seen that look before (it's their own).
        assert_eq!(notices.iter().filter(|o| o.to == vec![2]).count(), 1);
        r.player_left(2);
        assert_eq!(r.look(2), None);
    }

    #[test]
    fn bots_walk_where_players_can_see_them() {
        let mut r = realm().with_bots(2, NEAR);
        put(&mut r, 1, NEAR);
        let seen = |r: &mut RealmState| {
            r.snapshots()
                .0
                .into_iter()
                .find(|(v, _)| *v == 1)
                .unwrap()
                .1
        };
        let before = seen(&mut r);
        assert_eq!(before.len(), 2);
        assert_eq!(before[0].player, FIRST_BOT_ID - 1);
        r.tick(Duration::from_secs(1));
        let after = seen(&mut r);
        let moved = (0..3)
            .map(|i| after[0].state.pos[i] - before[0].state.pos[i])
            .map(|d| d * d)
            .sum::<f32>()
            .sqrt();
        assert!((250.0..=310.0).contains(&moved), "{moved}");
    }
}
