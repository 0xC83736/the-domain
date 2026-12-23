//! Real clients and a real server over UDP on loopback: connect with a
//! ticket, claim cells, hear about nearby claims (and only nearby ones);
//! bad tickets and hostile messages get nowhere.

use nexus_net::*;
use nexus_server::{ClaimRealm, RealmDef};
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
    fn start() -> Self {
        let local: SocketAddr = "127.0.0.1:0".parse().unwrap();
        let mut server = NetServer::bind(local, local, DEV_KEY, 8).unwrap();
        let addr = server.public_addr();
        let stop = Arc::new(AtomicBool::new(false));
        let flag = stop.clone();
        let thread = std::thread::spawn(move || {
            let mut realm = ClaimRealm::new(RealmDef::builtin("Regolith")).with_interest_radius(2);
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
        client.send_position(pos);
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
        owner,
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

fn welcomed(client: &mut NetClient) -> ClientEvent {
    wait_for(client, "the welcome", |e| {
        matches!(e, ClientEvent::Connected { .. })
    })
}

#[test]
fn claims_round_trip_between_two_nearby_players() {
    let server = TestServer::start();
    let mut alice = connect(server.addr, 1001, &DEV_KEY);
    let mut bob = connect(server.addr, 1002, &DEV_KEY);
    assert_eq!(
        welcomed(&mut alice),
        ClientEvent::Connected {
            player: 1001,
            realm: "Regolith".into()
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
        Response::ClaimCell(ClaimOutcome::ClaimedByOther { owner: 1001 })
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
    let server = TestServer::start();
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
