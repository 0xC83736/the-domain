//! # nexus_gateway
//!
//! The front door (ADR-014, "Process topology" in the master build
//! reference): players sign in here and are handed connect tickets for
//! realm servers. Realm servers trust a ticket because it was minted with
//! the key they share with the gateway (`--key-file` on both); the player
//! id inside it is the player's account id, so nobody can play as someone
//! else.
//!
//! A small JSON API over HTTP:
//!
//! ```text
//! POST /v1/accounts  {"name","password"}      -> 201 {"player","name"}
//! POST /v1/login     {"name","password"}      -> 200 {"session","player","name","expires_in"}
//! POST /v1/logout    Authorization: Bearer S  -> 204
//! GET  /v1/realms                             -> 200 {"realms":["Regolith",...]}
//! POST /v1/tickets   {"realm"} + Bearer S     -> 200 {"realm","address","ticket","player","expires_in"}
//! GET  /v1/health                             -> 200 {"ok":true}
//! ```
//!
//! Errors are `{"error": code, "message": text}` with codes `bad_request`,
//! `bad_name`, `bad_password`, `name_taken`, `wrong_login`,
//! `too_many_attempts` (with `retry_after` seconds), `not_signed_in`,
//! `unknown_realm` and `server_error`. Tickets are base64.
//!
//! Passwords travel in the request body: anything but loopback must sit
//! behind TLS (the binary refuses to listen elsewhere without
//! `--allow-insecure-http`).

pub mod accounts;
mod limiter;

pub use accounts::{Account, AccountError, AccountStore};
use limiter::Limiter;

use axum::extract::rejection::JsonRejection;
use axum::extract::{ConnectInfo, DefaultBodyLimit, State};
use axum::http::{header, HeaderMap, StatusCode};
use axum::response::{IntoResponse, Response};
use axum::routing::{get, post};
use axum::{Json, Router};
use base64::engine::general_purpose::{STANDARD, URL_SAFE_NO_PAD};
use base64::Engine;
use nexus_net::Ticket;
use parking_lot::Mutex;
use rand_core::{OsRng, RngCore};
use serde::Deserialize;
use serde_json::json;
use std::collections::{BTreeMap, HashMap};
use std::net::{IpAddr, SocketAddr};
use std::sync::Arc;
use std::time::{Duration, Instant};

/// How the gateway behaves.
#[derive(Clone, Debug)]
pub struct GatewayConfig {
    /// The ticket key, shared with the realm servers.
    pub key: [u8; 32],
    /// Where each realm's server is, as players reach it.
    pub realms: BTreeMap<String, SocketAddr>,
    /// How long a sign-in lasts.
    pub session_ttl: Duration,
    /// How long a player has to use a ticket.
    pub ticket_ttl: Duration,
    pub limits: Limits,
}

impl GatewayConfig {
    pub fn new(key: [u8; 32]) -> Self {
        Self {
            key,
            realms: BTreeMap::new(),
            session_ttl: Duration::from_secs(12 * 60 * 60),
            ticket_ttl: Duration::from_secs(30),
            limits: Limits::default(),
        }
    }

    pub fn with_realm(mut self, realm: &str, addr: SocketAddr) -> Self {
        self.realms.insert(realm.to_owned(), addr);
        self
    }
}

/// Brakes on guessing passwords and on making accounts in bulk.
#[derive(Clone, Debug)]
pub struct Limits {
    /// Failed sign-ins allowed per name per window...
    pub failures_per_name: u32,
    /// ...and per address.
    pub failures_per_address: u32,
    pub failure_window: Duration,
    /// Accounts one address may make per window.
    pub signups_per_address: u32,
    pub signup_window: Duration,
}

impl Default for Limits {
    fn default() -> Self {
        Self {
            failures_per_name: 5,
            failures_per_address: 20,
            failure_window: Duration::from_secs(5 * 60),
            signups_per_address: 10,
            signup_window: Duration::from_secs(60 * 60),
        }
    }
}

struct Session {
    account: Account,
    expires: Instant,
}

/// The gateway's state, shared by every request.
pub struct Gateway {
    config: GatewayConfig,
    accounts: Mutex<AccountStore>,
    sessions: Mutex<HashMap<String, Session>>,
    limiter: Mutex<Limiter>,
}

impl Gateway {
    pub fn new(config: GatewayConfig, accounts: AccountStore) -> Arc<Self> {
        Arc::new(Self {
            config,
            accounts: Mutex::new(accounts),
            sessions: Mutex::new(HashMap::new()),
            limiter: Mutex::new(Limiter::default()),
        })
    }

    pub fn config(&self) -> &GatewayConfig {
        &self.config
    }

