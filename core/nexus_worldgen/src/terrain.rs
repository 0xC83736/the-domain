//! Generated-realm terrain (design doc §3): "N recipes, one resolver", not
//! a bespoke generator per realm. A [`TerrainRecipe`] plus a [`ZoneConfig`]
//! and a seed deterministically produces a [`Zone`] — the same
//! `nexus_world` chunk storage a hand-authored flagship realm's data
//! already occupies, so nothing downstream (meshing, streaming,
//! replication) needs to know which path produced it.
//!
//! The heightfield half (layered noise, optionally ridged) and the crater
//! feature stamp are implemented. Ridgelines beyond the ridged-noise
//! option and cave-mouth openings are the recipe's documented but
//! unimplemented extension points (design doc §9's "recipe/palette
//! library size for v1" is a content question, not an architecture one —
//! adding a stamp variant here doesn't change how recipes are resolved).

use nexus_world::noise::fbm;
use nexus_world::zone::{Zone, ZoneConfig, ZoneError, CHUNK_SIZE};

/// One procedural feature carved into a recipe's base heightfield, in
/// zone-local world units (the same frame as [`nexus_world::SphereEdit`]).
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum FeatureStamp {
    /// Lowers the heightfield in a circular bowl: `depth` at the centre,
    /// easing to 0 at `radius_cm`.
    Crater {
        center_xy_cm: [f32; 2],
        radius_cm: f32,
        depth_cm: f32,
    },
}

/// A parameterised terrain recipe (design doc §3). The same recipe, seed
/// and [`ZoneConfig`] always yields the same [`Zone`] — determinism is for
/// reproducible realm creation, not a guarantee terrain never changes
/// (players still dig and build on top of it like any other zone).
#[derive(Clone, Debug, PartialEq)]
pub struct TerrainRecipe {
    /// Base height as a fraction of the zone's vertical extent (`0..1`).
    pub base_height_frac: f32,
    /// Heightfield amplitude as a fraction of the zone's vertical extent.
    pub amplitude_frac: f32,
    /// Noise feature size, in cells; larger is smoother/broader hills.
    pub scale: f32,
    /// fBm octave count (see [`nexus_world::noise::fbm`]).
    pub octaves: u32,
    /// `true` folds the noise into ridges (`1 - |fbm|`) instead of the
    /// plain rolling-hills profile `nexus_world::Zone::terrain` uses.
    pub ridged: bool,
    pub features: Vec<FeatureStamp>,
}

#[derive(Debug, thiserror::Error, PartialEq)]
pub enum WorldgenError {
    #[error("base_height_frac and amplitude_frac must be finite and in [0, 1], got {0:?}")]
    BadFraction([f32; 2]),
    #[error("scale must be finite and > 0, got {0}")]
    BadScale(f32),
    #[error(transparent)]
    Zone(#[from] ZoneError),
}

impl TerrainRecipe {
    /// A reasonable default: the same rolling-hills profile
    /// `nexus_world::Zone::terrain` uses built-in, expressed as a recipe —
    /// a starting point for a recipe library, not meant to be the only one.
    pub fn rolling_hills(octaves: u32) -> Self {
        Self {
            base_height_frac: 0.4,
            amplitude_frac: 0.25,
            scale: 48.0,
            octaves,
            ridged: false,
            features: Vec::new(),
        }
    }

    /// Cinderreach's volcanic terrain
    /// (`cinderreach-terrain-texture-generation.md` §4): a ridged, jagged
    /// heightfield (not rolling hills) with three caldera bowls, sized and
    /// placed as fractions of the zone's horizontal extent so the recipe
    /// looks right at any `ZoneConfig` size rather than being tuned to one
    /// fixed footprint.
    ///
    /// `dims_xy_cells` is the zone's horizontal extent in cells
    /// (`ZoneConfig.chunks[0]/[1] * CHUNK_SIZE`) this recipe will actually
    /// be generated against. Note, same as every other [`FeatureStamp`]:
    /// despite the `_cm`-suffixed field names, [`Self::heights`] consumes
    /// `center_xy_cm`/`radius_cm` directly as cell indices (it never
    /// divides by `voxel_size`), so this method does too — it isn't a new
    /// unit convention, just matching the one the existing crater math
    /// already uses.
    pub fn volcanic_caldera(octaves: u32, dims_xy_cells: [f32; 2]) -> Self {
        let [w, h] = dims_xy_cells;
        let span = w.min(h);
        let caldera = |fx: f32, fy: f32, radius_frac: f32, depth_frac: f32| FeatureStamp::Crater {
            center_xy_cm: [w * fx, h * fy],
            radius_cm: span * radius_frac,
            depth_cm: span * depth_frac,
        };
        Self {
            base_height_frac: 0.45,
            amplitude_frac: 0.35,
            scale: 36.0,
            octaves,
            ridged: true,
            features: vec![
                // Primary caldera, dead centre — the deepest, widest bowl,
                // meant to line up with the realm manifest's central
                // lava-hazard field (`HazardZoneDef`).
                caldera(0.5, 0.5, 0.22, 0.9),
                // Two smaller secondary vents off-centre, for silhouette
                // variety rather than gameplay hazards of their own.
                caldera(0.22, 0.3, 0.1, 0.6),
                caldera(0.78, 0.65, 0.12, 0.65),
            ],
        }
    }

