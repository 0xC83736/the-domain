//! The gateway over real HTTP, with a real realm server that shares its
//! key: make an account, sign in, get a ticket, and play as that account;
//! wrong passwords, stale sessions, unknown realms and bulk guessing get
//! nowhere; a ticket made with any other key doesn't open the realm.

use nexus_gateway::{AccountStore, Gateway, GatewayConfig, Limits};
use nexus_net::*;
use nexus_server::{RealmDef, RealmState};
use serde_json::{json, Value};
use std::io::{Read, Write};
use std::net::{SocketAddr, TcpStream};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::thread::JoinHandle;
use std::time::{Duration, Instant};

const KEY: [u8; 32] = *b"a test key, not the dev key, 32b";
const STEP: Duration = Duration::from_millis(5);

/// A realm server on loopback, using KEY.
struct TestRealm {
    addr: SocketAddr,
    stop: Arc<AtomicBool>,
    thread: Option<JoinHandle<()>>,
}

impl TestRealm {
    fn start() -> Self {
        let local: SocketAddr = "127.0.0.1:0".parse().unwrap();
        let mut server = NetServer::bind(local, local, KEY, 8).unwrap();
        let addr = server.public_addr();
        let mut realm = RealmState::new(RealmDef::builtin("Regolith"));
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

impl Drop for TestRealm {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
        if let Some(t) = self.thread.take() {
            t.join().unwrap();
        }
    }
}

/// A gateway on loopback, serving from its own runtime.
struct TestGateway {
    addr: SocketAddr,
    gateway: Arc<Gateway>,
    _runtime: tokio::runtime::Runtime,
}

impl TestGateway {
    fn start(config: GatewayConfig) -> Self {
        let runtime = tokio::runtime::Runtime::new().unwrap();
        let gateway = Gateway::new(config, AccountStore::in_memory().unwrap());
        let listener = runtime
            .block_on(tokio::net::TcpListener::bind("127.0.0.1:0"))
            .unwrap();
        let addr = listener.local_addr().unwrap();
        runtime.spawn(nexus_gateway::serve(listener, gateway.clone()));
        Self {
            addr,
            gateway,
            _runtime: runtime,
        }
    }

    /// Sends one request; returns the status and the JSON body (Null if none).
    fn call(
        &self,
        method: &str,
        path: &str,
        session: Option<&str>,
        body: Option<Value>,
    ) -> (u16, Value) {
        let mut stream = TcpStream::connect(self.addr).unwrap();
        stream
            .set_read_timeout(Some(Duration::from_secs(10)))
            .unwrap();
        let body = body.map(|b| b.to_string()).unwrap_or_default();
        let auth = session
            .map(|s| format!("Authorization: Bearer {s}\r\n"))
            .unwrap_or_default();
        write!(
            stream,
            "{method} {path} HTTP/1.1\r\nHost: gateway\r\nConnection: close\r\n{auth}\
             Content-Type: application/json\r\nContent-Length: {}\r\n\r\n{body}",
            body.len()
        )
        .unwrap();
        let mut raw = String::new();
        stream.read_to_string(&mut raw).unwrap();
        let status = raw[9..12].parse().unwrap();
        let (_, rest) = raw.split_once("\r\n\r\n").unwrap();
        (status, serde_json::from_str(rest).unwrap_or(Value::Null))
    }

    fn credentials(name: &str, password: &str) -> Option<Value> {
        Some(json!({"name": name, "password": password}))
    }

    fn sign_up(&self, name: &str, password: &str) -> (u16, Value) {
        self.call(
            "POST",
            "/v1/accounts",
            None,
            Self::credentials(name, password),
        )
    }

    fn sign_in(&self, name: &str, password: &str) -> (u16, Value) {
        self.call("POST", "/v1/login", None, Self::credentials(name, password))
    }

