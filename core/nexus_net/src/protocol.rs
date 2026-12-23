//! Messages between game clients and realm servers, and how they are framed.
//!
//! Every message is bitcode-encoded (ADR-008). A request carries a client
//! chosen [`RequestId`] so the client can match the response; the request's
//! own variant says which system handles it, so one send path serves every
//! system.

use bitcode::{Decode, Encode};

/// Bumped whenever a message changes shape. Part of [`PROTOCOL_ID`], so a
/// client and server built from different protocol versions refuse each
/// other at the handshake instead of misreading messages.
pub const PROTOCOL_VERSION: u64 = 4;

/// netcode protocol id: "NXDM" and the protocol version.
pub const PROTOCOL_ID: u64 = 0x4E58_444D_0000_0000 | PROTOCOL_VERSION;

/// Requests, responses and notices: reliable and ordered.
pub const CHANNEL_RELIABLE: u8 = 0;
/// Moves and snapshots, where a late packet is simply dropped
/// (unreliable).
pub const CHANNEL_SNAPSHOTS: u8 = 2;

/// A player, as named by their connect ticket.
pub type PlayerId = u64;

/// Chosen by the client, unique per connection; echoed in the response.
pub type RequestId = u32;

/// A claim cell: one octree node at the claim depth of a sandbox zone,
/// named by the zone's persistence id ("Regolith.DigSite") and its integer
/// cell coordinates within the zone.
#[derive(Encode, Decode, Clone, Debug, PartialEq, Eq, Hash)]
pub struct CellRef {
    pub zone: String,
    pub cell: [i32; 3],
}

/// What a client asks the realm server to do.
#[derive(Encode, Decode, Clone, Debug, PartialEq)]
pub enum Request {
    /// Stake a claim on a cell. (Its Shard cost arrives with nexus_economy.)
    ClaimCell(CellRef),
    /// Sets how this player looks to others: an avatar appearance block,
    /// at most [`MAX_LOOK_BYTES`]. The server doesn't read it; the game
    /// encodes and decodes it (ADR-011).
    SetLook(Vec<u8>),
}

/// The largest appearance block a player may set.
pub const MAX_LOOK_BYTES: usize = 256;

/// Names an appearance block in snapshots, so clients fetch each look once
/// and cache it (FNV-1a, 64-bit; never 0, which means "no look").
pub fn look_hash(block: &[u8]) -> u64 {
    let h = block.iter().fold(0xcbf2_9ce4_8422_2325u64, |h, b| {
        (h ^ u64::from(*b)).wrapping_mul(0x0100_0000_01b3)
    });
    h.max(1)
}

/// The realm server's answer to a [`Request`].
#[derive(Encode, Decode, Clone, Debug, PartialEq)]
pub enum Response {
    ClaimCell(ClaimOutcome),
    /// Done, nothing more to say (SetLook).
    Ok,
    /// The request was well-formed but this server can't serve it
    /// (e.g. no such zone in this realm).
    Refused {
        reason: String,
    },
}

#[derive(Encode, Decode, Clone, Copy, Debug, PartialEq, Eq)]
pub enum ClaimOutcome {
    Granted,
    /// The player already holds this cell.
    AlreadyYours,
    /// Somebody else holds it.
    ClaimedByOther {
        owner: PlayerId,
    },
}

/// Something that changed in the realm, pushed to the clients that need it.
#[derive(Encode, Decode, Clone, Debug, PartialEq)]
pub enum Notice {
    CellClaimed {
        cell: CellRef,
        owner: PlayerId,
    },
    /// The appearance block a snapshot's `look` hash names. Sent to each
    /// player once per hash, before or with the first snapshot that uses it.
    Look {
        hash: u64,
        block: Vec<u8>,
    },
}

/// [`MoveState::flags`]: the character is in the air (jumping or falling).
pub const MOVE_AIRBORNE: u8 = 1;

/// Where a player's character is and how it's moving: what a client
/// reports for its own player, and what snapshots carry for the others.
#[derive(Encode, Decode, Clone, Copy, Debug, Default, PartialEq)]
pub struct MoveState {
    /// World position, cm.
    pub pos: [f32; 3],
    /// Velocity, cm/s (drives remote players' animation).
    pub vel: [f32; 3],
    /// Facing, degrees.
    pub yaw: f32,
    /// `MOVE_*` bits.
    pub flags: u8,
}

