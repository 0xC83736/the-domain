//! nexus_server: runs one realm.
//!
//! ```text
//! nexus_server --realm Regolith --port 5000 --dev
//! ```
//!
//! ```text
//! --realm NAME     realm id (default Regolith)
//! --port N         UDP port (default 5000; 0 picks a free one)
//! --bind IP        address to listen on (default 127.0.0.1)
//! --public IP      address players reach it at (default: the bind address)
//! --zone ID        a sandbox zone players may claim in (repeatable;
//!                  default: the realm's known zones)
//! --dev            accept tickets minted with the public development key
//! --key-file PATH  32-byte ticket key shared with the gateway
//! --max-players N  default 64
//! ```
//!
//! Prints "nexus_server: listening on ADDR" once ready.

use nexus_net::{NetServer, DEV_KEY};
use nexus_server::ClaimRealm;
use std::net::{IpAddr, SocketAddr};
use std::time::{Duration, Instant};

/// Server ticks per second.
const TICK_HZ: u32 = 30;

fn main() {
    if let Err(e) = run() {
        eprintln!("nexus_server: {e}");
        std::process::exit(1);
    }
}

fn run() -> Result<(), String> {
    let mut realm_id = "Regolith".to_owned();
    let mut port: u16 = 5000;
    let mut bind: IpAddr = [127, 0, 0, 1].into();
    let mut public: Option<IpAddr> = None;
    let mut zones = Vec::new();
    let mut key: Option<[u8; 32]> = None;
    let mut max_players = 64usize;

    let mut args = std::env::args().skip(1);
    while let Some(arg) = args.next() {
        let mut value = || args.next().ok_or_else(|| format!("{arg} needs a value"));
        match arg.as_str() {
            "--realm" => realm_id = value()?,
            "--port" => port = value()?.parse().map_err(|e| format!("--port: {e}"))?,
            "--bind" => bind = value()?.parse().map_err(|e| format!("--bind: {e}"))?,
            "--public" => public = Some(value()?.parse().map_err(|e| format!("--public: {e}"))?),
            "--zone" => zones.push(value()?),
            "--max-players" => {
                max_players = value()?
                    .parse()
                    .map_err(|e| format!("--max-players: {e}"))?
            }
            "--dev" => key = Some(DEV_KEY),
            "--key-file" => {
                let bytes = std::fs::read(value()?).map_err(|e| format!("--key-file: {e}"))?;
                key = Some(
                    bytes
                        .try_into()
                        .map_err(|_| "--key-file must hold exactly 32 bytes".to_owned())?,
                );
            }
            other => return Err(format!("unknown argument {other}")),
        }
    }
    let key = key.ok_or("give --key-file, or --dev for local development")?;
    if zones.is_empty() {
        zones = ClaimRealm::default_zones(&realm_id);
    }

    let mut server = NetServer::bind(
        SocketAddr::new(bind, port),
        SocketAddr::new(public.unwrap_or(bind), port),
        key,
        max_players,
    )
    .map_err(|e| e.to_string())?;
    let mut realm = ClaimRealm::new(realm_id.clone(), zones.clone());
    println!("nexus_server: realm {realm_id}, zones {zones:?}");
    println!("nexus_server: listening on {}", server.public_addr());

    let tick = Duration::from_secs(1) / TICK_HZ;
    let mut last = Instant::now();
    let mut players = 0;
    let mut claims = 0;
    loop {
        let start = Instant::now();
        server
            .update(start - last, &mut realm)
            .map_err(|e| e.to_string())?;
        last = start;
        if server.players().len() != players || realm.claim_count() != claims {
            players = server.players().len();
            claims = realm.claim_count();
            println!("nexus_server: {players} players, {claims} claims");
        }
        if let Some(rest) = tick.checked_sub(start.elapsed()) {
            std::thread::sleep(rest);
        }
    }
}
