//! Types shared verbatim between the weapon and armor sides — both design
//! docs describe the identical `ModSlot { slot_id, slot_type, required }`
//! schema and the same two universal slots (`Material`, `Charm`), so this
//! crate defines one `ModSlotType` enum rather than two near-duplicates
//! (weapon-system.md §3.1, armor-equipment-system.md §4.1).

use serde::{Deserialize, Serialize};

/// Flavor/cosmetic only, shared by weapons and armor — never a
/// mechanical gate (both docs are explicit about this).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum EraTag {
    Ancient,
    Medieval,
    Industrial,
    Modern,
    NearFuture,
    FarFuture,
    Arcane,
}

/// Every mod slot type across both weapons and armor. Carrying all of
/// them in one enum (rather than a `WeaponModSlotType`/`ArmorModSlotType`
/// pair) mirrors the docs' own framing that `Material`/`Charm` are "the
/// same universal slot" on both sides — one schema, not two schemas that
/// happen to share two variant names.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum ModSlotType {
    // Firearm / energy weapons
    Barrel,
    Sight,
    Underbarrel,
    Magazine,
    Stock,
    Muzzle,
    // Melee weapons
    BladeOrHead,
    Guard,
    Grip,
    Pommel,
    // Magic weapons
    FocusCore,
    Binding,
    Inlay,
    Catalyst,
    // Heavy / plate / exo armor
    Plating,
    Joint,
    Visor,
    PowerCell,
    // Light / cloth / leather armor
    Weave,
    Trim,
    Clasp,
    // Tactical / modern-future armor
    PlateInsert,
    Rig,
    Optic,
    Filter,
    // Magic / arcane armor
    Ward,
    Sigil,
    Lining,
    // Universal — every weapon and every armor piece has these two.
    Material,
    Charm,
}

/// One slot a `WeaponDef`/`ArmorDef` exposes. `required` records that
/// some slots ship filled and can't be emptied (a sword's blade); this
/// crate has no equip/unequip state to enforce that against yet (see
/// ADR-021), so the field is carried through for data fidelity without
/// being checked anywhere in this crate.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct ModSlot {
    pub slot_id: u32,
    pub slot_type: ModSlotType,
    pub required: bool,
}

/// The same six-tier table the UI/design-system page and the economy
/// doc's item rarity model both specify. Rolling an item onto this table
/// (the "`StatAffixComponent` + `RarityComponent` rolling algorithm" both
/// docs reference) is built in [`crate::itemization`], in this crate
/// rather than `nexus_economy` (see that module's doc for why) — this
/// type itself just carries the tier a mod was authored or rolled at.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash, Serialize, Deserialize)]
pub enum ItemRarityTier {
    Common,
    Uncommon,
    Rare,
    Epic,
    Legendary,
    Relic,
}

/// How one stat delta combines with a base value. Flat deltas from every
/// equipped mod sum first; the multiplicative deltas then apply as one
/// product on top — a deliberate, documented ordering choice (ADR-021),
/// since neither design doc specifies the combination order for "same
/// affix math as the economy doc," which doesn't exist yet to specify it
/// either.
#[derive(Clone, Copy, Debug, PartialEq, Serialize, Deserialize)]
pub enum Modifier {
    Flat(f32),
    Multiplicative(f32),
}

/// Folds a base value through every delta that targets it, flat first,
/// then multiplicative — the one combination rule every stat-resolution
/// function in this crate shares.
pub(crate) fn apply_modifiers(base: f32, modifiers: impl Iterator<Item = Modifier>) -> f32 {
    let mut flat_sum = 0.0;
    let mut mult_product = 1.0;
    for m in modifiers {
        match m {
            Modifier::Flat(v) => flat_sum += v,
            Modifier::Multiplicative(v) => mult_product *= v,
        }
    }
    (base + flat_sum) * mult_product
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn flat_deltas_sum_before_the_multiplicative_product_applies() {
        let result = apply_modifiers(
            10.0,
            vec![
                Modifier::Flat(5.0),
                Modifier::Multiplicative(2.0),
                Modifier::Flat(-1.0),
            ]
            .into_iter(),
        );
        // (10 + 5 - 1) * 2.0 = 28.0
        assert_eq!(result, 28.0);
    }

    #[test]
    fn no_modifiers_returns_the_base_value_unchanged() {
        assert_eq!(apply_modifiers(42.0, std::iter::empty()), 42.0);
    }
}
