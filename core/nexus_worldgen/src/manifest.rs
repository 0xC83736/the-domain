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

/// One band of [`BiomeMaterialRule::height_bands`]: ground whose height
/// (the same `0..1` fraction of the zone's vertical extent
/// [`crate::terrain::TerrainRecipe`] already uses for
/// `base_height_frac`/`amplitude_frac`) falls at or below
/// `max_height_frac` and above the previous band's `max_height_frac` (0.0
/// implicitly) is textured with `material_slot`. Bands are checked in
/// ascending order, so the first one whose `max_height_frac` covers a
/// given height wins.
#[derive(Clone, Debug, PartialEq)]
pub struct MaterialHeightBand {
    pub max_height_frac: f32,
    pub material_slot: String,
}

/// Height/slope → material-slot rule for a realm's terrain
/// (`cinderreach-terrain-texture-generation.md` §5): deliberately data
/// only, same "opaque until the content pipeline gives it meaning"
/// discipline [`BiomePaletteDef::material_indices`] already uses.
/// `material_slot`/`slope_override_slot` are names a UE5 master terrain
/// material's parameters resolve, not asset references — this crate has
/// no UE dependency and never will.
///
/// No per-voxel material channel is stored anywhere in `nexus_world` for
/// this: a generated realm's terrain material is a pure function of the
/// *rendered* surface's height and slope, resolved once by the UE5
/// material shader, not a second parallel octree. See
/// `cinderreach-terrain-texture-generation.md` §3 for why that's the
/// right trade-off for this use (and when it wouldn't be).
#[derive(Clone, Debug, PartialEq)]
pub struct BiomeMaterialRule {
    pub name: String,
    /// Checked in ascending order; must cover the whole `0..=1` range with
    /// no gaps (the last band's `max_height_frac` must be `1.0`).
    pub height_bands: Vec<MaterialHeightBand>,
    /// Ground steeper than this — `dot(surface_normal, up)` below this
    /// threshold, `1.0` flat, `0.0` vertical — uses `slope_override_slot`
    /// regardless of which height band the ground falls in.
    pub slope_threshold: f32,
    pub slope_override_slot: String,
}

#[derive(Debug, thiserror::Error, PartialEq)]
pub enum MaterialRuleError {
    #[error("height_bands must not be empty")]
    EmptyBands,
    #[error("height_bands[{0}].max_height_frac must be finite and in (0, 1], got {1}")]
    BadBandFraction(usize, f32),
    #[error("height_bands[{0}].material_slot must not be empty")]
    EmptyBandSlot(usize),
    #[error("height_bands must be strictly ascending by max_height_frac, got {0:?}")]
    BandsNotAscending(Vec<f32>),
    #[error("the last height_bands entry must have max_height_frac == 1.0, got {0}")]
    BandsDoNotCoverFullRange(f32),
    #[error("slope_threshold must be finite and in [0, 1], got {0}")]
    BadSlopeThreshold(f32),
    #[error("slope_override_slot must not be empty")]
    EmptySlopeSlot,
}

impl BiomeMaterialRule {
    /// Checks the invariants [`BiomeMaterialRule::material_slot`] relies
    /// on: non-empty, strictly ascending, full-range-covering height
    /// bands with non-empty slot names, and a finite in-range slope
    /// threshold with a non-empty override slot.
    pub fn validate(&self) -> Result<(), MaterialRuleError> {
        if self.height_bands.is_empty() {
            return Err(MaterialRuleError::EmptyBands);
        }
        let mut prev = 0.0f32;
        for (i, band) in self.height_bands.iter().enumerate() {
            let f = band.max_height_frac;
            if !(f.is_finite() && f > 0.0 && f <= 1.0) {
                return Err(MaterialRuleError::BadBandFraction(i, f));
            }
            if band.material_slot.is_empty() {
                return Err(MaterialRuleError::EmptyBandSlot(i));
            }
            if i > 0 && f <= prev {
                return Err(MaterialRuleError::BandsNotAscending(
                    self.height_bands.iter().map(|b| b.max_height_frac).collect(),
                ));
            }
            prev = f;
        }
        let last = self.height_bands.last().expect("checked non-empty above");
        if (last.max_height_frac - 1.0).abs() > f32::EPSILON {
            return Err(MaterialRuleError::BandsDoNotCoverFullRange(
                last.max_height_frac,
            ));
        }
        let s = self.slope_threshold;
        if !(s.is_finite() && (0.0..=1.0).contains(&s)) {
            return Err(MaterialRuleError::BadSlopeThreshold(s));
        }
        if self.slope_override_slot.is_empty() {
            return Err(MaterialRuleError::EmptySlopeSlot);
        }
        Ok(())
    }

    /// Resolves the material slot for a point at `height_frac` (the same
    /// `0..1` fraction [`MaterialHeightBand`] bands are expressed in) with
    /// surface-normal-vs-up dot product `slope`. The slope override wins
    /// outright; otherwise the first band whose `max_height_frac` is `>=
    /// height_frac` applies. Callers should call [`Self::validate`] first
    /// — on invalid data this falls back to the last band rather than
    /// panicking, since this is read on a render-ish path.
    pub fn material_slot(&self, height_frac: f32, slope: f32) -> &str {
        if slope < self.slope_threshold {
            return &self.slope_override_slot;
        }
        self.height_bands
            .iter()
            .find(|b| height_frac <= b.max_height_frac)
            .or_else(|| self.height_bands.last())
            .map(|b| b.material_slot.as_str())
            .unwrap_or("")
    }

