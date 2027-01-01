//! Real clients and a real server over UDP on loopback: connect with a
//! ticket, claim cells, hear about nearby claims (and only nearby ones),
//! see nearby players move, get corrected after an impossible move; bad
//! tickets and hostile messages get nowhere; terrain edits reach everyone
//! holding the zone; with collision, input that doesn't match the reported
//! position is corrected.

use nexus_combat::{BehaviorTier, EnemyArchetype, EnemyDef, EnemyTable, NpcInstanceId};
use nexus_net::*;
use nexus_server::{CollisionWorld, MoveRules, RealmDef, RealmState, Reason, NPC_RESPAWN_SECONDS_MAX};
use nexus_world::ChunkCoord;
use std::net::SocketAddr;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::thread::JoinHandle;
use std::time::{Duration, Instant};

const STEP: Duration = Duration::from_millis(5);

struct TestServer {
    addr: SocketAddr,
    stop: Arc<AtomicBool>,
    thread: Option<JoinHandle<()>>,
}

impl TestServer {
    /// A Regolith server with a 2-chunk interest radius, where players may
    /// move as fast as they like (so tests can jump about).
    fn start() -> Self {
        Self::start_with(MoveRules {
            max_speed_cm_s: 1.0e9,
            max_rise_cm_s: 1.0e9,
            max_fall_cm_s: 1.0e9,
            max_elapsed_s: 1.0,
            ..MoveRules::default()
        })
    }

    fn start_with(rules: MoveRules) -> Self {
        Self::launch(rules, false, &[])
    }

    /// Like [`Self::start`], but each `(player, shards)` pair is credited
    /// to that player's wallet before the server starts accepting
    /// connections — test setup standing in for the quest-reward/vendor
    /// faucets that don't exist yet, so claim-cost tests don't need a
    /// network round trip just to get funded.
    fn start_funded(grants: &[(PlayerId, u64)]) -> Self {
        Self::launch(
            MoveRules {
                max_speed_cm_s: 1.0e9,
                max_rise_cm_s: 1.0e9,
                max_fall_cm_s: 1.0e9,
                max_elapsed_s: 1.0,
                ..MoveRules::default()
            },
            false,
            grants,
        )
    }

    /// A Regolith server with a 2-chunk interest radius and one real,
    /// farmable NPC already spawned (an unarmored grunt, `aggro_range_cm`
    /// 1000, 50 health — same shape as `nexus_server`'s own in-crate
    /// `one_enemy()` test helper, which is private to that crate so this
    /// duplicates its shape here). Players may move as fast as they
    /// like. Returns the spawned instance's id alongside the server.
    fn start_with_enemy(spawn_pos: [f32; 3]) -> (Self, NpcInstanceId) {
        let local: SocketAddr = "127.0.0.1:0".parse().unwrap();
        let mut server = NetServer::bind(local, local, DEV_KEY, 8).unwrap();
        let addr = server.public_addr();
        let mut def = RealmDef::builtin("Regolith");
        def.movement = MoveRules {
            max_speed_cm_s: 1.0e9,
            max_rise_cm_s: 1.0e9,
            max_fall_cm_s: 1.0e9,
            max_elapsed_s: 1.0,
            ..MoveRules::default()
        };
        let mut realm = RealmState::new(def)
            .with_interest_radius(2)
            .with_enemies(
                EnemyTable::build(vec![EnemyDef {
                    enemy_id: 1,
                    archetype: EnemyArchetype::Grunt,
                    tier: 1,
                    max_health: 50.0,
                    armor: nexus_equipment::ArmorStatBlock {
                        physical_resist_slash: 0.0,
                        physical_resist_pierce: 0.0,
                        physical_resist_blunt: 0.0,
                        elemental_resist_fire: 0.0,
                        elemental_resist_frost: 0.0,
                        elemental_resist_shock: 0.0,
                        elemental_resist_arcane: 0.0,
                        elemental_resist_radiation: 0.0,
                        env_protection_cold: 0.0,
                        env_protection_heat: 0.0,
                        env_protection_vacuum: 0.0,
                        env_protection_toxin: 0.0,
                        env_protection_radiation: 0.0,
                        encumbrance: 0.0,
                        mobility_mult: 1.0,
                        stealth_mult: 1.0,
                    },
                    behavior: BehaviorTier::Aggro,
                    aggro_range_cm: 1_000.0,
                    flees_below_health: None,
                    loot_table_id: "wolf_common".to_string(),
                    xp_award: 25,
                    quest_kill_tags: Vec::new(),
                    visual_asset: None,
                    ai: None,
                }])
                .expect("one enemy, no duplicates"),
            );
        let npc = realm
            .spawn_npc(1, ChunkCoord::from_world(spawn_pos), spawn_pos)
            .expect("enemy 1 exists");
        let stop = Arc::new(AtomicBool::new(false));
        let flag = stop.clone();
        let thread = std::thread::spawn(move || {
            let mut last = Instant::now();
            while !flag.load(Ordering::Relaxed) {
                let now = Instant::now();
                server.update(now - last, &mut realm).unwrap();
                last = now;
                std::thread::sleep(STEP);
            }
        });
        (
            Self {
                addr,
                stop,
                thread: Some(thread),
            },
            npc,
        )
    }

