//! Saving a sandbox zone's edits (ADR-006).
//!
//! A zone is rebuilt from its [`ZoneConfig`] (procedural terrain from the
//! seed) and then its edit log is replayed, so only the log is saved. That
//! keeps saves small (17 bytes an edit), and the same log is what the
//! network layer will send between players.
//!
//! # Format (version 1, little-endian)
//!
//! | Bytes | Field |
//! |---|---|
//! | 4 | magic `NXZE` |
//! | 2 | version (1) |
//! | 2 | reserved, 0 |
//! | 12 | chunk counts x, y, z (`u32`) |
//! | 4 | voxel size (`f32`) |
//! | 8 | seed (`u64`) |
//! | 4 | edit count (`u32`) |
//! | 17 each | edit: mode (`u8`, 0 = remove, 1 = add), centre x, y, z, radius (`f32`) |
//!
//! The header's config must match the zone the edits are loaded into: the
//! same edits on different terrain would make a different shape.

use crate::zone::{EditMode, SphereEdit, Zone, ZoneConfig};

/// First four bytes of every save.
pub const MAGIC: [u8; 4] = *b"NXZE";
/// Current format version.
pub const VERSION: u16 = 1;
/// Bytes before the first edit.
pub const HEADER_LEN: usize = 36;
/// Bytes per saved edit.
pub const EDIT_LEN: usize = 17;

#[derive(Debug, thiserror::Error, PartialEq)]
pub enum PersistError {
    #[error("not a zone edit save (bad magic)")]
    BadMagic,
    #[error("unsupported zone edit save version {0}")]
    UnsupportedVersion(u16),
    #[error("zone edit save is truncated")]
    Truncated,
    #[error("zone edit save has {0} unexpected trailing bytes")]
    TrailingBytes(usize),
    #[error("edits were saved for {saved:?} but the zone is {zone:?}")]
    ConfigMismatch { saved: ZoneConfig, zone: ZoneConfig },
    #[error("saved edit {0} is invalid")]
    BadEdit(usize),
}

/// Encodes `config` and `edits` in the format above.
pub fn encode(config: &ZoneConfig, edits: &[SphereEdit]) -> Vec<u8> {
    let mut out = Vec::with_capacity(HEADER_LEN + edits.len() * EDIT_LEN);
    out.extend_from_slice(&MAGIC);
    out.extend_from_slice(&VERSION.to_le_bytes());
    out.extend_from_slice(&0u16.to_le_bytes());
    for c in config.chunks {
        out.extend_from_slice(&c.to_le_bytes());
    }
    out.extend_from_slice(&config.voxel_size.to_le_bytes());
    out.extend_from_slice(&config.seed.to_le_bytes());
    out.extend_from_slice(&(edits.len() as u32).to_le_bytes());
    for e in edits {
        out.push(match e.mode {
            EditMode::Remove => 0,
            EditMode::Add => 1,
        });
        for v in [e.center[0], e.center[1], e.center[2], e.radius] {
            out.extend_from_slice(&v.to_le_bytes());
        }
    }
    out
}

/// Little-endian reader over a byte slice.
struct Reader<'a> {
    bytes: &'a [u8],
    pos: usize,
}

impl<'a> Reader<'a> {
    fn take<const N: usize>(&mut self) -> Result<[u8; N], PersistError> {
        let end = self.pos.checked_add(N).ok_or(PersistError::Truncated)?;
        let slice = self
            .bytes
            .get(self.pos..end)
            .ok_or(PersistError::Truncated)?;
        self.pos = end;
        Ok(slice.try_into().expect("slice has length N"))
    }
    fn u8(&mut self) -> Result<u8, PersistError> {
        Ok(self.take::<1>()?[0])
    }
    fn u16(&mut self) -> Result<u16, PersistError> {
        Ok(u16::from_le_bytes(self.take()?))
    }
    fn u32(&mut self) -> Result<u32, PersistError> {
        Ok(u32::from_le_bytes(self.take()?))
    }
    fn u64(&mut self) -> Result<u64, PersistError> {
        Ok(u64::from_le_bytes(self.take()?))
    }
    fn f32(&mut self) -> Result<f32, PersistError> {
        Ok(f32::from_le_bytes(self.take()?))
    }
}