    /// Cinderreach's volcanic palette
    /// (`cinderreach-terrain-texture-generation.md` §5): obsidian at
    /// caldera floors, ash and scorched rock on the mid slopes, cooled
    /// crust at the ridge tops, with exposed volcanic scree on anything
    /// too steep for ash to have settled.
    pub fn cinderreach() -> Self {
        Self {
            name: "cinderreach_volcanic".into(),
            height_bands: vec![
                MaterialHeightBand {
                    max_height_frac: 0.35,
                    material_slot: "obsidian_flat".into(),
                },
                MaterialHeightBand {
                    max_height_frac: 0.65,
                    material_slot: "ash".into(),
                },
                MaterialHeightBand {
                    max_height_frac: 0.85,
                    material_slot: "scorched_rock".into(),
                },
                MaterialHeightBand {
                    max_height_frac: 1.0,
                    material_slot: "cooled_crust".into(),
                },
            ],
            slope_threshold: 0.6,
            slope_override_slot: "volcanic_scree".into(),
        }
    }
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

    fn band(max: f32, slot: &str) -> MaterialHeightBand {
        MaterialHeightBand {
            max_height_frac: max,
            material_slot: slot.into(),
        }
    }

    #[test]
    fn cinderreach_rule_is_valid() {
        assert_eq!(BiomeMaterialRule::cinderreach().validate(), Ok(()));
    }

    #[test]
    fn material_slot_resolves_by_height_band() {
        let rule = BiomeMaterialRule::cinderreach();
        assert_eq!(rule.material_slot(0.1, 1.0), "obsidian_flat");
        assert_eq!(rule.material_slot(0.35, 1.0), "obsidian_flat");
        assert_eq!(rule.material_slot(0.4, 1.0), "ash");
        assert_eq!(rule.material_slot(0.7, 1.0), "scorched_rock");
        assert_eq!(rule.material_slot(1.0, 1.0), "cooled_crust");
    }

    #[test]
    fn slope_override_wins_regardless_of_height() {
        let rule = BiomeMaterialRule::cinderreach();
        // Low ground, but steeper than the threshold: scree, not obsidian.
        assert_eq!(rule.material_slot(0.1, 0.2), "volcanic_scree");
        // Ridge top, but steeper than the threshold: still scree.
        assert_eq!(rule.material_slot(0.99, 0.0), "volcanic_scree");
        // Exactly at the threshold is not an override (`<`, not `<=`).
        assert_eq!(rule.material_slot(0.1, 0.6), "obsidian_flat");
    }

    #[test]
    fn empty_bands_are_rejected() {
        let rule = BiomeMaterialRule {
            name: "x".into(),
            height_bands: Vec::new(),
            slope_threshold: 0.5,
            slope_override_slot: "scree".into(),
        };
        assert_eq!(rule.validate(), Err(MaterialRuleError::EmptyBands));
    }

    #[test]
    fn bands_must_be_strictly_ascending() {
        let rule = BiomeMaterialRule {
            name: "x".into(),
            height_bands: vec![band(0.5, "a"), band(0.5, "b")],
            slope_threshold: 0.5,
            slope_override_slot: "scree".into(),
        };
        assert!(matches!(
            rule.validate(),
            Err(MaterialRuleError::BandsNotAscending(_))
        ));

        let rule = BiomeMaterialRule {
            name: "x".into(),
            height_bands: vec![band(0.6, "a"), band(0.3, "b")],
            slope_threshold: 0.5,
            slope_override_slot: "scree".into(),
        };
        assert!(matches!(
            rule.validate(),
            Err(MaterialRuleError::BandsNotAscending(_))
        ));
    }

    #[test]
    fn bands_must_cover_the_full_range() {
        let rule = BiomeMaterialRule {
            name: "x".into(),
            height_bands: vec![band(0.5, "a"), band(0.9, "b")],
            slope_threshold: 0.5,
            slope_override_slot: "scree".into(),
        };
        assert_eq!(
            rule.validate(),
            Err(MaterialRuleError::BandsDoNotCoverFullRange(0.9))
        );
    }

    #[test]
    fn bad_fractions_and_empty_slots_are_rejected() {
        let rule = BiomeMaterialRule {
            name: "x".into(),
            height_bands: vec![band(0.0, "a"), band(1.0, "b")],
            slope_threshold: 0.5,
            slope_override_slot: "scree".into(),
        };
        assert!(matches!(
            rule.validate(),
            Err(MaterialRuleError::BadBandFraction(0, _))
        ));

        let rule = BiomeMaterialRule {
            name: "x".into(),
            height_bands: vec![band(1.0, "")],
            slope_threshold: 0.5,
            slope_override_slot: "scree".into(),
        };
        assert_eq!(rule.validate(), Err(MaterialRuleError::EmptyBandSlot(0)));

        let rule = BiomeMaterialRule {
            name: "x".into(),
            height_bands: vec![band(1.0, "a")],
            slope_threshold: 1.5,
            slope_override_slot: "scree".into(),
        };
        assert!(matches!(
            rule.validate(),
            Err(MaterialRuleError::BadSlopeThreshold(_))
        ));

        let rule = BiomeMaterialRule {
            name: "x".into(),
            height_bands: vec![band(1.0, "a")],
            slope_threshold: 0.5,
            slope_override_slot: "".into(),
        };
        assert_eq!(rule.validate(), Err(MaterialRuleError::EmptySlopeSlot));
    }
}
