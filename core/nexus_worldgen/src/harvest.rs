//! Generated-realm gathering content (`gathering-harvesting-system.md` §7):
//! picking which spots in a realm carry a harvestable flora node or a
//! harvestable creature, and which catalog entry each spot gets — a
//! *selection* algorithm over opaque ids, the same discipline
//! [`crate::population`] already established for ore veins and NPC spawn
//! points. This module does not know what a `node_id`/`creature_id`
//! actually means in game terms, and per this crate's `Cargo.toml` it
//! never will: `nexus_worldgen` has no dependency on `nexus_server`, the
//! crate that owns `ResourceNodeDef`/`CreatureDef` (parallel to how this
//! crate already has no dependency on `nexus_claims`/`nexus_combat` for
//! `OreDef`/`EnemyDef`).
//!
//! The caller — `nexus_server`'s realm-creation path, which already owns
//! the gathering catalog — is the one that turns a [`NodePlacement`]'s
//! `node_id` into a real `ResourceNodeDef` lookup and registers a
//! harvestable instance, and a [`CreatureSpawnPlacement`]'s `creature_id`
//! into a real `CreatureDef` lookup and spawns it — the same split
//! `population::OreDepositPlacement`/`SpawnPlacement` already draw
//! against `nexus_claims`/`nexus_combat`.
//!
//! Flora nodes reuse [`crate::population::generate_ore_deposits`]'s
//! vein-clustering shape (`gathering-harvesting-system.md`'s flora is
//! groves and clusters, not uniform scatter, the same reasoning
//! `mining-building-system.md` §5 gives for ore) but resolve a `node_id`
//! directly per recipe rather than a richness value — a harvest node is
//! present or it isn't, with no "poor vs. rich" axis to roll. Creature
//! spawns reuse [`crate::population::generate_spawn_points`]'s grid/density
//! shape, but — unlike NPC spawns, which resolve an opaque numeric `tier`
//! against `EnemyTable::ids_at_tier` — pick a `creature_id` directly by
//! weight, since a gathering catalog has no tier-organized lookup to
//! resolve against; the weighting happens here instead of in the caller.

use crate::{AreaBounds, CellBounds, PopulationError};
use nexus_world::noise::{fbm, value_noise};
use serde::Deserialize;

/// One flora-node placement recipe: which node, how common its clusters
/// are. Same fields as [`crate::population::OreVeinRecipe`] minus
/// `richness_range` — a harvest node has no richness axis.
#[derive(Clone, Debug, Deserialize, PartialEq)]
pub struct NodePlacementRecipe {
    pub node_id: String,
    /// Noise feature size, in cells — larger means broader, more
    /// contiguous clusters (same unit as [`OreVeinRecipe::scale`]).
    pub scale: f32,
    /// fBm octave count (see `nexus_world::noise::fbm`).
    pub octaves: u32,
    /// A cell carries this node where its noise sample (roughly `[-1,
    /// 1]`) exceeds this cutoff — higher is rarer. Recipes are tried in
    /// list order per cell; the first whose cutoff is cleared wins, same
    /// priority rule as `OreVeinRecipe::noise_cutoff`'s own doc comment.
    pub noise_cutoff: f32,
}

impl NodePlacementRecipe {
    fn validate(&self) -> Result<(), PopulationError> {
        if !(self.scale.is_finite() && self.scale > 0.0) {
            return Err(PopulationError::BadScale(self.scale));
        }
        if !(self.noise_cutoff.is_finite() && (-1.0..=1.0).contains(&self.noise_cutoff)) {
            return Err(PopulationError::BadCutoff(self.noise_cutoff));
        }
        Ok(())
    }
}

/// One cell this pass decided should carry a harvestable flora node.
#[derive(Clone, Debug, PartialEq)]
pub struct NodePlacement {
    pub cell: [i32; 3],
    pub node_id: String,
}

/// A distinct seed salt per node recipe (by its position in the list),
/// same construction as `population::salted_seed` — reimplemented rather
/// than shared across a private fn boundary, same small-reimplementation
/// precedent `nexus_server::loot::hash_u64`'s own doc comment names for
/// `nexus_equipment::itemization`'s hash.
fn salted_seed(seed: u64, salt: u64) -> u64 {
    seed ^ salt.wrapping_mul(0x9E37_79B9_7F4A_7C15)
}

