//! Named fast-travel points: `multiplayer-architecture.md` §8's
//! `FastTravelPointDef`/`PointRole` design, reconciled down to the slice
//! this pass actually builds — a player who has previously reached a
//! point marked [`FastTravelPointDef::is_primary_entry`] `false` may ask
//! to travel there again from anywhere in the realm; the realm's one
//! `PrimaryEntry` point (its portal arrival area) is always a valid
//! destination, needing no prior discovery, matching that doc's "always
//! present, ungated" framing.
//!
//! Where this departs from §8's fuller sketch: no `GateCondition`/
//! `shard_cost` (every non-primary point gates on discovery alone, not a
//! Shard spend — a real cost is a future extension once there's
//! Cinderreach content to actually balance it against, not a blocker to
//! shipping discovery itself), and no `topology`/`Linear` shape (every
//! point here is a single position, `multiplayer-architecture.md` §8's
//! "Loop" case — nothing in this project yet names a realm whose
//! internal travel needs the "Linear" spawn/finish pair).
//!
//! [`FastTravelTable`] starts empty, same "content, not engineering"
//! discipline as `crate::chest::ChestTable`/`nexus_combat::EnemyTable`:
//! real points (where, and whether one is the realm's primary entry) are
//! content to author, not decided here. Install them with
//! `RealmState::with_fast_travel_points`.
//!
//! # What this doesn't do
//!
//! Discovery is server-authoritative but in-memory only, same as every
//! other per-player runtime state this crate tracks (`RealmState`'s own
//! doc comments on `npc_targets`/`players`: "not persisted, rebuilt from
//! nothing on restart") — a server restart forgets who discovered what,
//! same gap this project accepts everywhere else pending a real
//! persistence layer. There is no UE5-side visual for an outpost
//! structure or its "you've discovered a new fast-travel point" moment
//! either — [`FastTravelPointDef::visual_asset`] only records which
//! catalogued asset a point *should* render as (ADR-035), the same
//! `Option<String>` role `nexus_combat::EnemyDef::visual_asset` already
//! plays (ADR-032).

use serde::Deserialize;
use std::collections::HashMap;

/// One named fast-travel point in a realm: where it is, whether it's the
/// realm's always-available primary entry, how large a radius around it
/// is kept free of hostile NPC spawns (`RealmState::populate_npc_spawns`,
/// ADR-035 — `0.0` means no exclusion), and which catalogued asset it
/// should render as, if one has been picked.
#[derive(Clone, Debug, PartialEq, Deserialize)]
pub struct FastTravelPointDef {
    pub pos: [f32; 3],
    /// The realm's portal arrival point: always a valid
    /// [`crate::Request::FastTravelTo`] destination, never requiring
    /// [`crate::Request::DiscoverFastTravelPoint`] first. A realm's
    /// content should name exactly one point `true`, though nothing here
    /// enforces that — same "a content gap, not a load-time error"
    /// choice this crate already makes for a dangling `loot_table_id`
    /// or `quest_kill_tags` entry.
    #[serde(default)]
    pub is_primary_entry: bool,
    /// A hostile NPC spawn placement (`nexus_worldgen::SpawnPlacement`)
    /// within this many cm of [`Self::pos`] is skipped — the "safe
    /// haven" property a scattered outpost needs to actually read as
    /// safe. `0.0` (the default) excludes nothing; only meaningful on a
    /// non-primary-entry point today (the realm's main arrival area
    /// already sits in whatever the realm's own spawn recipe places
    /// there, a separate, earlier content decision this field doesn't
    /// retroactively change).
    #[serde(default)]
    pub safe_radius_cm: f32,
    /// A stable reference into the project's asset catalogue
    /// (`docs/assets/asset-catalogue.csv`) naming which catalogued
    /// structure this point should render as — the same role
    /// [`nexus_combat::EnemyDef::visual_asset`] plays for an enemy
    /// (ADR-032), carried here instead since a fast-travel point, not an
    /// `EnemyDef`, is this system's own content unit. `None` means no
    /// asset has been selected yet.
    #[serde(default)]
    pub visual_asset: Option<String>,
}