    pub fn session_count(&self) -> usize {
        self.sessions.lock().len()
    }

    fn start_session(&self, account: Account) -> String {
        let mut bytes = [0u8; 32];
        OsRng.fill_bytes(&mut bytes);
        let token = URL_SAFE_NO_PAD.encode(bytes);
        let now = Instant::now();
        let mut sessions = self.sessions.lock();
        sessions.retain(|_, s| s.expires > now);
        sessions.insert(
            token.clone(),
            Session {
                account,
                expires: now + self.config.session_ttl,
            },
        );
        token
    }

    fn session(&self, headers: &HeaderMap) -> Result<Account, ApiError> {
        let token = headers
            .get(header::AUTHORIZATION)
            .and_then(|v| v.to_str().ok())
            .and_then(|v| v.strip_prefix("Bearer "))
            .ok_or_else(not_signed_in)?;
        let sessions = self.sessions.lock();
        match sessions.get(token.trim()) {
            Some(s) if s.expires > Instant::now() => Ok(s.account.clone()),
            _ => Err(not_signed_in()),
        }
    }
}

/// The HTTP API. Serve it with connect info, e.g.
/// `axum::serve(listener, router(g).into_make_service_with_connect_info::<SocketAddr>())`.
pub fn router(gateway: Arc<Gateway>) -> Router {
    Router::new()
        .route("/v1/health", get(health))
        .route("/v1/accounts", post(create_account))
        .route("/v1/login", post(login))
        .route("/v1/logout", post(logout))
        .route("/v1/realms", get(realms))
        .route("/v1/tickets", post(ticket))
        .layer(DefaultBodyLimit::max(4096))
        .with_state(gateway)
}

/// Serves the API on `listener` until the process ends.
pub async fn serve(
    listener: tokio::net::TcpListener,
    gateway: Arc<Gateway>,
) -> std::io::Result<()> {
    axum::serve(
        listener,
        router(gateway).into_make_service_with_connect_info::<SocketAddr>(),
    )
    .await
}

/// An error answer.
#[derive(Debug)]
struct ApiError {
    status: StatusCode,
    code: &'static str,
    message: String,
    retry_after: Option<u64>,
}

impl ApiError {
    fn new(status: StatusCode, code: &'static str, message: impl Into<String>) -> Self {
        Self {
            status,
            code,
            message: message.into(),
            retry_after: None,
        }
    }
}

fn not_signed_in() -> ApiError {
    ApiError::new(
        StatusCode::UNAUTHORIZED,
        "not_signed_in",
        "sign in first (or again: the sign-in expired)",
    )
}

fn too_many(wait: Duration) -> ApiError {
    let secs = wait.as_secs().max(1);
    ApiError {
        retry_after: Some(secs),
        ..ApiError::new(
            StatusCode::TOO_MANY_REQUESTS,
            "too_many_attempts",
            format!("too many attempts: try again in {secs} s"),
        )
    }
}

impl From<AccountError> for ApiError {
    fn from(e: AccountError) -> Self {
        let message = e.to_string();
        match e {
            AccountError::BadName(_) => ApiError::new(StatusCode::BAD_REQUEST, "bad_name", message),
            AccountError::BadPassword(_) => {
                ApiError::new(StatusCode::BAD_REQUEST, "bad_password", message)
            }
            AccountError::NameTaken => ApiError::new(StatusCode::CONFLICT, "name_taken", message),
            AccountError::WrongLogin => {
                ApiError::new(StatusCode::UNAUTHORIZED, "wrong_login", message)
            }
            AccountError::Storage(e) => {
                eprintln!("nexus_gateway: {e}");
                server_error()
            }
        }
    }
}

fn server_error() -> ApiError {
    ApiError::new(
        StatusCode::INTERNAL_SERVER_ERROR,
        "server_error",
        "the gateway hit a problem: try again",
    )
}

impl From<JsonRejection> for ApiError {
    fn from(e: JsonRejection) -> Self {
        ApiError::new(StatusCode::BAD_REQUEST, "bad_request", e.body_text())
    }
}

impl IntoResponse for ApiError {
    fn into_response(self) -> Response {
        let mut body = json!({"error": self.code, "message": self.message});
        let mut response = if let Some(secs) = self.retry_after {
            body["retry_after"] = secs.into();
            (
                self.status,
                [(header::RETRY_AFTER, secs.to_string())],
                Json(body),
            )
                .into_response()
        } else {
            (self.status, Json(body)).into_response()
        };
        response
            .headers_mut()
            .insert(header::CACHE_CONTROL, "no-store".parse().unwrap());
        response
    }
}

type ApiResult = Result<Response, ApiError>;

