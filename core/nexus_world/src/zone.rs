//! Sandbox zone: a bounded, editable voxel volume (ADR-003).
//!
//! # Coordinates
//!
//! A zone is `chunks[a] * CHUNK_SIZE` **cells** along each axis `a`, i.e.
//! density **samples** at integer points `0..=dims[a]`. Axis 2 is "up"
//! (matches Unreal's Z-up). World-unit positions (e.g. centimetres in
//! Unreal) are `sample * voxel_size`, relative to the zone origin.
//!
//! Samples on (or beyond) the zone's outer boundary always read as air, so
//! the solid is strictly interior and the combined mesh of all chunks is a
//! closed surface — terrain gets a bottom and walls instead of open edges.
//!
//! # Density
//!
//! Positive = solid, `<= 0` = air. Values are a signed distance in voxel
//! units, truncated to `±TRUNCATION`. Truncation keeps deep solid / deep
//! air regions bit-identical so the octree collapses them into single
//! uniform nodes.

use crate::mesher::{mesh_region, ChunkMesh};
use crate::noise::fbm;
use crate::octree::Octree;

/// Cells per chunk edge. ADR-003 budgets 64³ chunks; 32³ keeps re-meshing
/// after an edit comfortably inside a frame and gives finer-grained
/// section updates on the UE side.
pub const CHUNK_SIZE: i32 = 32;
/// Upper bound on chunks per axis (guards FFI callers against huge allocs).
pub const MAX_CHUNKS_PER_AXIS: u32 = 32;
/// Densities are clamped to `[-TRUNCATION, TRUNCATION]` (voxel units).
pub const TRUNCATION: f32 = 2.0;
/// Density of empty space.
pub const AIR: f32 = -TRUNCATION;
/// Density deep inside solid material.
pub const SOLID: f32 = TRUNCATION;

/// Construction parameters for a [`Zone`].
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct ZoneConfig {
    /// Chunk count per axis (x, y, z); each in `1..=MAX_CHUNKS_PER_AXIS`.
    pub chunks: [u32; 3],
    /// Edge length of one voxel in world units (> 0).
    pub voxel_size: f32,
    /// Seed for procedural terrain.
    pub seed: u64,
}

#[derive(Debug, thiserror::Error, PartialEq)]
pub enum ZoneError {
    #[error("chunk counts must each be in 1..={MAX_CHUNKS_PER_AXIS}, got {0:?}")]
    BadChunkCount([u32; 3]),
    #[error("voxel size must be finite and > 0, got {0}")]
    BadVoxelSize(f32),
}

/// Whether a sphere edit adds or removes material.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum EditMode {
    Add,
    Remove,
}

/// One recorded sphere edit, in zone-local world units.
///
/// A zone keeps every edit that changed it, in order. Replaying the log on
/// a zone freshly built from the same [`ZoneConfig`] rebuilds the edited
/// terrain bit for bit, because replay runs the same code as the live edit.
/// See [`crate::persist`] for the on-disk form.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct SphereEdit {
    pub center: [f32; 3],
    pub radius: f32,
    pub mode: EditMode,
}

/// Inclusive range of chunk coordinates.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct ChunkRange {
    pub min: [i32; 3],
    pub max: [i32; 3],
}

impl ChunkRange {
    pub fn contains(&self, c: [i32; 3]) -> bool {
        (0..3).all(|a| (self.min[a]..=self.max[a]).contains(&c[a]))
    }
}

/// An editable sandbox zone backed by a sparse voxel octree.
#[derive(Clone, Debug)]
pub struct Zone {
    config: ZoneConfig,
    /// Cells per axis (`chunks * CHUNK_SIZE`).
    dims: [i32; 3],
    octree: Octree,
    /// Every edit that changed the zone since it was built, in order.
    edits: Vec<SphereEdit>,
}

