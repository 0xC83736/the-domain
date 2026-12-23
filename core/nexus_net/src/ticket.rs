//! Connect tickets: how a player gets into a realm server.
//!
//! A ticket is a netcode.io connect token. The gateway mints it after
//! authenticating the player, with a private key it shares only with realm
//! servers: it names the player, the servers it is good for and when it
//! expires (seconds). The client can read the addresses but can't alter the
//! encrypted part, so it can't change who it is; a realm server accepts each
//! ticket from one address only.
//!
//! The gateway is `nexus_gateway` (ADR-014): players sign in there and get
//! a ticket whose player id is their account id. A server started with
//! `--dev` accepts tickets minted with [`DEV_KEY`] instead, which anyone can
//! mint: never use it outside development.

use crate::protocol::{PlayerId, PROTOCOL_ID};
use crate::NetError;
use renet_netcode::{ConnectToken, NETCODE_KEY_BYTES};
use std::net::SocketAddr;
use std::time::{Duration, SystemTime};

/// Development-only key. Public by design: a server using it lets anyone in
/// as anyone.
pub const DEV_KEY: [u8; NETCODE_KEY_BYTES] = *b"the-domain-dev-key-NOT-FOR-PROD!";

/// Seconds without packets before either side drops the connection.
pub const TIMEOUT_SECONDS: i32 = 15;

/// A connect ticket.
pub struct Ticket(pub(crate) ConnectToken);

impl Ticket {
    /// Mints a ticket for `player` that's good for `servers` for `ttl`.
    pub fn mint(
        key: &[u8; NETCODE_KEY_BYTES],
        player: PlayerId,
        servers: Vec<SocketAddr>,
        ttl: Duration,
    ) -> Result<Self, NetError> {
        ConnectToken::generate(
            now(),
            PROTOCOL_ID,
            ttl.as_secs().max(1),
            player,
            TIMEOUT_SECONDS,
            servers,
            None,
            key,
        )
        .map(Ticket)
        .map_err(|e| NetError::Ticket(e.to_string()))
    }

    pub fn player(&self) -> PlayerId {
        self.0.client_id
    }

    pub fn to_bytes(&self) -> Vec<u8> {
        let mut out = Vec::new();
        self.0.write(&mut out).expect("writing to a Vec can't fail");
        out
    }

    pub fn from_bytes(mut bytes: &[u8]) -> Result<Self, NetError> {
        ConnectToken::read(&mut bytes)
            .map(Ticket)
            .map_err(|e| NetError::Ticket(e.to_string()))
    }
}

pub(crate) fn now() -> Duration {
    SystemTime::now()
        .duration_since(SystemTime::UNIX_EPOCH)
        .unwrap_or_default()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn tickets_round_trip_through_bytes() {
        let t = Ticket::mint(
            &DEV_KEY,
            42,
            vec!["127.0.0.1:5000".parse().unwrap()],
            Duration::from_secs(60),
        )
        .unwrap();
        let back = Ticket::from_bytes(&t.to_bytes()).unwrap();
        assert_eq!(back.player(), 42);
        assert!(Ticket::from_bytes(&[1, 2, 3]).is_err());
    }
}
