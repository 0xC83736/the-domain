//! C ABI for sandbox zones, consumed by the NexusCore UE plugin
//! (`plugins/NexusCore/Source/NexusCore/Public/NexusZoneFFI.h`).
//!
//! Symbols use the `nexus_zone_` prefix; `nexus_world_*` is already taken by
//! the ECS bridge in `nexus_ecs`.
//!
//! # Ownership rules
//!
//! - [`nexus_zone_create`] returns an owned `Zone*`; release it with exactly
//!   one call to [`nexus_zone_destroy`].
//! - [`nexus_zone_mesh_chunk`] returns an owned, independent `ChunkMesh*`
//!   (it does not borrow the zone, so it may outlive it); release it with
//!   exactly one call to [`nexus_zone_mesh_destroy`].
//! - [`nexus_zone_mesh_view`] fills a [`NexusMeshView`] whose pointers
//!   *borrow* the mesh: they stay valid until that mesh is destroyed. Copy
//!   the data out before calling [`nexus_zone_mesh_destroy`].
//!
//! # Null safety
//!
//! Every function accepts null pointers and treats them as a no-op /
//! failure (null or `false` return) instead of dereferencing them.
//!
//! # Threading
//!
//! A zone has no internal locking. `nexus_zone_mesh_chunk` only reads the
//! zone, so it may run on several threads at once for the same zone, but
//! never concurrently with `nexus_zone_apply_sphere` or `nexus_zone_destroy`
//! on that zone.

use std::ptr;

use crate::mesher::ChunkMesh;
use crate::zone::{EditMode, Zone, ZoneConfig};

/// Zone construction parameters (C layout).
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct NexusZoneDesc {
    pub chunks_x: u32,
    pub chunks_y: u32,
    pub chunks_z: u32,
    /// Voxel edge length in world units (Unreal: centimetres).
    pub voxel_size: f32,
    pub seed: u64,
}

/// Inclusive chunk-coordinate range (C layout).
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct NexusChunkRange {
    pub min_x: i32,
    pub min_y: i32,
    pub min_z: i32,
    pub max_x: i32,
    pub max_y: i32,
    pub max_z: i32,
}

/// Borrowed view of a [`ChunkMesh`] (C layout).
///
/// - `positions` / `normals`: `vertex_count * 3` floats each, xyz
///   interleaved; positions are zone-local world units, normals unit length.
/// - `indices`: `index_count` (a multiple of 3) `u32`s, triangles wound so
///   that `cross(b - a, c - a)` points out of the solid.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct NexusMeshView {
    pub positions: *const f32,
    pub normals: *const f32,
    pub vertex_count: u32,
    pub indices: *const u32,
    pub index_count: u32,
}

impl Default for NexusMeshView {
    fn default() -> Self {
        Self {
            positions: ptr::null(),
            normals: ptr::null(),
            vertex_count: 0,
            indices: ptr::null(),
            index_count: 0,
        }
    }
}

/// Creates a zone filled with procedural terrain. Returns null if `desc` is
/// null or invalid (chunk counts outside `1..=32`, non-positive voxel size).
///
/// # Safety
/// `desc` must be null or point to a valid `NexusZoneDesc`.
#[no_mangle]
pub unsafe extern "C" fn nexus_zone_create(desc: *const NexusZoneDesc) -> *mut Zone {
    let Some(desc) = desc.as_ref() else {
        return ptr::null_mut();
    };
    let config = ZoneConfig {
        chunks: [desc.chunks_x, desc.chunks_y, desc.chunks_z],
        voxel_size: desc.voxel_size,
        seed: desc.seed,
    };
    match Zone::terrain(config) {
        Ok(zone) => Box::into_raw(Box::new(zone)),
        Err(_) => ptr::null_mut(),
    }
}

/// # Safety
/// `zone` must be null or a pointer returned by [`nexus_zone_create`] that
/// has not been destroyed yet.
#[no_mangle]
pub unsafe extern "C" fn nexus_zone_destroy(zone: *mut Zone) {
    if !zone.is_null() {
        drop(Box::from_raw(zone));
    }
}

