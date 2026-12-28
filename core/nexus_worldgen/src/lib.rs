//! # nexus_worldgen
//!
//! Procedural realm generation (design doc: `worldgen-realm-content-pipeline.md`).
//! Closes the "hundreds of realms" gap: flagship realms (Concourse,
//! Regolith, …) stay fully hand authored; generated realms get their
//! terrain, and eventually their population, assembled from data instead
//! of bespoke code per realm.
//!
//! This crate currently implements the **terrain-generation half** only
//! (design doc §3, §8): a [`manifest::RealmManifestDef`] describes a
//! realm, and for a [`manifest::AuthoringTier::Generated`] realm its
//! [`terrain::TerrainRecipe`] deterministically produces a
//! `nexus_world::Zone`. The **population half** (§4 — picking which
//! `EnemyDef`/`QuestDef`/loot-table rows populate a realm) is explicitly
//! deferred: it consumes data shapes from `nexus_combat`, `nexus_economy`
//! and `nexus_quests`, none of which are scaffolded yet, so
//! [`manifest::PopulationTableRef`] exists only as inert data for now.
//!
//! Module map:
//! - [`manifest`]: `RealmManifestDef` and the realm-identity data it carries.
//! - [`terrain`]: recipe-driven heightfield + feature-stamp generation,
//!   writing into the same `nexus_world::Zone` storage a hand-authored
//!   realm already uses.

pub mod manifest;
pub mod terrain;

pub use manifest::{
    AtmosphereKind, AuthoringTier, BiomePaletteDef, FastTravelPointDef, HazardZoneDef,
    ManifestError, PhysicsProfileDef, PopulationTableRef, RealmManifestDef,
};
pub use terrain::{FeatureStamp, TerrainRecipe, WorldgenError};
