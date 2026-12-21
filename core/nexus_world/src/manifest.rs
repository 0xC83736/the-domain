//! Realm manifest: the data that makes a realm a registry entry.
//!
//! A manifest is versioned and immutable once registered. See ADR-004.

use serde::{Deserialize, Serialize};
use thiserror::Error;

/// Hard ceiling on VRAM any realm may declare (the 6 GB minimum-spec budget).
pub const MAX_VRAM_MB: u32 = 6144;
/// Maximum avatars per shard a creator-owned realm may declare.
pub const CREATOR_MAX_AVATARS_PER_SHARD: u32 = 150;
/// Tolerance when checking that Nanite and SVO shares sum to one.
const SHARE_EPSILON: f32 = 1e-4;

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub enum Owner {
    FirstParty,
    Creator,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub enum BuildingRule {
    None,
    Claims,
    Open,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct WorldMode {
    pub nanite_share: f32,
    pub svo_share: f32,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Physics {
    /// Gravity in m/s^2 (Earth is 9.81).
    pub gravity: f32,
    /// Air control multiplier, 0.0 to 1.0.
    pub air_control: f32,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Lighting {
    pub preset: String,
    pub rt_reflections: bool,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Caps {
    pub avatars_per_shard: u32,
    pub npcs: u32,
    pub dynamic_props: u32,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Rules {
    pub pvp: bool,
    pub building: BuildingRule,
    pub economy: bool,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Portal {
    pub material: String,
    pub thumbnail: String,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Budget {
    pub vram_mb: u32,
    pub min_gpu: String,
    pub download_mb: u32,
}

/// One realm, as the registry stores it. Maps to the Unreal-side zone profile.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct ZoneProfile {
    pub id: String,
    pub version: u32,
    pub name: String,
    pub cluster: String,
    #[serde(default)]
    pub tags: Vec<String>,
    pub owner: Owner,
    pub mode: WorldMode,
    pub physics: Physics,
    pub lighting: Lighting,
    pub caps: Caps,
    pub rules: Rules,
    pub portal: Portal,
    pub budget: Budget,
}

#[derive(Debug, Error, PartialEq, Eq)]
pub enum ManifestError {
    #[error("invalid manifest JSON: {0}")]
    Parse(String),
    #[error("realm id {0:?} must be 1-64 characters of a-z, 0-9, '-' or '_'")]
    BadId(String),
    #[error("version must be at least 1")]
    BadVersion,
    #[error("{0} must not be empty")]
    Empty(&'static str),
    #[error("nanite_share and svo_share must each be 0..=1 and sum to 1")]
    BadShares,
    #[error("gravity must be greater than 0 and at most 30 m/s^2")]
    BadGravity,
    #[error("air_control must be within 0..=1")]
    BadAirControl,
    #[error("caps must all be greater than 0")]
    BadCaps,
    #[error("declared vram_mb {0} exceeds the {MAX_VRAM_MB} MB ceiling")]
    VramOverCeiling(u32),
    #[error("creator realms may declare at most {CREATOR_MAX_AVATARS_PER_SHARD} avatars per shard")]
    CreatorCapExceeded,
}

impl ZoneProfile {
    /// Parse a manifest from JSON and validate it.
    pub fn from_json(text: &str) -> Result<Self, ManifestError> {
        let profile: ZoneProfile =
            serde_json::from_str(text).map_err(|e| ManifestError::Parse(e.to_string()))?;
        profile.validate()?;
        Ok(profile)
    }

    pub fn to_json(&self) -> String {
        serde_json::to_string_pretty(self).expect("ZoneProfile always serialises")
    }

    /// Check every invariant the registry relies on.
    pub fn validate(&self) -> Result<(), ManifestError> {
        let id_ok = !self.id.is_empty()
            && self.id.len() <= 64
            && self
                .id
                .chars()
                .all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '-' || c == '_');
        if !id_ok {
            return Err(ManifestError::BadId(self.id.clone()));
        }
        if self.version < 1 {
            return Err(ManifestError::BadVersion);
        }
        if self.name.trim().is_empty() {
            return Err(ManifestError::Empty("name"));
        }
        if self.cluster.trim().is_empty() {
            return Err(ManifestError::Empty("cluster"));
        }
        let (n, s) = (self.mode.nanite_share, self.mode.svo_share);
        let in_range = |x: f32| (0.0..=1.0).contains(&x);
        if !in_range(n) || !in_range(s) || (n + s - 1.0).abs() > SHARE_EPSILON {
            return Err(ManifestError::BadShares);
        }
        if !(self.physics.gravity > 0.0 && self.physics.gravity <= 30.0) {
            return Err(ManifestError::BadGravity);
        }
        if !in_range(self.physics.air_control) {
            return Err(ManifestError::BadAirControl);
        }
        let c = &self.caps;
        if c.avatars_per_shard == 0 || c.npcs == 0 || c.dynamic_props == 0 {
            return Err(ManifestError::BadCaps);
        }
        if self.budget.vram_mb > MAX_VRAM_MB {
            return Err(ManifestError::VramOverCeiling(self.budget.vram_mb));
        }
        if self.owner == Owner::Creator && c.avatars_per_shard > CREATOR_MAX_AVATARS_PER_SHARD {
            return Err(ManifestError::CreatorCapExceeded);
        }
        Ok(())
    }
}
