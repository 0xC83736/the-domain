//! C interface for the game (NexusNetFFI.h in the NexusCore plugin).
//!
//! Poll-style, as the master reference asks: the game creates a client from
//! a ticket, calls [`nexus_net_poll_events`] once per tick to exchange
//! packets and drain what happened, and sends every request through the one
//! [`nexus_net_send_request`], as bytes built by a request encoder such as
//! [`nexus_net_encode_claim_cell`].

use crate::client::{ClientEvent, NetClient};
use crate::protocol::*;
use crate::ticket::{Ticket, DEV_KEY};
use std::collections::VecDeque;
use std::ffi::{c_char, CStr};
use std::net::SocketAddr;
use std::time::Duration;

/// A client and the events not yet handed to the game.
pub struct NexusNetClient {
    client: NetClient,
    pending: VecDeque<ClientEvent>,
}

pub const NEXUS_NET_CONNECTING: u32 = 0;
pub const NEXUS_NET_CONNECTED: u32 = 1;
pub const NEXUS_NET_DISCONNECTED: u32 = 2;

pub const NEXUS_NET_EVENT_CONNECTED: u32 = 1;
pub const NEXUS_NET_EVENT_DISCONNECTED: u32 = 2;
/// A response to a ClaimCell request: `code` is a NEXUS_NET_CLAIM_* value.
pub const NEXUS_NET_EVENT_CLAIM_RESULT: u32 = 3;
/// A notice that a cell was claimed (by anyone, including this player).
pub const NEXUS_NET_EVENT_CELL_CLAIMED: u32 = 4;
/// A request the server refused; `text` says why.
pub const NEXUS_NET_EVENT_REFUSED: u32 = 5;
/// The server rejected a move: put the character at `pos` (ADR-010).
pub const NEXUS_NET_EVENT_CORRECTED: u32 = 6;
/// A request done with nothing more to say (SetLook).
pub const NEXUS_NET_EVENT_OK: u32 = 7;

pub const NEXUS_NET_CLAIM_GRANTED: u32 = 0;
pub const NEXUS_NET_CLAIM_ALREADY_YOURS: u32 = 1;
pub const NEXUS_NET_CLAIM_CLAIMED_BY_OTHER: u32 = 2;

pub const NEXUS_NET_TEXT_BYTES: usize = 96;

/// One event, flattened for C. Which fields mean something depends on kind.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct NexusNetEvent {
    pub kind: u32,
    /// The request this answers (CLAIM_RESULT, REFUSED).
    pub request_id: u32,
    /// CLAIM_RESULT: a NEXUS_NET_CLAIM_* value.
    pub code: u32,
    pub cell: [i32; 3],
    /// CORRECTED: where the character should be (world cm).
    pub pos: [f32; 3],
    /// CONNECTED: this player. CLAIM_RESULT and CELL_CLAIMED: the cell's owner.
    pub player: u64,
    /// UTF-8, NUL-terminated (cut short if needed). CONNECTED: the realm.
    /// DISCONNECTED and REFUSED: the reason. CELL_CLAIMED: the zone.
    pub text: [u8; NEXUS_NET_TEXT_BYTES],
}

impl NexusNetEvent {
    fn new(kind: u32) -> Self {
        Self {
            kind,
            request_id: 0,
            code: 0,
            cell: [0; 3],
            pos: [0.0; 3],
            player: 0,
            text: [0; NEXUS_NET_TEXT_BYTES],
        }
    }

    fn with_text(mut self, s: &str) -> Self {
        // Cut at a character boundary, leaving room for the NUL.
        let mut end = s.len().min(NEXUS_NET_TEXT_BYTES - 1);
        while !s.is_char_boundary(end) {
            end -= 1;
        }
        self.text[..end].copy_from_slice(&s.as_bytes()[..end]);
        self
    }

    fn from_event(event: &ClientEvent) -> Self {
        match event {
            ClientEvent::Connected { player, realm } => Self {
                player: *player,
                ..Self::new(NEXUS_NET_EVENT_CONNECTED)
            }
            .with_text(realm),
            ClientEvent::Disconnected { reason } => {
                Self::new(NEXUS_NET_EVENT_DISCONNECTED).with_text(reason)
            }
            ClientEvent::Response {
                id,
                response: Response::ClaimCell(outcome),
            } => {
                let (code, owner) = match *outcome {
                    ClaimOutcome::Granted => (NEXUS_NET_CLAIM_GRANTED, 0),
                    ClaimOutcome::AlreadyYours => (NEXUS_NET_CLAIM_ALREADY_YOURS, 0),
                    ClaimOutcome::ClaimedByOther { owner } => {
                        (NEXUS_NET_CLAIM_CLAIMED_BY_OTHER, owner)
                    }
                };
                Self {
                    request_id: *id,
                    code,
                    player: owner,
                    ..Self::new(NEXUS_NET_EVENT_CLAIM_RESULT)
                }
            }
            ClientEvent::Response {
                id,
                response: Response::Refused { reason },
            } => Self {
                request_id: *id,
                ..Self::new(NEXUS_NET_EVENT_REFUSED)
            }
            .with_text(reason),
            ClientEvent::Response {
                id,
                response: Response::Ok,
            } => Self {
                request_id: *id,
                ..Self::new(NEXUS_NET_EVENT_OK)
            },
            // Looks are cached by the client, never handed over as events.
            ClientEvent::Notice(Notice::Look { .. }) => Self::new(0),
            ClientEvent::Notice(Notice::CellClaimed { cell, owner }) => Self {
                cell: cell.cell,
                player: *owner,
                ..Self::new(NEXUS_NET_EVENT_CELL_CLAIMED)
            }
            .with_text(&cell.zone),
            ClientEvent::Corrected { pos } => Self {
                pos: *pos,
                ..Self::new(NEXUS_NET_EVENT_CORRECTED)
            },
        }
    }
}

