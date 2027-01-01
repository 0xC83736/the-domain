//! # nexus_worldgen
//!
//! Procedural realm generation (design doc: `worldgen-realm-content-pipeline.md`).
//! Closes the "hundreds of realms" gap: flagship realms (Concourse,
//! Regolith, …) stay fully hand authored; generated realms get their
//! terrain, and eventually their population, assembled from data instead
//! of bespoke code per realm.
//!
//! This crate implements both the **terrain-generation half** (design doc
//! §3, §8) and, now that `nexus_combat`/`nexus_claims` exist, the start of
//! the **population half** (§4): a [`manifest::RealmManifestDef`] describes
//! a realm, and for a [`manifest::AuthoringTier::Generated`] realm its
//! [`terrain::TerrainRecipe`] deterministically produces a
//! `nexus_world::Zone`, while [`population`]'s ore-vein and NPC-spawn-point
//! algorithms decide *where* a realm's ore deposits and NPCs go. Loot-table
//! and quest placement (also §4) are still deferred — see [`population`]'s
//! module doc for why. [`manifest::PopulationTableRef`] is still carried
//! as inert data: it names *which* `enemy_pool`/`loot_pool`/`quest_pool`
//! rows a realm draws from, which [`population`] doesn't read — the
//! caller resolves a pool id to a real table before calling in.
//!
//! Module map:
//! - [`manifest`]: `RealmManifestDef` and the realm-identity data it carries,
//!   now including [`manifest::BiomeMaterialRule`] — a height/slope → UE5
//!   material-slot rule (`cinderreach-terrain-texture-generation.md` §5),
//!   deliberately data-only: no per-voxel material channel exists anywhere
//!   in `nexus_world`, and this doesn't add one (see that doc's §3 for why).
//! - [`terrain`]: recipe-driven heightfield + feature-stamp generation,
//!   writing into the same `nexus_world::Zone` storage a hand-authored
//!   realm already uses. [`terrain::TerrainRecipe::volcanic_caldera`] is
//!   Cinderreach's recipe — ridged terrain plus three caldera bowls.
//! - [`population`]: deterministic ore-vein and NPC-spawn-point selection
//!   over a realm's cells/area — the long-standing "ore-yield chokepoint"
//!   gap this crate was blocking, closed as a pure selection algorithm the
//!   caller feeds into `nexus_claims::ClaimStore::register_deposit` and
//!   `nexus_server::RealmState::spawn_npc`.
//! - [`harvest`]: `gathering-harvesting-system.md`'s per-realm half —
//!   deterministic flora-node and creature-spawn selection, same
//!   catalog-agnostic discipline as [`population`]. The catalog types
//!   (`ResourceNodeDef`/`CreatureDef`) this module's opaque ids resolve
//!   against live in `nexus_server`, same split as `OreDef`/`EnemyDef`.

pub mod cinder;
pub mod harvest;
pub mod manifest;
pub mod population;
pub mod terrain;

pub use harvest::{
    generate_creature_spawns, generate_node_placements, CreatureSpawnPlacement,
    CreatureSpawnRecipe, NodePlacement, NodePlacementRecipe,
};
pub use manifest::{
    AtmosphereKind, AuthoringTier, BiomeMaterialRule, BiomePaletteDef, FastTravelPointDef,
    HazardZoneDef, ManifestError, MaterialHeightBand, MaterialRuleError, PhysicsProfileDef,
    PopulationTableRef, RealmManifestDef,
};
pub use population::{
    generate_ore_deposits, generate_spawn_points, AreaBounds, CellBounds, OreDepositPlacement,
    OreVeinRecipe, PopulationError, SpawnPlacement, SpawnTableRecipe,
};
pub use terrain::{FeatureStamp, TerrainRecipe, WorldgenError};
