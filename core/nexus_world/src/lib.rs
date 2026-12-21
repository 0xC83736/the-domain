//! # nexus_world
//!
//! Realm data model and the `WorldZoneRegistry` (ADR-004). A realm is a
//! versioned, immutable manifest; the registry decides which version is live.
//! SVO and marching-cubes code (Phase 2) will build on this crate.

pub mod manifest;
pub mod registry;

pub use manifest::{ManifestError, Owner, ZoneProfile};
pub use registry::{RegistryError, WorldZoneRegistry, GATE_SLOTS_PER_HALL};

#[cfg(test)]
mod tests;
