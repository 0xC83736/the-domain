//! Armor data and stat resolution (armor-equipment-system.md §1–4) — the
//! direct structural mirror of [`crate::weapon`], same "one ECS shape, N
//! data tables" principle, `ArmorWeightClass` playing the role
//! `WeaponClass` plays on the weapon side.

use crate::common::{apply_modifiers, ItemRarityTier, ModSlot, ModSlotType, Modifier};
use crate::ArmorId;
use serde::Deserialize;
use std::collections::HashMap;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum ArmorSlot {
    Head,
    Chest,
    Shoulders,
    Arms,
    Hands,
    Legs,
    Feet,
    Back,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Deserialize)]
pub enum ArmorWeightClass {
    Light,
    Medium,
    Heavy,
}

/// `shield_pool` (armor-equipment-system.md §3 — energy-armor/arcane-ward
/// regenerating absorb shields) is left out of this scaffold for the
/// same reason `WeaponStatBlock` leaves out `resource_pool`: it needs a
/// runtime value ticked by a combat loop that doesn't exist yet
/// (ADR-021).
#[derive(Clone, Debug, PartialEq, Deserialize)]
pub struct ArmorStatBlock {
    pub physical_resist_slash: f32,
    pub physical_resist_pierce: f32,
    pub physical_resist_blunt: f32,
    pub elemental_resist_fire: f32,
    pub elemental_resist_frost: f32,
    pub elemental_resist_shock: f32,
    pub elemental_resist_arcane: f32,
    pub elemental_resist_radiation: f32,
    pub env_protection_cold: f32,
    pub env_protection_heat: f32,
    pub env_protection_vacuum: f32,
    pub env_protection_toxin: f32,
    pub env_protection_radiation: f32,
    pub encumbrance: f32,
    pub mobility_mult: f32,
    pub stealth_mult: f32,
}

#[derive(Clone, Debug, PartialEq)]
pub struct ArmorDef {
    pub armor_id: ArmorId,
    pub slot: ArmorSlot,
    pub weight_class: ArmorWeightClass,
    pub era_tag: crate::EraTag,
    pub base_stats: ArmorStatBlock,
    pub slot_layout: Vec<ModSlot>,
    /// Stands in for the real render-system mesh reference
    /// (`MeshSlotRef`) — a render asset id, not this crate's concern
    /// beyond carrying it through.
    pub visual_mesh_ref: String,
    /// The transmog layer (armor doc §5) — carried through unchanged;
    /// nothing in this crate applies it to rendering.
    pub appearance_override: Option<String>,
}

#[derive(Clone, Debug, PartialEq, Deserialize)]
pub struct ArmorModDef {
    pub mod_id: u32,
    pub slot_type: ModSlotType,
    pub compatible_weight_classes: Vec<ArmorWeightClass>,
    pub stat_deltas: Vec<(ArmorStatField, Modifier)>,
    pub tier: ItemRarityTier,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Deserialize)]
pub enum ArmorStatField {
    PhysicalResistSlash,
    PhysicalResistPierce,
    PhysicalResistBlunt,
    ElementalResistFire,
    ElementalResistFrost,
    ElementalResistShock,
    ElementalResistArcane,
    ElementalResistRadiation,
    EnvProtectionCold,
    EnvProtectionHeat,
    EnvProtectionVacuum,
    EnvProtectionToxin,
    EnvProtectionRadiation,
    Encumbrance,
    MobilityMult,
    StealthMult,
}

#[derive(Debug, PartialEq, Eq, thiserror::Error)]
pub enum ArmorTableError {
    #[error("armor piece {0} is listed twice in the same table")]
    DuplicateArmor(ArmorId),
    #[error("armor {armor}'s slot_layout repeats slot id {slot_id}")]
    DuplicateSlotId { armor: ArmorId, slot_id: u32 },
}

#[derive(Debug, Default)]
pub struct ArmorTable {
    pieces: HashMap<ArmorId, ArmorDef>,
}

