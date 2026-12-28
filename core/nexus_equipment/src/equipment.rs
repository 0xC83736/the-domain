//! Per-player equipped-gear state (ADR-026) — the store ADR-021
//! deliberately left out, back when "there is no mutable authoritative
//! state yet for a chokepoint to guard." Both design docs already write
//! as though it exists: the armor doc's §6 names `request_equip_item`
//! resolving "slot conflicts and weight-class/strength gates
//! server-side," and the inventory doc's §3 says "an equipped
//! weapon/armor piece lives in its own `EquipmentComponent` slot
//! reference," separate from a bag/bank slot. `nexus_combat`'s
//! `ResolveHit` chokepoint has trusted the client for a hit's
//! damage/range/damage type since ADR-020 for exactly the reason this
//! closes: nothing server-side could check them against what a player
//! actually has equipped.
//!
//! Scope, deliberately narrow, same "leaf, not chokepoint" discipline
//! this crate already holds to elsewhere: this validates that an item
//! exists in the installed [`crate::WeaponTable`]/[`crate::ArmorTable`]
//! and tracks which item occupies which slot per player. It does
//! **not** re-derive `nexus_inventory` bag ownership (whether the
//! caller's bag actually holds the item being equipped) or track a
//! per-slot rolled-mod loadout (no caller has rolled/instanced mods
//! onto a specific equip slot yet, only onto a bag stack's
//! [`crate::itemization::RolledItem`]-shaped data in `nexus_inventory`).
//! A caller that also owns `nexus_inventory` (`nexus_server`) is
//! expected to check bag ownership and vacate the bag slot itself — the
//! same division of labor `nexus_claims` already draws between itself
//! and its caller for a cell's realm identity.
//!
//! No hash-chained ledger here, unlike the real chokepoint crates
//! (`nexus_economy`/`nexus_progression`/`nexus_quests`/`nexus_combat`/
//! `nexus_inventory`/`nexus_social`/`nexus_claims`): equipping something
//! moves nothing of economic weight (no Shards spent, no item created
//! or destroyed) and is trivially re-derivable from "what's in each
//! equip slot right now" — this crate's own module doc already gives
//! this same reasoning for not needing one.
//!
//! Only one weapon slot exists today — no off-hand/shield slot, and no
//! universal Charm/trinket slot either, both of which the design docs
//! leave as open questions rather than settled shapes. Adding either is
//! additive to [`EquippedLoadout`], not a reshape of what's here.

use crate::armor::ArmorSlot;
use crate::{
    ArmorDef, ArmorId, ArmorStatBlock, ArmorTable, WeaponId, WeaponStatBlock, WeaponTable,
};
use std::collections::HashMap;

/// A player, as every other gameplay-system store in this project names
/// one locally rather than depending on `nexus_net` for it.
pub type PlayerId = u64;

#[derive(Debug, PartialEq, Eq, thiserror::Error)]
pub enum EquipmentError {
    #[error("weapon {0} doesn't exist in the installed weapon table")]
    UnknownWeapon(WeaponId),
    #[error("armor piece {0} doesn't exist in the installed armor table")]
    UnknownArmor(ArmorId),
    #[error("nothing is equipped there")]
    SlotAlreadyEmpty,
}

/// One player's equip slots: a single main-hand weapon slot, plus one
/// slot per [`ArmorSlot`] — see this module's doc comment for what's
/// deliberately left out of this shape for now.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct EquippedLoadout {
    pub weapon: Option<WeaponId>,
    pub armor: HashMap<ArmorSlot, ArmorId>,
}

/// The installed weapon/armor tables (same tables `nexus_server`
/// installs for itemization/loot, reused rather than duplicated) and
/// every player's current loadout.
pub struct EquipmentStore {
    weapons: WeaponTable,
    armor: ArmorTable,
    loadouts: HashMap<PlayerId, EquippedLoadout>,
}

impl EquipmentStore {
    pub fn new(weapons: WeaponTable, armor: ArmorTable) -> Self {
        Self {
            weapons,
            armor,
            loadouts: HashMap::new(),
        }
    }

    pub fn weapons(&self) -> &WeaponTable {
        &self.weapons
    }

    pub fn armor_table(&self) -> &ArmorTable {
        &self.armor
    }

    /// `None` means "never equipped anything," same as an absent entry
    /// everywhere else in this project (e.g. `nexus_social`'s
    /// `loot_round_robin`) — not the same as an empty loadout recorded
    /// on purpose, which doesn't happen here since unequipping removes
    /// the map entry's field rather than leaving a hollow record.
    pub fn loadout(&self, player: PlayerId) -> Option<&EquippedLoadout> {
        self.loadouts.get(&player)
    }