/// Writes the zone's chunk counts. Returns `false` if any pointer is null.
///
/// # Safety
/// `zone` must be null or a live zone; the out pointers null or writable.
#[no_mangle]
pub unsafe extern "C" fn nexus_zone_chunk_counts(
    zone: *const Zone,
    out_x: *mut u32,
    out_y: *mut u32,
    out_z: *mut u32,
) -> bool {
    let Some(zone) = zone.as_ref() else {
        return false;
    };
    if out_x.is_null() || out_y.is_null() || out_z.is_null() {
        return false;
    }
    let [x, y, z] = zone.config().chunks;
    *out_x = x;
    *out_y = y;
    *out_z = z;
    true
}

/// Adds (`add = true`) or removes material in a sphere given in zone-local
/// world units. Returns `true` if any voxel changed, in which case the
/// chunks needing a re-mesh are written to `out_range` (if non-null).
///
/// # Safety
/// `zone` must be null or a live zone not used concurrently elsewhere;
/// `out_range` must be null or writable.
#[no_mangle]
pub unsafe extern "C" fn nexus_zone_apply_sphere(
    zone: *mut Zone,
    x: f32,
    y: f32,
    z: f32,
    radius: f32,
    add: bool,
    out_range: *mut NexusChunkRange,
) -> bool {
    let Some(zone) = zone.as_mut() else {
        return false;
    };
    let mode = if add { EditMode::Add } else { EditMode::Remove };
    match zone.apply_sphere([x, y, z], radius, mode) {
        Some(r) => {
            if let Some(out) = out_range.as_mut() {
                *out = NexusChunkRange {
                    min_x: r.min[0],
                    min_y: r.min[1],
                    min_z: r.min[2],
                    max_x: r.max[0],
                    max_y: r.max[1],
                    max_z: r.max[2],
                };
            }
            true
        }
        None => false,
    }
}

/// Meshes one chunk. Returns an owned mesh (possibly with zero triangles),
/// or null if `zone` is null or the chunk coordinate is out of range.
///
/// # Safety
/// `zone` must be null or a live zone (see the module threading notes).
#[no_mangle]
pub unsafe extern "C" fn nexus_zone_mesh_chunk(
    zone: *const Zone,
    cx: i32,
    cy: i32,
    cz: i32,
) -> *mut ChunkMesh {
    match zone.as_ref().and_then(|z| z.mesh_chunk([cx, cy, cz])) {
        Some(mesh) => Box::into_raw(Box::new(mesh)),
        None => ptr::null_mut(),
    }
}

/// Fills `out_view` with borrowed pointers into `mesh`. Returns `false`
/// (leaving `out_view` untouched) if either pointer is null.
///
/// # Safety
/// `mesh` must be null or a live mesh from [`nexus_zone_mesh_chunk`];
/// `out_view` null or writable.
#[no_mangle]
pub unsafe extern "C" fn nexus_zone_mesh_view(
    mesh: *const ChunkMesh,
    out_view: *mut NexusMeshView,
) -> bool {
    let (Some(mesh), Some(out)) = (mesh.as_ref(), out_view.as_mut()) else {
        return false;
    };
    *out = NexusMeshView {
        positions: mesh.positions.as_ptr().cast(),
        normals: mesh.normals.as_ptr().cast(),
        vertex_count: mesh.positions.len() as u32,
        indices: mesh.indices.as_ptr(),
        index_count: mesh.indices.len() as u32,
    };
    true
}