    /// A Regolith server that simulates movement on a floor whose top is
    /// at z = 0 (plus the dig site's terrain).
    fn start_simulating() -> Self {
        Self::launch(
            MoveRules {
                max_speed_cm_s: 1.0e9,
                max_rise_cm_s: 1.0e9,
                max_fall_cm_s: 1.0e9,
                ..MoveRules::default()
            },
            true,
            &[],
        )
    }

    fn launch(rules: MoveRules, simulate: bool, fund: &[(PlayerId, u64)]) -> Self {
        let local: SocketAddr = "127.0.0.1:0".parse().unwrap();
        let mut server = NetServer::bind(local, local, DEV_KEY, 8).unwrap();
        let addr = server.public_addr();
        // Built before the clients start: the terrain takes a while.
        let mut def = RealmDef::builtin("Regolith");
        def.movement = rules;
        let mut realm = RealmState::new(def).with_interest_radius(2);
        for &(player, amount) in fund {
            realm
                .credit_shards(player, amount, Reason::QuestReward)
                .unwrap();
        }
        if simulate {
            let floor = r#"{"realm":"Regolith","shapes":[
                {"actor":"Floor","box":{"centre":[0,0,-50],"half":[20000,20000,50]}}]}"#;
            realm = realm.with_collision(CollisionWorld::from_json(floor).unwrap());
        }
        let stop = Arc::new(AtomicBool::new(false));
        let flag = stop.clone();
        let thread = std::thread::spawn(move || {
            let mut last = Instant::now();
            while !flag.load(Ordering::Relaxed) {
                let now = Instant::now();
                server.update(now - last, &mut realm).unwrap();
                last = now;
                std::thread::sleep(STEP);
            }
        });
        Self {
            addr,
            stop,
            thread: Some(thread),
        }
    }
}

impl Drop for TestServer {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
        if let Some(t) = self.thread.take() {
            t.join().unwrap();
        }
    }
}

fn connect(addr: SocketAddr, player: PlayerId, key: &[u8; 32]) -> NetClient {
    NetClient::connect(Ticket::mint(key, player, vec![addr], Duration::from_secs(30)).unwrap())
        .unwrap()
}

/// Updates the client until `pred` matches an event (returned), or panics after 5 s.
fn wait_for(
    client: &mut NetClient,
    what: &str,
    pred: impl Fn(&ClientEvent) -> bool,
) -> ClientEvent {
    let deadline = Instant::now() + Duration::from_secs(5);
    while Instant::now() < deadline {
        for e in client.update(STEP) {
            if pred(&e) {
                return e;
            }
        }
        std::thread::sleep(STEP);
    }
    panic!("timed out waiting for {what}");
}

fn cell(x: i32) -> CellRef {
    CellRef {
        zone: "Regolith.DigSite".into(),
        cell: [x, 1, 0],
    }
}