unsafe fn str_arg<'a>(s: *const c_char) -> Option<&'a str> {
    if s.is_null() {
        return None;
    }
    CStr::from_ptr(s).to_str().ok()
}

unsafe fn write_out(bytes: &[u8], out: *mut u8, cap: usize) -> usize {
    if out.is_null() || bytes.len() > cap {
        return 0;
    }
    std::ptr::copy_nonoverlapping(bytes.as_ptr(), out, bytes.len());
    bytes.len()
}

/// DEVELOPMENT ONLY. Mints a ticket for `player` to the server at
/// `address` ("127.0.0.1:5000") with the public dev key, into `out`.
/// Returns its length, or 0 if `address` is bad or `out` too small (2048
/// bytes is always enough). Only a server started with `--dev` accepts it.
///
/// # Safety
/// `address` must be a NUL-terminated string; `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_dev_ticket(
    player: u64,
    address: *const c_char,
    out: *mut u8,
    cap: usize,
) -> usize {
    let Some(addr) = str_arg(address).and_then(|a| a.parse::<SocketAddr>().ok()) else {
        return 0;
    };
    match Ticket::mint(&DEV_KEY, player, vec![addr], Duration::from_secs(300)) {
        Ok(ticket) => write_out(&ticket.to_bytes(), out, cap),
        Err(_) => 0,
    }
}

/// Starts connecting with a ticket. Returns null if the ticket is unreadable
/// or no socket could be opened. Free with [`nexus_net_client_destroy`].
///
/// # Safety
/// `ticket` must point to `len` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_client_connect(
    ticket: *const u8,
    len: usize,
) -> *mut NexusNetClient {
    if ticket.is_null() {
        return std::ptr::null_mut();
    }
    let bytes = std::slice::from_raw_parts(ticket, len);
    match Ticket::from_bytes(bytes).and_then(NetClient::connect) {
        Ok(client) => Box::into_raw(Box::new(NexusNetClient {
            client,
            pending: VecDeque::new(),
        })),
        Err(_) => std::ptr::null_mut(),
    }
}

/// Disconnects and frees a client.
///
/// # Safety
/// `client` must come from [`nexus_net_client_connect`] (or be null), once.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_client_destroy(client: *mut NexusNetClient) {
    if !client.is_null() {
        drop(Box::from_raw(client));
    }
}

/// NEXUS_NET_CONNECTING, NEXUS_NET_CONNECTED or NEXUS_NET_DISCONNECTED.
///
/// # Safety
/// `client` must be a live client from [`nexus_net_client_connect`].
#[no_mangle]
pub unsafe extern "C" fn nexus_net_client_state(client: *const NexusNetClient) -> u32 {
    let Some(c) = client.as_ref() else {
        return NEXUS_NET_DISCONNECTED;
    };
    if c.client.is_disconnected() {
        NEXUS_NET_DISCONNECTED
    } else if c.client.is_connected() {
        NEXUS_NET_CONNECTED
    } else {
        NEXUS_NET_CONNECTING
    }
}

/// Encodes a ClaimCell request for [`nexus_net_send_request`] into `out`.
/// Returns its length, or 0 if `zone` is bad or `out` too small.
///
/// # Safety
/// `zone` must be a NUL-terminated string; `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_claim_cell(
    zone: *const c_char,
    x: i32,
    y: i32,
    z: i32,
    out: *mut u8,
    cap: usize,
) -> usize {
    let Some(zone) = str_arg(zone) else {
        return 0;
    };
    write_out(
        &encode(&Request::ClaimCell(CellRef {
            zone: zone.to_owned(),
            cell: [x, y, z],
        })),
        out,
        cap,
    )
}