impl Zone {
    fn validate(config: &ZoneConfig) -> Result<[i32; 3], ZoneError> {
        if config
            .chunks
            .iter()
            .any(|&c| c == 0 || c > MAX_CHUNKS_PER_AXIS)
        {
            return Err(ZoneError::BadChunkCount(config.chunks));
        }
        if !(config.voxel_size.is_finite() && config.voxel_size > 0.0) {
            return Err(ZoneError::BadVoxelSize(config.voxel_size));
        }
        Ok(config.chunks.map(|c| c as i32 * CHUNK_SIZE))
    }

    /// Builds a zone whose density at sample `(x, y, z)` is `f(x, y, z)`
    /// clamped to `±TRUNCATION`.
    pub fn from_fn<F>(config: ZoneConfig, mut f: F) -> Result<Self, ZoneError>
    where
        F: FnMut(i32, i32, i32) -> f32,
    {
        let dims = Self::validate(&config)?;
        // Samples at index dims (and 0) are forced to air by `density`, so
        // only 0..dims is stored; with dims a multiple of the brick size, a
        // fully solid interior then collapses to uniform nodes entirely.
        let bounds = dims;
        let max = *bounds.iter().max().expect("3 axes") as u32;
        let octree = Octree::from_fn(max, AIR, bounds, |x, y, z| {
            f(x, y, z).clamp(-TRUNCATION, TRUNCATION)
        });
        Ok(Self {
            config,
            dims,
            octree,
            edits: Vec::new(),
        })
    }

    /// An all-air zone.
    pub fn empty(config: ZoneConfig) -> Result<Self, ZoneError> {
        let dims = Self::validate(&config)?;
        let max = *dims.iter().max().expect("3 axes");
        Ok(Self {
            config,
            dims,
            octree: Octree::new(max as u32, AIR),
            edits: Vec::new(),
        })
    }

    /// Procedural rolling-hills terrain: an fBm heightfield whose mean sits
    /// at 40% of the zone height.
    pub fn terrain(config: ZoneConfig) -> Result<Self, ZoneError> {
        let dims = Self::validate(&config)?;
        let (w, h) = ((dims[0] + 1) as usize, (dims[1] + 1) as usize);
        let height = dims[2] as f32;
        let (base, amp, scale) = (height * 0.4, height * 0.25, 48.0);
        let mut heights = vec![0.0f32; w * h];
        for y in 0..h {
            for x in 0..w {
                heights[x + y * w] =
                    base + amp * fbm(config.seed, x as f32 / scale, y as f32 / scale, 4);
            }
        }
        Self::from_fn(config, |x, y, z| {
            heights[x as usize + y as usize * w] - z as f32
        })
    }

    pub fn config(&self) -> &ZoneConfig {
        &self.config
    }

    /// Cells per axis.
    pub fn dims(&self) -> [i32; 3] {
        self.dims
    }

    pub fn octree(&self) -> &Octree {
        &self.octree
    }

    /// Every edit that changed this zone since it was built, oldest first.
    pub fn edits(&self) -> &[SphereEdit] {
        &self.edits
    }

    /// Density at sample `(x, y, z)`; boundary and outside samples are air.
    pub fn density(&self, x: i32, y: i32, z: i32) -> f32 {
        let d = self.dims;
        if x <= 0 || y <= 0 || z <= 0 || x >= d[0] || y >= d[1] || z >= d[2] {
            AIR
        } else {
            self.octree.get(x, y, z)
        }
    }

