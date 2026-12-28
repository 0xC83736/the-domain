//! Itemization & rarity-rolling (`economy-system.md` §4): picking an
//! item's rarity tier, and which of this crate's pre-authored
//! `WeaponModDef`/`ArmorModDef` rows fill its RNG affix slots. Both
//! `common.rs` and the weapon/armor modules have pointed at this as
//! "`nexus_economy`'s unbuilt job" since ADR-021; it landed here
//! instead. `nexus_economy`'s own module doc is explicit that it stays
//! dependency-free (no `nexus_ecs`, no `nexus_net`, no `nexus_world`),
//! and the thing being rolled — `ItemRarityTier`, `WeaponModDef`,
//! `ArmorModDef` — is already owned by this crate, so rather than
//! either crate depending on the other, the roll lives next to the data
//! it rolls over: the same choice `nexus_worldgen::population` made,
//! putting its selection algorithms next to nothing but opaque ids.
//!
//! **What this does:** given a tier-weight table and this crate's own
//! mod catalog, deterministically answers "what tier, and which mods,
//! would this roll produce" — same seed-in, same-result-out contract
//! `nexus_worldgen`'s generation functions already use, via a
//! self-contained splitmix64-style hash rather than a `rand` crate
//! dependency (this crate still depends on nothing but
//! `serde`/`thiserror`).
//!
//! **What this doesn't do:** decide which real item drops, or at what
//! rate — that's content (`economy-system.md` §4's own loot-table
//! entries), not this crate's job to author. `nexus_inventory::ItemStackRef`
//! can carry a rolled result now (`RolledItem`, PR #73) and
//! `nexus_server`'s `spawn_rolled_weapon_item`/`spawn_rolled_armor_item`
//! call through to this module and attach the result; `nexus_server`'s
//! `loot` module now resolves a kill's `loot_table_id` against installed
//! loot-table content and calls those on a hit, so a real kill can drop a
//! real rolled item — the content catalog itself (which enemy's table
//! drops which item, at what tier weights) is still empty until
//! authored, same "content, not engineering" split as the empty enemy/
//! skill/quest tables. A chest can resolve the same way now too
//! (`nexus_server::chest`, reusing the same `loot` content and roll
//! functions a kill does) — the content catalog is the shared gap for
//! both, not an engineering one left over on the chest side.
//!
//! **Relics are structurally excluded**, not just a tier that happens
//! to never get picked: `economy-system.md` §4 is explicit that a Relic
//! is "a fixed, hand-authored kit... no RNG affixes." Every function
//! here refuses an [`ItemRarityTier::Relic`] input with
//! [`ItemizationError::RelicCannotBeRolled`] rather than silently
//! treating it as a valid tier with zero affixes, which would look like
//! a successful roll rather than a caller asking for the one tier this
//! system is not allowed to produce.

use crate::common::ItemRarityTier;
use crate::{ArmorModDef, WeaponModDef};

#[derive(Debug, PartialEq, Eq, thiserror::Error)]
pub enum ItemizationError {
    #[error("Relics are hand-authored, not rolled — they can't appear in a tier-weight table or be asked for by this module")]
    RelicCannotBeRolled,
    #[error("tier_weights must be non-empty with finite, non-negative weights and no zero total")]
    BadTierWeights,
    #[error("tier {tier:?} needs {needed} distinct mod(s) for slot {slot:?}, but only {available} candidate(s) of that tier fit that slot")]
    NotEnoughCandidates {
        tier: ItemRarityTier,
        slot: crate::ModSlotType,
        needed: usize,
        available: usize,
    },
}

/// Weighted odds across Common..Legendary for rolling an item's rarity
/// tier (`economy-system.md` §4's six-tier table minus Relic — see the
/// module doc). Weights need not sum to 1; they're normalized
/// internally, the same convention `nexus_worldgen::SpawnTableRecipe`
/// uses for its own tier weights.
#[derive(Clone, Debug, PartialEq, serde::Deserialize)]
#[serde(try_from = "Vec<(ItemRarityTier, f32)>")]
pub struct TierWeights(Vec<(ItemRarityTier, f32)>);