/// In the dig site, and 1.6 km away (far outside the test's 2-chunk radius).
const NEAR: [f32; 3] = [0.0, 0.0, 0.0];
const FAR: [f32; 3] = [160_000.0, 0.0, 0.0];

/// Reports a position for a moment (it travels unreliably), returning the
/// events that arrived meanwhile.
fn stand_at(client: &mut NetClient, pos: [f32; 3]) -> Vec<ClientEvent> {
    let mut events = Vec::new();
    for _ in 0..10 {
        client.send_move(MoveState {
            pos,
            ..Default::default()
        });
        events.extend(client.update(STEP));
        std::thread::sleep(STEP);
    }
    events
}

/// Updates for `ms` and returns what arrived.
fn listen(client: &mut NetClient, ms: u64) -> Vec<ClientEvent> {
    let mut events = Vec::new();
    let deadline = Instant::now() + Duration::from_millis(ms);
    while Instant::now() < deadline {
        events.extend(client.update(STEP));
        std::thread::sleep(STEP);
    }
    events
}

fn claimed(x: i32, owner: PlayerId) -> ClientEvent {
    ClientEvent::Notice(Notice::CellClaimed {
        cell: cell(x),
        owner: ClaimOwner::Player(owner),
    })
}

fn claim(client: &mut NetClient, x: i32) -> Response {
    let id = client.send(Request::ClaimCell(cell(x))).expect("connected");
    match wait_for(
        client,
        "a claim response",
        |e| matches!(e, ClientEvent::Response { id: i, .. } if *i == id),
    ) {
        ClientEvent::Response { response, .. } => response,
        _ => unreachable!(),
    }
}

/// Sends any request and returns its response, ignoring any notices
/// that arrive alongside it (see `request_then`, below, for when a
/// notice matters too).
fn request(client: &mut NetClient, req: Request) -> Response {
    let id = client.send(req).expect("connected");
    match wait_for(
        client,
        "a response",
        |e| matches!(e, ClientEvent::Response { id: i, .. } if *i == id),
    ) {
        ClientEvent::Response { response, .. } => response,
        _ => unreachable!(),
    }
}

fn welcomed(client: &mut NetClient) -> ClientEvent {
    wait_for(client, "the welcome", |e| {
        matches!(e, ClientEvent::Connected { .. })
    })
}

#[test]
fn claims_round_trip_between_two_nearby_players() {
    // Alice stakes twice (cell 3, then retakes AlreadyYours for free), Bob
    // stakes once (cell 2; his cell-3 attempt is refused before it charges).
    let server = TestServer::start_funded(&[
        (1001, nexus_server::CLAIM_STAKE_COST_SHARDS * 2),
        (1002, nexus_server::CLAIM_STAKE_COST_SHARDS),
    ]);
    let mut alice = connect(server.addr, 1001, &DEV_KEY);
    let mut bob = connect(server.addr, 1002, &DEV_KEY);
    assert_eq!(
        welcomed(&mut alice),
        ClientEvent::Connected {
            player: 1001,
            realm: "Regolith".into(),
            layout_seed: 0,
        }
    );
    welcomed(&mut bob);
    stand_at(&mut alice, NEAR);
    stand_at(&mut bob, NEAR);

    assert_eq!(
        claim(&mut alice, 3),
        Response::ClaimCell(ClaimOutcome::Granted)
    );
    wait_for(&mut bob, "the claim notice", |e| *e == claimed(3, 1001));
    assert_eq!(
        claim(&mut bob, 3),
        Response::ClaimCell(ClaimOutcome::ClaimedByOther {
            owner: ClaimOwner::Player(1001)
        })
    );
    assert_eq!(
        claim(&mut alice, 3),
        Response::ClaimCell(ClaimOutcome::AlreadyYours)
    );
    assert_eq!(
        claim(&mut bob, 2),
        Response::ClaimCell(ClaimOutcome::Granted)
    );
    wait_for(&mut alice, "bob's claim notice", |e| *e == claimed(2, 1002));

    for bad in [
        CellRef {
            zone: "Nowhere".into(),
            cell: [0; 3],
        },
        cell(9),
    ] {
        let id = alice.send(Request::ClaimCell(bad)).unwrap();
        let refused = wait_for(
            &mut alice,
            "a refusal",
            |e| matches!(e, ClientEvent::Response { id: i, .. } if *i == id),
        );
        assert!(matches!(
            refused,
            ClientEvent::Response {
                response: Response::Refused { .. },
                ..
            }
        ));
    }
}

