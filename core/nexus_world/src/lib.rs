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
//! - [`persist`]: saving a zone's edit log and replaying it on load.
//! - [`grid`]: the realm-wide chunk grid ([`ChunkCoord`]) for area of interest.

pub mod ffi;
pub mod grid;
pub mod mesher;
pub mod noise;
pub mod octree;
pub mod persist;
pub mod zone;

pub use grid::{ChunkCoord, REALM_CHUNK_CM};
pub use mesher::ChunkMesh;
pub use octree::Octree;
pub use persist::PersistError;
pub use zone::{ChunkRange, EditMode, SphereEdit, Zone, ZoneConfig, ZoneError, CHUNK_SIZE};