impl TryFrom<Vec<(ItemRarityTier, f32)>> for TierWeights {
    type Error = ItemizationError;

    /// Lets content JSON deserialize straight into a validated
    /// `TierWeights` (`#[serde(try_from = ...)]` above) — `TierWeights::new`'s
    /// own validation runs on every value loaded from a worldgen file, the
    /// same discipline `OreTable::build`/`LootTable::build` already apply
    /// to their own content at load time, rather than trusting JSON to
    /// already be valid.
    fn try_from(weights: Vec<(ItemRarityTier, f32)>) -> Result<Self, Self::Error> {
        Self::new(weights)
    }
}

impl TierWeights {
    pub fn new(weights: Vec<(ItemRarityTier, f32)>) -> Result<Self, ItemizationError> {
        if weights.iter().any(|(t, _)| *t == ItemRarityTier::Relic) {
            return Err(ItemizationError::RelicCannotBeRolled);
        }
        let total: f32 = weights.iter().map(|(_, w)| *w).sum();
        let all_finite_nonneg = weights.iter().all(|(_, w)| w.is_finite() && *w >= 0.0);
        if weights.is_empty() || !all_finite_nonneg || total <= 0.0 {
            return Err(ItemizationError::BadTierWeights);
        }
        Ok(Self(weights))
    }

    /// Picks the tier at cumulative weight fraction `t` (`0..1`), this
    /// table's order defining the cumulative order — identical shape to
    /// `nexus_worldgen::SpawnTableRecipe::tier_at`.
    fn tier_at(&self, t: f32) -> ItemRarityTier {
        let total: f32 = self.0.iter().map(|(_, w)| *w).sum();
        let target = t.clamp(0.0, 1.0) * total;
        let mut acc = 0.0;
        for (tier, w) in &self.0 {
            acc += w;
            if target <= acc {
                return *tier;
            }
        }
        self.0.last().unwrap().0
    }
}

/// `economy-system.md` §4's affix-count table. Legendary's "+ one fixed
/// unique passive" is hand-authored content layered on top by the
/// caller, not an RNG affix — this returns only the rolled-affix count.
pub fn affix_count_for_tier(tier: ItemRarityTier) -> Result<usize, ItemizationError> {
    match tier {
        ItemRarityTier::Common => Ok(0),
        ItemRarityTier::Uncommon => Ok(1),
        ItemRarityTier::Rare => Ok(2),
        ItemRarityTier::Epic => Ok(3),
        ItemRarityTier::Legendary => Ok(4),
        ItemRarityTier::Relic => Err(ItemizationError::RelicCannotBeRolled),
    }
}

/// A small, dependency-free splitmix64-style hash — deterministic,
/// well-distributed, and good enough for "pick N of these" without
/// pulling in a `rand` crate, the same discipline `nexus_worldgen`
/// applies by hashing through `nexus_world::noise` instead (this crate
/// has no equivalent dependency to reuse, so it rolls its own).
fn hash_u64(mut x: u64) -> u64 {
    x = x.wrapping_add(0x9E37_79B9_7F4A_7C15);
    let mut z = x;
    z = (z ^ (z >> 30)).wrapping_mul(0xBF58_476D_1CE4_E5B9);
    z = (z ^ (z >> 27)).wrapping_mul(0x94D0_49BB_1331_11EB);
    z ^ (z >> 31)
}

/// Deterministic float in `[0, 1)` from a `(seed, salt)` pair.
fn roll_unit(seed: u64, salt: u64) -> f32 {
    let h = hash_u64(seed ^ salt.wrapping_mul(0x9E37_79B9_7F4A_7C15));
    (h >> 11) as f32 / (1u64 << 53) as f32
}

