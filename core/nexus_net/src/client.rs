//! The game client's side of the connection.

use crate::interp::RemoteView;
use crate::protocol::*;
use crate::ticket::{now, Ticket};
use crate::NetError;
use renet::{ConnectionConfig, RenetClient};
use renet_netcode::{ClientAuthentication, NetcodeClientTransport};
use std::collections::{HashMap, VecDeque};
use std::net::{SocketAddr, UdpSocket};
use std::time::Duration;

/// What happened on the connection since the last update.
#[derive(Clone, Debug, PartialEq)]
pub enum ClientEvent {
    /// The server accepted the ticket.
    Connected {
        player: PlayerId,
        realm: String,
        /// The seed the realm's generated land is built from; 0 if none.
        layout_seed: u32,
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
    /// The server rejected one of this player's moves: put the character at
    /// `pos`, moving at `vel`, in the air or not. `pos` is the server's
    /// position plus everything moved since the rejected move
    /// (reconciliation), so legitimate movement isn't lost.
    Corrected {
        pos: [f32; 3],
        vel: [f32; 3],
        airborne: bool,
    },
}

/// Moves remembered for reconciliation: a couple of seconds' worth.
const MOVE_HISTORY: usize = 128;

/// How much input each move repeats, so a lost move loses none: the frames
/// of the last quarter second, at most [`MAX_INPUT_FRAMES`].
const INPUT_WINDOW_S: f32 = 0.25;

/// Looks kept by hash; the oldest go first beyond this.
const LOOK_CACHE: usize = 1024;

/// A connection to one realm server. Call [`NetClient::update`] once per
/// frame and handle the events it returns.
pub struct NetClient {
    client: RenetClient,
    transport: NetcodeClientTransport,
    next_id: RequestId,
    welcomed: bool,
    ended: bool,
    epoch: u16,
    next_seq: u32,
    /// (seq, position) of recent moves, oldest first.
    sent: VecDeque<(u32, [f32; 3])>,
    remotes: RemoteView,
    /// The last snapshot's NPCs, unlike `remotes` not interpolated —
    /// see [`NpcSnapshot`]'s own doc comment for why. Replaced whole on
    /// every newer snapshot; an out-of-order (stale) unreliable packet
    /// is ignored via `remote_npcs_time`, the same staleness guard
    /// `RemoteView::push` applies to `remotes` internally.
    remote_npcs: Vec<NpcSnapshot>,
    remote_npcs_time: f64,
    looks: HashMap<u64, Vec<u8>>,
    look_order: VecDeque<u64>,
    /// Recent input frames, newest last, and the number of the next one.
    inputs: VecDeque<InputFrame>,
    next_frame: u32,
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
            epoch: 0,
            next_seq: 1,
            sent: VecDeque::new(),
            remotes: RemoteView::default(),
            remote_npcs: Vec::new(),
            remote_npcs_time: f64::NEG_INFINITY,
            looks: HashMap::new(),
            look_order: VecDeque::new(),
            inputs: VecDeque::new(),
            next_frame: 0,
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

    /// Records one frame of the player's input, after the game has moved
    /// their character with it (ADR-012). Call it every frame while
    /// connected; the next [`NetClient::send_move`] sends it.
    pub fn record_input(&mut self, frame: InputFrame) {
        if !self.is_connected() {
            return;
        }
        self.inputs.push_back(frame);
        self.next_frame = self.next_frame.wrapping_add(1);
        // Keep the newest frames covering the window.
        let mut covered = 0.0;
        let mut keep = 0;
        for f in self.inputs.iter().rev() {
            if keep == MAX_INPUT_FRAMES || (keep > 0 && covered >= INPUT_WINDOW_S) {
                break;
            }
            covered += f.dt.max(0.0);
            keep += 1;
        }
        while self.inputs.len() > keep {
            self.inputs.pop_front();
        }
    }