impl ArmorTable {
    pub fn build(pieces: Vec<ArmorDef>) -> Result<Self, ArmorTableError> {
        let mut table = HashMap::with_capacity(pieces.len());
        for def in pieces {
            let mut seen_slots = std::collections::HashSet::new();
            for slot in &def.slot_layout {
                if !seen_slots.insert(slot.slot_id) {
                    return Err(ArmorTableError::DuplicateSlotId {
                        armor: def.armor_id,
                        slot_id: slot.slot_id,
                    });
                }
            }
            if table.contains_key(&def.armor_id) {
                return Err(ArmorTableError::DuplicateArmor(def.armor_id));
            }
            table.insert(def.armor_id, def);
        }
        Ok(Self { pieces: table })
    }

    pub fn get(&self, armor: ArmorId) -> Option<&ArmorDef> {
        self.pieces.get(&armor)
    }

    pub fn len(&self) -> usize {
        self.pieces.len()
    }

    pub fn is_empty(&self) -> bool {
        self.pieces.is_empty()
    }
}

#[derive(Debug, PartialEq, Eq, thiserror::Error)]
pub enum EquipError {
    #[error("armor piece has no slot {0}")]
    NoSuchSlot(u32),
    #[error("slot {slot} is a {expected:?} slot, mod {mod_id} is a {got:?}")]
    SlotTypeMismatch {
        slot: u32,
        mod_id: u32,
        expected: ModSlotType,
        got: ModSlotType,
    },
    #[error("mod {mod_id} doesn't fit weight class {weight_class:?}")]
    WeightClassMismatch {
        mod_id: u32,
        weight_class: ArmorWeightClass,
    },
    #[error("slot {0} has more than one mod equipped in it")]
    SlotUsedTwice(u32),
}

fn apply_field(stats: &mut ArmorStatBlock, field: ArmorStatField, modifier: Modifier) {
    let target = match field {
        ArmorStatField::PhysicalResistSlash => &mut stats.physical_resist_slash,
        ArmorStatField::PhysicalResistPierce => &mut stats.physical_resist_pierce,
        ArmorStatField::PhysicalResistBlunt => &mut stats.physical_resist_blunt,
        ArmorStatField::ElementalResistFire => &mut stats.elemental_resist_fire,
        ArmorStatField::ElementalResistFrost => &mut stats.elemental_resist_frost,
        ArmorStatField::ElementalResistShock => &mut stats.elemental_resist_shock,
        ArmorStatField::ElementalResistArcane => &mut stats.elemental_resist_arcane,
        ArmorStatField::ElementalResistRadiation => &mut stats.elemental_resist_radiation,
        ArmorStatField::EnvProtectionCold => &mut stats.env_protection_cold,
        ArmorStatField::EnvProtectionHeat => &mut stats.env_protection_heat,
        ArmorStatField::EnvProtectionVacuum => &mut stats.env_protection_vacuum,
        ArmorStatField::EnvProtectionToxin => &mut stats.env_protection_toxin,
        ArmorStatField::EnvProtectionRadiation => &mut stats.env_protection_radiation,
        ArmorStatField::Encumbrance => &mut stats.encumbrance,
        ArmorStatField::MobilityMult => &mut stats.mobility_mult,
        ArmorStatField::StealthMult => &mut stats.stealth_mult,
    };
    *target = apply_modifiers(*target, std::iter::once(modifier));
}

