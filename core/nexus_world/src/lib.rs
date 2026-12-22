//! # nexus_world
//!
//! Sandbox-zone voxel terrain (ADR-003): the editable half of the hybrid
//! world model. A [`Zone`] stores signed density in a sparse voxel octree
//! ([`Octree`]), is filled with procedural terrain, supports additive /
//! subtractive sphere edits, and is meshed per chunk with marching cubes
//! ([`ChunkMesh`]).
//!
//! The C ABI used by the NexusCore UE plugin lives in [`ffi`].
//!
//! Module map:
//! - [`octree`]: SVO storage (uniform / branch / dense-brick nodes).
//! - [`zone`]: zone bounds, terrain fill, edits, chunk addressing.
//! - [`mesher`]: marching cubes with a generated, watertight case table.
//! - [`noise`]: small deterministic value-noise fBm for terrain.

pub mod ffi;
pub mod mesher;
pub mod noise;
pub mod octree;
pub mod zone;

pub use mesher::ChunkMesh;
pub use octree::Octree;
pub use zone::{ChunkRange, EditMode, Zone, ZoneConfig, ZoneError, CHUNK_SIZE};