/// Deterministically picks which cells in `bounds` carry a harvestable
/// flora node, and which, per `recipes` — the flora analogue of
/// [`crate::population::generate_ore_deposits`], same vein-clustering
/// construction, same one-placement-per-cell / earlier-recipe-wins
/// contract. Same `seed`, `bounds` and `recipes` always yields the same
/// result.
pub fn generate_node_placements(
    seed: u64,
    bounds: &CellBounds,
    recipes: &[NodePlacementRecipe],
) -> Result<Vec<NodePlacement>, PopulationError> {
    bounds.validate()?;
    for recipe in recipes {
        recipe.validate()?;
    }
    let mut out = Vec::new();
    for z in bounds.min[2]..=bounds.max[2] {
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
                    out.push(NodePlacement {
                        cell: [x, y, z],
                        node_id: recipe.node_id.clone(),
                    });
                    claimed.insert([x, y]);
                }
            }
        }
    }
    Ok(out)
}

/// A generated realm's creature-spawn recipe
/// (`gathering-harvesting-system.md` §4): which creatures, how dense,
/// weighted directly over catalog ids rather than an opaque numeric tier
/// — a gathering catalog has no tier-organized lookup for the caller to
/// resolve against the way `EnemyTable::ids_at_tier` does for NPCs, so
/// this recipe picks the final `creature_id` itself.
#[derive(Clone, Debug, Deserialize, PartialEq)]
pub struct CreatureSpawnRecipe {
    /// `(creature_id, weight)` pairs; weights need not sum to 1
    /// (normalized internally). Must be non-empty with finite,
    /// non-negative weights and at least one weight > 0.
    pub creature_weights: Vec<(String, f32)>,
    /// Same per-unit-area grid/density shape as
    /// [`crate::population::SpawnTableRecipe`].
    pub grid_cell_size: f32,
    pub density: f32,
}

impl CreatureSpawnRecipe {
    fn validate(&self) -> Result<(), PopulationError> {
        if !(self.grid_cell_size.is_finite() && self.grid_cell_size > 0.0) {
            return Err(PopulationError::BadGridCellSize(self.grid_cell_size));
        }
        if !(self.density.is_finite() && (0.0..=1.0).contains(&self.density)) {
            return Err(PopulationError::BadDensity(self.density));
        }
        let total: f32 = self.creature_weights.iter().map(|(_, w)| *w).sum();
        let all_finite_nonneg = self
            .creature_weights
            .iter()
            .all(|(_, w)| w.is_finite() && *w >= 0.0);
        if self.creature_weights.is_empty() || !all_finite_nonneg || total <= 0.0 {
            return Err(PopulationError::BadTierWeights);
        }
        Ok(())
    }

    /// Picks the creature id at cumulative weight fraction `t` (`0..1`),
    /// `creature_weights` order defining the cumulative order — same
    /// construction as `SpawnTableRecipe::tier_at`.
    fn creature_at(&self, t: f32) -> &str {
        let total: f32 = self.creature_weights.iter().map(|(_, w)| *w).sum();
        let target = t.clamp(0.0, 1.0) * total;
        let mut acc = 0.0;
        for (id, w) in &self.creature_weights {
            acc += w;
            if target <= acc {
                return id;
            }
        }
        &self.creature_weights.last().unwrap().0
    }
}

/// One spot this pass decided should get a harvestable creature, and
/// which one.
#[derive(Clone, Debug, PartialEq)]
pub struct CreatureSpawnPlacement {
    pub pos: [f32; 3],
    pub creature_id: String,
}

