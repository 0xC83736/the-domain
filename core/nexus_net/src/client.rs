//! The game client's side of the connection.

use crate::protocol::*;
use crate::ticket::{now, Ticket};
use crate::NetError;
use renet::{ConnectionConfig, RenetClient};
use renet_netcode::{ClientAuthentication, NetcodeClientTransport};
use std::net::{SocketAddr, UdpSocket};
use std::time::Duration;

/// What happened on the connection since the last update.
#[derive(Clone, Debug, PartialEq)]
pub enum ClientEvent {
    /// The server accepted the ticket.
    Connected {
        player: PlayerId,
        realm: String,
    },
    /// The connection ended (or never started); no more events follow.
    Disconnected {
        reason: String,
    },
    Response {
        id: RequestId,
        response: Response,
    },
    Notice(Notice),
}

/// A connection to one realm server. Call [`NetClient::update`] once per
/// frame and handle the events it returns.
pub struct NetClient {
    client: RenetClient,
    transport: NetcodeClientTransport,
    next_id: RequestId,
    welcomed: bool,
    ended: bool,
}

impl NetClient {
    /// Starts connecting with `ticket`, to the first server it names.
    pub fn connect(ticket: Ticket) -> Result<Self, NetError> {
        let socket = UdpSocket::bind(SocketAddr::from(([0, 0, 0, 0], 0)))?;
        let transport = NetcodeClientTransport::new(
            now(),
            ClientAuthentication::Secure {
                connect_token: ticket.0,
            },
            socket,
        )
        .map_err(|e| NetError::Transport(e.to_string()))?;
        Ok(Self {
            client: RenetClient::new(ConnectionConfig::default()),
            transport,
            next_id: 1,
            welcomed: false,
            ended: false,
        })
    }

    /// Connected, and welcomed by the server.
    pub fn is_connected(&self) -> bool {
        self.welcomed && !self.ended
    }

    pub fn is_disconnected(&self) -> bool {
        self.ended
    }

    /// Queues a request; its response arrives as a [`ClientEvent::Response`]
    /// with the returned id. Returns None unless connected.
    pub fn send(&mut self, request: Request) -> Option<RequestId> {
        if !self.is_connected() {
            return None;
        }
        let id = self.next_id;
        self.next_id = self.next_id.wrapping_add(1).max(1);
        self.client.send_message(
            CHANNEL_RELIABLE,
            encode(&ClientMessage::Request { id, request }),
        );
        Some(id)
    }

    /// Reports where the player is (world cm), for area of interest. Sent
    /// unreliably: call it a few times a second. Ignored unless connected.
    pub fn send_position(&mut self, pos: [f32; 3]) {
        if self.is_connected() {
            self.client
                .send_message(CHANNEL_SNAPSHOTS, encode(&ClientMessage::Position { pos }));
        }
    }

    /// Exchanges packets and returns what happened. `dt` is the time since
    /// the last update.
    pub fn update(&mut self, dt: Duration) -> Vec<ClientEvent> {
        let mut events = Vec::new();
        if self.ended {
            return events;
        }
        self.client.update(dt);
        let mut failure = self
            .transport
            .update(dt, &mut self.client)
            .err()
            .map(|e| e.to_string());

        while let Some(bytes) = self.client.receive_message(CHANNEL_RELIABLE) {
            match decode::<ServerMessage>(&bytes) {
                Some(ServerMessage::Welcome { player, realm }) => {
                    self.welcomed = true;
                    events.push(ClientEvent::Connected { player, realm });
                }
                Some(ServerMessage::Response { id, response }) => {
                    events.push(ClientEvent::Response { id, response })
                }
                Some(ServerMessage::Notice(notice)) => events.push(ClientEvent::Notice(notice)),
                None => failure = Some("the server sent a message this client can't read".into()),
            }
        }

        if failure.is_none() && !self.client.is_disconnected() {
            if let Err(e) = self.transport.send_packets(&mut self.client) {
                failure = Some(e.to_string());
            }
        }
        if failure.is_some() || self.client.is_disconnected() {
            let reason = failure
                .or_else(|| self.transport.disconnect_reason().map(|r| format!("{r:?}")))
                .or_else(|| self.client.disconnect_reason().map(|r| format!("{r:?}")))
                .unwrap_or_else(|| "disconnected".into());
            self.transport.disconnect();
            self.ended = true;
            events.push(ClientEvent::Disconnected { reason });
        }
        events
    }

    /// Sends raw bytes as if they were a message: for testing how servers
    /// treat malformed or hostile clients.
    #[doc(hidden)]
    pub fn send_raw_for_tests(&mut self, bytes: Vec<u8>) {
        self.client.send_message(CHANNEL_RELIABLE, bytes);
    }

    /// Says goodbye to the server.
    pub fn disconnect(&mut self) {
        if !self.ended {
            self.client.disconnect();
            self.transport.disconnect();
            self.ended = true;
        }
    }
}

impl Drop for NetClient {
    fn drop(&mut self) {
        self.disconnect();
    }
}