/// The armor-side mirror of [`crate::weapon::resolve_weapon_stats`] —
/// same validation shape (slot exists, slot type matches, weight-class
/// compatible, no slot double-booked), same flat-then-multiplicative
/// fold. Also pure and stateless; see ADR-021 for what a real
/// server-authoritative equip chokepoint still needs.
pub fn resolve_armor_stats(
    armor: &ArmorDef,
    equipped: &[(u32, &ArmorModDef)],
) -> Result<ArmorStatBlock, EquipError> {
    let mut used_slots = std::collections::HashSet::new();
    for (slot_id, m) in equipped {
        if !used_slots.insert(*slot_id) {
            return Err(EquipError::SlotUsedTwice(*slot_id));
        }
        let slot = armor
            .slot_layout
            .iter()
            .find(|s| s.slot_id == *slot_id)
            .ok_or(EquipError::NoSuchSlot(*slot_id))?;
        if slot.slot_type != m.slot_type {
            return Err(EquipError::SlotTypeMismatch {
                slot: *slot_id,
                mod_id: m.mod_id,
                expected: slot.slot_type,
                got: m.slot_type,
            });
        }
        if !m.compatible_weight_classes.contains(&armor.weight_class) {
            return Err(EquipError::WeightClassMismatch {
                mod_id: m.mod_id,
                weight_class: armor.weight_class,
            });
        }
    }

    let mut stats = armor.base_stats.clone();
    for (_, m) in equipped {
        for (field, modifier) in &m.stat_deltas {
            apply_field(&mut stats, *field, *modifier);
        }
    }
    Ok(stats)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::EraTag;

    fn base_stats() -> ArmorStatBlock {
        ArmorStatBlock {
            physical_resist_slash: 0.1,
            physical_resist_pierce: 0.1,
            physical_resist_blunt: 0.1,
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
            encumbrance: 5.0,
            mobility_mult: 1.0,
            stealth_mult: 1.0,
        }
    }

    fn plate_cuirass() -> ArmorDef {
        ArmorDef {
            armor_id: 1,
            slot: ArmorSlot::Chest,
            weight_class: ArmorWeightClass::Heavy,
            era_tag: EraTag::Medieval,
            base_stats: base_stats(),
            slot_layout: vec![
                ModSlot {
                    slot_id: 1,
                    slot_type: ModSlotType::Plating,
                    required: false,
                },
                ModSlot {
                    slot_id: 2,
                    slot_type: ModSlotType::Joint,
                    required: false,
                },
            ],
            visual_mesh_ref: "chest_plate_01".to_string(),
            appearance_override: None,
        }
    }

    fn plating_mod() -> ArmorModDef {
        ArmorModDef {
            mod_id: 200,
            slot_type: ModSlotType::Plating,
            compatible_weight_classes: vec![ArmorWeightClass::Heavy],
            stat_deltas: vec![
                (ArmorStatField::PhysicalResistSlash, Modifier::Flat(0.15)),
                (ArmorStatField::MobilityMult, Modifier::Multiplicative(0.9)),
            ],
            tier: ItemRarityTier::Epic,
        }
    }

    #[test]
    fn a_table_with_unique_ids_and_slot_ids_builds() {
        let table = ArmorTable::build(vec![plate_cuirass()]).unwrap();
        assert_eq!(table.len(), 1);
    }

    #[test]
    fn a_duplicate_armor_id_is_rejected() {
        assert_eq!(
            ArmorTable::build(vec![plate_cuirass(), plate_cuirass()]).unwrap_err(),
            ArmorTableError::DuplicateArmor(1)
        );
    }

    #[test]
    fn resolving_with_no_mods_returns_the_base_stats_unchanged() {
        let def = plate_cuirass();
        let resolved = resolve_armor_stats(&def, &[]).unwrap();
        assert_eq!(resolved, def.base_stats);
    }

    #[test]
    fn a_compatible_mod_folds_its_deltas_in_order() {
        let def = plate_cuirass();
        let m = plating_mod();
        let resolved = resolve_armor_stats(&def, &[(1, &m)]).unwrap();
        assert_eq!(resolved.physical_resist_slash, 0.25); // 0.1 + 0.15 flat
        assert!((resolved.mobility_mult - 0.9).abs() < f32::EPSILON); // 1.0 * 0.9
    }

    #[test]
    fn a_mod_that_doesn_t_fit_the_weight_class_is_refused() {
        let mut def = plate_cuirass();
        def.weight_class = ArmorWeightClass::Light;
        let m = plating_mod();
        assert_eq!(
            resolve_armor_stats(&def, &[(1, &m)]).unwrap_err(),
            EquipError::WeightClassMismatch {
                mod_id: 200,
                weight_class: ArmorWeightClass::Light
            }
        );
    }

    #[test]
    fn a_mod_in_a_slot_of_the_wrong_type_is_refused() {
        let def = plate_cuirass();
        let m = plating_mod();
        let err = resolve_armor_stats(&def, &[(2, &m)]).unwrap_err(); // slot 2 is Joint
        assert_eq!(
            err,
            EquipError::SlotTypeMismatch {
                slot: 2,
                mod_id: 200,
                expected: ModSlotType::Joint,
                got: ModSlotType::Plating,
            }
        );
    }
}