    /// Adds (`EditMode::Add`) or carves (`EditMode::Remove`) a sphere.
    /// `center` and `radius` are in zone-local world units.
    ///
    /// Returns the chunks whose meshes may have changed, or `None` if
    /// nothing changed (sphere outside the zone, non-finite input, ...).
    pub fn apply_sphere(
        &mut self,
        center: [f32; 3],
        radius: f32,
        mode: EditMode,
    ) -> Option<ChunkRange> {
        if !(radius.is_finite() && radius > 0.0) || center.iter().any(|c| !c.is_finite()) {
            return None;
        }
        let vs = self.config.voxel_size;
        let c = center.map(|v| v / vs);
        let r = radius / vs;
        // Only interior samples are stored meaningfully (boundary reads air).
        let reach = r + TRUNCATION;
        let mut lo = [0i32; 3];
        let mut hi = [0i32; 3];
        for a in 0..3 {
            lo[a] = ((c[a] - reach).floor().max(1.0)) as i32;
            hi[a] = ((c[a] + reach).ceil().min((self.dims[a] - 1) as f32)) as i32;
            if lo[a] > hi[a] {
                return None;
            }
        }
        let mut changed: Option<([i32; 3], [i32; 3])> = None;
        for z in lo[2]..=hi[2] {
            for y in lo[1]..=hi[1] {
                for x in lo[0]..=hi[0] {
                    let (dx, dy, dz) = (x as f32 - c[0], y as f32 - c[1], z as f32 - c[2]);
                    let sd =
                        (r - (dx * dx + dy * dy + dz * dz).sqrt()).clamp(-TRUNCATION, TRUNCATION);
                    let old = self.octree.get(x, y, z);
                    let new = match mode {
                        EditMode::Add => old.max(sd),
                        EditMode::Remove => old.min(-sd),
                    };
                    if new != old {
                        self.octree.set(x, y, z, new);
                        let p = [x, y, z];
                        changed = Some(match changed {
                            None => (p, p),
                            Some((mn, mx)) => (
                                [0, 1, 2].map(|a| mn[a].min(p[a])),
                                [0, 1, 2].map(|a| mx[a].max(p[a])),
                            ),
                        });
                    }
                }
            }
        }
        self.octree.collapse();
        let (mn, mx) = changed?;
        self.edits.push(SphereEdit {
            center,
            radius,
            mode,
        });
        // Cell `c` reads samples c..=c+1 for its corners and c-1..=c+2 for
        // normals, so a changed sample `s` affects cells s-2..=s+1.
        let mut range = ChunkRange {
            min: [0; 3],
            max: [0; 3],
        };
        for a in 0..3 {
            let last = self.config.chunks[a] as i32 - 1;
            range.min[a] = (mn[a] - 2).div_euclid(CHUNK_SIZE).clamp(0, last);
            range.max[a] = (mx[a] + 1).div_euclid(CHUNK_SIZE).clamp(0, last);
        }
        Some(range)
    }

    /// Meshes chunk `chunk`; `None` if the coordinate is outside the zone.
    /// Takes `&self` only, so several chunks of one zone may be meshed
    /// concurrently as long as no edit runs at the same time.
    pub fn mesh_chunk(&self, chunk: [i32; 3]) -> Option<ChunkMesh> {
        if (0..3).any(|a| chunk[a] < 0 || chunk[a] >= self.config.chunks[a] as i32) {
            return None;
        }
        let base = chunk.map(|c| c * CHUNK_SIZE);
        Some(mesh_region(
            |x, y, z| self.density(x, y, z),
            base,
            CHUNK_SIZE,
            self.config.voxel_size,
        ))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::HashMap;

    fn cfg(chunks: [u32; 3]) -> ZoneConfig {
        ZoneConfig {
            chunks,
            voxel_size: 1.0,
            seed: 7,
        }
    }

    fn sphere(center: [f32; 3], r: f32) -> impl Fn(i32, i32, i32) -> f32 {
        move |x, y, z| {
            let d = [
                x as f32 - center[0],
                y as f32 - center[1],
                z as f32 - center[2],
            ];
            r - (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]).sqrt()
        }
    }

    fn sub(a: [f32; 3], b: [f32; 3]) -> [f32; 3] {
        [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
    }

    fn cross(a: [f32; 3], b: [f32; 3]) -> [f32; 3] {
        [
            a[1] * b[2] - a[2] * b[1],
            a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0],
        ]
    }

