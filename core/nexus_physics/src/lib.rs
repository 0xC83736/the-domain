//! # nexus_physics
//!
//! Collision and character movement for the realm server (ADR-012).
//!
//! [`CollisionWorld`] holds a realm's static shapes, read from the
//! `<Realm>.collision.json` file exported from the Unreal level.
//! [`step`] moves a capsule character through it the way Unreal's
//! `UCharacterMovementComponent` does: walking with friction and braking,
//! stepping up ledges, sliding along walls, snapping to the floor, jumping
//! and falling with air control. The server runs it to decide where a
//! player is; the game keeps its own movement and the two are compared in
//! the `TheDomain.Physics.MatchesUnreal` test.
//!
//! Units are Unreal's: centimetres, seconds, Z up. Positions are the
//! capsule centre, as for an Unreal character.

pub mod ffi;
mod mover;
mod world;

pub use mover::{step, CharacterState, MoveInput, MoveMode, MoveParams};
pub use world::{CollisionWorld, SweepHit, WorldError, SKIN};

pub use parry3d;
