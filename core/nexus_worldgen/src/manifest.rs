//! `RealmManifestDef` and the data it is built from (design doc §2).
//!
//! A realm's identity is one manifest, read by every crate that varies
//! behaviour per realm — `nexus_physics` for gravity, `nexus_world` for
//! biome palette and terrain, later `nexus_combat` for spawn tables. This
//! module defines the shape; `WorldZoneRegistry` (the UE5 side) and any
//! future `request_create_realm` op are what actually read and write it.
//!
//! Only the fields this crate's terrain half (see [`crate::terrain`])
//! needs to *act on* are validated here. `biome_palette`,
//! `population_tables` and `fast_travel_points` are carried as plain data:
//! their consumers (`nexus_world`'s material palette, the not-yet-built
//! `nexus_combat`/`nexus_economy`/`nexus_quests` tables, and the
//! multiplayer doc's fast-travel system) don't exist yet, so this crate
//! neither interprets nor validates their contents — see §8 of the design
//! doc.

use crate::terrain::TerrainRecipe;

/// A realm's authoring tier (design doc §1). Flagship realms are hand
/// authored end to end; this crate does nothing to them. Generated realms
/// get their terrain, and eventually their population, assembled from
/// `self`'s data.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum AuthoringTier {
    Flagship,
    Generated,
}

/// How much atmosphere a realm has, for whatever weather/wind systems
/// later gate on it (mining doc §7). Carried here, not interpreted.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum AtmosphereKind {
    None,
    Thin,
    Standard,
}

/// A hazard volume (lava, vacuum, radiation, …): a sphere in zone-local
/// world units (the same frame [`nexus_world::SphereEdit`] uses) plus a
/// name a future `nexus_combat`/`nexus_physics` hazard-tick system
/// resolves against `ArmorStatBlock` resistances. Not interpreted here.
#[derive(Clone, Debug, PartialEq)]
pub struct HazardZoneDef {
    pub kind: String,
    pub center: [f32; 3],
    pub radius: f32,
}

/// Per-realm physics (design doc §2).
#[derive(Clone, Debug, PartialEq)]
pub struct PhysicsProfileDef {
    /// Multiple of Earth gravity: 1.0 is Concourse, 0.17 is Regolith.
    pub gravity: f32,
    pub atmosphere: AtmosphereKind,
    pub hazard_fields: Vec<HazardZoneDef>,
}

impl PhysicsProfileDef {
    pub const EARTH: Self = Self {
        gravity: 1.0,
        atmosphere: AtmosphereKind::Standard,
        hazard_fields: Vec::new(),
    };
}

/// Voxel-material palette indices for a realm's terrain (mining doc §2's
/// "material field, palette index"), plus the Skyline/Horizon-shell
/// dressing kit a generated realm reuses from the Concourse doc's §2.1
/// layering, generalised to any realm. Opaque indices here: `nexus_world`
/// and the UE content pipeline give them meaning.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct BiomePaletteDef {
    pub name: String,
    pub material_indices: Vec<u8>,
}

/// Which existing data-table rows a generated realm draws its population
/// from (design doc §4) — a *selection*, never new content. Opaque ids:
/// the tables these index into (`EnemyDef`, loot tables, `QuestDef`) don't
/// exist yet, so nothing in this crate reads these fields (design doc §8).
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct PopulationTableRef {
    pub enemy_pool: Vec<String>,
    pub loot_pool: Vec<String>,
    pub quest_pool: Vec<String>,
}

/// A fast-travel point, in the shape `multiplayer-architecture.md` §8
/// already defines; `PrimaryEntry` is the realm's portal arrival point.
#[derive(Clone, Debug, PartialEq)]
pub struct FastTravelPointDef {
    pub name: String,
    pub is_primary_entry: bool,
    pub position: [f32; 3],
}