#[derive(Deserialize)]
struct Credentials {
    name: String,
    password: String,
}

#[derive(Deserialize)]
struct TicketRequest {
    realm: String,
}

async fn health() -> Json<serde_json::Value> {
    Json(json!({"ok": true}))
}

async fn create_account(
    State(g): State<Arc<Gateway>>,
    ConnectInfo(from): ConnectInfo<SocketAddr>,
    body: Result<Json<Credentials>, JsonRejection>,
) -> ApiResult {
    let Json(c) = body?;
    let ip = from.ip();
    {
        let limits = &g.config.limits;
        let mut limiter = g.limiter.lock();
        let key = signup_key(ip);
        if let Some(wait) = limiter.blocked(&key, limits.signups_per_address) {
            return Err(too_many(wait));
        }
    }
    let g2 = g.clone();
    let made = tokio::task::spawn_blocking(move || g2.accounts.lock().create(&c.name, &c.password))
        .await
        .map_err(|_| server_error())??;
    let limits = &g.config.limits;
    g.limiter.lock().note(&signup_key(ip), limits.signup_window);
    println!("nexus_gateway: new account {} ({})", made.name, made.player);
    Ok((
        StatusCode::CREATED,
        Json(json!({"player": made.player, "name": made.name})),
    )
        .into_response())
}

async fn login(
    State(g): State<Arc<Gateway>>,
    ConnectInfo(from): ConnectInfo<SocketAddr>,
    body: Result<Json<Credentials>, JsonRejection>,
) -> ApiResult {
    let Json(c) = body?;
    let limits = g.config.limits.clone();
    let by_name = format!("name:{}", c.name.to_ascii_lowercase());
    let by_addr = format!("addr:{}", from.ip());
    {
        let mut limiter = g.limiter.lock();
        let wait = limiter
            .blocked(&by_name, limits.failures_per_name)
            .max(limiter.blocked(&by_addr, limits.failures_per_address));
        if let Some(wait) = wait {
            return Err(too_many(wait));
        }
    }
    let g2 = g.clone();
    let checked =
        tokio::task::spawn_blocking(move || g2.accounts.lock().verify(&c.name, &c.password))
            .await
            .map_err(|_| server_error())?;
    let account = match checked {
        Ok(a) => a,
        Err(e) => {
            if e == AccountError::WrongLogin {
                let mut limiter = g.limiter.lock();
                limiter.note(&by_name, limits.failure_window);
                limiter.note(&by_addr, limits.failure_window);
            }
            return Err(e.into());
        }
    };
    g.limiter.lock().clear(&by_name);
    let (player, name) = (account.player, account.name.clone());
    let session = g.start_session(account);
    Ok(Json(json!({
        "session": session,
        "player": player,
        "name": name,
        "expires_in": g.config.session_ttl.as_secs(),
    }))
    .into_response())
}

async fn logout(State(g): State<Arc<Gateway>>, headers: HeaderMap) -> ApiResult {
    g.session(&headers)?;
    if let Some(token) = headers
        .get(header::AUTHORIZATION)
        .and_then(|v| v.to_str().ok())
        .and_then(|v| v.strip_prefix("Bearer "))
    {
        g.sessions.lock().remove(token.trim());
    }
    Ok(StatusCode::NO_CONTENT.into_response())
}

async fn realms(State(g): State<Arc<Gateway>>) -> Json<serde_json::Value> {
    Json(json!({"realms": g.config.realms.keys().collect::<Vec<_>>()}))
}

async fn ticket(
    State(g): State<Arc<Gateway>>,
    headers: HeaderMap,
    body: Result<Json<TicketRequest>, JsonRejection>,
) -> ApiResult {
    let account = g.session(&headers)?;
    let Json(req) = body?;
    let Some((realm, &addr)) = g.config.realms.get_key_value(&req.realm) else {
        return Err(ApiError::new(
            StatusCode::NOT_FOUND,
            "unknown_realm",
            format!("no server runs {}", req.realm),
        ));
    };
    let ticket = Ticket::mint(
        &g.config.key,
        account.player,
        vec![addr],
        g.config.ticket_ttl,
    )
    .map_err(|e| {
        eprintln!("nexus_gateway: minting a ticket: {e}");
        server_error()
    })?;
    Ok((
        [(header::CACHE_CONTROL, "no-store")],
        Json(json!({
            "realm": realm,
            "address": addr.to_string(),
            "ticket": STANDARD.encode(ticket.to_bytes()),
            "player": account.player,
            "expires_in": g.config.ticket_ttl.as_secs(),
        })),
    )
        .into_response())
}

fn signup_key(ip: IpAddr) -> String {
    format!("signup:{ip}")
}
