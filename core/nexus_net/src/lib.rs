//! # nexus_net
//!
//! The Domain's networking layer (ADR-008, "Multiplayer Systems" in the
//! master build reference). One authority model for every system: clients
//! send intent as a [`Request`] on the reliable channel, the realm server
//! validates it and answers with a [`Response`], and pushes [`Notice`]s
//! about what changed. Clients never compute legality.
//!
//! * Transport: renet over UDP, with netcode.io connect tickets
//!   ([`ticket`]). The player's identity comes from the ticket, which only
//!   the gateway (or, in development, the dev key) can mint; nothing a
//!   client sends can change it.
//! * Wire format: bitcode ([`protocol`]).
//! * [`server::NetServer`] runs inside the headless `nexus_server`;
//!   [`client::NetClient`] runs inside the game, behind the poll-style FFI
//!   in [`ffi`].
//!
//! Slice 1 of the networking plan built the transport, the reliable
//! channel and one real request (`ClaimCell`); slice 2 adds area of
//! interest: clients report positions and the realm decides who hears each
//! notice ([`Outgoing`]); slice 3 adds movement (ADR-010): clients
//! report moves the realm accepts or corrects, and see the other players
//! near them through snapshots, interpolated ([`interp`]). Instancing
//! follows.

pub mod client;
pub mod ffi;
pub mod interp;
pub mod protocol;
pub mod server;
pub mod ticket;

pub use client::{ClientEvent, NetClient};
pub use protocol::*;
pub use server::{MoveReport, NetServer, Outgoing, Realm, ViewerSnapshots};
pub use ticket::{Ticket, DEV_KEY};

use thiserror::Error;

#[derive(Debug, Error)]
pub enum NetError {
    #[error("socket error: {0}")]
    Io(#[from] std::io::Error),
    #[error("bad connect ticket: {0}")]
    Ticket(String),
    #[error("transport error: {0}")]
    Transport(String),
}