/// # Safety
/// `mesh` must be null or a pointer returned by [`nexus_zone_mesh_chunk`]
/// that has not been destroyed yet.
#[no_mangle]
pub unsafe extern "C" fn nexus_zone_mesh_destroy(mesh: *mut ChunkMesh) {
    if !mesh.is_null() {
        drop(Box::from_raw(mesh));
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::slice;

    fn desc() -> NexusZoneDesc {
        NexusZoneDesc {
            chunks_x: 2,
            chunks_y: 2,
            chunks_z: 1,
            voxel_size: 50.0,
            seed: 1337,
        }
    }

    #[test]
    fn null_safety() {
        unsafe {
            assert!(nexus_zone_create(ptr::null()).is_null());
            nexus_zone_destroy(ptr::null_mut());
            let (mut x, mut y, mut z) = (0, 0, 0);
            assert!(!nexus_zone_chunk_counts(
                ptr::null(),
                &mut x,
                &mut y,
                &mut z
            ));
            let mut range = NexusChunkRange::default();
            assert!(!nexus_zone_apply_sphere(
                ptr::null_mut(),
                0.0,
                0.0,
                0.0,
                100.0,
                true,
                &mut range
            ));
            assert!(nexus_zone_mesh_chunk(ptr::null(), 0, 0, 0).is_null());
            let mut view = NexusMeshView::default();
            assert!(!nexus_zone_mesh_view(ptr::null(), &mut view));
            nexus_zone_mesh_destroy(ptr::null_mut());

            let zone = nexus_zone_create(&desc());
            assert!(!zone.is_null());
            assert!(!nexus_zone_chunk_counts(
                zone,
                ptr::null_mut(),
                &mut y,
                &mut z
            ));
            let mesh = nexus_zone_mesh_chunk(zone, 0, 0, 0);
            assert!(!mesh.is_null());
            assert!(!nexus_zone_mesh_view(mesh, ptr::null_mut()));
            nexus_zone_mesh_destroy(mesh);
            nexus_zone_destroy(zone);
        }
    }

    #[test]
    fn invalid_desc_returns_null() {
        let mut d = desc();
        d.chunks_y = 0;
        assert!(unsafe { nexus_zone_create(&d) }.is_null());
        let mut d = desc();
        d.voxel_size = 0.0;
        assert!(unsafe { nexus_zone_create(&d) }.is_null());
    }

    #[test]
    fn create_mesh_edit_roundtrip() {
        unsafe {
            let zone = nexus_zone_create(&desc());
            assert!(!zone.is_null());
            let (mut x, mut y, mut z) = (0, 0, 0);
            assert!(nexus_zone_chunk_counts(zone, &mut x, &mut y, &mut z));
            assert_eq!((x, y, z), (2, 2, 1));

            assert!(nexus_zone_mesh_chunk(zone, 2, 0, 0).is_null());
            assert!(nexus_zone_mesh_chunk(zone, 0, 0, -1).is_null());

            let mesh = nexus_zone_mesh_chunk(zone, 0, 0, 0);
            let mut view = NexusMeshView::default();
            assert!(nexus_zone_mesh_view(mesh, &mut view));
            assert!(view.index_count > 0);
            assert_eq!(view.index_count % 3, 0);
            let idx = slice::from_raw_parts(view.indices, view.index_count as usize);
            assert!(idx.iter().all(|&i| i < view.vertex_count));
            let normals = slice::from_raw_parts(view.normals, view.vertex_count as usize * 3);
            for n in normals.as_chunks::<3>().0 {
                let len = (n[0] * n[0] + n[1] * n[1] + n[2] * n[2]).sqrt();
                assert!((len - 1.0).abs() < 1e-4);
            }
            let before = view.index_count;
            nexus_zone_mesh_destroy(mesh);

            // Carve a big hole in the middle of chunk (0,0,0)
            // (zone height is 32 voxels * 50 = 1600; terrain mean at 640).
            let mut range = NexusChunkRange::default();
            assert!(nexus_zone_apply_sphere(
                zone, 800.0, 800.0, 640.0, 400.0, false, &mut range
            ));
            assert_eq!(
                range,
                NexusChunkRange {
                    min_x: 0,
                    min_y: 0,
                    min_z: 0,
                    max_x: 0,
                    max_y: 0,
                    max_z: 0
                }
            );
            let mesh = nexus_zone_mesh_chunk(zone, 0, 0, 0);
            assert!(nexus_zone_mesh_view(mesh, &mut view));
            assert_ne!(view.index_count, before, "edit did not change the mesh");
            nexus_zone_mesh_destroy(mesh);

            // Edits outside the zone report no change; null out_range is fine.
            assert!(!nexus_zone_apply_sphere(
                zone,
                -5000.0,
                0.0,
                0.0,
                100.0,
                true,
                ptr::null_mut()
            ));
            assert!(nexus_zone_apply_sphere(
                zone,
                800.0,
                800.0,
                640.0,
                200.0,
                true,
                ptr::null_mut()
            ));
            nexus_zone_destroy(zone);
        }
    }

    #[test]
    fn mesh_outlives_zone() {
        unsafe {
            let zone = nexus_zone_create(&desc());
            let mesh = nexus_zone_mesh_chunk(zone, 1, 1, 0);
            nexus_zone_destroy(zone);
            let mut view = NexusMeshView::default();
            assert!(nexus_zone_mesh_view(mesh, &mut view));
            assert!(view.vertex_count > 0);
            nexus_zone_mesh_destroy(mesh);
        }
    }
}
