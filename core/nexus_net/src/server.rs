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

/// A realm's authoritative state, as far as the network is concerned: it
/// answers requests and says what changed. `nexus_server` implements it.
pub trait Realm {
    /// The realm's id, sent to each player on connecting ("Regolith").
    fn realm_id(&self) -> &str;

    /// Validates and applies one request from `player`. Returns the answer
    /// and any notices to push to the realm's players.
    fn handle(&mut self, player: PlayerId, request: &Request) -> (Response, Vec<Notice>);
}

/// Accepts players holding a valid ticket and routes their requests to a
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

    /// Receives, handles every pending request in order, and sends the
    /// answers. `dt` is the time since the last update.
    pub fn update(&mut self, dt: Duration, realm: &mut impl Realm) -> Result<(), NetError> {
        self.server.update(dt);
        self.transport
            .update(dt, &mut self.server)
            .map_err(|e| NetError::Transport(e.to_string()))?;

        while let Some(event) = self.server.get_event() {
            if let ServerEvent::ClientConnected { client_id } = event {
                let welcome = ServerMessage::Welcome {
                    player: client_id,
                    realm: realm.realm_id().to_owned(),
                };
                self.server
                    .send_message(client_id, CHANNEL_RELIABLE, encode(&welcome));
            }
        }

        for player in self.server.clients_id() {
            while let Some(bytes) = self.server.receive_message(player, CHANNEL_RELIABLE) {
                let Some(ClientMessage::Request { id, request }) = decode::<ClientMessage>(&bytes)
                else {
                    // Our own clients never send this: a crafted packet.
                    self.server.disconnect(player);
                    break;
                };
                let (response, notices) = realm.handle(player, &request);
                self.server.send_message(
                    player,
                    CHANNEL_RELIABLE,
                    encode(&ServerMessage::Response { id, response }),
                );
                for notice in notices {
                    // Everyone in the realm for now; area of interest arrives in slice 2.
                    self.server.broadcast_message(
                        CHANNEL_RELIABLE,
                        encode(&ServerMessage::Notice(notice)),
                    );
                }
            }
        }

        self.transport.send_packets(&mut self.server);
        Ok(())
    }
}
