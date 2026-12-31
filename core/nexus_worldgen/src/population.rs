//! Generated-realm population (design doc §4): picking which spots in a
//! generated realm get an ore vein or an NPC spawn point, and at what
//! richness/tier — a *selection* algorithm over opaque ids, never a
//! second content system. This module does not know what an `OreId` or
//! enemy tier actually means in game terms, and it never will: per this
//! crate's `Cargo.toml`, `nexus_worldgen` never depends on
//! `nexus_claims`, `nexus_combat`, `nexus_economy` or `nexus_quests`.
//! The caller — typically `nexus_server`'s realm-creation path, which
//! already depends on those crates — is the one that:
//! - turns an [`OreDepositPlacement`]'s `ore_id`/`richness` into a real
//!   `nexus_claims::OreDeposit` and calls `ClaimStore::register_deposit`
//!   (closing the long-standing "no ore-yield chokepoint" gap: that
//!   chokepoint was always `register_deposit` itself — what was missing
//!   was something to call it with real, procedurally chosen data), and
//! - turns a [`SpawnPlacement`]'s `tier` into a real `EnemyId` picked
//!   from the realm's enemy table at that tier (using `variant_roll` to
//!   choose among same-tier candidates when there's more than one,
//!   ADR-033), and calls `RealmState::spawn_npc`.
//!
//! Loot-table and quest placement (also named in design doc §4) are
//! **not** implemented here: `PopulationTableRef::loot_pool` and
//! `quest_pool` select rows from loot tables and `QuestDef`s that don't
//! exist as real authored content yet (a content gap, not an engineering
//! one — see `nexus_quests`/`nexus_inventory`'s own loot-table state).
//! Wiring a selection algorithm against tables with nothing in them
//! would just be untested dead code, so that's deferred until that
//! content exists.

use nexus_world::noise::{fbm, value_noise};
use serde::Deserialize;

#[derive(Debug, thiserror::Error, PartialEq)]
pub enum PopulationError {
    #[error("scale must be finite and > 0, got {0}")]
    BadScale(f32),
    #[error("noise_cutoff must be finite and in [-1, 1], got {0}")]
    BadCutoff(f32),
    #[error("richness_range must be finite with min <= max, got {0:?}")]
    BadRichnessRange((f32, f32)),
    #[error("density must be finite and in [0, 1], got {0}")]
    BadDensity(f32),
    #[error("grid_cell_size must be finite and > 0, got {0}")]
    BadGridCellSize(f32),
    #[error("tier_weights must be non-empty with finite, non-negative weights")]
    BadTierWeights,
    #[error("bounds min must be <= max on every axis, got min={0:?} max={1:?}")]
    BadBounds([i32; 3], [i32; 3]),
}

/// An inclusive range of claim cells (the same integer coordinates
/// `nexus_claims::CellId` uses — plain `[i32; 3]` here so this crate
/// doesn't need to depend on `nexus_claims` for a three-field tuple).
#[derive(Clone, Copy, Debug, Deserialize, PartialEq, Eq)]
pub struct CellBounds {
    pub min: [i32; 3],
    pub max: [i32; 3],
}

impl CellBounds {
    /// `pub(crate)` rather than private: `harvest::generate_node_placements`
    /// reuses this bounds check too (gathering flora shares this type
    /// rather than duplicating it — `gathering-harvesting-system.md` §7).
    pub(crate) fn validate(&self) -> Result<(), PopulationError> {
        if (0..3).any(|a| self.min[a] > self.max[a]) {
            return Err(PopulationError::BadBounds(self.min, self.max));
        }
        Ok(())
    }
}