    fn armor_def(&self, armor: ArmorId) -> Result<&ArmorDef, EquipmentError> {
        self.armor
            .get(armor)
            .ok_or(EquipmentError::UnknownArmor(armor))
    }

    /// Equips `weapon` to the player's one weapon slot, validated
    /// against the installed [`WeaponTable`] — refused if `weapon`
    /// isn't a known id. Returns whichever weapon was equipped before
    /// this call, if any, so a caller that also owns an inventory
    /// (`nexus_server`) can decide what happens to it.
    pub fn request_equip_weapon(
        &mut self,
        player: PlayerId,
        weapon: WeaponId,
    ) -> Result<Option<WeaponId>, EquipmentError> {
        if self.weapons.get(weapon).is_none() {
            return Err(EquipmentError::UnknownWeapon(weapon));
        }
        let loadout = self.loadouts.entry(player).or_default();
        Ok(loadout.weapon.replace(weapon))
    }

    /// Clears the player's weapon slot, returning what was equipped.
    /// Refused if nothing was.
    pub fn request_unequip_weapon(&mut self, player: PlayerId) -> Result<WeaponId, EquipmentError> {
        let loadout = self.loadouts.entry(player).or_default();
        loadout
            .weapon
            .take()
            .ok_or(EquipmentError::SlotAlreadyEmpty)
    }

    /// Equips `armor` into the slot its own [`ArmorDef::slot`] names —
    /// the caller never picks a slot, the item does, same discipline a
    /// mod's own `slot_type` already uses for its socket. Refused if
    /// `armor` isn't a known id. Returns whatever previously occupied
    /// that slot, if anything.
    pub fn request_equip_armor(
        &mut self,
        player: PlayerId,
        armor: ArmorId,
    ) -> Result<Option<ArmorId>, EquipmentError> {
        let slot = self.armor_def(armor)?.slot;
        let loadout = self.loadouts.entry(player).or_default();
        Ok(loadout.armor.insert(slot, armor))
    }

    /// Clears one armor slot, returning what was equipped there.
    /// Refused if nothing was.
    pub fn request_unequip_armor(
        &mut self,
        player: PlayerId,
        slot: ArmorSlot,
    ) -> Result<ArmorId, EquipmentError> {
        let loadout = self.loadouts.entry(player).or_default();
        loadout
            .armor
            .remove(&slot)
            .ok_or(EquipmentError::SlotAlreadyEmpty)
    }

    /// The player's actually-equipped weapon, resolved to real stats
    /// through [`crate::resolve_weapon_stats`] — `None` if nothing is
    /// equipped (including "never called `request_equip_weapon`," the
    /// common case today). No mods are folded in: no caller tracks a
    /// per-slot mod loadout yet (see this module's doc comment), so
    /// this is base stats only, same as an un-modded
    /// `resolve_weapon_stats` call. A def that validated when it was
    /// equipped always resolves (`resolve_weapon_stats` can only refuse
    /// over mod-slot mismatches, and no mods are ever passed here), so
    /// this silently treats a resolve failure the same as nothing
    /// equipped rather than threading a second error type through.
    pub fn resolved_weapon_stats(&self, player: PlayerId) -> Option<WeaponStatBlock> {
        let weapon_id = self.loadouts.get(&player)?.weapon?;
        let def = self.weapons.get(weapon_id)?;
        crate::resolve_weapon_stats(def, &[]).ok()
    }

