//! The realm server's side of the connection.

use crate::protocol::*;
use crate::ticket::now;
use crate::NetError;
use renet::{ConnectionConfig, RenetServer, ServerEvent};
use renet_netcode::{
    NetcodeServerTransport, ServerAuthentication, ServerConfig, NETCODE_KEY_BYTES,
};
use std::net::{SocketAddr, UdpSocket};
use std::time::Duration;

/// A notice and the players who should get it.
#[derive(Clone, Debug, PartialEq)]
pub struct Outgoing {
    pub to: Vec<PlayerId>,
    pub notice: Notice,
}

/// A realm's authoritative state, as far as the network is concerned: it
/// answers requests, says what changed and decides who hears about it
/// (area of interest). `nexus_server` implements it.
pub trait Realm {
    /// The realm's id, sent to each player on connecting ("Regolith").
    fn realm_id(&self) -> &str;

    /// Validates and applies one request from `player`. Returns the answer
    /// and the notices to push, each with its audience.
    fn handle(&mut self, player: PlayerId, request: &Request) -> (Response, Vec<Outgoing>);

    /// `player` reported a position (world cm). Returns what they should now
    /// hear about, e.g. the state of the area they just moved into.
    fn player_moved(&mut self, _player: PlayerId, _pos: [f32; 3]) -> Vec<Outgoing> {
        Vec::new()
    }

    /// `player` left (or was dropped).
    fn player_left(&mut self, _player: PlayerId) {}
}

/// Accepts players holding a valid ticket and routes their messages to a
/// [`Realm`]. Call [`NetServer::update`] once per server tick.
pub struct NetServer {
    server: RenetServer,
    transport: NetcodeServerTransport,
}

impl NetServer {
    /// Listens on `bind`, accepting tickets minted with `key` that name
    /// `public` (the address players reach this server at).
    pub fn bind(
        bind: SocketAddr,
        public: SocketAddr,
        key: [u8; NETCODE_KEY_BYTES],
        max_players: usize,
    ) -> Result<Self, NetError> {
        let socket = UdpSocket::bind(bind)?;
        // Port 0 means "any": advertise the port actually bound.
        let public = if public.port() == 0 {
            SocketAddr::new(public.ip(), socket.local_addr()?.port())
        } else {
            public
        };
        let config = ServerConfig {
            current_time: now(),
            max_clients: max_players,
            protocol_id: PROTOCOL_ID,
            public_addresses: vec![public],
            authentication: ServerAuthentication::Secure { private_key: key },
        };
        Ok(Self {
            server: RenetServer::new(ConnectionConfig::default()),
            transport: NetcodeServerTransport::new(config, socket)?,
        })
    }

    /// Where players reach this server.
    pub fn public_addr(&self) -> SocketAddr {
        self.transport.addresses()[0]
    }

    pub fn players(&self) -> Vec<PlayerId> {
        self.server.clients_id()
    }

    /// Receives, handles every pending message in order, and sends the
    /// answers. `dt` is the time since the last update.
    pub fn update(&mut self, dt: Duration, realm: &mut impl Realm) -> Result<(), NetError> {
        self.server.update(dt);
        self.transport
            .update(dt, &mut self.server)
            .map_err(|e| NetError::Transport(e.to_string()))?;

        while let Some(event) = self.server.get_event() {
            match event {
                ServerEvent::ClientConnected { client_id } => {
                    let welcome = ServerMessage::Welcome {
                        player: client_id,
                        realm: realm.realm_id().to_owned(),
                    };
                    self.server
                        .send_message(client_id, CHANNEL_RELIABLE, encode(&welcome));
                }
                ServerEvent::ClientDisconnected { client_id, .. } => realm.player_left(client_id),
            }
        }

        for player in self.server.clients_id() {
            // Positions first, so a request in the same tick is judged with
            // the player where they now are. Only the latest one matters.
            let mut latest = None;
            while let Some(bytes) = self.server.receive_message(player, CHANNEL_SNAPSHOTS) {
                match decode::<ClientMessage>(&bytes) {
                    Some(ClientMessage::Position { pos }) => latest = Some(pos),
                    _ => {
                        self.server.disconnect(player); // crafted: see below
                        break;
                    }
                }
            }
            if let Some(pos) = latest {
                let out = realm.player_moved(player, pos);
                self.send_all(out);
            }
            while let Some(bytes) = self.server.receive_message(player, CHANNEL_RELIABLE) {
                let Some(ClientMessage::Request { id, request }) = decode::<ClientMessage>(&bytes)
                else {
                    // Our own clients never send a message we can't read, or
                    // the wrong message on a channel: this one is crafted.
                    self.server.disconnect(player);
                    break;
                };
                let (response, out) = realm.handle(player, &request);
                self.server.send_message(
                    player,
                    CHANNEL_RELIABLE,
                    encode(&ServerMessage::Response { id, response }),
                );
                self.send_all(out);
            }
        }

        self.transport.send_packets(&mut self.server);
        Ok(())
    }

    fn send_all(&mut self, out: Vec<Outgoing>) {
        for Outgoing { to, notice } in out {
            let bytes = renet::Bytes::from(encode(&ServerMessage::Notice(notice)));
            for player in to {
                if self.server.is_connected(player) {
                    self.server
                        .send_message(player, CHANNEL_RELIABLE, bytes.clone());
                }
            }
        }
    }
}