/// One ore-vein recipe (design doc §4, mining doc §5): which ore, how
/// common its veins are, and what richness range they roll in. `ore_id`
/// is an opaque `u32` — the same representation `nexus_claims::OreId`
/// uses, without a dependency on that crate (see module doc).
#[derive(Clone, Debug, Deserialize, PartialEq)]
pub struct OreVeinRecipe {
    pub ore_id: u32,
    /// Noise feature size, in cells — larger means broader, more
    /// contiguous veins (same unit as [`crate::terrain::TerrainRecipe::scale`]).
    pub scale: f32,
    /// fBm octave count (see `nexus_world::noise::fbm`).
    pub octaves: u32,
    /// A cell carries this vein where its noise sample (roughly `[-1,
    /// 1]`) exceeds this cutoff — higher is rarer. Recipes are tried in
    /// list order per cell; the first whose cutoff is cleared wins, so
    /// an earlier recipe in the list takes priority over a later one
    /// where both would otherwise claim the same cell.
    pub noise_cutoff: f32,
    /// Richness rolls linearly across this range as the noise sample
    /// rises from `noise_cutoff` to 1.0 — a cell right at the cutoff is
    /// a poor vein, a cell at the noise peak is as rich as this recipe
    /// gets (mining doc §5's "a poor vein and a rich vein of the same
    /// ore... differing only in richness").
    pub richness_range: (f32, f32),
}

impl OreVeinRecipe {
    fn validate(&self) -> Result<(), PopulationError> {
        if !(self.scale.is_finite() && self.scale > 0.0) {
            return Err(PopulationError::BadScale(self.scale));
        }
        if !(self.noise_cutoff.is_finite() && (-1.0..=1.0).contains(&self.noise_cutoff)) {
            return Err(PopulationError::BadCutoff(self.noise_cutoff));
        }
        let (lo, hi) = self.richness_range;
        if !(lo.is_finite() && hi.is_finite() && lo <= hi) {
            return Err(PopulationError::BadRichnessRange(self.richness_range));
        }
        Ok(())
    }
}

/// One cell this pass decided should carry an ore deposit.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct OreDepositPlacement {
    pub cell: [i32; 3],
    pub ore_id: u32,
    pub richness: f32,
}

/// A distinct seed salt per ore recipe (by its position in the list) so
/// two recipes with the same `scale`/`octaves` don't sample identical
/// noise fields and therefore always pick the same cells.
fn salted_seed(seed: u64, salt: u64) -> u64 {
    seed ^ salt.wrapping_mul(0x9E37_79B9_7F4A_7C15)
}

/// Deterministically picks which cells in `bounds` carry an ore vein,
/// and at what richness, per `recipes` (design doc §4's ore selection,
/// mining doc §5's "vein-based deposits, not uniform scatter" — veins
/// come from spatially coherent noise, not independent per-cell rolls).
/// Same `seed`, `bounds` and `recipes` always yields the same result.
/// This is deliberately a 2-D (x, y) vein field repeated per `z` layer
/// (with a per-layer seed salt so layers differ) rather than true 3-D
/// noise: every realm with claims scaffolded so far (Regolith's dig
/// site) is a single z layer, and `nexus_world::noise` has no 3-D
/// primitive yet — a documented extension point, same spirit as
/// `terrain::TerrainRecipe`'s unimplemented ridgeline/cave-mouth stamps.
pub fn generate_ore_deposits(
    seed: u64,
    bounds: &CellBounds,
    recipes: &[OreVeinRecipe],
) -> Result<Vec<OreDepositPlacement>, PopulationError> {
    bounds.validate()?;
    for recipe in recipes {
        recipe.validate()?;
    }
    let mut out = Vec::new();
    for z in bounds.min[2]..=bounds.max[2] {
        // Tracks which `[x, y]` cells this z-layer has already placed a
        // deposit for, so a later recipe can't silently steal a cell an
        // earlier one already claimed — see `OreVeinRecipe::noise_cutoff`'s
        // doc comment: "an earlier recipe in the list takes priority over
        // a later one where both would otherwise claim the same cell."
        // Without this, every clearing recipe pushed a placement for the
        // same cell, and the caller's deposit map (a plain `HashMap`
        // keyed by cell) kept whichever placement it inserted *last* —
        // i.e. the *last* recipe in the list, backwards from the
        // documented contract.
        let mut claimed = std::collections::HashSet::new();
        for (i, recipe) in recipes.iter().enumerate() {
            let layer_seed = salted_seed(seed, (i as u64) << 32 | z as u32 as u64);
            for y in bounds.min[1]..=bounds.max[1] {
                for x in bounds.min[0]..=bounds.max[0] {
                    if claimed.contains(&[x, y]) {
                        continue;
                    }
                    let n = fbm(
                        layer_seed,
                        x as f32 / recipe.scale,
                        y as f32 / recipe.scale,
                        recipe.octaves,
                    );
                    if n <= recipe.noise_cutoff {
                        continue;
                    }
                    let t =
                        ((n - recipe.noise_cutoff) / (1.0 - recipe.noise_cutoff)).clamp(0.0, 1.0);
                    let (lo, hi) = recipe.richness_range;
                    out.push(OreDepositPlacement {
                        cell: [x, y, z],
                        ore_id: recipe.ore_id,
                        richness: lo + (hi - lo) * t,
                    });
                    claimed.insert([x, y]);
                }
            }
        }
    }
    Ok(out)
}

