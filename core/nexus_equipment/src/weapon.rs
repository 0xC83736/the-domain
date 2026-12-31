//! Weapon data and stat resolution (weapon-system.md §1–3). One ECS
//! shape for every weapon class — the archetype, not the code, is what
//! varies.

use crate::common::{apply_modifiers, ItemRarityTier, ModSlot, ModSlotType, Modifier};
use crate::WeaponId;
use serde::Deserialize;
use std::collections::HashMap;

/// The only hard fork in combat-resolution logic (weapon-system.md §2) —
/// everything else (era, archetype, visuals) is data. `Ranged` is split
/// into its three named sub-kinds from the doc's own table rather than
/// kept as one `Ranged` variant with a nested field, since
/// `compatible_classes` on a mod needs to name exactly which of the
/// three a mod fits (a `Magazine` mod fits `RangedFirearm`, not
/// `RangedEnergy`'s heat pool).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Deserialize)]
pub enum WeaponClass {
    Melee,
    RangedProjectile,
    RangedFirearm,
    RangedEnergy,
    Magic,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Deserialize)]
pub enum DamageType {
    Slash,
    Pierce,
    Blunt,
    Fire,
    Frost,
    Shock,
    Arcane,
    Radiation,
    True,
}

/// `falloff_curve` and `resource_pool` (weapon-system.md §1/§2 — ranged
/// drop-off and the Energy/Magic regenerating resource pool) are left
/// out of this scaffold: both need a runtime value that changes over
/// time or distance, which belongs to the not-yet-built combat/casting
/// loop that would own and tick it, not to a static data table (ADR-021).
#[derive(Clone, Debug, PartialEq)]
pub struct WeaponStatBlock {
    pub damage: f32,
    pub damage_type: DamageType,
    pub attack_speed: f32,
    pub range: f32,
    pub stamina_or_resource_cost: f32,
    pub stability: f32,
    pub handling: f32,
    /// How detectable firing this weapon makes the shooter, for the
    /// brief post-fire window `stealth-detection-system.md` §3
    /// describes — not a loudness unit in meters/decibels, just a
    /// scalar `StealthProfile::trigger_fire_noise_spike` feeds in
    /// directly. A `Suppressor` mod (an existing `Muzzle`-slot mod,
    /// weapon doc §3.1) lowers it via a `stat_deltas` entry like any
    /// other field — no new mod shape needed.
    pub noise_emission: f32,
}

#[derive(Clone, Debug, PartialEq)]
pub struct WeaponDef {
    pub weapon_id: WeaponId,
    pub class: WeaponClass,
    pub era_tag: crate::EraTag,
    pub base_stats: WeaponStatBlock,
    pub slot_layout: Vec<ModSlot>,
    /// Free-form rather than a closed enum: the doc's own archetype
    /// table ("Sword | Axe | Bow | Pistol | ... — examples, not
    /// exhaustive") is content that grows over time, same "data, not
    /// code" principle the project applies everywhere else.
    pub archetype: String,
}

/// A mod is just another item flagged with the slot(s) it fits
/// (weapon-system.md §3.2) — no second itemization system. Rolling a
/// set of these onto a rarity tier is [`crate::itemization::roll_weapon_mods`].
#[derive(Clone, Debug, PartialEq, Deserialize)]
pub struct WeaponModDef {
    pub mod_id: u32,
    pub slot_type: ModSlotType,
    pub compatible_classes: Vec<WeaponClass>,
    pub stat_deltas: Vec<(WeaponStatField, Modifier)>,
    pub tier: ItemRarityTier,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Deserialize)]
pub enum WeaponStatField {
    Damage,
    AttackSpeed,
    Range,
    StaminaOrResourceCost,
    Stability,
    Handling,
    NoiseEmission,
}

#[derive(Debug, PartialEq, Eq, thiserror::Error)]
pub enum WeaponTableError {
    #[error("weapon {0} is listed twice in the same table")]
    DuplicateWeapon(WeaponId),
    #[error("weapon {weapon}'s slot_layout repeats slot id {slot_id}")]
    DuplicateSlotId { weapon: WeaponId, slot_id: u32 },
}