/// One other player in a [`ServerMessage::Snapshot`].
#[derive(Encode, Decode, Clone, Copy, Debug, PartialEq)]
pub struct PlayerSnapshot {
    pub player: PlayerId,
    pub state: MoveState,
    /// Their [`look_hash`], or 0 if they haven't set a look.
    pub look: u64,
}

#[derive(Encode, Decode, Clone, Debug, PartialEq)]
pub enum ClientMessage {
    Request {
        id: RequestId,
        request: Request,
    },
    /// The player's own movement, every frame or so, on
    /// [`CHANNEL_SNAPSHOTS`] (ADR-010). `seq` counts up per move; `epoch`
    /// is the last [`ServerMessage::Correction`]'s, so the server can ignore
    /// moves made before the client heard of a correction.
    Move {
        epoch: u16,
        seq: u32,
        state: MoveState,
    },
}

#[derive(Encode, Decode, Clone, Debug, PartialEq)]
pub enum ServerMessage {
    /// First message on every connection: who the server took you for, and
    /// which realm you are in.
    Welcome {
        player: PlayerId,
        realm: String,
    },
    Response {
        id: RequestId,
        response: Response,
    },
    Notice(Notice),
    /// Reliable. The server rejected move `seq` as implausible: the player
    /// is at `pos`. Moves now carry `epoch`.
    Correction {
        epoch: u16,
        seq: u32,
        pos: [f32; 3],
    },
    /// Unreliable, every server tick: the other players near this one, at
    /// server time `time` (seconds). Anyone not listed is out of range.
    Snapshot {
        time: f64,
        players: Vec<PlayerSnapshot>,
    },
}

pub fn encode<T: Encode + ?Sized>(message: &T) -> Vec<u8> {
    bitcode::encode(message)
}

pub fn decode<'a, T: Decode<'a>>(bytes: &'a [u8]) -> Option<T> {
    bitcode::decode(bytes).ok()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn messages_round_trip() {
        let m = ClientMessage::Request {
            id: 7,
            request: Request::ClaimCell(CellRef {
                zone: "Regolith.DigSite".into(),
                cell: [1, -2, 3],
            }),
        };
        assert_eq!(decode::<ClientMessage>(&encode(&m)), Some(m));
        let r = ServerMessage::Response {
            id: 7,
            response: Response::ClaimCell(ClaimOutcome::ClaimedByOther { owner: 9 }),
        };
        assert_eq!(decode::<ServerMessage>(&encode(&r)), Some(r));
        let s = ServerMessage::Snapshot {
            time: 12.5,
            players: vec![PlayerSnapshot {
                player: 3,
                state: MoveState {
                    pos: [1.0, 2.0, 3.0],
                    vel: [0.0, 600.0, 0.0],
                    yaw: 90.0,
                    flags: MOVE_AIRBORNE,
                },
                look: 42,
            }],
        };
        assert_eq!(decode::<ServerMessage>(&encode(&s)), Some(s));
    }

    #[test]
    fn a_hundred_player_snapshot_fits_a_few_packets() {
        let players = (0..100)
            .map(|i| PlayerSnapshot {
                player: 1000 + i,
                state: MoveState {
                    pos: [i as f32 * 123.4, -5000.0 + i as f32, 96.0],
                    vel: [600.0, 0.0, 0.0],
                    yaw: i as f32,
                    flags: 0,
                },
                look: look_hash(&[i as u8]),
            })
            .collect();
        let bytes = encode(&ServerMessage::Snapshot { time: 1.0, players });
        assert!(bytes.len() < 4000, "{} bytes", bytes.len());
    }

    #[test]
    fn look_hashes_differ_and_are_never_zero() {
        assert_ne!(look_hash(b"a"), look_hash(b"b"));
        assert_ne!(look_hash(&[]), 0);
        assert_eq!(look_hash(b"same"), look_hash(b"same"));
    }

    #[test]
    fn garbage_does_not_decode() {
        assert_eq!(decode::<ClientMessage>(&[0xFF, 0xFF, 0xFF]), None);
        assert_eq!(decode::<ClientMessage>(&[]), None);
    }
}