#[test]
fn far_away_players_hear_nothing_until_they_come_near() {
    let server = TestServer::start_funded(&[(1001, nexus_server::CLAIM_STAKE_COST_SHARDS * 2)]);
    let mut alice = connect(server.addr, 1001, &DEV_KEY);
    let mut carol = connect(server.addr, 1003, &DEV_KEY);
    welcomed(&mut alice);
    welcomed(&mut carol);
    stand_at(&mut alice, NEAR);
    stand_at(&mut carol, FAR);

    assert_eq!(
        claim(&mut alice, 0),
        Response::ClaimCell(ClaimOutcome::Granted)
    );
    assert_eq!(
        claim(&mut alice, 1),
        Response::ClaimCell(ClaimOutcome::Granted)
    );
    let heard = listen(&mut carol, 300);
    assert!(
        !heard.iter().any(|e| matches!(e, ClientEvent::Notice(_))),
        "far away, carol heard {heard:?}"
    );

    // Walking over brings the claims already there.
    let mut heard = stand_at(&mut carol, NEAR);
    heard.extend(listen(&mut carol, 300));
    assert!(
        heard.contains(&claimed(0, 1001)) && heard.contains(&claimed(1, 1001)),
        "near, carol heard {heard:?}"
    );
}

#[test]
fn claim_cell_for_a_party_round_trips_with_its_group_owner_and_refuses_non_members() {
    let server = TestServer::start_funded(&[(1001, nexus_server::CLAIM_STAKE_COST_SHARDS)]);
    let mut alice = connect(server.addr, 1001, &DEV_KEY);
    let mut bob = connect(server.addr, 1002, &DEV_KEY);
    welcomed(&mut alice);
    welcomed(&mut bob);
    stand_at(&mut alice, NEAR);
    stand_at(&mut bob, NEAR);

    let Response::PartyCreated { party } = request(&mut alice, Request::CreateParty) else {
        panic!("expected PartyCreated");
    };

    let claim_for_party = Request::ClaimCellFor {
        cell: cell(2),
        group: ClaimGroup::Party(party),
    };
    assert_eq!(
        request(&mut alice, claim_for_party.clone()),
        Response::ClaimCell(ClaimOutcome::Granted)
    );
    wait_for(&mut bob, "the party's claim notice", |e| {
        *e == ClientEvent::Notice(Notice::CellClaimed {
            cell: cell(2),
            owner: ClaimOwner::Party(party),
        })
    });

    // Bob isn't in the party, so he can't stake for it.
    assert_eq!(
        request(
            &mut bob,
            Request::ClaimCellFor {
                cell: cell(3),
                group: ClaimGroup::Party(party),
            }
        ),
        Response::Refused {
            reason: format!("you're not a member of party {party}")
        }
    );

    // Staking cell 4 for himself individually reports the party as its
    // owner, not AlreadyYours — he isn't the party.
    assert_eq!(
        request(&mut bob, Request::ClaimCell(cell(2))),
        Response::ClaimCell(ClaimOutcome::ClaimedByOther {
            owner: ClaimOwner::Party(party)
        })
    );
}

#[test]
fn tickets_minted_with_another_key_are_refused() {
    let server = TestServer::start();
    let mut mallory = connect(server.addr, 1001, &[9u8; 32]);
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline && !mallory.is_disconnected() {
        for e in mallory.update(STEP) {
            assert!(
                !matches!(e, ClientEvent::Connected { .. }),
                "a forged ticket got in"
            );
        }
        std::thread::sleep(STEP);
    }
    assert!(!mallory.is_connected());
}