#[derive(Debug, Default)]
pub struct WeaponTable {
    weapons: HashMap<WeaponId, WeaponDef>,
}

impl WeaponTable {
    pub fn build(weapons: Vec<WeaponDef>) -> Result<Self, WeaponTableError> {
        let mut table = HashMap::with_capacity(weapons.len());
        for def in weapons {
            let mut seen_slots = std::collections::HashSet::new();
            for slot in &def.slot_layout {
                if !seen_slots.insert(slot.slot_id) {
                    return Err(WeaponTableError::DuplicateSlotId {
                        weapon: def.weapon_id,
                        slot_id: slot.slot_id,
                    });
                }
            }
            if table.contains_key(&def.weapon_id) {
                return Err(WeaponTableError::DuplicateWeapon(def.weapon_id));
            }
            table.insert(def.weapon_id, def);
        }
        Ok(Self { weapons: table })
    }

    pub fn get(&self, weapon: WeaponId) -> Option<&WeaponDef> {
        self.weapons.get(&weapon)
    }

    pub fn len(&self) -> usize {
        self.weapons.len()
    }

    pub fn is_empty(&self) -> bool {
        self.weapons.is_empty()
    }
}

#[derive(Debug, PartialEq, Eq, thiserror::Error)]
pub enum EquipError {
    #[error("weapon has no slot {0}")]
    NoSuchSlot(u32),
    #[error("slot {slot} is a {expected:?} slot, mod {mod_id} is a {got:?}")]
    SlotTypeMismatch {
        slot: u32,
        mod_id: u32,
        expected: ModSlotType,
        got: ModSlotType,
    },
    #[error("mod {mod_id} doesn't fit weapon class {class:?}")]
    ClassMismatch { mod_id: u32, class: WeaponClass },
    #[error("slot {0} has more than one mod equipped in it")]
    SlotUsedTwice(u32),
}

fn apply_field(stats: &mut WeaponStatBlock, field: WeaponStatField, modifier: Modifier) {
    let target = match field {
        WeaponStatField::Damage => &mut stats.damage,
        WeaponStatField::AttackSpeed => &mut stats.attack_speed,
        WeaponStatField::Range => &mut stats.range,
        WeaponStatField::StaminaOrResourceCost => &mut stats.stamina_or_resource_cost,
        WeaponStatField::Stability => &mut stats.stability,
        WeaponStatField::Handling => &mut stats.handling,
        WeaponStatField::NoiseEmission => &mut stats.noise_emission,
    };
    *target = apply_modifiers(*target, std::iter::once(modifier));
}