    fn validate(&self) -> Result<(), WorldgenError> {
        let fracs = [self.base_height_frac, self.amplitude_frac];
        if fracs
            .iter()
            .any(|f| !(f.is_finite() && (0.0..=1.0).contains(f)))
        {
            return Err(WorldgenError::BadFraction(fracs));
        }
        if !(self.scale.is_finite() && self.scale > 0.0) {
            return Err(WorldgenError::BadScale(self.scale));
        }
        Ok(())
    }

    /// Builds the heightfield this recipe describes for a zone of
    /// `dims[0] + 1` by `dims[1] + 1` sample columns, seeded with `seed`.
    fn heights(&self, seed: u64, dims: [i32; 3]) -> Vec<f32> {
        let (w, h) = ((dims[0] + 1) as usize, (dims[1] + 1) as usize);
        let extent = dims[2] as f32;
        let (base, amp) = (extent * self.base_height_frac, extent * self.amplitude_frac);
        let mut heights = vec![0.0f32; w * h];
        for y in 0..h {
            for x in 0..w {
                let n = fbm(
                    seed,
                    x as f32 / self.scale,
                    y as f32 / self.scale,
                    self.octaves,
                );
                let n = if self.ridged { 1.0 - n.abs() } else { n };
                heights[x + y * w] = base + amp * n;
            }
        }
        for feature in &self.features {
            let FeatureStamp::Crater {
                center_xy_cm,
                radius_cm,
                depth_cm,
            } = feature;
            if *radius_cm <= 0.0 {
                continue;
            }
            for y in 0..h {
                for x in 0..w {
                    let d = (((x as f32 - center_xy_cm[0]).powi(2)
                        + (y as f32 - center_xy_cm[1]).powi(2))
                    .sqrt())
                        / radius_cm;
                    if d < 1.0 {
                        // Smoothstep bowl: full depth at the centre, 0 at the rim.
                        let t = 1.0 - d;
                        let ease = t * t * (3.0 - 2.0 * t);
                        heights[x + y * w] -= depth_cm * ease;
                    }
                }
            }
        }
        heights
    }