#[test]
fn a_hostile_message_gets_the_client_dropped() {
    let server = TestServer::start();
    let mut client = connect(server.addr, 1003, &DEV_KEY);
    welcomed(&mut client);
    client.send_raw_for_tests(vec![0xFF; 16]);
    wait_for(&mut client, "being dropped", |e| {
        matches!(e, ClientEvent::Disconnected { .. })
    });
    assert!(client.send(Request::ClaimCell(cell(1))).is_none());
}

/// Calls `each` and updates, until `pred` holds for the client's remote
/// players, or panics after 5 s. The client keeps reporting a move at the
/// origin, so the server keeps it in the realm.
fn wait_to_see(
    client: &mut NetClient,
    what: &str,
    mut each: impl FnMut(),
    pred: impl Fn(&[PlayerSnapshot]) -> bool,
) -> Vec<PlayerSnapshot> {
    let deadline = Instant::now() + Duration::from_secs(5);
    while Instant::now() < deadline {
        each();
        client.send_move(MoveState::default());
        client.update(STEP);
        let seen = client.remote_players();
        if pred(&seen) {
            return seen;
        }
        std::thread::sleep(STEP);
    }
    panic!(
        "timed out waiting to see {what}: {:?}",
        client.remote_players()
    );
}

#[test]
fn nearby_players_see_each_other_move() {
    let server = TestServer::start();
    let mut alice = connect(server.addr, 1001, &DEV_KEY);
    let mut bob = connect(server.addr, 1002, &DEV_KEY);
    let mut carol = connect(server.addr, 1003, &DEV_KEY);
    welcomed(&mut alice);
    welcomed(&mut bob);
    welcomed(&mut carol);
    stand_at(&mut carol, FAR);
    stand_at(&mut alice, NEAR);

    // Bob walks along x; alice sees him get there, carol never sees anyone.
    let mut x = 0.0;
    let seen = wait_to_see(
        &mut alice,
        "bob walking",
        || {
            x += 10.0;
            bob.send_move(MoveState {
                pos: [x, 0.0, 0.0],
                vel: [600.0, 0.0, 0.0],
                yaw: 0.0,
                flags: 0,
            });
            bob.update(STEP);
        },
        |seen| seen.len() == 1 && seen[0].player == 1002 && seen[0].state.pos[0] > 200.0,
    );
    assert_eq!(seen[0].state.vel, [600.0, 0.0, 0.0]);
    stand_at(&mut carol, FAR);
    assert!(carol.remote_players().is_empty());

    // Bob leaves; alice stops seeing him.
    drop(bob);
    wait_to_see(&mut alice, "bob gone", || {}, |seen| seen.is_empty());
}

#[test]
fn an_impossible_move_is_corrected_and_later_moves_reconciled() {
    let server = TestServer::start_with(MoveRules::default());
    let mut alice = connect(server.addr, 1001, &DEV_KEY);
    welcomed(&mut alice);
    let at = |x: f32| MoveState {
        pos: [x, 0.0, 0.0],
        ..Default::default()
    };
    stand_at(&mut alice, NEAR);

    // A 50 m jump in one move, then 30 cm more walked before hearing back.
    alice.send_move(at(5000.0));
    alice.send_move(at(5030.0));
    let corrected = wait_for(&mut alice, "a correction", |e| {
        matches!(e, ClientEvent::Corrected { .. })
    });
    // Unless the server saw the second move first (it may, being
    // unreliable): then that one was the one rejected.
    let ClientEvent::Corrected { pos, vel, airborne } = corrected else {
        unreachable!()
    };
    assert!(
        pos == [30.0, 0.0, 0.0] || pos == [0.0, 0.0, 0.0],
        "{corrected:?}"
    );
    // Standing still, on the ground: as she last was.
    assert_eq!((vel, airborne), ([0.0; 3], false));

    // Back where the server says, moves are accepted again: no more corrections.
    let mut events = Vec::new();
    for i in 0..20 {
        alice.send_move(at(pos[0] + i as f32 * 5.0));
        events.extend(alice.update(STEP));
        std::thread::sleep(Duration::from_millis(20));
    }
    events.extend(listen(&mut alice, 200));
    assert!(
        !events
            .iter()
            .any(|e| matches!(e, ClientEvent::Corrected { .. })),
        "{events:?}"
    );
}

