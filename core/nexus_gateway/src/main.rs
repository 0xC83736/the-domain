//! nexus_gateway: signs players in and hands them realm tickets.
//!
//! ```text
//! nexus_gateway --new-key realm.key
//! nexus_gateway --key-file realm.key --realm Regolith=127.0.0.1:5000
//! nexus_server  --key-file realm.key --realm Regolith --port 5000
//! ```
//!
//! ```text
//! --bind IP:PORT     where to listen (default 127.0.0.1:8080; port 0 picks
//!                    a free one)
//! --db PATH          the account database (default gateway-data/accounts.db
//!                    beside the executable)
//! --key-file PATH    32-byte ticket key shared with the realm servers
//! --dev              use the public development key instead: pairs with
//!                    `nexus_server --dev`. Never outside development
//! --new-key PATH     write a fresh random key to PATH and exit
//! --realm NAME=ADDR  a realm's server, as players reach it (repeatable)
//! --realms-file F    realms as JSON: {"Regolith": "203.0.113.7:5000", ...}
//! --allow-insecure-http  listen on an address other than loopback without
//!                    TLS. Passwords cross the network in the clear: only
//!                    behind a proxy that adds TLS
//! ```
//!
//! Prints "nexus_gateway: listening on http://ADDR" once ready.

use nexus_gateway::{serve, AccountStore, Gateway, GatewayConfig};
use nexus_net::DEV_KEY;
use rand_core::{OsRng, RngCore};
use std::collections::BTreeMap;
use std::net::SocketAddr;
use std::path::PathBuf;

fn main() {
    if let Err(e) = run() {
        eprintln!("nexus_gateway: {e}");
        std::process::exit(1);
    }
}

fn run() -> Result<(), String> {
    let mut bind: SocketAddr = "127.0.0.1:8080".parse().unwrap();
    let mut db: Option<PathBuf> = None;
    let mut key: Option<[u8; 32]> = None;
    let mut realms = BTreeMap::new();
    let mut insecure = false;

    let mut args = std::env::args().skip(1);
    while let Some(arg) = args.next() {
        let mut value = || args.next().ok_or_else(|| format!("{arg} needs a value"));
        match arg.as_str() {
            "--bind" => bind = value()?.parse().map_err(|e| format!("--bind: {e}"))?,
            "--db" => db = Some(value()?.into()),
            "--dev" => key = Some(DEV_KEY),
            "--key-file" => {
                let path = value()?;
                let bytes = std::fs::read(&path).map_err(|e| format!("--key-file {path}: {e}"))?;
                key = Some(
                    bytes
                        .try_into()
                        .map_err(|_| "--key-file must hold exactly 32 bytes".to_owned())?,
                );
            }
            "--new-key" => return new_key(PathBuf::from(value()?)),
            "--realm" => {
                let spec = value()?;
                let (name, addr) = spec
                    .split_once('=')
                    .ok_or_else(|| format!("--realm {spec}: expected NAME=IP:PORT"))?;
                realms.insert(name.to_owned(), parse_addr(addr, "--realm")?);
            }
            "--realms-file" => {
                let path = value()?;
                let text = std::fs::read_to_string(&path)
                    .map_err(|e| format!("--realms-file {path}: {e}"))?;
                let listed: BTreeMap<String, String> = serde_json::from_str(&text)
                    .map_err(|e| format!("--realms-file {path}: {e}"))?;
                for (name, addr) in listed {
                    realms.insert(name, parse_addr(&addr, "--realms-file")?);
                }
            }
            "--allow-insecure-http" => insecure = true,
            other => return Err(format!("unknown argument {other}")),
        }
    }
    let key = key.ok_or("give --key-file (see --new-key), or --dev for local development")?;
    if !bind.ip().is_loopback() && !insecure {
        return Err(format!(
            "{bind} isn't loopback: passwords would cross the network in the clear. \
             Put the gateway behind a TLS proxy and pass --allow-insecure-http"
        ));
    }
    if realms.is_empty() {
        eprintln!("nexus_gateway: no realms given (--realm): players can sign in but not play");
    }
    let db = db.unwrap_or_else(default_db);
    let accounts = AccountStore::open(&db).map_err(|e| format!("{}: {e}", db.display()))?;
    let count = accounts.count().map_err(|e| e.to_string())?;

    let mut config = GatewayConfig::new(key);
    config.realms = realms;
    println!(
        "nexus_gateway: {count} accounts in {}; realms {:?}{}",
        db.display(),
        config.realms,
        if key == DEV_KEY {
            " (development key)"
        } else {
            ""
        }
    );
    let gateway = Gateway::new(config, accounts);

    let runtime = tokio::runtime::Runtime::new().map_err(|e| e.to_string())?;
    runtime.block_on(async move {
        let listener = tokio::net::TcpListener::bind(bind)
            .await
            .map_err(|e| format!("--bind {bind}: {e}"))?;
        let addr = listener.local_addr().map_err(|e| e.to_string())?;
        println!("nexus_gateway: listening on http://{addr}");
        serve(listener, gateway).await.map_err(|e| e.to_string())
    })
}

fn parse_addr(text: &str, flag: &str) -> Result<SocketAddr, String> {
    text.trim()
        .parse()
        .map_err(|e| format!("{flag} {text}: {e} (expected IP:PORT)"))
}

fn new_key(path: PathBuf) -> Result<(), String> {
    if path.exists() {
        return Err(format!("{} exists: not overwriting a key", path.display()));
    }
    let mut key = [0u8; 32];
    OsRng.fill_bytes(&mut key);
    std::fs::write(&path, key).map_err(|e| format!("{}: {e}", path.display()))?;
    println!(
        "nexus_gateway: wrote a new ticket key to {}; give it to the gateway and every realm \
         server (--key-file), and keep it secret",
        path.display()
    );
    Ok(())
}

fn default_db() -> PathBuf {
    std::env::current_exe()
        .ok()
        .and_then(|exe| exe.parent().map(|d| d.to_path_buf()))
        .unwrap_or_default()
        .join("gateway-data")
        .join("accounts.db")
}
