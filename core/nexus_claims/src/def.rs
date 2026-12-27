//! Claim and ore-deposit data shapes (`mining-building-system.md` §4,
//! §5). A claim cell is the same granularity the doc names — "one
//! octree node at a fixed depth = one claim cell" — represented here
//! as plain integer coordinates rather than `nexus_world::ChunkCoord`
//! itself (see the crate's module doc and ADR-025): this crate never
//! constructs a real chunk address, it only needs a stable, hashable
//! key for the cell a caller already identified.

use nexus_social::GroupRef;
use serde::{Deserialize, Serialize};

/// A claim cell's coordinates. Deliberately the same three `i32` fields
/// `nexus_world::ChunkCoord` carries, at whatever fixed octree depth a
/// caller has chosen for "one claim cell" — this crate doesn't care
/// which depth, only that two calls naming the same cell produce the
/// same `CellId`.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash, Serialize, Deserialize)]
pub struct CellId {
    pub x: i32,
    pub y: i32,
    pub z: i32,
}

impl CellId {
    pub const fn new(x: i32, y: i32, z: i32) -> Self {
        Self { x, y, z }
    }
}

/// A staked claim (§4). `owner` is a [`GroupRef`] rather than a bare
/// player id specifically so a claim can be shared with a party or
/// guild for joint digging and building (§14's "Collaborative claims"
/// bullet) without a second ownership shape.
#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct ClaimComponent {
    pub cell: CellId,
    pub owner: GroupRef,
    pub staked_at_epoch: u64,
    /// The epoch upkeep is paid through; once `now_epoch` passes this
    /// plus the grace period, the claim is lapsed (§4: "a grace period
    /// before an unpaid claim lapses back into the unclaimed pool").
    pub upkeep_paid_through_epoch: u64,
}

/// One ore type, as a data table row — the doc's starter set (§5):
/// regolith silica, iron-nickel ore, helium-3, and a capstone-tier
/// exotic. Kept as data, never code, same philosophy as every other
/// `*Def`/`*Table` pair in this project (`WeaponTable`, `SkillTreeTable`,
/// `QuestTable`, `EnemyTable`).
#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct OreDef {
    pub ore_id: OreId,
    pub name: String,
    /// Yield per dig at each tool tier, in whole units — index 0 is the
    /// hand tool, index 1 the mining laser/drill, and so on (§3's tool
    /// tiers). A tier beyond this list's length yields the last entry
    /// (clamped, not an error): adding a new tool tier should never
    /// retroactively break an `OreDef` authored before it existed.
    pub yield_per_tier: Vec<u32>,
    /// Whether this ore is ordinarily Exchange-tradeable at its highest
    /// grade, or gated behind the Trial/Relic capstone pattern instead
    /// — §11's open decision, carried here as a flag so content can
    /// answer it per-ore rather than needing a second table.
    pub capstone_gated: bool,
}

pub type OreId = u32;

#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
pub struct OreTable {
    ores: Vec<OreDef>,
}

#[derive(Debug, PartialEq, Eq, thiserror::Error)]
pub enum OreTableError {
    #[error("ore {0} is listed twice in the same table")]
    DuplicateOre(OreId),
}

impl OreTable {
    pub fn build(ores: Vec<OreDef>) -> Result<Self, OreTableError> {
        let mut seen = std::collections::HashSet::new();
        for ore in &ores {
            if !seen.insert(ore.ore_id) {
                return Err(OreTableError::DuplicateOre(ore.ore_id));
            }
        }
        Ok(Self { ores })
    }

    pub fn get(&self, id: OreId) -> Option<&OreDef> {
        self.ores.iter().find(|o| o.ore_id == id)
    }

    pub fn len(&self) -> usize {
        self.ores.len()
    }

    pub fn is_empty(&self) -> bool {
        self.ores.is_empty()
    }
}

/// Per-cell ore presence — "vein-based deposits, not uniform scatter"
/// (§13): a cell either has a deposit of a given ore at a given
/// richness, or it doesn't. `nexus_worldgen`'s noise pass is what would
/// actually populate a real realm's table; this crate only validates
/// and reads it (ADR-025).
#[derive(Clone, Copy, Debug, PartialEq, Serialize, Deserialize)]
pub struct OreDeposit {
    pub ore_id: OreId,
    /// A richness multiplier applied on top of `OreDef`'s per-tier
    /// base yield — a poor vein and a rich vein of the same ore use
    /// the same `OreDef`, differing only here.
    pub richness: f32,
}

#[derive(Debug, PartialEq, Eq, thiserror::Error)]
pub enum ClaimError {
    #[error("cell {0:?} is already claimed")]
    AlreadyClaimed(CellId),
    #[error("cell {0:?} is not claimed")]
    NotClaimed(CellId),
    #[error("player {0} may not act for this claim's owner")]
    NotAuthorized(nexus_social::PlayerId),
    #[error(transparent)]
    Economy(#[from] nexus_economy::EconomyError),
}