/// Decodes a save into its config and edits, validating everything.
pub fn decode(bytes: &[u8]) -> Result<(ZoneConfig, Vec<SphereEdit>), PersistError> {
    let mut r = Reader { bytes, pos: 0 };
    if r.take::<4>().map_err(|_| PersistError::BadMagic)? != MAGIC {
        return Err(PersistError::BadMagic);
    }
    let version = r.u16()?;
    if version != VERSION {
        return Err(PersistError::UnsupportedVersion(version));
    }
    r.u16()?; // reserved
    let config = ZoneConfig {
        chunks: [r.u32()?, r.u32()?, r.u32()?],
        voxel_size: r.f32()?,
        seed: r.u64()?,
    };
    let count = r.u32()? as usize;
    // Check the length before allocating, so a corrupt count cannot ask
    // for gigabytes.
    let expected = count
        .checked_mul(EDIT_LEN)
        .and_then(|n| n.checked_add(HEADER_LEN))
        .ok_or(PersistError::Truncated)?;
    if bytes.len() < expected {
        return Err(PersistError::Truncated);
    }
    if bytes.len() > expected {
        return Err(PersistError::TrailingBytes(bytes.len() - expected));
    }
    let mut edits = Vec::with_capacity(count);
    for i in 0..count {
        let mode = match r.u8()? {
            0 => EditMode::Remove,
            1 => EditMode::Add,
            _ => return Err(PersistError::BadEdit(i)),
        };
        let center = [r.f32()?, r.f32()?, r.f32()?];
        let radius = r.f32()?;
        if center.iter().any(|c| !c.is_finite()) || !(radius.is_finite() && radius > 0.0) {
            return Err(PersistError::BadEdit(i));
        }
        edits.push(SphereEdit {
            center,
            radius,
            mode,
        });
    }
    Ok((config, edits))
}

impl Zone {
    /// This zone's config and edit log, in the save format.
    pub fn save_edits(&self) -> Vec<u8> {
        encode(self.config(), self.edits())
    }