    fn dot(a: [f32; 3], b: [f32; 3]) -> f32 {
        a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
    }

    fn assert_valid(mesh: &ChunkMesh) {
        assert_eq!(mesh.indices.len() % 3, 0);
        assert_eq!(mesh.positions.len(), mesh.normals.len());
        let n = mesh.positions.len() as u32;
        assert!(mesh.indices.iter().all(|&i| i < n), "index out of range");
        for nrm in &mesh.normals {
            let len = dot(*nrm, *nrm).sqrt();
            assert!((len - 1.0).abs() < 1e-4, "normal not unit: {nrm:?}");
        }
        for p in &mesh.positions {
            assert!(p.iter().all(|c| c.is_finite()));
        }
    }

    /// Every directed edge must appear exactly once and its reverse exactly
    /// once: a closed, consistently oriented 2-manifold.
    fn assert_closed(indices: &[u32]) {
        let mut edges: HashMap<(u32, u32), u32> = HashMap::new();
        for t in indices.as_chunks::<3>().0 {
            for k in 0..3 {
                let (a, b) = (t[k], t[(k + 1) % 3]);
                assert_ne!(a, b, "degenerate triangle");
                *edges.entry((a, b)).or_default() += 1;
            }
        }
        for (&(a, b), &count) in &edges {
            assert_eq!(count, 1, "directed edge {a}->{b} used {count} times");
            assert_eq!(edges.get(&(b, a)), Some(&1), "edge {a}->{b} has no twin");
        }
    }

    #[test]
    fn sphere_mesh_is_valid_closed_and_outward() {
        let center = [16.37, 15.81, 16.23];
        let r = 9.5;
        let zone = Zone::from_fn(cfg([1, 1, 1]), sphere(center, r)).unwrap();
        let mesh = zone.mesh_chunk([0, 0, 0]).unwrap();
        assert!(mesh.triangle_count() > 100);
        assert_valid(&mesh);
        assert_closed(&mesh.indices);
        for t in mesh.indices.as_chunks::<3>().0 {
            let [a, b, c] = [0, 1, 2].map(|k| mesh.positions[t[k] as usize]);
            let n = cross(sub(b, a), sub(c, a));
            let centroid = [0, 1, 2].map(|i| (a[i] + b[i] + c[i]) / 3.0);
            assert!(dot(n, sub(centroid, center)) > 0.0, "triangle faces inward");
        }
        for (p, nrm) in mesh.positions.iter().zip(&mesh.normals) {
            let d = sub(*p, center);
            let dist = dot(d, d).sqrt();
            assert!((dist - r).abs() < 0.1, "vertex off the sphere: {dist}");
            assert!(dot(*nrm, d) / dist > 0.95, "normal not radial");
        }
    }

    #[test]
    fn sphere_across_chunks_is_seamless() {
        // Sphere straddling the corner shared by 8 chunks; merging vertices
        // by exact position must reproduce one closed surface (no cracks).
        let center = [32.3, 31.6, 32.45];
        let zone = Zone::from_fn(cfg([2, 2, 2]), sphere(center, 12.2)).unwrap();
        let mut ids: HashMap<[u32; 3], u32> = HashMap::new();
        let mut merged = Vec::new();
        for z in 0..2 {
            for y in 0..2 {
                for x in 0..2 {
                    let m = zone.mesh_chunk([x, y, z]).unwrap();
                    assert!(!m.is_empty(), "chunk {x},{y},{z} empty");
                    assert_valid(&m);
                    for &i in &m.indices {
                        let key = m.positions[i as usize].map(f32::to_bits);
                        let next = ids.len() as u32;
                        merged.push(*ids.entry(key).or_insert(next));
                    }
                }
            }
        }
        assert_closed(&merged);
    }