/// Rolls a rarity tier for `seed` against `weights`. Same `seed` and
/// `weights` always yields the same tier.
pub fn roll_tier(seed: u64, weights: &TierWeights) -> ItemRarityTier {
    weights.tier_at(roll_unit(seed, 0))
}

/// Deterministically picks `count` distinct indices out of `0..len`,
/// ordering candidates by their individual roll rather than drawing
/// with a mutable running RNG state — makes the result trivially
/// reproducible and independent of iteration order.
fn pick_distinct(seed: u64, salt: u64, len: usize, count: usize) -> Vec<usize> {
    let mut indices: Vec<usize> = (0..len).collect();
    indices.sort_by(|a, b| {
        let ra = roll_unit(
            seed,
            salt ^ (*a as u64 + 1).wrapping_mul(0xD6E8_FEB8_6659_FD93),
        );
        let rb = roll_unit(
            seed,
            salt ^ (*b as u64 + 1).wrapping_mul(0xD6E8_FEB8_6659_FD93),
        );
        ra.partial_cmp(&rb).unwrap()
    });
    indices.truncate(count);
    indices
}

/// Rolls `tier`'s affixes for `slot_type` out of `candidates` —
/// `WeaponModDef`s already authored at that tier and compatible with
/// that slot. Refuses an `ItemRarityTier::Relic` request (see module
/// doc) and refuses when the catalog doesn't have enough distinct
/// candidates to fill the tier's affix count.
pub fn roll_weapon_mods(
    seed: u64,
    tier: ItemRarityTier,
    slot_type: crate::ModSlotType,
    candidates: &[WeaponModDef],
) -> Result<Vec<&WeaponModDef>, ItemizationError> {
    let count = affix_count_for_tier(tier)?;
    let pool: Vec<&WeaponModDef> = candidates
        .iter()
        .filter(|m| m.tier == tier && m.slot_type == slot_type)
        .collect();
    if pool.len() < count {
        return Err(ItemizationError::NotEnoughCandidates {
            tier,
            slot: slot_type,
            needed: count,
            available: pool.len(),
        });
    }
    let picked = pick_distinct(seed, 1, pool.len(), count);
    Ok(picked.into_iter().map(|i| pool[i]).collect())
}

