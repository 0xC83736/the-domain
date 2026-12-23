//! Real clients and a real server over UDP on loopback: connect with a
//! ticket, claim cells, see each other's claims; bad tickets and hostile
//! messages get nowhere.

use nexus_net::*;
use nexus_server::ClaimRealm;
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
            let mut realm = ClaimRealm::new("Regolith", ClaimRealm::default_zones("Regolith"));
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
        cell: [x, 1, 2],
    }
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

#[test]
fn claims_round_trip_between_two_players() {
    let server = TestServer::start();
    let mut alice = connect(server.addr, 1001, &DEV_KEY);
    let mut bob = connect(server.addr, 1002, &DEV_KEY);

    let welcome = wait_for(&mut alice, "alice's welcome", |e| {
        matches!(e, ClientEvent::Connected { .. })
    });
    assert_eq!(
        welcome,
        ClientEvent::Connected {
            player: 1001,
            realm: "Regolith".into()
        }
    );
    wait_for(&mut bob, "bob's welcome", |e| {
        matches!(e, ClientEvent::Connected { .. })
    });

    assert_eq!(
        claim(&mut alice, 7),
        Response::ClaimCell(ClaimOutcome::Granted)
    );
    // Bob hears about Alice's claim, then can't take the cell.
    wait_for(&mut bob, "the claim notice", |e| {
        *e == ClientEvent::Notice(Notice::CellClaimed {
            cell: cell(7),
            owner: 1001,
        })
    });
    assert_eq!(
        claim(&mut bob, 7),
        Response::ClaimCell(ClaimOutcome::ClaimedByOther { owner: 1001 })
    );
    assert_eq!(
        claim(&mut alice, 7),
        Response::ClaimCell(ClaimOutcome::AlreadyYours)
    );
    assert_eq!(
        claim(&mut bob, 8),
        Response::ClaimCell(ClaimOutcome::Granted)
    );

    let id = alice
        .send(Request::ClaimCell(CellRef {
            zone: "Nowhere".into(),
            cell: [0; 3],
        }))
        .unwrap();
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
    wait_for(&mut client, "the welcome", |e| {
        matches!(e, ClientEvent::Connected { .. })
    });
    client.send_raw_for_tests(vec![0xFF; 16]);
    wait_for(&mut client, "being dropped", |e| {
        matches!(e, ClientEvent::Disconnected { .. })
    });
    assert!(client.send(Request::ClaimCell(cell(1))).is_none());
}