    #[test]
    fn empty_and_full_chunks_produce_no_triangles() {
        let empty = Zone::empty(cfg([2, 2, 2])).unwrap();
        for c in [[0, 0, 0], [1, 1, 1], [0, 1, 0]] {
            assert!(empty.mesh_chunk(c).unwrap().is_empty());
        }
        // The middle chunk of a solid 3³ zone never touches the air boundary.
        let full = Zone::from_fn(cfg([3, 3, 3]), |_, _, _| SOLID).unwrap();
        let mid = full.mesh_chunk([1, 1, 1]).unwrap();
        assert!(mid.is_empty());
        assert!(mid.positions.is_empty());
        // ...while boundary chunks get the closing shell.
        assert!(!full.mesh_chunk([0, 0, 0]).unwrap().is_empty());
    }

    #[test]
    fn full_zone_shell_is_closed() {
        let full = Zone::from_fn(cfg([1, 1, 1]), |_, _, _| SOLID).unwrap();
        let mesh = full.mesh_chunk([0, 0, 0]).unwrap();
        assert_valid(&mesh);
        assert_closed(&mesh.indices);
    }

    #[test]
    fn solid_interior_is_sparse() {
        let full = Zone::from_fn(cfg([3, 3, 3]), |_, _, _| SOLID).unwrap();
        let s = full.octree().stats();
        // Stored samples are all SOLID; everything collapses.
        assert_eq!(s.bricks, 0, "{s:?}");
        assert_eq!(full.octree().get(50, 50, 50), SOLID);
    }

    #[test]
    fn add_sphere_creates_material() {
        let mut zone = Zone::empty(cfg([2, 2, 2])).unwrap();
        let range = zone
            .apply_sphere([20.0, 20.0, 20.0], 6.0, EditMode::Add)
            .expect("edit inside zone changes something");
        assert!(zone.density(20, 20, 20) > 0.0);
        assert!(zone.density(20, 20, 27) <= 0.0);
        assert_eq!(zone.density(50, 50, 50), AIR);
        assert!(range.contains([0, 0, 0]));
        let mesh = zone.mesh_chunk([0, 0, 0]).unwrap();
        assert!(!mesh.is_empty());
        assert_valid(&mesh);
        assert_closed(&mesh.indices);
    }

    #[test]
    fn remove_sphere_carves_material() {
        let mut zone = Zone::from_fn(cfg([2, 2, 2]), |_, _, _| SOLID).unwrap();
        let range = zone
            .apply_sphere([32.0, 32.0, 32.0], 5.0, EditMode::Remove)
            .unwrap();
        assert!(zone.density(32, 32, 32) <= 0.0);
        assert!(zone.density(32, 32, 40) > 0.0);
        // Edit touches the corner shared by all 8 chunks.
        assert_eq!(
            range,
            ChunkRange {
                min: [0, 0, 0],
                max: [1, 1, 1]
            }
        );
    }

    #[test]
    fn edit_range_is_local_and_includes_neighbours_at_seams() {
        let mut zone = Zone::empty(cfg([4, 4, 4])).unwrap();
        // Well inside chunk (1,1,1).
        let r = zone
            .apply_sphere([48.0, 48.0, 48.0], 3.0, EditMode::Add)
            .unwrap();
        assert_eq!(
            r,
            ChunkRange {
                min: [1, 1, 1],
                max: [1, 1, 1]
            }
        );
        // Right next to the x seam between chunk 1 and 2.
        let r = zone
            .apply_sphere([63.0, 48.0, 48.0], 3.0, EditMode::Add)
            .unwrap();
        assert_eq!(r.min[0], 1);
        assert_eq!(r.max[0], 2);
    }

    #[test]
    fn edits_respect_voxel_size() {
        let mut zone = Zone::empty(ZoneConfig {
            chunks: [1, 1, 1],
            voxel_size: 50.0,
            seed: 0,
        })
        .unwrap();
        // 800 world units = voxel 16; radius 200 = 4 voxels.
        zone.apply_sphere([800.0, 800.0, 800.0], 200.0, EditMode::Add)
            .unwrap();
        assert!(zone.density(16, 16, 19) > 0.0);
        assert!(zone.density(16, 16, 21) <= 0.0);
        let mesh = zone.mesh_chunk([0, 0, 0]).unwrap();
        for p in &mesh.positions {
            let d = sub(*p, [800.0, 800.0, 800.0]);
            assert!((dot(d, d).sqrt() - 200.0).abs() < 5.0);
        }
    }

