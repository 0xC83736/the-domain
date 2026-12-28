//! # nexus_assets
//!
//! Async asset streaming (Phase 1 brief, P1-005): reads asset bytes off
//! disk on a bounded worker pool and caches them under a hard byte
//! budget, so streaming in a new area never stalls the main thread
//! waiting on disk and never grows memory without bound.
//!
//! This is the streaming/caching core only. Two pieces from the original
//! brief are deliberately out of scope here and tracked separately:
//! - **`nexus_ugc_ingest`** (glTF validation for user-submitted meshes) is
//!   its own concern — content *validation*, not streaming — and belongs
//!   with the Backlot/UGC design work once that's scoped, not bolted onto
//!   the cache.
//! - **A C ABI / `UNexusAssetSubsystem` bridge** is deferred until the UE
//!   side actually has a concrete caller for it (today, Nanite/static
//!   mesh content streams through Unreal's own asset system; this crate
//!   is for data `nexus_world`/`nexus_worldgen` or a UGC pipeline hand to
//!   the engine, which doesn't exist yet).
//!
//! Module map:
//! - [`cache`]: the byte-capped LRU ([`cache::AssetCache`]).
//! - [`manager`]: [`manager::StreamingManager`], the public entry point.

pub mod cache;
pub mod manager;

pub use manager::{AssetError, StreamingManager, StreamingStats};