/// Deterministically picks creature spawn points across `bounds` per
/// `recipe` — the gathering analogue of
/// [`crate::population::generate_spawn_points`], same per-cell
/// presence/selection construction (independent per-cell hashing, no
/// spatial clustering — a passive critter has no reason to vein-cluster
/// the way ore or flora does). Same `seed`, `bounds` and `recipe` always
/// yields the same result.
pub fn generate_creature_spawns(
    seed: u64,
    bounds: &AreaBounds,
    recipe: &CreatureSpawnRecipe,
) -> Result<Vec<CreatureSpawnPlacement>, PopulationError> {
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
            let pick_roll = value_noise(seed.wrapping_add(1), gx as f32, gy as f32) * 0.5 + 0.5;
            let jitter_x = value_noise(seed.wrapping_add(2), gx as f32, gy as f32) * 0.5 + 0.5;
            let jitter_y = value_noise(seed.wrapping_add(3), gx as f32, gy as f32) * 0.5 + 0.5;
            let x = bounds.min_xy[0] + (gx as f32 + jitter_x) * recipe.grid_cell_size;
            let y = bounds.min_xy[1] + (gy as f32 + jitter_y) * recipe.grid_cell_size;
            out.push(CreatureSpawnPlacement {
                pos: [x, y, bounds.height],
                creature_id: recipe.creature_at(pick_roll).to_string(),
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

    fn glowvine_recipe() -> NodePlacementRecipe {
        NodePlacementRecipe {
            node_id: "glowvine".to_string(),
            scale: 6.0,
            octaves: 3,
            noise_cutoff: 0.2,
        }
    }

    #[test]
    fn same_seed_and_recipe_is_deterministic() {
        let a = generate_node_placements(42, &bounds(), &[glowvine_recipe()]).unwrap();
        let b = generate_node_placements(42, &bounds(), &[glowvine_recipe()]).unwrap();
        assert_eq!(a, b);
    }

    #[test]
    fn a_different_seed_changes_which_cells_carry_a_node() {
        let a = generate_node_placements(1, &bounds(), &[glowvine_recipe()]).unwrap();
        let b = generate_node_placements(2, &bounds(), &[glowvine_recipe()]).unwrap();
        assert_ne!(a, b);
    }

    #[test]
    fn nodes_are_sparse_not_every_cell_and_all_in_bounds() {
        let nodes = generate_node_placements(7, &bounds(), &[glowvine_recipe()]).unwrap();
        let total_cells = 16 * 16;
        assert!(!nodes.is_empty(), "expected at least one node cell");
        assert!(
            nodes.len() < total_cells,
            "a sparse node shouldn't cover every cell"
        );
        for n in &nodes {
            assert!((0..=15).contains(&n.cell[0]));
            assert!((0..=15).contains(&n.cell[1]));
            assert_eq!(n.cell[2], 0);
            assert_eq!(n.node_id, "glowvine");
        }
    }

    #[test]
    fn two_recipes_give_the_earlier_one_priority_on_overlap() {
        let skyberry = NodePlacementRecipe {
            node_id: "skyberry".to_string(),
            ..glowvine_recipe()
        };
        let glowvine_only = generate_node_placements(7, &bounds(), &[glowvine_recipe()]).unwrap();
        let both = generate_node_placements(7, &bounds(), &[glowvine_recipe(), skyberry]).unwrap();
        let both_glowvine_cells: std::collections::HashSet<_> = both
            .iter()
            .filter(|n| n.node_id == "glowvine")
            .map(|n| n.cell)
            .collect();
        for n in &glowvine_only {
            assert!(both_glowvine_cells.contains(&n.cell));
        }
        let skyberry_cells: std::collections::HashSet<_> = both
            .iter()
            .filter(|n| n.node_id == "skyberry")
            .map(|n| n.cell)
            .collect();
        assert!(skyberry_cells
            .difference(&both_glowvine_cells)
            .next()
            .is_some());
    }

    #[test]
    fn no_two_placements_share_a_cell_in_the_same_z_layer() {
        let rare = NodePlacementRecipe {
            node_id: "skyberry".to_string(),
            scale: 6.0,
            octaves: 3,
            noise_cutoff: 0.2,
        };
        let common = NodePlacementRecipe {
            node_id: "glowvine".to_string(),
            noise_cutoff: -0.9,
            ..glowvine_recipe()
        };
        let placements =
            generate_node_placements(7, &bounds(), &[rare.clone(), common.clone()]).unwrap();
        let mut seen = std::collections::HashSet::new();
        for p in &placements {
            assert!(
                seen.insert(p.cell),
                "cell {:?} was placed more than once",
                p.cell
            );
        }
        assert!(placements.iter().any(|p| p.node_id == rare.node_id));
    }

    #[test]
    fn bad_node_recipe_fields_are_rejected() {
        let mut bad_scale = glowvine_recipe();
        bad_scale.scale = 0.0;
        assert_eq!(
            generate_node_placements(1, &bounds(), &[bad_scale]),
            Err(PopulationError::BadScale(0.0))
        );

        let mut bad_cutoff = glowvine_recipe();
        bad_cutoff.noise_cutoff = 2.0;
        assert_eq!(
            generate_node_placements(1, &bounds(), &[bad_cutoff]),
            Err(PopulationError::BadCutoff(2.0))
        );
    }

    fn area() -> AreaBounds {
        AreaBounds {
            min_xy: [0.0, 0.0],
            max_xy: [1000.0, 1000.0],
            height: 50.0,
        }
    }

    fn driftling_grove() -> CreatureSpawnRecipe {
        CreatureSpawnRecipe {
            creature_weights: vec![("driftling".to_string(), 3.0), ("skyfox".to_string(), 1.0)],
            grid_cell_size: 40.0,
            density: 0.15,
        }
    }

    #[test]
    fn creature_spawns_are_deterministic_and_in_bounds() {
        let a = generate_creature_spawns(11, &area(), &driftling_grove()).unwrap();
        let b = generate_creature_spawns(11, &area(), &driftling_grove()).unwrap();
        assert_eq!(a, b);
        assert!(!a.is_empty());
        for s in &a {
            assert!((area().min_xy[0]..=area().max_xy[0]).contains(&s.pos[0]));
            assert!((area().min_xy[1]..=area().max_xy[1]).contains(&s.pos[1]));
            assert_eq!(s.pos[2], area().height);
            assert!(s.creature_id == "driftling" || s.creature_id == "skyfox");
        }
    }

    #[test]
    fn higher_density_spawns_more_creatures() {
        let sparse = CreatureSpawnRecipe {
            density: 0.05,
            ..driftling_grove()
        };
        let dense = CreatureSpawnRecipe {
            density: 0.9,
            ..driftling_grove()
        };
        let a = generate_creature_spawns(11, &area(), &sparse).unwrap();
        let b = generate_creature_spawns(11, &area(), &dense).unwrap();
        assert!(b.len() > a.len());
    }

    #[test]
    fn creature_weights_are_respected_over_many_grid_cells() {
        let big_area = AreaBounds {
            min_xy: [0.0, 0.0],
            max_xy: [4000.0, 4000.0],
            height: 0.0,
        };
        let dense = CreatureSpawnRecipe {
            density: 1.0,
            ..driftling_grove()
        };
        let points = generate_creature_spawns(3, &big_area, &dense).unwrap();
        let driftlings = points
            .iter()
            .filter(|p| p.creature_id == "driftling")
            .count();
        let skyfoxes = points.iter().filter(|p| p.creature_id == "skyfox").count();
        assert!(
            driftlings > 0 && skyfoxes > 0,
            "expected both creatures to appear"
        );
        let ratio = driftlings as f32 / skyfoxes as f32;
        assert!((1.5..6.0).contains(&ratio), "ratio was {ratio}");
    }

    #[test]
    fn bad_creature_recipe_fields_are_rejected() {
        let mut bad_grid = driftling_grove();
        bad_grid.grid_cell_size = -1.0;
        assert_eq!(
            generate_creature_spawns(1, &area(), &bad_grid),
            Err(PopulationError::BadGridCellSize(-1.0))
        );

        let mut bad_density = driftling_grove();
        bad_density.density = 1.5;
        assert_eq!(
            generate_creature_spawns(1, &area(), &bad_density),
            Err(PopulationError::BadDensity(1.5))
        );

        let empty_weights = CreatureSpawnRecipe {
            creature_weights: vec![],
            ..driftling_grove()
        };
        assert_eq!(
            generate_creature_spawns(1, &area(), &empty_weights),
            Err(PopulationError::BadTierWeights)
        );

        let all_zero_weights = CreatureSpawnRecipe {
            creature_weights: vec![("driftling".to_string(), 0.0), ("skyfox".to_string(), 0.0)],
            ..driftling_grove()
        };
        assert_eq!(
            generate_creature_spawns(1, &area(), &all_zero_weights),
            Err(PopulationError::BadTierWeights)
        );
    }
}
