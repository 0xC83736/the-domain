//! The realm server's side of the connection.

use crate::protocol::*;
use crate::ticket::now;
use crate::NetError;
use renet::{ConnectionConfig, RenetServer, ServerEvent};
use renet_netcode::{
    NetcodeServerTransport, ServerAuthentication, ServerConfig, NETCODE_KEY_BYTES,
};
use std::collections::HashMap;
use std::net::{SocketAddr, UdpSocket};
use std::time::Duration;

/// A notice and the players who should get it.
#[derive(Clone, Debug, PartialEq)]
pub struct Outgoing {
    pub to: Vec<PlayerId>,
    pub notice: Notice,
}

/// What [`Realm::snapshots`] returns for one viewer: who they are, and
/// the other players and NPCs they should see this tick.
pub type ViewerSnapshots = (PlayerId, Vec<PlayerSnapshot>, Vec<NpcSnapshot>);

/// One move a player reported: where their game put them, and the input
/// that got them there (ADR-012).
#[derive(Clone, Copy, Debug)]
pub struct MoveReport<'a> {
    pub state: MoveState,
    /// The number of `inputs[0]`; later frames count up from it.
    pub first_frame: u32,
    /// Recent input frames, oldest first, at most [`MAX_INPUT_FRAMES`].
    /// They overlap earlier reports'; skip the ones already applied.
    pub inputs: &'a [InputFrame],
}

/// A realm's authoritative state, as far as the network is concerned: it
/// answers requests, says what changed and decides who hears about it
/// (area of interest). `nexus_server` implements it.
pub trait Realm {
    /// The realm's id, sent to each player on connecting ("Regolith").
    fn realm_id(&self) -> &str;

    /// The seed this realm's generated land is built from, sent to each
    /// player on connecting (ADR-039); 0 for a realm without one.
    fn layout_seed(&self) -> u32 {
        0
    }

    /// Validates and applies one request from `player`. Returns the answer
    /// and the notices to push, each with its audience.
    fn handle(&mut self, player: PlayerId, request: &Request) -> (Response, Vec<Outgoing>);

    /// Time passed (once per update, before any message is handled).
    fn tick(&mut self, _dt: Duration) {}

    /// `player` reported a move (reports come in the order the player made
    /// them). Accept it with `Ok`, and what they should now hear about
    /// (e.g. the state of the area they just moved into), or reject it with
    /// `Err` and the state their character is really in; the server then
    /// sends a [`ServerMessage::Correction`].
    fn player_moved(
        &mut self,
        _player: PlayerId,
        _report: &MoveReport,
    ) -> Result<Vec<Outgoing>, MoveState> {
        Ok(Vec::new())
    }

    /// The other players and NPCs each player should see this tick (once
    /// per update, after every message), and notices to send first (e.g.
    /// looks the snapshots name that a player hasn't had). Players left
    /// out get no snapshot.
    fn snapshots(&mut self) -> (Vec<ViewerSnapshots>, Vec<Outgoing>) {
        (Vec::new(), Vec::new())
    }

    /// `player` left (or was dropped).
    fn player_left(&mut self, _player: PlayerId) {}
}

/// Accepts players holding a valid ticket and routes their messages to a
/// [`Realm`]. Call [`NetServer::update`] once per server tick.
pub struct NetServer {
    server: RenetServer,
    transport: NetcodeServerTransport,
    /// Seconds since the server started; stamps snapshots.
    clock: f64,
    /// Each player's correction epoch: moves from an older one are stale.
    epochs: HashMap<PlayerId, u16>,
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
            clock: 0.0,
            epochs: HashMap::new(),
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
        self.clock += dt.as_secs_f64();
        realm.tick(dt);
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
                        layout_seed: realm.layout_seed(),
                    };
                    self.server
                        .send_message(client_id, CHANNEL_RELIABLE, encode(&welcome));
                }
                ServerEvent::ClientDisconnected { client_id, .. } => {
                    self.epochs.remove(&client_id);
                    realm.player_left(client_id);
                }
            }
        }

        for player in self.server.clients_id() {
            // Moves first, so a request in the same tick is judged with the
            // player where they now are. Every current-epoch move counts, in
            // the order they were made: each carries input the realm
            // replays (ADR-012).
            let epoch = self.epochs.get(&player).copied().unwrap_or(0);
            let mut moves: Vec<(u32, MoveState, u32, Vec<InputFrame>)> = Vec::new();
            let mut crafted = false;
            while let Some(bytes) = self.server.receive_message(player, CHANNEL_SNAPSHOTS) {
                match decode::<ClientMessage>(&bytes) {
                    Some(ClientMessage::Move {
                        epoch: e,
                        seq,
                        state,
                        first_frame,
                        inputs,
                    }) if inputs.len() <= MAX_INPUT_FRAMES => {
                        if e == epoch {
                            moves.push((seq, state, first_frame, inputs));
                        }
                    }
                    _ => {
                        crafted = true; // see below
                        break;
                    }
                }
            }
            if crafted {
                self.server.disconnect(player);
                continue;
            }
            moves.sort_by_key(|m| m.0);
            moves.dedup_by_key(|m| m.0);
            for (seq, state, first_frame, inputs) in moves {
                let report = MoveReport {
                    state,
                    first_frame,
                    inputs: &inputs,
                };
                match realm.player_moved(player, &report) {
                    Ok(out) => self.send_all(out),
                    Err(state) => {
                        let epoch = epoch.wrapping_add(1);
                        self.epochs.insert(player, epoch);
                        let correction = ServerMessage::Correction { epoch, seq, state };
                        self.server
                            .send_message(player, CHANNEL_RELIABLE, encode(&correction));
                        break; // the rest were made before the correction
                    }
                }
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

        let (snapshots, notices) = realm.snapshots();
        self.send_all(notices);
        for (player, players, npcs) in snapshots {
            if self.server.is_connected(player) {
                let time = self.clock;
                let snapshot = ServerMessage::Snapshot { time, players, npcs };
                self.server
                    .send_message(player, CHANNEL_SNAPSHOTS, encode(&snapshot));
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