    /// Generates a [`Zone`] for a generated realm: a heightfield from this
    /// recipe's noise and feature stamps, in the same
    /// `height - z` density shape `Zone::terrain` uses.
    pub fn generate(&self, config: ZoneConfig) -> Result<Zone, WorldgenError> {
        self.validate()?;
        // Mirrors `Zone::terrain`'s own dims computation so a bad
        // `ZoneConfig` reports `ZoneError` from the one place that owns
        // that validation, instead of being re-checked here too.
        let dims = [0, 1, 2].map(|a| config.chunks[a] as i32 * CHUNK_SIZE);
        let heights = self.heights(config.seed, dims);
        let w = (dims[0] + 1) as usize;
        Ok(Zone::from_fn(config, |x, y, z| {
            heights[x as usize + y as usize * w] - z as f32
        })?)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn cfg(seed: u64) -> ZoneConfig {
        ZoneConfig {
            chunks: [2, 2, 1],
            voxel_size: 50.0,
            seed,
        }
    }

    #[test]
    fn same_recipe_seed_and_config_is_deterministic() {
        let recipe = TerrainRecipe::rolling_hills(4);
        let a = recipe.generate(cfg(7)).unwrap();
        let b = recipe.generate(cfg(7)).unwrap();
        let d = a.dims();
        for z in 0..=d[2] {
            for y in 0..=d[1] {
                for x in 0..=d[0] {
                    assert_eq!(a.density(x, y, z).to_bits(), b.density(x, y, z).to_bits());
                }
            }
        }
    }

    #[test]
    fn a_different_seed_changes_the_terrain() {
        let recipe = TerrainRecipe::rolling_hills(4);
        let a = recipe.generate(cfg(1)).unwrap();
        let b = recipe.generate(cfg(2)).unwrap();
        let d = a.dims();
        let differs = (0..=d[0]).any(|x| {
            (0..=d[1]).any(|y| (0..=d[2]).any(|z| a.density(x, y, z) != b.density(x, y, z)))
        });
        assert!(differs);
    }

    #[test]
    fn ridged_mode_changes_the_terrain_from_plain_fbm() {
        let mut ridged = TerrainRecipe::rolling_hills(4);
        ridged.ridged = true;
        let plain = TerrainRecipe::rolling_hills(4).generate(cfg(3)).unwrap();
        let ridged = ridged.generate(cfg(3)).unwrap();
        let d = plain.dims();
        let differs = (0..=d[0]).any(|x| {
            (0..=d[1])
                .any(|y| (0..=d[2]).any(|z| plain.density(x, y, z) != ridged.density(x, y, z)))
        });
        assert!(differs);
    }

    #[test]
    fn a_crater_lowers_the_terrain_under_it() {
        let flat = TerrainRecipe {
            base_height_frac: 0.5,
            amplitude_frac: 0.0,
            scale: 48.0,
            octaves: 1,
            ridged: false,
            features: Vec::new(),
        };
        let mut cratered = flat.clone();
        cratered.features.push(FeatureStamp::Crater {
            center_xy_cm: [32.0, 32.0],
            radius_cm: 20.0,
            depth_cm: 500.0, // far more than the zone's height: carves to open air
        });

        let flat = flat.generate(cfg(1)).unwrap();
        let cratered = cratered.generate(cfg(1)).unwrap();
        // z=5 is interior (z=0 and z=dims[2] are always forced to air by
        // Zone's own boundary rule, independent of what density() returns).
        // Directly under the crater centre, the flat zone is solid there
        // and the cratered one has been carved down to air.
        assert!(flat.density(32, 32, 5) > 0.0);
        assert!(cratered.density(32, 32, 5) <= 0.0);
        // Far from the crater (corner of the zone, well past its radius),
        // the two should agree: the stamp is local.
        assert_eq!(flat.density(0, 0, 5), cratered.density(0, 0, 5));
    }

    #[test]
    fn bad_recipes_are_rejected_before_generating() {
        let mut bad = TerrainRecipe::rolling_hills(4);
        bad.scale = 0.0;
        assert_eq!(
            bad.generate(cfg(1)).unwrap_err(),
            WorldgenError::BadScale(0.0)
        );

        let mut bad = TerrainRecipe::rolling_hills(4);
        bad.amplitude_frac = 1.5;
        assert_eq!(
            bad.generate(cfg(1)).unwrap_err(),
            WorldgenError::BadFraction([0.4, 1.5])
        );
    }

    #[test]
    fn volcanic_caldera_is_ridged_with_three_calderas() {
        let recipe = TerrainRecipe::volcanic_caldera(4, [64.0, 64.0]);
        assert!(recipe.ridged);
        assert_eq!(recipe.features.len(), 3);
        for f in &recipe.features {
            let FeatureStamp::Crater {
                center_xy_cm,
                radius_cm,
                depth_cm,
            } = f;
            assert!(center_xy_cm[0] >= 0.0 && center_xy_cm[0] <= 64.0);
            assert!(center_xy_cm[1] >= 0.0 && center_xy_cm[1] <= 64.0);
            assert!(*radius_cm > 0.0);
            assert!(*depth_cm > 0.0);
        }
    }

    #[test]
    fn volcanic_caldera_calderas_scale_with_zone_size() {
        let small = TerrainRecipe::volcanic_caldera(4, [64.0, 64.0]);
        let big = TerrainRecipe::volcanic_caldera(4, [128.0, 128.0]);
        let FeatureStamp::Crater {
            radius_cm: small_r, ..
        } = small.features[0];
        let FeatureStamp::Crater { radius_cm: big_r, .. } = big.features[0];
        assert!(big_r > small_r, "caldera radius should grow with zone size");
        // Primary caldera stays centred regardless of zone size.
        let FeatureStamp::Crater {
            center_xy_cm: small_c,
            ..
        } = small.features[0];
        let FeatureStamp::Crater { center_xy_cm: big_c, .. } = big.features[0];
        assert_eq!(small_c, [32.0, 32.0]);
        assert_eq!(big_c, [64.0, 64.0]);
    }

    #[test]
    fn volcanic_caldera_generates_a_valid_deterministic_zone() {
        let recipe = TerrainRecipe::volcanic_caldera(4, [64.0, 64.0]);
        let a = recipe.generate(cfg(42)).unwrap();
        let b = recipe.generate(cfg(42)).unwrap();
        let d = a.dims();
        for z in 0..=d[2] {
            for y in 0..=d[1] {
                for x in 0..=d[0] {
                    assert_eq!(a.density(x, y, z).to_bits(), b.density(x, y, z).to_bits());
                }
            }
        }
        // The primary caldera carves down near the zone centre.
        assert!(a.density(32, 32, 20) <= 0.0);
    }

    #[test]
    fn volcanic_caldera_differs_from_rolling_hills() {
        let volcanic = TerrainRecipe::volcanic_caldera(4, [64.0, 64.0])
            .generate(cfg(5))
            .unwrap();
        let hills = TerrainRecipe::rolling_hills(4).generate(cfg(5)).unwrap();
        let d = volcanic.dims();
        let differs = (0..=d[0]).any(|x| {
            (0..=d[1]).any(|y| {
                (0..=d[2]).any(|z| volcanic.density(x, y, z) != hills.density(x, y, z))
            })
        });
        assert!(differs);
    }

    #[test]
    fn a_bad_zone_config_surfaces_as_zone_error() {
        let recipe = TerrainRecipe::rolling_hills(4);
        let bad_config = ZoneConfig {
            chunks: [0, 2, 1],
            ..cfg(1)
        };
        assert!(matches!(
            recipe.generate(bad_config),
            Err(WorldgenError::Zone(_))
        ));
    }
}
