//! WorldZoneRegistry: the single source of truth for realms (ADR-004).
//!
//! Published versions are immutable. The "active" version of a realm is a
//! pointer, so a rollback is a pointer move and never an edit.

use std::collections::{BTreeMap, HashMap};

use thiserror::Error;

use crate::manifest::{ManifestError, ZoneProfile};

#[derive(Debug, Error, PartialEq)]
pub enum RegistryError {
    #[error(transparent)]
    Manifest(#[from] ManifestError),
    #[error("realm {id:?} version {version} is already registered with different content")]
    ImmutableVersion { id: String, version: u32 },
    #[error("realm {0:?} is not registered")]
    UnknownRealm(String),
    #[error("realm {id:?} has no version {version}")]
    UnknownVersion { id: String, version: u32 },
}

#[derive(Default)]
struct Realm {
    versions: BTreeMap<u32, ZoneProfile>,
    active: u32,
}

#[derive(Default)]
pub struct WorldZoneRegistry {
    realms: HashMap<String, Realm>,
}

impl WorldZoneRegistry {
    pub fn new() -> Self {
        Self::default()
    }

    /// Number of distinct realms.
    pub fn len(&self) -> usize {
        self.realms.len()
    }

    pub fn is_empty(&self) -> bool {
        self.realms.is_empty()
    }

    /// Register a validated manifest. Re-registering identical content is a
    /// no-op; different content under the same id and version is refused.
    /// A newly registered higher version becomes the active one.
    pub fn register(&mut self, profile: ZoneProfile) -> Result<(), RegistryError> {
        profile.validate()?;
        let realm = self.realms.entry(profile.id.clone()).or_default();
        if let Some(existing) = realm.versions.get(&profile.version) {
            return if *existing == profile {
                Ok(())
            } else {
                Err(RegistryError::ImmutableVersion {
                    id: profile.id,
                    version: profile.version,
                })
            };
        }
        if profile.version > realm.active {
            realm.active = profile.version;
        }
        realm.versions.insert(profile.version, profile);
        Ok(())
    }

    pub fn register_json(&mut self, text: &str) -> Result<(), RegistryError> {
        self.register(ZoneProfile::from_json(text)?)
    }

    /// The active version of a realm.
    pub fn active(&self, id: &str) -> Option<&ZoneProfile> {
        let realm = self.realms.get(id)?;
        realm.versions.get(&realm.active)
    }

    pub fn get(&self, id: &str, version: u32) -> Option<&ZoneProfile> {
        self.realms.get(id)?.versions.get(&version)
    }

    /// Move the active pointer to an already-published version (rollback or roll-forward).
    pub fn set_active(&mut self, id: &str, version: u32) -> Result<(), RegistryError> {
        let realm = self
            .realms
            .get_mut(id)
            .ok_or_else(|| RegistryError::UnknownRealm(id.to_string()))?;
        if !realm.versions.contains_key(&version) {
            return Err(RegistryError::UnknownVersion {
                id: id.to_string(),
                version,
            });
        }
        realm.active = version;
        Ok(())
    }

    /// Active profiles in a cluster, sorted by id for stable Atlas output.
    pub fn by_cluster(&self, cluster: &str) -> Vec<&ZoneProfile> {
        let mut found: Vec<&ZoneProfile> = self
            .realms
            .values()
            .filter_map(|r| r.versions.get(&r.active))
            .filter(|p| p.cluster == cluster)
            .collect();
        found.sort_by(|a, b| a.id.cmp(&b.id));
        found
    }

    /// Number of 12-slot Gate Halls needed for the current realm count.
    pub fn gate_halls_needed(&self) -> usize {
        self.len().div_ceil(GATE_SLOTS_PER_HALL)
    }
}

/// Gate slots in one Gate Hall (see the Concourse blockout spec).
pub const GATE_SLOTS_PER_HALL: usize = 12;