#[test]
fn a_look_set_by_one_player_reaches_another_once() {
    let server = TestServer::start();
    let mut alice = connect(server.addr, 1001, &DEV_KEY);
    let mut bob = connect(server.addr, 1002, &DEV_KEY);
    welcomed(&mut alice);
    welcomed(&mut bob);
    stand_at(&mut alice, NEAR);
    stand_at(&mut bob, NEAR);

    let block = b"\x01quinn, red suit, helmet".to_vec();
    let id = alice.send(Request::SetLook(block.clone())).unwrap();
    let ok = wait_for(
        &mut alice,
        "the look accepted",
        |e| matches!(e, ClientEvent::Response { id: i, .. } if *i == id),
    );
    assert_eq!(
        ok,
        ClientEvent::Response {
            id,
            response: Response::Ok
        }
    );

    let hash = look_hash(&block);
    let alice_ref = &mut alice;
    wait_to_see(
        &mut bob,
        "alice's look",
        || {
            alice_ref.send_move(MoveState::default());
            alice_ref.update(STEP);
        },
        |seen| seen.len() == 1 && seen[0].look == hash,
    );
    let deadline = Instant::now() + Duration::from_secs(5);
    while bob.look(hash).is_none() && Instant::now() < deadline {
        bob.update(STEP);
        std::thread::sleep(STEP);
    }
    assert_eq!(bob.look(hash), Some(block.as_slice()));

    let too_big = alice
        .send(Request::SetLook(vec![0; MAX_LOOK_BYTES + 1]))
        .unwrap();
    let refused = wait_for(
        &mut alice,
        "a refusal",
        |e| matches!(e, ClientEvent::Response { id: i, .. } if *i == too_big),
    );
    assert!(matches!(
        refused,
        ClientEvent::Response {
            response: Response::Refused { .. },
            ..
        }
    ));
}

/// Sends a request and returns its response, and whether a notice
/// matching `then` came with it or soon after.
fn ask(
    client: &mut NetClient,
    request: Request,
    then: impl Fn(&ClientEvent) -> bool,
) -> (Response, bool) {
    let id = client.send(request).expect("connected");
    let mut response = None;
    let mut heard = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline && (response.is_none() || !heard) {
        for e in client.update(STEP) {
            match e {
                ClientEvent::Response { id: i, response: r } if i == id => response = Some(r),
                e if then(&e) => heard = true,
                _ => {}
            }
        }
        std::thread::sleep(STEP);
    }
    (response.expect("a response"), heard)
}

/// Sends a request and waits for its response and a notice matching
/// `then` (which may arrive with the response, or before it).
fn request_then(
    client: &mut NetClient,
    request: Request,
    then: impl Fn(&ClientEvent) -> bool,
) -> Response {
    let (response, heard) = ask(client, request, then);
    assert!(heard, "no notice; the response was {response:?}");
    response
}