/// `ArmorModDef` sibling of [`roll_weapon_mods`] — identical contract.
pub fn roll_armor_mods(
    seed: u64,
    tier: ItemRarityTier,
    slot_type: crate::ModSlotType,
    candidates: &[ArmorModDef],
) -> Result<Vec<&ArmorModDef>, ItemizationError> {
    let count = affix_count_for_tier(tier)?;
    let pool: Vec<&ArmorModDef> = candidates
        .iter()
        .filter(|m| m.tier == tier && m.slot_type == slot_type)
        .collect();
    if pool.len() < count {
        return Err(ItemizationError::NotEnoughCandidates {
            tier,
            slot: slot_type,
            needed: count,
            available: pool.len(),
        });
    }
    let picked = pick_distinct(seed, 2, pool.len(), count);
    Ok(picked.into_iter().map(|i| pool[i]).collect())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{ModSlotType, Modifier, WeaponClass, WeaponStatField};

    fn weights() -> TierWeights {
        TierWeights::new(vec![
            (ItemRarityTier::Common, 60.0),
            (ItemRarityTier::Uncommon, 25.0),
            (ItemRarityTier::Rare, 10.0),
            (ItemRarityTier::Epic, 4.0),
            (ItemRarityTier::Legendary, 1.0),
        ])
        .unwrap()
    }

    #[test]
    fn a_relic_weight_is_refused_at_construction() {
        let err = TierWeights::new(vec![(ItemRarityTier::Relic, 1.0)]).unwrap_err();
        assert_eq!(err, ItemizationError::RelicCannotBeRolled);
    }

    #[test]
    fn empty_or_all_zero_weights_are_refused() {
        assert_eq!(
            TierWeights::new(vec![]).unwrap_err(),
            ItemizationError::BadTierWeights
        );
        assert_eq!(
            TierWeights::new(vec![(ItemRarityTier::Common, 0.0)]).unwrap_err(),
            ItemizationError::BadTierWeights
        );
    }

    #[test]
    fn rolling_a_tier_is_deterministic_for_the_same_seed() {
        let w = weights();
        let a = roll_tier(777, &w);
        let b = roll_tier(777, &w);
        assert_eq!(a, b);
    }

    #[test]
    fn different_seeds_produce_a_spread_across_tiers_matching_the_weights() {
        let w = weights();
        let mut counts = std::collections::HashMap::new();
        for seed in 0..4000u64 {
            *counts.entry(roll_tier(seed, &w)).or_insert(0u32) += 1;
        }
        // Common (60/100 share) should dominate, Legendary (1/100) should
        // be rare but not absent across 4000 independent seeds.
        assert!(*counts.get(&ItemRarityTier::Common).unwrap() > 2000);
        assert!(*counts.get(&ItemRarityTier::Legendary).unwrap_or(&0) > 0);
        assert!(*counts.get(&ItemRarityTier::Legendary).unwrap_or(&0) < 200);
    }

    #[test]
    fn affix_counts_match_the_design_doc_table() {
        assert_eq!(affix_count_for_tier(ItemRarityTier::Common).unwrap(), 0);
        assert_eq!(affix_count_for_tier(ItemRarityTier::Uncommon).unwrap(), 1);
        assert_eq!(affix_count_for_tier(ItemRarityTier::Rare).unwrap(), 2);
        assert_eq!(affix_count_for_tier(ItemRarityTier::Epic).unwrap(), 3);
        assert_eq!(affix_count_for_tier(ItemRarityTier::Legendary).unwrap(), 4);
        assert_eq!(
            affix_count_for_tier(ItemRarityTier::Relic).unwrap_err(),
            ItemizationError::RelicCannotBeRolled
        );
    }

    fn barrel_mod(mod_id: u32, tier: ItemRarityTier) -> WeaponModDef {
        WeaponModDef {
            mod_id,
            slot_type: ModSlotType::Barrel,
            compatible_classes: vec![WeaponClass::RangedFirearm],
            stat_deltas: vec![(WeaponStatField::Range, Modifier::Flat(100.0))],
            tier,
        }
    }

    #[test]
    fn rolling_weapon_mods_picks_the_right_count_and_tier_and_slot() {
        let candidates = vec![
            barrel_mod(1, ItemRarityTier::Rare),
            barrel_mod(2, ItemRarityTier::Rare),
            barrel_mod(3, ItemRarityTier::Rare),
            barrel_mod(4, ItemRarityTier::Common), // wrong tier
            WeaponModDef {
                mod_id: 5,
                slot_type: ModSlotType::Magazine, // wrong slot
                compatible_classes: vec![WeaponClass::RangedFirearm],
                stat_deltas: vec![],
                tier: ItemRarityTier::Rare,
            },
        ];
        let rolled =
            roll_weapon_mods(555, ItemRarityTier::Rare, ModSlotType::Barrel, &candidates).unwrap();
        assert_eq!(rolled.len(), 2); // Rare = 2 affixes
        let ids: std::collections::HashSet<u32> = rolled.iter().map(|m| m.mod_id).collect();
        assert_eq!(ids.len(), 2); // distinct
        for m in &rolled {
            assert_eq!(m.tier, ItemRarityTier::Rare);
            assert_eq!(m.slot_type, ModSlotType::Barrel);
        }
    }

    #[test]
    fn rolling_weapon_mods_is_deterministic_for_the_same_seed() {
        let candidates = vec![
            barrel_mod(1, ItemRarityTier::Epic),
            barrel_mod(2, ItemRarityTier::Epic),
            barrel_mod(3, ItemRarityTier::Epic),
            barrel_mod(4, ItemRarityTier::Epic),
        ];
        let a = roll_weapon_mods(42, ItemRarityTier::Epic, ModSlotType::Barrel, &candidates)
            .unwrap()
            .iter()
            .map(|m| m.mod_id)
            .collect::<Vec<_>>();
        let b = roll_weapon_mods(42, ItemRarityTier::Epic, ModSlotType::Barrel, &candidates)
            .unwrap()
            .iter()
            .map(|m| m.mod_id)
            .collect::<Vec<_>>();
        assert_eq!(a, b);
    }

    #[test]
    fn rolling_weapon_mods_refuses_an_undersized_pool() {
        let candidates = vec![barrel_mod(1, ItemRarityTier::Legendary)]; // needs 4, has 1
        let err = roll_weapon_mods(
            1,
            ItemRarityTier::Legendary,
            ModSlotType::Barrel,
            &candidates,
        )
        .unwrap_err();
        assert_eq!(
            err,
            ItemizationError::NotEnoughCandidates {
                tier: ItemRarityTier::Legendary,
                slot: ModSlotType::Barrel,
                needed: 4,
                available: 1,
            }
        );
    }

    #[test]
    fn rolling_weapon_mods_refuses_a_relic_request() {
        let candidates = vec![barrel_mod(1, ItemRarityTier::Rare)];
        let err = roll_weapon_mods(1, ItemRarityTier::Relic, ModSlotType::Barrel, &candidates)
            .unwrap_err();
        assert_eq!(err, ItemizationError::RelicCannotBeRolled);
    }

    fn plating_mod(mod_id: u32, tier: ItemRarityTier) -> ArmorModDef {
        ArmorModDef {
            mod_id,
            slot_type: ModSlotType::Plating,
            compatible_weight_classes: vec![crate::ArmorWeightClass::Heavy],
            stat_deltas: vec![(
                crate::ArmorStatField::PhysicalResistBlunt,
                Modifier::Flat(0.05),
            )],
            tier,
        }
    }

    #[test]
    fn rolling_armor_mods_mirrors_the_weapon_side() {
        let candidates = vec![
            plating_mod(10, ItemRarityTier::Uncommon),
            plating_mod(11, ItemRarityTier::Uncommon),
        ];
        let rolled = roll_armor_mods(
            9,
            ItemRarityTier::Uncommon,
            ModSlotType::Plating,
            &candidates,
        )
        .unwrap();
        assert_eq!(rolled.len(), 1); // Uncommon = 1 affix
        assert_eq!(rolled[0].tier, ItemRarityTier::Uncommon);
    }

    #[test]
    fn weapon_and_armor_rolls_for_the_same_seed_are_independent() {
        // Different salts (1 vs 2) in roll_weapon_mods/roll_armor_mods
        // mean the two selections don't accidentally mirror each other
        // just because they share a seed.
        let weapon_candidates = vec![
            barrel_mod(1, ItemRarityTier::Rare),
            barrel_mod(2, ItemRarityTier::Rare),
            barrel_mod(3, ItemRarityTier::Rare),
        ];
        let armor_candidates = vec![
            plating_mod(1, ItemRarityTier::Rare),
            plating_mod(2, ItemRarityTier::Rare),
            plating_mod(3, ItemRarityTier::Rare),
        ];
        let w = roll_weapon_mods(
            123,
            ItemRarityTier::Rare,
            ModSlotType::Barrel,
            &weapon_candidates,
        )
        .unwrap()
        .iter()
        .map(|m| m.mod_id)
        .collect::<Vec<_>>();
        let a = roll_armor_mods(
            123,
            ItemRarityTier::Rare,
            ModSlotType::Plating,
            &armor_candidates,
        )
        .unwrap()
        .iter()
        .map(|m| m.mod_id)
        .collect::<Vec<_>>();
        // Not asserting they must differ (small pool, could coincide) —
        // just that both independently produce a valid, correctly-sized
        // result from the shared seed.
        assert_eq!(w.len(), 2);
        assert_eq!(a.len(), 2);
    }
}