    /// Replays saved edits onto this zone and returns how many were
    /// replayed. Meant for a zone freshly built from the same config: the
    /// edits are applied on top of whatever the zone holds now.
    ///
    /// The whole save is validated first, so on error the zone is
    /// unchanged. Every chunk may change, so re-mesh them all afterwards.
    pub fn load_edits(&mut self, bytes: &[u8]) -> Result<usize, PersistError> {
        let (saved, edits) = decode(bytes)?;
        let zone = *self.config();
        // Compare the voxel size bit for bit: the save stores the exact value.
        if saved.chunks != zone.chunks
            || saved.seed != zone.seed
            || saved.voxel_size.to_bits() != zone.voxel_size.to_bits()
        {
            return Err(PersistError::ConfigMismatch { saved, zone });
        }
        for e in &edits {
            self.apply_sphere(e.center, e.radius, e.mode);
        }
        Ok(edits.len())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn cfg() -> ZoneConfig {
        ZoneConfig {
            chunks: [2, 2, 1],
            voxel_size: 50.0,
            seed: 1969,
        }
    }

    /// A few digs and builds on seeded terrain.
    fn edited_zone() -> Zone {
        let mut zone = Zone::terrain(cfg()).unwrap();
        let edits = [
            ([800.0, 800.0, 600.0], 150.0, EditMode::Remove),
            ([1600.0, 900.0, 650.0], 220.0, EditMode::Remove),
            ([1200.0, 1500.0, 700.0], 180.0, EditMode::Add),
            ([1210.0, 1490.0, 900.0], 120.0, EditMode::Add),
            ([3150.0, 3150.0, 600.0], 300.0, EditMode::Remove), // straddles the zone edge
        ];
        for (c, r, m) in edits {
            zone.apply_sphere(c, r, m);
        }
        zone
    }

    fn assert_same_density(a: &Zone, b: &Zone) {
        let d = a.dims();
        for z in 0..=d[2] {
            for y in 0..=d[1] {
                for x in 0..=d[0] {
                    assert_eq!(
                        a.density(x, y, z).to_bits(),
                        b.density(x, y, z).to_bits(),
                        "density differs at {x},{y},{z}"
                    );
                }
            }
        }
    }

    #[test]
    fn edits_that_change_nothing_are_not_logged() {
        let mut zone = Zone::terrain(cfg()).unwrap();
        // Far outside the zone, and removing from open air above the terrain.
        assert!(zone
            .apply_sphere([-5000.0, 0.0, 0.0], 100.0, EditMode::Add)
            .is_none());
        assert!(zone
            .apply_sphere([800.0, 800.0, 1500.0], 100.0, EditMode::Remove)
            .is_none());
        assert!(zone.edits().is_empty());
        zone.apply_sphere([800.0, 800.0, 600.0], 150.0, EditMode::Remove)
            .unwrap();
        assert_eq!(zone.edits().len(), 1);
    }

    #[test]
    fn save_and_load_rebuilds_identical_terrain() {
        let edited = edited_zone();
        assert_eq!(edited.edits().len(), 5);
        let bytes = edited.save_edits();
        assert_eq!(bytes.len(), HEADER_LEN + 5 * EDIT_LEN);

        let mut loaded = Zone::terrain(cfg()).unwrap();
        assert_eq!(loaded.load_edits(&bytes), Ok(5));
        assert_eq!(loaded.edits(), edited.edits());
        assert_same_density(&edited, &loaded);
        // The meshes match too, so players see the same ground.
        for c in [[0, 0, 0], [1, 0, 0], [0, 1, 0], [1, 1, 0]] {
            let (a, b) = (edited.mesh_chunk(c).unwrap(), loaded.mesh_chunk(c).unwrap());
            assert_eq!(a.positions, b.positions);
            assert_eq!(a.indices, b.indices);
        }
        // Saving again gives the same bytes.
        assert_eq!(loaded.save_edits(), bytes);
    }

    #[test]
    fn empty_log_round_trips() {
        let zone = Zone::terrain(cfg()).unwrap();
        let bytes = zone.save_edits();
        assert_eq!(bytes.len(), HEADER_LEN);
        let mut loaded = Zone::terrain(cfg()).unwrap();
        assert_eq!(loaded.load_edits(&bytes), Ok(0));
        assert_same_density(&zone, &loaded);
    }

    #[test]
    fn config_mismatch_is_rejected_and_leaves_zone_unchanged() {
        let bytes = edited_zone().save_edits();
        for other in [
            ZoneConfig {
                seed: 1970,
                ..cfg()
            },
            ZoneConfig {
                chunks: [2, 2, 2],
                ..cfg()
            },
            ZoneConfig {
                voxel_size: 25.0,
                ..cfg()
            },
        ] {
            let mut zone = Zone::terrain(other).unwrap();
            let fresh = zone.clone();
            assert!(matches!(
                zone.load_edits(&bytes),
                Err(PersistError::ConfigMismatch { .. })
            ));
            assert!(zone.edits().is_empty());
            assert_same_density(&zone, &fresh);
        }
    }

    #[test]
    fn corrupt_saves_are_rejected() {
        let good = edited_zone().save_edits();
        let mut zone = Zone::terrain(cfg()).unwrap();

        assert_eq!(zone.load_edits(&[]), Err(PersistError::BadMagic));
        assert_eq!(zone.load_edits(b"NOPE"), Err(PersistError::BadMagic));

        let mut v2 = good.clone();
        v2[4..6].copy_from_slice(&2u16.to_le_bytes());
        assert_eq!(
            zone.load_edits(&v2),
            Err(PersistError::UnsupportedVersion(2))
        );

        assert_eq!(
            zone.load_edits(&good[..HEADER_LEN - 1]),
            Err(PersistError::Truncated)
        );
        assert_eq!(
            zone.load_edits(&good[..good.len() - 1]),
            Err(PersistError::Truncated)
        );

        let mut long = good.clone();
        long.push(0);
        assert_eq!(zone.load_edits(&long), Err(PersistError::TrailingBytes(1)));

        // An absurd edit count fails on length, without allocating for it.
        let mut huge = good[..HEADER_LEN].to_vec();
        huge[32..36].copy_from_slice(&u32::MAX.to_le_bytes());
        assert_eq!(zone.load_edits(&huge), Err(PersistError::Truncated));

        let mut bad_mode = good.clone();
        bad_mode[HEADER_LEN + EDIT_LEN] = 7; // second edit's mode byte
        assert_eq!(zone.load_edits(&bad_mode), Err(PersistError::BadEdit(1)));

        let mut bad_radius = good.clone();
        let r = HEADER_LEN + 13; // first edit's radius
        bad_radius[r..r + 4].copy_from_slice(&f32::NAN.to_le_bytes());
        assert_eq!(zone.load_edits(&bad_radius), Err(PersistError::BadEdit(0)));

        // Nothing above touched the zone.
        assert!(zone.edits().is_empty());
    }
}