/// Validates `equipped` (each `(slot_id, mod)` pair) against `weapon`'s
/// own `slot_layout` and `class`, then folds every matching mod's
/// `stat_deltas` onto `weapon.base_stats` (flat before multiplicative,
/// per field — see [`crate::common::apply_modifiers`]). Pure and
/// stateless: nothing here is a chokepoint, because there is no
/// per-player equipped-mod state to be authoritative over yet — see
/// ADR-021 for what a real `request_socket_mod`-style chokepoint would
/// need that this crate doesn't build.
pub fn resolve_weapon_stats(
    weapon: &WeaponDef,
    equipped: &[(u32, &WeaponModDef)],
) -> Result<WeaponStatBlock, EquipError> {
    let mut used_slots = std::collections::HashSet::new();
    for (slot_id, m) in equipped {
        if !used_slots.insert(*slot_id) {
            return Err(EquipError::SlotUsedTwice(*slot_id));
        }
        let slot = weapon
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
        if !m.compatible_classes.contains(&weapon.class) {
            return Err(EquipError::ClassMismatch {
                mod_id: m.mod_id,
                class: weapon.class,
            });
        }
    }

    let mut stats = weapon.base_stats.clone();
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

    fn rifle() -> WeaponDef {
        WeaponDef {
            weapon_id: 1,
            class: WeaponClass::RangedFirearm,
            era_tag: EraTag::Modern,
            base_stats: WeaponStatBlock {
                damage: 20.0,
                damage_type: DamageType::Pierce,
                attack_speed: 2.0,
                range: 8000.0,
                stamina_or_resource_cost: 0.0,
                stability: 0.6,
                handling: 0.7,
                noise_emission: 0.5,
            },
            slot_layout: vec![
                ModSlot {
                    slot_id: 1,
                    slot_type: ModSlotType::Barrel,
                    required: false,
                },
                ModSlot {
                    slot_id: 2,
                    slot_type: ModSlotType::Magazine,
                    required: false,
                },
            ],
            archetype: "Rifle".to_string(),
        }
    }

    fn barrel_mod() -> WeaponModDef {
        WeaponModDef {
            mod_id: 100,
            slot_type: ModSlotType::Barrel,
            compatible_classes: vec![WeaponClass::RangedFirearm, WeaponClass::RangedEnergy],
            stat_deltas: vec![
                (WeaponStatField::Range, Modifier::Flat(2000.0)),
                (WeaponStatField::Damage, Modifier::Multiplicative(1.1)),
            ],
            tier: ItemRarityTier::Rare,
        }
    }

    #[test]
    fn a_table_with_unique_ids_and_slot_ids_builds() {
        let table = WeaponTable::build(vec![rifle()]).unwrap();
        assert_eq!(table.len(), 1);
    }

    #[test]
    fn a_duplicate_weapon_id_is_rejected() {
        assert_eq!(
            WeaponTable::build(vec![rifle(), rifle()]).unwrap_err(),
            WeaponTableError::DuplicateWeapon(1)
        );
    }

    #[test]
    fn a_duplicate_slot_id_within_one_weapon_is_rejected() {
        let mut def = rifle();
        def.slot_layout.push(ModSlot {
            slot_id: 1,
            slot_type: ModSlotType::Sight,
            required: false,
        });
        assert_eq!(
            WeaponTable::build(vec![def]).unwrap_err(),
            WeaponTableError::DuplicateSlotId {
                weapon: 1,
                slot_id: 1
            }
        );
    }

    #[test]
    fn resolving_with_no_mods_returns_the_base_stats_unchanged() {
        let def = rifle();
        let resolved = resolve_weapon_stats(&def, &[]).unwrap();
        assert_eq!(resolved, def.base_stats);
    }

    #[test]
    fn a_compatible_mod_in_the_right_slot_folds_its_deltas_in_order() {
        let def = rifle();
        let m = barrel_mod();
        let resolved = resolve_weapon_stats(&def, &[(1, &m)]).unwrap();
        assert_eq!(resolved.range, 10_000.0); // 8000 + 2000 flat
        assert_eq!(resolved.damage, 22.0); // 20 * 1.1 multiplicative
    }

    #[test]
    fn a_mod_in_a_slot_of_the_wrong_type_is_refused() {
        let def = rifle();
        let m = barrel_mod();
        let err = resolve_weapon_stats(&def, &[(2, &m)]).unwrap_err(); // slot 2 is Magazine
        assert_eq!(
            err,
            EquipError::SlotTypeMismatch {
                slot: 2,
                mod_id: 100,
                expected: ModSlotType::Magazine,
                got: ModSlotType::Barrel,
            }
        );
    }

    #[test]
    fn a_mod_that_doesn_t_fit_the_weapon_s_class_is_refused() {
        let mut def = rifle();
        def.class = WeaponClass::Melee;
        let m = barrel_mod();
        assert_eq!(
            resolve_weapon_stats(&def, &[(1, &m)]).unwrap_err(),
            EquipError::ClassMismatch {
                mod_id: 100,
                class: WeaponClass::Melee
            }
        );
    }

    #[test]
    fn an_unknown_slot_id_is_refused() {
        let def = rifle();
        let m = barrel_mod();
        assert_eq!(
            resolve_weapon_stats(&def, &[(99, &m)]).unwrap_err(),
            EquipError::NoSuchSlot(99)
        );
    }

    #[test]
    fn two_mods_claiming_the_same_slot_is_refused() {
        let def = rifle();
        let m = barrel_mod();
        assert_eq!(
            resolve_weapon_stats(&def, &[(1, &m), (1, &m)]).unwrap_err(),
            EquipError::SlotUsedTwice(1)
        );
    }
}