/// Sends an encoded request. Returns its request id, or 0 if the bytes
/// aren't a request or the client isn't connected.
///
/// # Safety
/// `client` must be a live client; `request` must point to `len` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_send_request(
    client: *mut NexusNetClient,
    request: *const u8,
    len: usize,
) -> u32 {
    let Some(c) = client.as_mut() else {
        return 0;
    };
    if request.is_null() {
        return 0;
    }
    let Some(request) = decode::<Request>(std::slice::from_raw_parts(request, len)) else {
        return 0;
    };
    c.client.send(request).unwrap_or(0)
}

/// A character's movement, flattened for C (see [`MoveState`]).
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct NexusNetMove {
    /// World position, cm.
    pub pos: [f32; 3],
    /// Velocity, cm/s.
    pub vel: [f32; 3],
    /// Facing, degrees.
    pub yaw: f32,
    /// NEXUS_NET_MOVE_* bits.
    pub flags: u32,
}

pub const NEXUS_NET_MOVE_AIRBORNE: u32 = MOVE_AIRBORNE as u32;

impl From<&NexusNetMove> for MoveState {
    fn from(m: &NexusNetMove) -> Self {
        Self {
            pos: m.pos,
            vel: m.vel,
            yaw: m.yaw,
            flags: m.flags as u8,
        }
    }
}

impl From<&MoveState> for NexusNetMove {
    fn from(m: &MoveState) -> Self {
        Self {
            pos: m.pos,
            vel: m.vel,
            yaw: m.yaw,
            flags: m.flags as u32,
        }
    }
}

/// Another player near this one, where the game should show them now.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct NexusNetRemotePlayer {
    pub player: u64,
    pub state: NexusNetMove,
    /// Their look hash (0: none yet); read it with nexus_net_look.
    pub look: u64,
}

/// Reports the player's movement; call it every frame or so (ADR-010).
/// Returns the move's sequence number, or 0 unless connected.
///
/// # Safety
/// `client` must be a live client from [`nexus_net_client_connect`] (or
/// null); `state` must point to a move (or be null).
#[no_mangle]
pub unsafe extern "C" fn nexus_net_send_move(
    client: *mut NexusNetClient,
    state: *const NexusNetMove,
) -> u32 {
    let (Some(c), Some(state)) = (client.as_mut(), state.as_ref()) else {
        return 0;
    };
    c.client.send_move(state.into()).unwrap_or(0)
}

/// Copies up to `cap` of the players near this one, interpolated to the
/// last [`nexus_net_poll_events`], into `out`, ordered by id. Returns how
/// many there are in all (which may be more than `cap`).
///
/// # Safety
/// `client` must be a live client (or null); `out` must hold `cap` entries.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_remote_players(
    client: *const NexusNetClient,
    out: *mut NexusNetRemotePlayer,
    cap: usize,
) -> usize {
    let Some(c) = client.as_ref() else {
        return 0;
    };
    let players = c.client.remote_players();
    if !out.is_null() {
        for (i, p) in players.iter().take(cap).enumerate() {
            out.add(i).write(NexusNetRemotePlayer {
                player: p.player,
                state: (&p.state).into(),
                look: p.look,
            });
        }
    }
    players.len()
}

/// Encodes a SetLook request carrying `len` bytes of appearance block into
/// `out`; returns its length, 0 on failure (null, or over MAX_LOOK_BYTES).
///
/// # Safety
/// `block` must hold `len` bytes; `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_set_look(
    block: *const u8,
    len: usize,
    out: *mut u8,
    cap: usize,
) -> usize {
    if block.is_null() || len > MAX_LOOK_BYTES {
        return 0;
    }
    let request = Request::SetLook(std::slice::from_raw_parts(block, len).to_vec());
    write_out(&encode(&request), out, cap)
}

/// Copies the appearance block `hash` names into `out` (up to `cap`
/// bytes) and returns its length, or 0 if it hasn't arrived.
///
/// # Safety
/// `client` must be a live client (or null); `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_look(
    client: *const NexusNetClient,
    hash: u64,
    out: *mut u8,
    cap: usize,
) -> usize {
    let Some(block) = client.as_ref().and_then(|c| c.client.look(hash)) else {
        return 0;
    };
    write_out(block, out, cap)
}

/// Exchanges packets (`dt_seconds` since the last call), then copies up to
/// `cap` events into `out`, oldest first, and returns how many. Events that
/// don't fit wait for the next call.
///
/// # Safety
/// `client` must be a live client; `out` must hold `cap` events.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_poll_events(
    client: *mut NexusNetClient,
    dt_seconds: f32,
    out: *mut NexusNetEvent,
    cap: usize,
) -> usize {
    let Some(c) = client.as_mut() else {
        return 0;
    };
    let dt = Duration::from_secs_f32(dt_seconds.clamp(0.0, 1.0));
    let events = c.client.update(dt);
    c.pending.extend(events);
    if out.is_null() {
        return 0;
    }
    let mut n = 0;
    while n < cap {
        let Some(event) = c.pending.pop_front() else {
            break;
        };
        out.add(n).write(NexusNetEvent::from_event(&event));
        n += 1;
    }
    n
}