/// A world-space rectangle (x, y) plus a fixed spawn height, in the same
/// world units `nexus_world`'s zone storage uses. `height` is a
/// placeholder z for the returned [`SpawnPlacement`]s — the caller is
/// expected to resample the real generated-terrain height at each
/// point's (x, y) (e.g. via the same recipe `terrain::TerrainRecipe`
/// used for this realm) rather than spawning everything on one flat
/// plane; this module has no terrain-sampling dependency of its own.
#[derive(Clone, Copy, Debug, Deserialize, PartialEq)]
pub struct AreaBounds {
    pub min_xy: [f32; 2],
    pub max_xy: [f32; 2],
    pub height: f32,
}

/// A generated realm's NPC spawn-table recipe (design doc §4: "pick
/// spawn points... and assign each an `EnemyDef`... weighted toward the
/// realm's intended difficulty tier"). This crate only knows tiers
/// (`u8`, the same field `EnemyDef::tier` uses) — mapping a tier to one
/// of the realm's actual `enemy_pool` ids is the caller's job (module
/// doc).
#[derive(Clone, Debug, Deserialize, PartialEq)]
pub struct SpawnTableRecipe {
    /// `(tier, weight)` pairs; weights need not sum to 1 (normalized
    /// internally). Must be non-empty with finite, non-negative weights
    /// and at least one weight > 0.
    pub tier_weights: Vec<(u8, f32)>,
    /// Spawn points are candidates on a regular grid of this cell size
    /// (world units) — one candidate per grid cell, thinned by
    /// `density` — not "N per zone" but "N per unit area", the same
    /// per-spatial-cell budget spirit as
    /// `combat-npc-encounter-system.md` §4's density cap.
    pub grid_cell_size: f32,
    /// Fraction of grid cells that get a spawn point, in `[0, 1]`.
    pub density: f32,
}

impl SpawnTableRecipe {
    fn validate(&self) -> Result<(), PopulationError> {
        if !(self.grid_cell_size.is_finite() && self.grid_cell_size > 0.0) {
            return Err(PopulationError::BadGridCellSize(self.grid_cell_size));
        }
        if !(self.density.is_finite() && (0.0..=1.0).contains(&self.density)) {
            return Err(PopulationError::BadDensity(self.density));
        }
        let total: f32 = self.tier_weights.iter().map(|(_, w)| *w).sum();
        let all_finite_nonneg = self
            .tier_weights
            .iter()
            .all(|(_, w)| w.is_finite() && *w >= 0.0);
        if self.tier_weights.is_empty() || !all_finite_nonneg || total <= 0.0 {
            return Err(PopulationError::BadTierWeights);
        }
        Ok(())
    }

    /// Picks the tier at cumulative weight fraction `t` (`0..1`),
    /// `tier_weights` order defining the cumulative order.
    fn tier_at(&self, t: f32) -> u8 {
        let total: f32 = self.tier_weights.iter().map(|(_, w)| *w).sum();
        let target = t.clamp(0.0, 1.0) * total;
        let mut acc = 0.0;
        for (tier, w) in &self.tier_weights {
            acc += w;
            if target <= acc {
                return *tier;
            }
        }
        self.tier_weights.last().unwrap().0
    }
}