    fn ticket(&self, session: &str, realm: &str) -> (u16, Value) {
        self.call(
            "POST",
            "/v1/tickets",
            Some(session),
            Some(json!({"realm": realm})),
        )
    }
}

fn decode(ticket: &Value) -> Vec<u8> {
    use base64::Engine;
    base64::engine::general_purpose::STANDARD
        .decode(ticket.as_str().unwrap())
        .unwrap()
}

/// Connects with `ticket` and returns the first Connected or Disconnected
/// event, or None if neither came within `wait`.
fn join_within(ticket: &[u8], wait: Duration) -> Option<ClientEvent> {
    let mut client = NetClient::connect(Ticket::from_bytes(ticket).unwrap()).unwrap();
    let deadline = Instant::now() + wait;
    while Instant::now() < deadline {
        for e in client.update(STEP) {
            if matches!(
                e,
                ClientEvent::Connected { .. } | ClientEvent::Disconnected { .. }
            ) {
                return Some(e);
            }
        }
        std::thread::sleep(STEP);
    }
    None
}

fn join(ticket: &[u8]) -> ClientEvent {
    join_within(ticket, Duration::from_secs(5)).expect("the realm server never answered")
}

#[test]
fn a_new_account_signs_in_and_plays_as_itself() {
    let realm = TestRealm::start();
    let gw = TestGateway::start(GatewayConfig::new(KEY).with_realm("Regolith", realm.addr));

    let (status, made) = gw.sign_up("Rook", "correct horse");
    assert_eq!(status, 201, "{made}");
    let player = made["player"].as_u64().unwrap();
    assert_eq!(made["name"], "Rook");

    let (status, body) = gw.call("GET", "/v1/realms", None, None);
    assert_eq!((status, body), (200, json!({"realms": ["Regolith"]})));

    let (status, signed) = gw.sign_in("rook", "correct horse");
    assert_eq!(status, 200, "{signed}");
    assert_eq!(signed["player"].as_u64(), Some(player));
    assert_eq!(signed["name"], "Rook");
    let session = signed["session"].as_str().unwrap().to_owned();

    let (status, t) = gw.ticket(&session, "Regolith");
    assert_eq!(status, 200, "{t}");
    assert_eq!(t["address"], realm.addr.to_string());
    assert_eq!(t["player"].as_u64(), Some(player));
    assert_eq!(
        join(&decode(&t["ticket"])),
        ClientEvent::Connected {
            player,
            realm: "Regolith".into(),
            layout_seed: 0,
        }
    );

    // A realm nobody runs.
    let (status, e) = gw.ticket(&session, "Verdance");
    assert_eq!((status, e["error"].as_str()), (404, Some("unknown_realm")));

    // Signed out, the session is no good.
    assert_eq!(gw.call("POST", "/v1/logout", Some(&session), None).0, 204);
    let (status, e) = gw.ticket(&session, "Regolith");
    assert_eq!((status, e["error"].as_str()), (401, Some("not_signed_in")));
    assert_eq!(gw.gateway.session_count(), 0);
}

#[test]
fn only_the_right_password_and_a_real_session_get_tickets() {
    let gw = TestGateway::start(
        GatewayConfig::new(KEY).with_realm("Regolith", "127.0.0.1:5999".parse().unwrap()),
    );
    assert_eq!(gw.sign_up("Rook", "correct horse").0, 201);

    let (status, e) = gw.sign_up("ROOK", "something else");
    assert_eq!((status, e["error"].as_str()), (409, Some("name_taken")));
    let (status, e) = gw.sign_up("Wren", "short");
    assert_eq!((status, e["error"].as_str()), (400, Some("bad_password")));
    let (status, e) = gw.sign_up("x", "long enough");
    assert_eq!((status, e["error"].as_str()), (400, Some("bad_name")));

    // Wrong password and unknown name look the same.
    let (status, wrong) = gw.sign_in("Rook", "wrong horse");
    assert_eq!(
        (status, wrong["error"].as_str()),
        (401, Some("wrong_login"))
    );
    let (status, unknown) = gw.sign_in("Nobody", "wrong horse");
    assert_eq!((status, &unknown), (401, &wrong));

    // No session, or a made-up one.
    let (status, e) = gw.call(
        "POST",
        "/v1/tickets",
        None,
        Some(json!({"realm": "Regolith"})),
    );
    assert_eq!((status, e["error"].as_str()), (401, Some("not_signed_in")));
    let (status, _) = gw.ticket("made-up", "Regolith");
    assert_eq!(status, 401);

    // Not JSON, or JSON missing a field.
    let (status, e) = gw.call("POST", "/v1/login", None, Some(json!({"name": "Rook"})));
    assert_eq!((status, e["error"].as_str()), (400, Some("bad_request")));
}

#[test]
fn guessing_is_stopped_after_a_few_tries() {
    let mut config = GatewayConfig::new(KEY);
    config.limits = Limits {
        failures_per_name: 3,
        signups_per_address: 2,
        ..Limits::default()
    };
    let gw = TestGateway::start(config);
    assert_eq!(gw.sign_up("Rook", "correct horse").0, 201);
    for _ in 0..3 {
        assert_eq!(gw.sign_in("Rook", "a guess!").0, 401);
    }
    // Now even the right password waits.
    let (status, e) = gw.sign_in("Rook", "correct horse");
    assert_eq!(
        (status, e["error"].as_str()),
        (429, Some("too_many_attempts"))
    );
    assert!(e["retry_after"].as_u64().unwrap() > 0);

    // Making accounts in bulk is limited too.
    assert_eq!(gw.sign_up("Wren", "correct horse").0, 201);
    assert_eq!(gw.sign_up("Finch", "correct horse").0, 429);
}

#[test]
fn tickets_made_with_another_key_do_not_open_the_realm() {
    let realm = TestRealm::start();
    // The server can't read it, so it never answers: the client gives up.
    let forged = Ticket::mint(&DEV_KEY, 7, vec![realm.addr], Duration::from_secs(30)).unwrap();
    let answer = join_within(&forged.to_bytes(), Duration::from_secs(2));
    assert!(
        !matches!(answer, Some(ClientEvent::Connected { .. })),
        "{answer:?}"
    );
}