    #[test]
    fn edits_outside_or_invalid_change_nothing() {
        let mut zone = Zone::empty(cfg([1, 1, 1])).unwrap();
        assert_eq!(
            zone.apply_sphere([-100.0, 0.0, 0.0], 5.0, EditMode::Add),
            None
        );
        assert_eq!(
            zone.apply_sphere([10.0, 10.0, 10.0], 0.0, EditMode::Add),
            None
        );
        assert_eq!(
            zone.apply_sphere([10.0, 10.0, 10.0], f32::NAN, EditMode::Add),
            None
        );
        assert_eq!(
            zone.apply_sphere([f32::INFINITY, 1.0, 1.0], 2.0, EditMode::Add),
            None
        );
        // Removing from empty space is a no-op too.
        assert_eq!(
            zone.apply_sphere([10.0, 10.0, 10.0], 3.0, EditMode::Remove),
            None
        );
        assert!(zone.mesh_chunk([0, 0, 0]).unwrap().is_empty());
    }

    #[test]
    fn mesh_chunk_rejects_out_of_range() {
        let zone = Zone::empty(cfg([2, 1, 1])).unwrap();
        assert!(zone.mesh_chunk([1, 0, 0]).is_some());
        assert!(zone.mesh_chunk([2, 0, 0]).is_none());
        assert!(zone.mesh_chunk([0, -1, 0]).is_none());
    }

    #[test]
    fn config_validation() {
        assert_eq!(
            Zone::empty(cfg([0, 1, 1])).unwrap_err(),
            ZoneError::BadChunkCount([0, 1, 1])
        );
        assert!(Zone::empty(cfg([1, MAX_CHUNKS_PER_AXIS + 1, 1])).is_err());
        let mut bad = cfg([1, 1, 1]);
        bad.voxel_size = -1.0;
        assert!(matches!(Zone::empty(bad), Err(ZoneError::BadVoxelSize(_))));
        bad.voxel_size = f32::NAN;
        assert!(Zone::empty(bad).is_err());
    }

    #[test]
    fn terrain_is_deterministic_seeded_and_closed() {
        let a = Zone::terrain(cfg([2, 2, 1])).unwrap();
        let b = Zone::terrain(cfg([2, 2, 1])).unwrap();
        let mut other = cfg([2, 2, 1]);
        other.seed = 8;
        let c = Zone::terrain(other).unwrap();
        let mut differs = false;
        for y in (1..64).step_by(5) {
            for x in (1..64).step_by(5) {
                for z in 1..32 {
                    assert_eq!(a.density(x, y, z), b.density(x, y, z));
                    differs |= a.density(x, y, z) != c.density(x, y, z);
                }
            }
        }
        assert!(differs, "seed had no effect");
        // Ground near the bottom, air near the top.
        assert!(a.density(10, 10, 1) > 0.0);
        assert!(a.density(10, 10, 31) <= 0.0);
        // The whole terrain block (4 chunks) merges into a closed surface.
        let mut ids: HashMap<[u32; 3], u32> = HashMap::new();
        let mut merged = Vec::new();
        for y in 0..2 {
            for x in 0..2 {
                let m = a.mesh_chunk([x, y, 0]).unwrap();
                assert!(!m.is_empty());
                assert_valid(&m);
                for &i in &m.indices {
                    let key = m.positions[i as usize].map(f32::to_bits);
                    let next = ids.len() as u32;
                    merged.push(*ids.entry(key).or_insert(next));
                }
            }
        }
        assert_closed(&merged);
    }
}