/// One spot this pass decided should get an NPC, and at what tier.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct SpawnPlacement {
    pub pos: [f32; 3],
    pub tier: u8,
    /// A deterministic `0.0..=1.0` roll, independent of `tier`'s own
    /// roll, for the caller to pick *which* enemy at this tier spawns
    /// here — this crate never depends on `nexus_combat` and has no
    /// idea how many enemies share a tier (`ids_at_tier`, over there),
    /// so it can't make that pick itself. Same role `tier` plays for
    /// `nexus_server::RealmState::populate_npc_spawns`: an opaque,
    /// seed-deterministic value this crate hands over, resolved against
    /// real content one layer up.
    pub variant_roll: f32,
}

/// Deterministically picks NPC spawn points across `bounds` per
/// `recipe` (design doc §4). Same `seed`, `bounds` and `recipe` always
/// yields the same result. Each grid cell independently rolls presence
/// (against `density`) and, if present, a tier (against
/// `tier_weights`) and an in-cell jitter offset — unlike ore veins,
/// spawn points have no reason to cluster spatially, so this is plain
/// per-cell hashing (`nexus_world::noise::value_noise` sampled at
/// integer lattice points, which returns its underlying per-cell hash
/// with no interpolation) rather than `fbm`.
pub fn generate_spawn_points(
    seed: u64,
    bounds: &AreaBounds,
    recipe: &SpawnTableRecipe,
) -> Result<Vec<SpawnPlacement>, PopulationError> {
    recipe.validate()?;
    let mut out = Vec::new();
    let cols = ((bounds.max_xy[0] - bounds.min_xy[0]) / recipe.grid_cell_size).floor() as i64;
    let rows = ((bounds.max_xy[1] - bounds.min_xy[1]) / recipe.grid_cell_size).floor() as i64;
    for gy in 0..rows.max(0) {
        for gx in 0..cols.max(0) {
            let presence = value_noise(seed, gx as f32, gy as f32) * 0.5 + 0.5;
            if presence > recipe.density {
                continue;
            }
            let tier_roll = value_noise(seed.wrapping_add(1), gx as f32, gy as f32) * 0.5 + 0.5;
            let jitter_x = value_noise(seed.wrapping_add(2), gx as f32, gy as f32) * 0.5 + 0.5;
            let jitter_y = value_noise(seed.wrapping_add(3), gx as f32, gy as f32) * 0.5 + 0.5;
            let variant_roll = value_noise(seed.wrapping_add(4), gx as f32, gy as f32) * 0.5 + 0.5;
            let x = bounds.min_xy[0] + (gx as f32 + jitter_x) * recipe.grid_cell_size;
            let y = bounds.min_xy[1] + (gy as f32 + jitter_y) * recipe.grid_cell_size;
            out.push(SpawnPlacement {
                pos: [x, y, bounds.height],
                tier: recipe.tier_at(tier_roll),
                variant_roll,
            });
        }
    }
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn bounds() -> CellBounds {
        CellBounds {
            min: [0, 0, 0],
            max: [15, 15, 0],
        }
    }

    fn iron_recipe() -> OreVeinRecipe {
        OreVeinRecipe {
            ore_id: 2,
            scale: 6.0,
            octaves: 3,
            noise_cutoff: 0.2,
            richness_range: (0.5, 2.0),
        }
    }

    #[test]
    fn same_seed_and_recipe_is_deterministic() {
        let a = generate_ore_deposits(42, &bounds(), &[iron_recipe()]).unwrap();
        let b = generate_ore_deposits(42, &bounds(), &[iron_recipe()]).unwrap();
        assert_eq!(a, b);
    }

    #[test]
    fn a_different_seed_changes_which_cells_carry_a_vein() {
        let a = generate_ore_deposits(1, &bounds(), &[iron_recipe()]).unwrap();
        let b = generate_ore_deposits(2, &bounds(), &[iron_recipe()]).unwrap();
        assert_ne!(a, b);
    }

    #[test]
    fn veins_are_sparse_not_every_cell_and_all_in_bounds() {
        let deposits = generate_ore_deposits(7, &bounds(), &[iron_recipe()]).unwrap();
        let total_cells = 16 * 16;
        assert!(!deposits.is_empty(), "expected at least one vein cell");
        assert!(
            deposits.len() < total_cells,
            "a rare vein shouldn't cover every cell"
        );
        for d in &deposits {
            assert!((0..=15).contains(&d.cell[0]));
            assert!((0..=15).contains(&d.cell[1]));
            assert_eq!(d.cell[2], 0);
            assert_eq!(d.ore_id, 2);
            assert!((0.5..=2.0).contains(&d.richness));
        }
    }

    #[test]
    fn two_recipes_give_the_earlier_one_priority_on_overlap() {
        // Two recipes with identical scale/cutoff would collide on
        // every vein cell if they weren't seed-salted per recipe
        // position; confirm the two recipes don't just produce
        // identical cell sets (i.e. the salting actually varies them).
        let gold = OreVeinRecipe {
            ore_id: 9,
            ..iron_recipe()
        };
        let iron_only = generate_ore_deposits(7, &bounds(), &[iron_recipe()]).unwrap();
        let both = generate_ore_deposits(7, &bounds(), &[iron_recipe(), gold]).unwrap();
        // Every cell iron claimed on its own, it still claims first here.
        let both_iron_cells: std::collections::HashSet<_> = both
            .iter()
            .filter(|d| d.ore_id == 2)
            .map(|d| d.cell)
            .collect();
        for d in &iron_only {
            assert!(both_iron_cells.contains(&d.cell));
        }
        // And gold picks up at least one different cell than iron did,
        // proving the two recipes aren't sampling identical fields.
        let gold_cells: std::collections::HashSet<_> = both
            .iter()
            .filter(|d| d.ore_id == 9)
            .map(|d| d.cell)
            .collect();
        assert!(gold_cells.difference(&both_iron_cells).next().is_some());
    }

    #[test]
    fn no_two_placements_share_a_cell_in_the_same_z_layer() {
        // Regression: `generate_ore_deposits` used to emit one placement
        // per *recipe* that cleared a cell's cutoff, with no per-cell
        // dedup at all — so a broad, common recipe and a narrow, rare
        // one could both place at the same cell. The caller's deposit
        // map (`ClaimStore::register_deposit`, a plain `HashMap::insert`)
        // then kept whichever placement came *last* in the returned
        // list, which is the *last* recipe, the opposite of what
        // `OreVeinRecipe::noise_cutoff`'s doc comment promises ("an
        // earlier recipe in the list takes priority"). Assert the
        // invariant directly: the returned placements are already
        // one-per-cell, so any caller just inserting them in order gets
        // the documented priority for free.
        let rare = OreVeinRecipe {
            ore_id: 9,
            scale: 6.0,
            octaves: 3,
            noise_cutoff: 0.2,
            richness_range: (0.5, 2.0),
        };
        let common = OreVeinRecipe {
            // Deliberately clears on almost every cell, so without the
            // fix it would steal cells `rare` already claimed.
            noise_cutoff: -0.9,
            ..iron_recipe()
        };
        let placements =
            generate_ore_deposits(7, &bounds(), &[rare.clone(), common.clone()]).unwrap();
        let mut seen = std::collections::HashSet::new();
        for p in &placements {
            assert!(
                seen.insert(p.cell),
                "cell {:?} was placed more than once",
                p.cell
            );
        }
        // And the earlier (rare) recipe must have actually kept at least
        // one of its cells rather than losing all of them to the common
        // recipe that follows it in the list.
        assert!(placements.iter().any(|p| p.ore_id == rare.ore_id));
    }

    #[test]
    fn empty_bounds_region_at_a_single_cell_is_handled() {
        let single = CellBounds {
            min: [3, 3, 0],
            max: [3, 3, 0],
        };
        // Must not panic; result is whatever that one cell rolls.
        let _ = generate_ore_deposits(1, &single, &[iron_recipe()]).unwrap();
    }

    #[test]
    fn inverted_bounds_are_rejected() {
        let bad = CellBounds {
            min: [5, 0, 0],
            max: [0, 10, 0],
        };
        assert_eq!(
            generate_ore_deposits(1, &bad, &[iron_recipe()]),
            Err(PopulationError::BadBounds(bad.min, bad.max))
        );
    }

    #[test]
    fn bad_recipe_fields_are_rejected() {
        let mut bad_scale = iron_recipe();
        bad_scale.scale = 0.0;
        assert_eq!(
            generate_ore_deposits(1, &bounds(), &[bad_scale]),
            Err(PopulationError::BadScale(0.0))
        );

        let mut bad_cutoff = iron_recipe();
        bad_cutoff.noise_cutoff = 2.0;
        assert_eq!(
            generate_ore_deposits(1, &bounds(), &[bad_cutoff]),
            Err(PopulationError::BadCutoff(2.0))
        );

        let mut bad_range = iron_recipe();
        bad_range.richness_range = (2.0, 1.0);
        assert_eq!(
            generate_ore_deposits(1, &bounds(), &[bad_range]),
            Err(PopulationError::BadRichnessRange((2.0, 1.0)))
        );
    }

    fn area() -> AreaBounds {
        AreaBounds {
            min_xy: [0.0, 0.0],
            max_xy: [1000.0, 1000.0],
            height: 50.0,
        }
    }

    fn goblin_camp() -> SpawnTableRecipe {
        SpawnTableRecipe {
            tier_weights: vec![(1, 3.0), (2, 1.0)],
            grid_cell_size: 40.0,
            density: 0.15,
        }
    }

    #[test]
    fn spawn_points_are_deterministic_and_in_bounds() {
        let a = generate_spawn_points(11, &area(), &goblin_camp()).unwrap();
        let b = generate_spawn_points(11, &area(), &goblin_camp()).unwrap();
        assert_eq!(a, b);
        assert!(!a.is_empty());
        for s in &a {
            assert!((area().min_xy[0]..=area().max_xy[0]).contains(&s.pos[0]));
            assert!((area().min_xy[1]..=area().max_xy[1]).contains(&s.pos[1]));
            assert_eq!(s.pos[2], area().height);
            assert!(s.tier == 1 || s.tier == 2);
        }
    }

    #[test]
    fn higher_density_spawns_more_points() {
        let sparse = SpawnTableRecipe {
            density: 0.05,
            ..goblin_camp()
        };
        let dense = SpawnTableRecipe {
            density: 0.9,
            ..goblin_camp()
        };
        let a = generate_spawn_points(11, &area(), &sparse).unwrap();
        let b = generate_spawn_points(11, &area(), &dense).unwrap();
        assert!(b.len() > a.len());
    }

    #[test]
    fn tier_weights_are_respected_over_many_grid_cells() {
        // 3:1 weighting toward tier 1 over a large enough sample.
        let big_area = AreaBounds {
            min_xy: [0.0, 0.0],
            max_xy: [4000.0, 4000.0],
            height: 0.0,
        };
        let dense = SpawnTableRecipe {
            density: 1.0,
            ..goblin_camp()
        };
        let points = generate_spawn_points(3, &big_area, &dense).unwrap();
        let tier1 = points.iter().filter(|p| p.tier == 1).count();
        let tier2 = points.iter().filter(|p| p.tier == 2).count();
        assert!(tier1 > 0 && tier2 > 0, "expected both tiers to appear");
        let ratio = tier1 as f32 / tier2 as f32;
        // 3.0 is exact over infinite samples; allow generous slack.
        assert!((1.5..6.0).contains(&ratio), "ratio was {ratio}");
    }

    #[test]
    fn bad_spawn_recipe_fields_are_rejected() {
        let mut bad_grid = goblin_camp();
        bad_grid.grid_cell_size = -1.0;
        assert_eq!(
            generate_spawn_points(1, &area(), &bad_grid),
            Err(PopulationError::BadGridCellSize(-1.0))
        );

        let mut bad_density = goblin_camp();
        bad_density.density = 1.5;
        assert_eq!(
            generate_spawn_points(1, &area(), &bad_density),
            Err(PopulationError::BadDensity(1.5))
        );

        let empty_weights = SpawnTableRecipe {
            tier_weights: vec![],
            ..goblin_camp()
        };
        assert_eq!(
            generate_spawn_points(1, &area(), &empty_weights),
            Err(PopulationError::BadTierWeights)
        );

        let all_zero_weights = SpawnTableRecipe {
            tier_weights: vec![(1, 0.0), (2, 0.0)],
            ..goblin_camp()
        };
        assert_eq!(
            generate_spawn_points(1, &area(), &all_zero_weights),
            Err(PopulationError::BadTierWeights)
        );
    }
}