#[derive(Debug, PartialEq, thiserror::Error)]
pub enum FastTravelTableError {
    #[error("fast-travel point {0:?} is listed twice in the same table")]
    DuplicatePoint(String),
}

/// A validated, static table of every fast-travel point a realm knows
/// about — built once, never mutated per-instance, same shape as
/// `crate::chest::ChestTable`.
#[derive(Debug, Default)]
pub struct FastTravelTable {
    points: HashMap<String, FastTravelPointDef>,
}

impl FastTravelTable {
    pub fn build(entries: Vec<(String, FastTravelPointDef)>) -> Result<Self, FastTravelTableError> {
        let mut points = HashMap::with_capacity(entries.len());
        for (name, def) in entries {
            if points.contains_key(&name) {
                return Err(FastTravelTableError::DuplicatePoint(name));
            }
            points.insert(name, def);
        }
        Ok(Self { points })
    }

    pub fn get(&self, name: &str) -> Option<&FastTravelPointDef> {
        self.points.get(name)
    }

    /// Every point with a positive [`FastTravelPointDef::safe_radius_cm`]
    /// — what `RealmState::populate_npc_spawns` actually needs to check
    /// a candidate placement against; a point with no exclusion radius
    /// is irrelevant to that check and filtered out here rather than at
    /// every call site.
    pub fn safe_zones(&self) -> impl Iterator<Item = (&[f32; 3], f32)> {
        self.points
            .values()
            .filter(|p| p.safe_radius_cm > 0.0)
            .map(|p| (&p.pos, p.safe_radius_cm))
    }

    pub fn len(&self) -> usize {
        self.points.len()
    }

    pub fn is_empty(&self) -> bool {
        self.points.is_empty()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn def(pos: [f32; 3]) -> FastTravelPointDef {
        FastTravelPointDef {
            pos,
            is_primary_entry: false,
            safe_radius_cm: 0.0,
            visual_asset: None,
        }
    }

    #[test]
    fn a_table_with_unique_names_builds() {
        let table = FastTravelTable::build(vec![
            ("Cinderford".to_string(), def([0.0, 0.0, 0.0])),
            ("Ashfall Outpost".to_string(), def([5000.0, 0.0, 0.0])),
        ])
        .unwrap();
        assert_eq!(table.len(), 2);
        assert!(table.get("Cinderford").is_some());
        assert!(table.get("missing").is_none());
    }

    #[test]
    fn a_duplicate_name_is_rejected() {
        assert_eq!(
            FastTravelTable::build(vec![
                ("Cinderford".to_string(), def([0.0, 0.0, 0.0])),
                ("Cinderford".to_string(), def([1.0, 0.0, 0.0])),
            ])
            .unwrap_err(),
            FastTravelTableError::DuplicatePoint("Cinderford".to_string())
        );
    }

    #[test]
    fn an_empty_table_is_empty() {
        let table = FastTravelTable::default();
        assert!(table.is_empty());
        assert_eq!(table.len(), 0);
        assert!(table.get("anything").is_none());
    }

    #[test]
    fn safe_zones_only_yields_points_with_a_positive_radius() {
        let table = FastTravelTable::build(vec![
            ("Cinderford".to_string(), def([0.0, 0.0, 0.0])),
            (
                "Ashfall Outpost".to_string(),
                FastTravelPointDef {
                    safe_radius_cm: 1500.0,
                    ..def([5000.0, 0.0, 0.0])
                },
            ),
        ])
        .unwrap();
        let zones: Vec<_> = table.safe_zones().collect();
        assert_eq!(zones.len(), 1);
        assert_eq!(zones[0].1, 1500.0);
    }
}