#[test]
fn terrain_edits_reach_everyone_holding_the_zone() {
    let server = TestServer::start_simulating();
    let mut alice = connect(server.addr, 1001, &DEV_KEY);
    let mut bob = connect(server.addr, 1002, &DEV_KEY);
    welcomed(&mut alice);
    welcomed(&mut bob);
    stand_at(&mut alice, NEAR);
    stand_at(&mut bob, FAR);
    let zone = "Regolith.DigSite".to_owned();

    // Bob holds the zone (from far away); its log is empty so far.
    let empty_log = |e: &ClientEvent| matches!(e, ClientEvent::Notice(Notice::ZoneEdits { from: 0, edits, .. }) if edits.is_empty());
    assert_eq!(
        request_then(&mut bob, Request::SyncZone(zone.clone()), empty_log),
        Response::Ok
    );

    // Build a lump in the middle of the site (an edit that changes
    // nothing, such as digging air, is answered but not passed on).
    let dig = TerrainEdit {
        zone: zone.clone(),
        center: [3200.0, 3200.0, 800.0],
        radius: 200.0,
        add: true,
    };
    let heard = ClientEvent::Notice(Notice::TerrainEdited {
        index: 0,
        edit: dig.clone(),
    });
    assert_eq!(
        request_then(&mut alice, Request::EditTerrain(dig.clone()), |e| *e
            == heard),
        Response::Ok
    );
    wait_for(&mut bob, "alice's edit", |e| *e == heard);

    // Out of reach is refused.
    let far = TerrainEdit {
        center: [100.0, 100.0, 800.0],
        ..dig
    };
    let (refused, heard) = ask(&mut alice, Request::EditTerrain(far), |e| {
        matches!(e, ClientEvent::Notice(Notice::TerrainEdited { .. }))
    });
    assert!(matches!(refused, Response::Refused { .. }) && !heard);

    // Someone joining later gets the log.
    let mut carol = connect(server.addr, 1003, &DEV_KEY);
    welcomed(&mut carol);
    let one_edit = |e: &ClientEvent| matches!(e, ClientEvent::Notice(Notice::ZoneEdits { from: 0, edits, .. }) if edits.len() == 1);
    assert_eq!(
        request_then(&mut carol, Request::SyncZone(zone), one_edit),
        Response::Ok
    );
}

#[test]
fn a_move_its_input_does_not_explain_is_corrected() {
    let server = TestServer::start_simulating();
    let mut alice = connect(server.addr, 1001, &DEV_KEY);
    welcomed(&mut alice);
    // Standing on the floor, outside the dig site.
    let standing = [5000.0, 0.0, 90.15];
    stand_at(&mut alice, standing);

    // Input says stand still; the reports say she ran 5 m. The
    // plausibility rules here would allow it; the simulation doesn't.
    let mut events = Vec::new();
    for i in 0..15 {
        alice.record_input(InputFrame::new([0.0, 0.0], 1.0 / 30.0, false));
        alice.send_move(MoveState {
            pos: [standing[0] + 35.0 * i as f32, 0.0, standing[2]],
            ..Default::default()
        });
        events.extend(alice.update(STEP));
        std::thread::sleep(Duration::from_millis(33));
    }
    events.extend(listen(&mut alice, 200));
    let corrected: Vec<_> = events
        .iter()
        .filter_map(|e| match e {
            ClientEvent::Corrected { pos, .. } => Some(*pos),
            _ => None,
        })
        .collect();
    assert!(!corrected.is_empty(), "{events:?}");
    // Put back near where she stood (the client adds what it has moved since).
    assert!((corrected[0][2] - standing[2]).abs() < 5.0, "{corrected:?}");
}

