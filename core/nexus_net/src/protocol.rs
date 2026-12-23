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
pub const PROTOCOL_VERSION: u64 = 2;

/// netcode protocol id: "NXDM" and the protocol version.
pub const PROTOCOL_ID: u64 = 0x4E58_444D_0000_0000 | PROTOCOL_VERSION;

/// Requests, responses and notices: reliable and ordered.
pub const CHANNEL_RELIABLE: u8 = 0;
/// Positions and other snapshots, where a late packet is simply dropped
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
}

/// The realm server's answer to a [`Request`].
#[derive(Encode, Decode, Clone, Debug, PartialEq)]
pub enum Response {
    ClaimCell(ClaimOutcome),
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
    CellClaimed { cell: CellRef, owner: PlayerId },
}

#[derive(Encode, Decode, Clone, Debug, PartialEq)]
pub enum ClientMessage {
    Request {
        id: RequestId,
        request: Request,
    },
    /// Where the player is (world cm), sent a few times a second on
    /// [`CHANNEL_SNAPSHOTS`]. The realm uses it only to decide what the
    /// player hears about (area of interest); authoritative movement
    /// replaces it in slice 3.
    Position {
        pos: [f32; 3],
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
    }

    #[test]
    fn garbage_does_not_decode() {
        assert_eq!(decode::<ClientMessage>(&[0xFF, 0xFF, 0xFF]), None);
        assert_eq!(decode::<ClientMessage>(&[]), None);
    }
}
