//! `nexus_combat` — the fourth chokepoint crate (ADR-020), after
//! `nexus_economy`, `nexus_progression` and `nexus_quests`. Implements
//! `combat-npc-encounter-system.md`'s core resolution loop:
//!
//! - **NPC data** ([`def`]) — a validated, static `EnemyTable`; NPCs are
//!   data, never code, same discipline as skill trees and quests. An
//!   NPC's defenses are the real `nexus_equipment::ArmorStatBlock`
//!   (ADR-022), not the placeholder `EnemyStatBlock` ADR-020 introduced.
//! - **Damage and kill resolution** ([`combat`]) — `resolve_damage_event`
//!   (all three weapon-doc resolvers funnel into this) and `resolve_kill`
//!   (the join point: loot-table passthrough, XP via `nexus_quests`, and
//!   quest kill-objective progress, atomically).
//! - **Its own hash-chained audit trail** ([`ledger`]), separate from the
//!   economy, skill-point and quest chains.

mod combat;
mod def;
mod ledger;
mod stealth;

pub use combat::{
    CombatError, CombatStore, DamageReceipt, HitContext, KillReceipt, NpcInstance, PlayerId,
    WeaponHit,
};
pub use def::{
    BehaviorTier, DamageType, EnemyAiDef, EnemyArchetype, EnemyDef, EnemyTable, NpcTableError,
};
pub use ledger::{CombatChain, CombatEvent, CombatEventKind, CombatEventPayload};
pub use stealth::{
    detection_profile_for_enemy, resolve_detection_check, DetectionProfile, StealthProfile,
    VisionModifierKind,
};
/// Re-exported so a caller resolving armor/weapon stats elsewhere doesn't
/// need a separate `nexus_equipment` import just to build an `EnemyDef`
/// or call [`WeaponHit::from_stats`].
pub use nexus_equipment::{ArmorStatBlock, WeaponStatBlock};

/// A table entry's id — deliberately a plain `u32`, local to this crate,
/// same reasoning `nexus_quests::QuestId`/`nexus_progression::NodeId`
/// give for staying leaf-local rather than reaching into a sibling.
pub type EnemyId = u32;

/// One spawned NPC's id — distinct from [`EnemyId`]: many instances can
/// share one `EnemyDef`.
pub type NpcInstanceId = u64;