    /// Reports the player's movement, unreliably: call it every frame or
    /// so. It carries the recent input frames. Returns the move's sequence
    /// number, or None unless connected.
    pub fn send_move(&mut self, state: MoveState) -> Option<u32> {
        if !self.is_connected() {
            return None;
        }
        let seq = self.next_seq;
        self.next_seq = self.next_seq.wrapping_add(1);
        let epoch = self.epoch;
        let inputs: Vec<InputFrame> = self.inputs.iter().copied().collect();
        let first_frame = self.next_frame.wrapping_sub(inputs.len() as u32);
        self.client.send_message(
            CHANNEL_SNAPSHOTS,
            encode(&ClientMessage::Move {
                epoch,
                seq,
                state,
                first_frame,
                inputs,
            }),
        );
        if self.sent.len() == MOVE_HISTORY {
            self.sent.pop_front();
        }
        self.sent.push_back((seq, state.pos));
        Some(seq)
    }

    /// The appearance block a snapshot's look hash names, once it has
    /// arrived (ADR-011).
    pub fn look(&self, hash: u64) -> Option<&[u8]> {
        self.looks.get(&hash).map(Vec::as_slice)
    }

    fn cache_look(&mut self, hash: u64, block: Vec<u8>) {
        if self.looks.insert(hash, block).is_none() {
            self.look_order.push_back(hash);
            if self.look_order.len() > LOOK_CACHE {
                if let Some(old) = self.look_order.pop_front() {
                    self.looks.remove(&old);
                }
            }
        }
    }

    /// The other players in range, interpolated for this frame (ADR-010),
    /// ordered by id.
    pub fn remote_players(&self) -> Vec<PlayerSnapshot> {
        self.remotes.sample()
    }

    /// The NPCs in range, as of the last snapshot — not interpolated
    /// (see [`NpcSnapshot`]'s own doc comment for why).
    pub fn remote_npcs(&self) -> &[NpcSnapshot] {
        &self.remote_npcs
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
                Some(ServerMessage::Welcome {
                    player,
                    realm,
                    layout_seed,
                }) => {
                    self.welcomed = true;
                    events.push(ClientEvent::Connected {
                        player,
                        realm,
                        layout_seed,
                    });
                }
                Some(ServerMessage::Response { id, response }) => {
                    events.push(ClientEvent::Response { id, response })
                }
                Some(ServerMessage::Notice(Notice::Look { hash, block })) => {
                    self.cache_look(hash, block)
                }
                Some(ServerMessage::Notice(notice)) => events.push(ClientEvent::Notice(notice)),
                Some(ServerMessage::Correction { epoch, seq, state }) => {
                    events.push(ClientEvent::Corrected {
                        pos: self.reconcile(epoch, seq, state.pos),
                        vel: state.vel,
                        airborne: state.flags & MOVE_AIRBORNE != 0,
                    })
                }
                Some(ServerMessage::Snapshot { .. }) | None => {
                    failure = Some("the server sent a message this client can't read".into())
                }
            }
        }

        while let Some(bytes) = self.client.receive_message(CHANNEL_SNAPSHOTS) {
            match decode::<ServerMessage>(&bytes) {
                Some(ServerMessage::Snapshot { time, players, npcs }) => {
                    self.remotes.push(time, &players);
                    if time > self.remote_npcs_time {
                        self.remote_npcs_time = time;
                        self.remote_npcs = npcs;
                    }
                }
                _ => failure = Some("the server sent a message this client can't read".into()),
            }
        }
        self.remotes.advance(dt.as_secs_f64());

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
            self.remotes.clear();
            events.push(ClientEvent::Disconnected { reason });
        }
        events
    }

    /// Adopts a correction's epoch and works out where the player should be
    /// now: the server's position, plus what was moved since move `seq`.
    fn reconcile(&mut self, epoch: u16, seq: u32, pos: [f32; 3]) -> [f32; 3] {
        self.epoch = epoch;
        let at_seq = self.sent.iter().find(|(s, _)| *s == seq).map(|(_, p)| *p);
        let newest = self.sent.back().map(|(_, p)| *p);
        self.sent.clear();
        match (at_seq, newest) {
            (Some(then), Some(now)) => std::array::from_fn(|i| pos[i] + (now[i] - then[i])),
            _ => pos,
        }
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
            self.remotes.clear();
        }
    }
}

impl Drop for NetClient {
    fn drop(&mut self) {
        self.disconnect();
    }
}
