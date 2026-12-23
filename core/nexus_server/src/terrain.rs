//! Sandbox terrain on the server (ADR-012): each zone's voxels, built from
//! the same seed as the game's, with the edits players have made, in the
//! order the server applied them. The edit log is saved in the game's own
//! format (`<data dir>/<zone id>.nxze`) and replayed on start-up.

use crate::ZoneDef;
use nexus_net::ZoneEdit;
use nexus_world::{ChunkMesh, ChunkRange, EditMode, Zone, ZoneConfig, CHUNK_SIZE};
use std::path::{Path, PathBuf};

/// One sandbox zone's terrain.
pub struct ZoneState {
    pub def: ZoneDef,
    zone: Zone,
    /// Edits not yet saved.
    dirty: bool,
}

impl ZoneState {
    /// Generates the zone's terrain as the game does for the same zone.
    pub fn build(def: &ZoneDef) -> Result<Self, String> {
        if (def.cell_cm - def.voxel_cm * CHUNK_SIZE as f32).abs() > 0.01 {
            return Err(format!(
                "{}: cell_cm must be {} voxels of voxel_cm",
                def.id, CHUNK_SIZE
            ));
        }
        let config = ZoneConfig {
            chunks: def.cells.map(|c| c.max(0) as u32),
            voxel_size: def.voxel_cm,
            seed: def.seed,
        };
        let zone = Zone::terrain(config).map_err(|e| format!("{}: {e}", def.id))?;
        Ok(Self {
            def: def.clone(),
            zone,
            dirty: false,
        })
    }

    /// Where this zone's edit log is saved under `dir`.
    pub fn save_path(&self, dir: &Path) -> PathBuf {
        let name: String = self
            .def
            .id
            .chars()
            .map(|c| {
                if c.is_alphanumeric() || c == '.' || c == '_' || c == '-' {
                    c
                } else {
                    '_'
                }
            })
            .collect();
        dir.join(format!("{name}.nxze"))
    }

    /// Replays a saved edit log; returns how many edits it held.
    pub fn load(&mut self, bytes: &[u8]) -> Result<usize, String> {
        self.zone.load_edits(bytes).map_err(|e| e.to_string())
    }

    /// Writes the edit log if it changed since the last save, beside the
    /// old file and then swapped in, so a crash can't leave half a file.
    pub fn save_if_dirty(&mut self, dir: &Path) -> std::io::Result<bool> {
        if !self.dirty {
            return Ok(false);
        }
        std::fs::create_dir_all(dir)?;
        let path = self.save_path(dir);
        let temp = path.with_extension("nxze.tmp");
        std::fs::write(&temp, self.zone.save_edits())?;
        std::fs::rename(&temp, &path)?;
        self.dirty = false;
        Ok(true)
    }

    /// Applies a sphere edit (centre relative to the zone's minimum
    /// corner, cm); returns the chunks it changed, or None if it changed
    /// nothing.
    pub fn apply(&mut self, center: [f32; 3], radius: f32, add: bool) -> Option<ChunkRange> {
        let mode = if add { EditMode::Add } else { EditMode::Remove };
        let range = self.zone.apply_sphere(center, radius, mode)?;
        self.dirty = true;
        Some(range)
    }

    pub fn edit_count(&self) -> usize {
        self.zone.edits().len()
    }

    /// The whole edit log, in order.
    pub fn edits(&self) -> Vec<ZoneEdit> {
        self.zone
            .edits()
            .iter()
            .map(|e| ZoneEdit {
                center: e.center,
                radius: e.radius,
                add: e.mode == EditMode::Add,
            })
            .collect()
    }

    /// Every chunk coordinate.
    pub fn all_chunks(&self) -> ChunkRange {
        ChunkRange {
            min: [0; 3],
            max: self.zone.config().chunks.map(|c| c as i32 - 1),
        }
    }

    pub fn mesh(&self, chunk: [i32; 3]) -> Option<ChunkMesh> {
        self.zone.mesh_chunk(chunk)
    }

    /// Is a world position (cm) inside the zone's box, grown by `margin`?
    pub fn contains_world(&self, p: [f32; 3], margin: f32) -> bool {
        let size = self
            .zone
            .config()
            .chunks
            .map(|c| c as f32 * self.def.cell_cm);
        (0..3).all(|i| {
            let local = p[i] - self.def.origin_cm[i];
            local >= -margin && local <= size[i] + margin
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn def() -> ZoneDef {
        ZoneDef {
            id: "Test.Zone".into(),
            origin_cm: [0.0; 3],
            cell_cm: 1600.0,
            cells: [1, 1, 1],
            voxel_cm: 50.0,
            seed: 7,
        }
    }

    #[test]
    fn edits_are_saved_and_replayed() {
        let dir = std::env::temp_dir().join(format!("nexus_server_terrain_{}", std::process::id()));
        let mut z = ZoneState::build(&def()).unwrap();
        assert!(z.apply([800.0, 800.0, 640.0], 200.0, false).is_some());
        assert_eq!(z.edit_count(), 1);
        assert!(z.save_if_dirty(&dir).unwrap());
        assert!(!z.save_if_dirty(&dir).unwrap(), "nothing new to save");

        let mut again = ZoneState::build(&def()).unwrap();
        let bytes = std::fs::read(z.save_path(&dir)).unwrap();
        assert_eq!(again.load(&bytes), Ok(1));
        assert_eq!(again.edits(), z.edits());
        // A zone with another seed refuses the log.
        let mut other = def();
        other.seed = 8;
        assert!(ZoneState::build(&other).unwrap().load(&bytes).is_err());
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn cell_size_must_be_a_chunk() {
        let mut bad = def();
        bad.cell_cm = 1000.0;
        assert!(ZoneState::build(&bad).is_err());
    }
}