/// One realm's identity (design doc §2). `terrain_generator` is `Some` iff
/// `authoring_tier` is [`AuthoringTier::Generated`] — a flagship realm's
/// terrain is hand-authored and stored as ordinary `nexus_world` chunk
/// data with no recipe behind it.
#[derive(Clone, Debug, PartialEq)]
pub struct RealmManifestDef {
    pub realm_id: String,
    pub authoring_tier: AuthoringTier,
    pub physics_profile: PhysicsProfileDef,
    pub biome_palette: BiomePaletteDef,
    pub terrain_generator: Option<TerrainRecipe>,
    pub population_tables: PopulationTableRef,
    pub fast_travel_points: Vec<FastTravelPointDef>,
}

#[derive(Debug, thiserror::Error, PartialEq)]
pub enum ManifestError {
    #[error("realm_id must not be empty")]
    EmptyRealmId,
    #[error("gravity must be finite and > 0, got {0}")]
    BadGravity(f32),
    #[error("a Flagship realm must not carry a terrain_generator")]
    FlagshipWithGenerator,
    #[error("a Generated realm must carry a terrain_generator")]
    GeneratedWithoutGenerator,
}

impl RealmManifestDef {
    /// Checks the invariants this crate relies on: a non-empty id, finite
    /// positive gravity, and `terrain_generator` present if and only if
    /// the realm is [`AuthoringTier::Generated`]. Does not (and cannot
    /// yet) validate `population_tables` or `fast_travel_points` — see
    /// the module doc.
    pub fn validate(&self) -> Result<(), ManifestError> {
        if self.realm_id.is_empty() {
            return Err(ManifestError::EmptyRealmId);
        }
        let g = self.physics_profile.gravity;
        if !(g.is_finite() && g > 0.0) {
            return Err(ManifestError::BadGravity(g));
        }
        match (self.authoring_tier, &self.terrain_generator) {
            (AuthoringTier::Flagship, Some(_)) => Err(ManifestError::FlagshipWithGenerator),
            (AuthoringTier::Generated, None) => Err(ManifestError::GeneratedWithoutGenerator),
            _ => Ok(()),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::terrain::TerrainRecipe;

    fn flagship() -> RealmManifestDef {
        RealmManifestDef {
            realm_id: "concourse".into(),
            authoring_tier: AuthoringTier::Flagship,
            physics_profile: PhysicsProfileDef::EARTH,
            biome_palette: BiomePaletteDef {
                name: "concourse".into(),
                material_indices: vec![0],
            },
            terrain_generator: None,
            population_tables: PopulationTableRef::default(),
            fast_travel_points: Vec::new(),
        }
    }

    #[test]
    fn flagship_and_generated_are_both_valid_in_their_own_shape() {
        assert_eq!(flagship().validate(), Ok(()));

        let mut generated = flagship();
        generated.realm_id = "frontier-07".into();
        generated.authoring_tier = AuthoringTier::Generated;
        generated.terrain_generator = Some(TerrainRecipe::rolling_hills(1));
        assert_eq!(generated.validate(), Ok(()));
    }

    #[test]
    fn a_flagship_realm_must_not_carry_a_generator() {
        let mut m = flagship();
        m.terrain_generator = Some(TerrainRecipe::rolling_hills(1));
        assert_eq!(m.validate(), Err(ManifestError::FlagshipWithGenerator));
    }

    #[test]
    fn a_generated_realm_must_carry_a_generator() {
        let mut m = flagship();
        m.authoring_tier = AuthoringTier::Generated;
        assert_eq!(m.validate(), Err(ManifestError::GeneratedWithoutGenerator));
    }

    #[test]
    fn empty_id_and_bad_gravity_are_rejected() {
        let mut m = flagship();
        m.realm_id.clear();
        assert_eq!(m.validate(), Err(ManifestError::EmptyRealmId));

        let mut m = flagship();
        m.physics_profile.gravity = 0.0;
        assert_eq!(m.validate(), Err(ManifestError::BadGravity(0.0)));

        let mut m = flagship();
        m.physics_profile.gravity = f32::NAN;
        assert!(matches!(m.validate(), Err(ManifestError::BadGravity(g)) if g.is_nan()));
    }
}
