//! `nexus_equipment` — weapon & armor data tables and mod-stat
//! resolution (weapon-system.md, armor-equipment-system.md; ADR-021).
//!
//! A leaf content/mechanism crate, not a chokepoint: it validates
//! `WeaponDef`/`ArmorDef`/mod tables and folds a mod loadout's stat
//! deltas onto a base stat block, both as pure functions. There is no
//! per-player equipped-mod state here and no hash-chained ledger,
//! because there is no mutable authoritative state yet for a chokepoint
//! to guard — see ADR-021 for exactly what's deferred (an
//! `EquipmentComponent` store, crafting) and why.
//!
//! **Itemization/rarity-rolling** (`economy-system.md` §4), previously
//! named here as deferred to `nexus_economy`, is built — see
//! [`itemization`]. It's pure selection functions over this crate's own
//! mod tables, same "leaf, not a chokepoint" shape as everything else
//! here: there's still no per-instance rolled-item state to be
//! authoritative over (see [`itemization`]'s module doc for exactly
//! what that would still need).
//!
//! **The per-player equipped-gear store** (`EquipmentComponent`) this
//! module doc's own opening paragraph named as deferred — "there is no
//! mutable authoritative state yet for a chokepoint to guard" — now
//! exists: see [`equipment`] (ADR-026) for what it covers and what it
//! deliberately still leaves out.

mod armor;
mod common;
pub mod equipment;
pub mod itemization;
mod weapon;

pub use armor::{
    resolve_armor_stats, ArmorDef, ArmorModDef, ArmorSlot, ArmorStatBlock, ArmorStatField,
    ArmorTable, ArmorTableError, ArmorWeightClass, EquipError as ArmorEquipError,
};
pub use common::{ItemRarityTier, ModSlot, ModSlotType, Modifier};
pub use equipment::{EquipmentError, EquipmentStore, EquippedLoadout};
pub use weapon::{
    resolve_weapon_stats, DamageType, EquipError as WeaponEquipError, WeaponClass, WeaponDef,
    WeaponModDef, WeaponStatBlock, WeaponStatField, WeaponTable, WeaponTableError,
};

pub type WeaponId = u32;
pub type ArmorId = u32;

/// Flavor/cosmetic era tag shared by both weapons and armor — re-export
/// so callers reach it as `nexus_equipment::EraTag` rather than reaching
/// into a private module.
pub use common::EraTag;

#[cfg(test)]
mod tests {
    use super::*;

    /// A crate-root smoke test exercising both sides together through
    /// their public re-exports, the way a caller actually would.
    #[test]
    fn a_weapon_and_an_armor_piece_each_resolve_their_base_stats_with_no_mods() {
        let rifle = WeaponDef {
            weapon_id: 1,
            class: WeaponClass::RangedFirearm,
            era_tag: EraTag::Modern,
            base_stats: WeaponStatBlock {
                damage: 15.0,
                damage_type: DamageType::Pierce,
                attack_speed: 1.5,
                range: 6000.0,
                stamina_or_resource_cost: 0.0,
                stability: 0.5,
                handling: 0.6,
            },
            slot_layout: vec![],
            archetype: "SMG".to_string(),
        };
        let resolved = resolve_weapon_stats(&rifle, &[]).unwrap();
        assert_eq!(resolved, rifle.base_stats);

        let jacket = ArmorDef {
            armor_id: 1,
            slot: ArmorSlot::Chest,
            weight_class: ArmorWeightClass::Medium,
            era_tag: EraTag::Modern,
            base_stats: ArmorStatBlock {
                physical_resist_slash: 0.2,
                physical_resist_pierce: 0.2,
                physical_resist_blunt: 0.2,
                elemental_resist_fire: 0.0,
                elemental_resist_frost: 0.0,
                elemental_resist_shock: 0.0,
                elemental_resist_arcane: 0.0,
                elemental_resist_radiation: 0.0,
                env_protection_cold: 0.0,
                env_protection_heat: 0.0,
                env_protection_vacuum: 0.0,
                env_protection_toxin: 0.0,
                env_protection_radiation: 0.0,
                encumbrance: 8.0,
                mobility_mult: 0.95,
                stealth_mult: 0.9,
            },
            slot_layout: vec![],
            visual_mesh_ref: "flak_vest_01".to_string(),
            appearance_override: None,
        };
        let resolved = resolve_armor_stats(&jacket, &[]).unwrap();
        assert_eq!(resolved, jacket.base_stats);
    }
}