    /// The armor piece equipped in one slot, resolved to real stats —
    /// `None` if that slot is empty. Same no-mods, same
    /// resolve-failure-is-just-empty caveats as
    /// [`Self::resolved_weapon_stats`].
    pub fn resolved_armor_stats(
        &self,
        player: PlayerId,
        slot: ArmorSlot,
    ) -> Option<ArmorStatBlock> {
        let armor_id = *self.loadouts.get(&player)?.armor.get(&slot)?;
        let def = self.armor.get(armor_id)?;
        crate::resolve_armor_stats(def, &[]).ok()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::armor::{ArmorStatBlock as ArmorStats, ArmorWeightClass};
    use crate::weapon::{DamageType, WeaponClass, WeaponDef, WeaponStatBlock as WeaponStats};
    use crate::EraTag;

    fn rifle(id: WeaponId) -> WeaponDef {
        WeaponDef {
            weapon_id: id,
            class: WeaponClass::RangedFirearm,
            era_tag: EraTag::Modern,
            base_stats: WeaponStats {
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
        }
    }

    fn helmet(id: ArmorId, slot: ArmorSlot) -> ArmorDef {
        ArmorDef {
            armor_id: id,
            slot,
            weight_class: ArmorWeightClass::Medium,
            era_tag: EraTag::Modern,
            base_stats: ArmorStats {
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
                encumbrance: 2.0,
                mobility_mult: 1.0,
                stealth_mult: 1.0,
            },
            slot_layout: vec![],
            visual_mesh_ref: format!("helmet_{id}"),
            appearance_override: None,
        }
    }

    fn store() -> EquipmentStore {
        EquipmentStore::new(
            WeaponTable::build(vec![rifle(1), rifle(2)]).unwrap(),
            ArmorTable::build(vec![
                helmet(10, ArmorSlot::Head),
                helmet(11, ArmorSlot::Head),
                helmet(20, ArmorSlot::Chest),
            ])
            .unwrap(),
        )
    }

    #[test]
    fn equipping_an_unknown_weapon_is_refused() {
        let mut s = store();
        assert_eq!(
            s.request_equip_weapon(1, 99),
            Err(EquipmentError::UnknownWeapon(99))
        );
    }

    #[test]
    fn equipping_a_weapon_with_nothing_equipped_returns_no_previous() {
        let mut s = store();
        assert_eq!(s.request_equip_weapon(1, 1), Ok(None));
    }

    #[test]
    fn equipping_a_second_weapon_replaces_and_returns_the_first() {
        let mut s = store();
        s.request_equip_weapon(1, 1).unwrap();
        assert_eq!(s.request_equip_weapon(1, 2), Ok(Some(1)));
        assert_eq!(s.loadout(1).unwrap().weapon, Some(2));
    }

    #[test]
    fn unequipping_an_empty_weapon_slot_is_refused() {
        let mut s = store();
        assert_eq!(
            s.request_unequip_weapon(1),
            Err(EquipmentError::SlotAlreadyEmpty)
        );
    }

    #[test]
    fn unequipping_clears_the_slot() {
        let mut s = store();
        s.request_equip_weapon(1, 1).unwrap();
        assert_eq!(s.request_unequip_weapon(1), Ok(1));
        assert_eq!(s.loadout(1).unwrap().weapon, None);
    }

    #[test]
    fn equipping_an_unknown_armor_piece_is_refused() {
        let mut s = store();
        assert_eq!(
            s.request_equip_armor(1, 999),
            Err(EquipmentError::UnknownArmor(999))
        );
    }

    #[test]
    fn armor_is_slotted_by_its_own_def_not_the_caller() {
        let mut s = store();
        s.request_equip_armor(1, 20).unwrap();
        assert_eq!(
            s.loadout(1).unwrap().armor.get(&ArmorSlot::Chest),
            Some(&20)
        );
    }

    #[test]
    fn equipping_two_pieces_to_the_same_slot_replaces_the_first() {
        let mut s = store();
        s.request_equip_armor(1, 10).unwrap();
        assert_eq!(s.request_equip_armor(1, 11), Ok(Some(10)));
        assert_eq!(s.loadout(1).unwrap().armor.get(&ArmorSlot::Head), Some(&11));
    }

    #[test]
    fn pieces_in_different_slots_dont_collide() {
        let mut s = store();
        s.request_equip_armor(1, 10).unwrap();
        s.request_equip_armor(1, 20).unwrap();
        assert_eq!(s.loadout(1).unwrap().armor.len(), 2);
    }

    #[test]
    fn unequipping_an_empty_armor_slot_is_refused() {
        let mut s = store();
        assert_eq!(
            s.request_unequip_armor(1, ArmorSlot::Head),
            Err(EquipmentError::SlotAlreadyEmpty)
        );
    }

    #[test]
    fn resolved_weapon_stats_is_none_until_something_is_equipped() {
        let s = store();
        assert_eq!(s.resolved_weapon_stats(1), None);
    }

    #[test]
    fn resolved_weapon_stats_matches_the_equipped_weapon_s_base_stats() {
        let mut s = store();
        s.request_equip_weapon(1, 1).unwrap();
        assert_eq!(s.resolved_weapon_stats(1), Some(rifle(1).base_stats));
    }

    #[test]
    fn resolved_weapon_stats_is_per_player() {
        let mut s = store();
        s.request_equip_weapon(1, 1).unwrap();
        assert_eq!(s.resolved_weapon_stats(2), None);
    }

    #[test]
    fn resolved_armor_stats_is_per_slot() {
        let mut s = store();
        s.request_equip_armor(1, 10).unwrap();
        assert_eq!(
            s.resolved_armor_stats(1, ArmorSlot::Head),
            Some(helmet(10, ArmorSlot::Head).base_stats)
        );
        assert_eq!(s.resolved_armor_stats(1, ArmorSlot::Chest), None);
    }
}