/// The full farm loop over a real network connection: aggro a real
/// spawned NPC by walking into its `aggro_range_cm`, land a lethal hit
/// on it, then wait past [`NPC_RESPAWN_SECONDS_MAX`] (the worst case for
/// a jittered delay) and confirm a fresh
/// instance has taken its place and can be aggroed again — proving
/// ADR-029's aggro wiring and this PR's respawn timer work together end
/// to end, over the wire, the way a real client would see them. Slow
/// (~20 real seconds, worst case) by nature: the respawn delay is measured against
/// the server's real clock, same as any other tick-driven timer here.
#[test]
fn an_npc_can_be_aggroed_killed_and_farmed_again_after_it_respawns() {
    let spawn_pos = [0.0, 0.0, 0.0];
    let (server, first) = TestServer::start_with_enemy(spawn_pos);
    let mut alice = connect(server.addr, 1, &DEV_KEY);
    welcomed(&mut alice);

    // Far away first: no aggro yet.
    let far = [160_000.0, 0.0, 0.0];
    let events = stand_at(&mut alice, far);
    assert!(!events
        .iter()
        .any(|e| matches!(e, ClientEvent::Notice(Notice::NpcAggroed { .. }))));

    // Walks within the grunt's 1000cm aggro_range_cm.
    let events = stand_at(&mut alice, [500.0, 0.0, 0.0]);
    assert!(
        events.iter().any(|e| matches!(
            e,
            ClientEvent::Notice(Notice::NpcAggroed { instance, enemy_id: 1, target: 1 })
                if *instance == first
        )),
        "{events:?}"
    );

    // Lands a lethal hit on it; `request_then` keeps the NpcKilled
    // notice even if it arrives in the same batch as the response
    // (unlike `request`/`wait_for`, which would discard it).
    let response = request_then(
        &mut alice,
        Request::ResolveHit {
            target: first,
            damage: 999.0,
            range_cm: 1_500.0,
            damage_type: DamageType::Slash,
        },
        |e| matches!(e, ClientEvent::Notice(Notice::NpcKilled { instance, .. }) if *instance == first),
    );
    assert!(
        matches!(response, Response::HitResolved { kill: Some(_), .. }),
        "{response:?}"
    );

    // Waits out the respawn timer. Keeps polling the connection the
    // whole time (via `listen`, same as elsewhere in this file) rather
    // than a single real sleep — the netcode.io session times out after
    // `TIMEOUT_SECONDS` (15s) without packets, which a respawn timer
    // this long would otherwise trip.
    listen(
        &mut alice,
        (NPC_RESPAWN_SECONDS_MAX * 1_000.0) as u64 + 500,
    );

    // Walks away and back in, same as the original aggro — proving the
    // respawned instance is a real, freshly farmable NPC, not a one-shot
    // kill. (A fresh instance id, never the dead one — see
    // `PendingRespawn`'s doc comment in `nexus_server`.)
    stand_at(&mut alice, far);
    let events = stand_at(&mut alice, [500.0, 0.0, 0.0]);
    assert!(
        events.iter().any(|e| matches!(
            e,
            ClientEvent::Notice(Notice::NpcAggroed { instance, enemy_id: 1, .. })
                if *instance != first
        )),
        "{events:?}"
    );
}

/// Closes `combat-npc-encounter-system.md` §6's push side over a real
/// network connection: a spawned NPC's existence, position and health
/// fraction now actually reach a connected client via the snapshot
/// channel, not just the in-process `RealmState::snapshots()` unit
/// test. Nothing had ever broadcast NPC state to clients before this
/// (ADR-029/ADR-030 both named the gap and deliberately left it alone).
#[test]
fn a_spawned_npc_is_visible_over_the_wire_and_its_health_fraction_updates() {
    let spawn_pos = [0.0, 0.0, 0.0];
    let (server, npc) = TestServer::start_with_enemy(spawn_pos);
    let mut alice = connect(server.addr, 1, &DEV_KEY);
    welcomed(&mut alice);

    // Far away: the NPC exists, but out of AOI range, so it's absent.
    stand_at(&mut alice, [160_000.0, 0.0, 0.0]);
    assert!(alice.remote_npcs().is_empty());

    // Walks over: the NPC shows up with full health.
    stand_at(&mut alice, spawn_pos);
    let seen = alice.remote_npcs().to_vec();
    assert_eq!(seen.len(), 1, "{seen:?}");
    assert_eq!(seen[0].instance, npc);
    assert_eq!(seen[0].enemy_id, 1);
    assert_eq!(seen[0].pos, spawn_pos);
    assert_eq!(seen[0].health_fraction, 1.0);

    // Damages it, short of a kill: the client sees the fraction drop,
    // not a raw health number (it has no field for one).
    let response = request(
        &mut alice,
        Request::ResolveHit {
            target: npc,
            damage: 25.0,
            range_cm: 1_500.0,
            damage_type: DamageType::Slash,
        },
    );
    assert!(
        matches!(response, Response::HitResolved { kill: None, .. }),
        "{response:?}"
    );
    stand_at(&mut alice, spawn_pos);
    let seen = alice.remote_npcs().to_vec();
    assert_eq!(seen[0].health_fraction, 0.5, "{seen:?}");
}
