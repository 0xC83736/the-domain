//! Marching-cubes mesher.
//!
//! # Conventions
//!
//! - Density is **positive inside solid material** and `<= 0` in air; the
//!   surface is the `0` iso-level.
//! - Cell corner `i` sits at offset `(i & 1, (i >> 1) & 1, (i >> 2) & 1)`
//!   from the cell's minimum corner. Case index bit `i` is set when corner
//!   `i` is solid.
//! - Output triangles are wound so that `cross(b - a, c - a)` points out of
//!   the solid (towards air), i.e. counter-clockwise when viewed from the
//!   air side in a right-handed frame. Callers whose renderer expects the
//!   opposite winding (Unreal does) swap two indices per triangle.
//!
//! # Triangulation table
//!
//! Instead of the classic hand-written 256×16 table, the table is generated
//! once at start-up from first principles: on each of the six cube faces
//! the iso-contour is a set of segments between sign-changing edges, and
//! chaining those segments around the cube yields closed loops which are
//! fan-triangulated. Ambiguous faces (two diagonally opposite solid
//! corners) always *separate* the solid corners. That rule depends only on
//! the face's own four corners, so the two cells sharing a face always
//! agree, and the resulting surface is watertight across cells and chunks.

use std::sync::OnceLock;

/// Interpolated vertices are kept at least this far (in voxels) from either
/// end of their lattice edge.
const EDGE_EPS: f32 = 1e-3;

/// Mesh of one chunk. Positions are in zone-local world units (voxel index ×
/// voxel size); normals are unit length and point out of the solid.
#[derive(Clone, Debug, Default)]
pub struct ChunkMesh {
    pub positions: Vec<[f32; 3]>,
    pub normals: Vec<[f32; 3]>,
    pub indices: Vec<u32>,
}

impl ChunkMesh {
    pub fn triangle_count(&self) -> usize {
        self.indices.len() / 3
    }

    pub fn is_empty(&self) -> bool {
        self.indices.is_empty()
    }
}

#[inline]
fn corner_offset(c: usize) -> [i32; 3] {
    [(c & 1) as i32, ((c >> 1) & 1) as i32, ((c >> 2) & 1) as i32]
}

/// Edge `axis * 4 + k` runs along `axis` from its lower corner to
/// `lower | (1 << axis)`. Returns `(lower_corner, axis)` for all 12 edges.
fn edges() -> [(usize, usize); 12] {
    let mut out = [(0, 0); 12];
    for axis in 0..3 {
        let (u, v) = ((axis + 1) % 3, (axis + 2) % 3);
        for k in 0..4 {
            let lower = ((k & 1) << u) | (((k >> 1) & 1) << v);
            out[axis * 4 + k] = (lower, axis);
        }
    }
    out
}

fn edge_between(edges: &[(usize, usize); 12], a: usize, b: usize) -> usize {
    let lower = a.min(b);
    let axis = (a ^ b).trailing_zeros() as usize;
    edges
        .iter()
        .position(|&e| e == (lower, axis))
        .expect("corners differ in exactly one bit")
}

/// The six faces, each as four corners in counter-clockwise order when
/// viewed from outside the cube (`cross(q1 - q0, q2 - q0)` points outward).
fn faces() -> [[usize; 4]; 6] {
    let mut out = [[0; 4]; 6];
    for axis in 0..3 {
        let (u, v) = ((axis + 1) % 3, (axis + 2) % 3);
        for side in 0..2 {
            let mut q = [(0, 0), (1, 0), (1, 1), (0, 1)]
                .map(|(du, dv): (usize, usize)| (side << axis) | (du << u) | (dv << v));
            let p = q.map(corner_offset);
            let e1 = [0, 1, 2].map(|i| p[1][i] - p[0][i]);
            let e2 = [0, 1, 2].map(|i| p[2][i] - p[0][i]);
            let n = cross_i(e1, e2);
            let outward = if side == 1 { 1 } else { -1 };
            if n[axis] != outward {
                q.reverse();
            }
            out[axis * 2 + side] = q;
        }
    }
    out
}

fn cross_i(a: [i32; 3], b: [i32; 3]) -> [i32; 3] {
    [
        a[1] * b[2] - a[2] * b[1],
        a[2] * b[0] - a[0] * b[2],
        a[0] * b[1] - a[1] * b[0],
    ]
}

/// Triangles (as triples of edge indices) for one case.
fn triangulate_case(
    case: usize,
    edges: &[(usize, usize); 12],
    faces: &[[usize; 4]; 6],
) -> Vec<[u8; 3]> {
    let solid = |c: usize| case & (1 << c) != 0;
    // next[e] = the edge that follows `e` along its contour loop.
    let mut next = [u8::MAX; 12];
    for q in faces {
        for i in 0..4 {
            let (a, b) = (q[i], q[(i + 1) % 4]);
            if solid(a) || !solid(b) {
                continue; // not an air -> solid ("entering") edge
            }
            // Pair with the next solid -> air ("exiting") edge going CCW;
            // this separates diagonal solid corners on ambiguous faces.
            for step in 1..4 {
                let j = (i + step) % 4;
                let (c, d) = (q[j], q[(j + 1) % 4]);
                if solid(c) && !solid(d) {
                    next[edge_between(edges, a, b)] = edge_between(edges, c, d) as u8;
                    break;
                }
            }
        }
    }
    let mut tris = Vec::new();
    let mut visited = [false; 12];
    for start in 0..12 {
        if next[start] == u8::MAX || visited[start] {
            continue;
        }
        let mut cycle = Vec::new();
        let mut e = start;
        while !visited[e] {
            visited[e] = true;
            cycle.push(e as u8);
            e = next[e] as usize;
        }
        for k in 1..cycle.len().saturating_sub(1) {
            tris.push([cycle[0], cycle[k], cycle[k + 1]]);
        }
    }
    tris
}

struct Tables {
    edges: [(usize, usize); 12],
    cases: Vec<Vec<[u8; 3]>>,
}

fn tables() -> &'static Tables {
    static TABLES: OnceLock<Tables> = OnceLock::new();
    TABLES.get_or_init(|| {
        let edges = edges();
        let faces = faces();
        let cases = (0..256)
            .map(|c| triangulate_case(c, &edges, &faces))
            .collect();
        Tables { edges, cases }
    })
}

/// Meshes the `cells³` block of cells whose minimum corner is `base`
/// (in sample coordinates), reading densities through `density`.
///
/// `density` is sampled on `[base - 1, base + cells + 1]` per axis: one
/// extra layer on each side is needed for central-difference normals.
pub fn mesh_region<D>(density: D, base: [i32; 3], cells: i32, voxel_size: f32) -> ChunkMesh
where
    D: Fn(i32, i32, i32) -> f32,
{
    let t = tables();
    // Local sample grid with a one-sample apron: local index = global - base + 1.
    let p = (cells + 3) as usize;
    let mut grid = vec![0.0f32; p * p * p];
    for z in 0..p {
        for y in 0..p {
            for x in 0..p {
                grid[x + p * (y + p * z)] = density(
                    base[0] + x as i32 - 1,
                    base[1] + y as i32 - 1,
                    base[2] + z as i32 - 1,
                );
            }
        }
    }
    // Sample at cell-local coordinates (0..=cells, plus the apron at -1/cells+1).
    let s = |x: i32, y: i32, z: i32| {
        grid[(x + 1) as usize + p * ((y + 1) as usize + p * (z + 1) as usize)]
    };
    let grad = |x: i32, y: i32, z: i32| {
        [
            0.5 * (s(x + 1, y, z) - s(x - 1, y, z)),
            0.5 * (s(x, y + 1, z) - s(x, y - 1, z)),
            0.5 * (s(x, y, z + 1) - s(x, y, z - 1)),
        ]
    };

    // One vertex per sign-changing lattice edge, shared by all cells
    // touching that edge: cache indexed by (axis, lower endpoint).
    let n = (cells + 1) as usize;
    let mut cache = vec![u32::MAX; 3 * n * n * n];
    let mut mesh = ChunkMesh::default();

    for z in 0..cells {
        for y in 0..cells {
            for x in 0..cells {
                let mut case = 0usize;
                for c in 0..8 {
                    let o = corner_offset(c);
                    if s(x + o[0], y + o[1], z + o[2]) > 0.0 {
                        case |= 1 << c;
                    }
                }
                let tris = &t.cases[case];
                if tris.is_empty() {
                    continue;
                }
                for tri in tris {
                    for &e in tri {
                        let (lower, axis) = t.edges[e as usize];
                        let o = corner_offset(lower);
                        let p0 = [x + o[0], y + o[1], z + o[2]];
                        let key =
                            axis + 3 * (p0[0] as usize + n * (p0[1] as usize + n * p0[2] as usize));
                        if cache[key] == u32::MAX {
                            cache[key] = mesh.positions.len() as u32;
                            let mut p1 = p0;
                            p1[axis] += 1;
                            let d0 = s(p0[0], p0[1], p0[2]);
                            let d1 = s(p1[0], p1[1], p1[2]);
                            // Keep vertices strictly inside their edge so two
                            // edges sharing a lattice point never produce
                            // coincident vertices (exact-zero samples).
                            let tt = (d0 / (d0 - d1)).clamp(EDGE_EPS, 1.0 - EDGE_EPS);
                            let mut pos = [0.0f32; 3];
                            for i in 0..3 {
                                pos[i] = (base[i] + p0[i]) as f32 * voxel_size;
                            }
                            pos[axis] += tt * voxel_size;
                            let (g0, g1) = (grad(p0[0], p0[1], p0[2]), grad(p1[0], p1[1], p1[2]));
                            let mut nrm = [0.0f32; 3];
                            for i in 0..3 {
                                nrm[i] = -(g0[i] + (g1[i] - g0[i]) * tt);
                            }
                            let len = (nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]).sqrt();
                            if len > 1e-6 && len.is_finite() {
                                nrm = nrm.map(|c| c / len);
                            } else {
                                // Degenerate gradient: fall back to the edge
                                // direction, pointing from solid to air.
                                nrm = [0.0; 3];
                                nrm[axis] = if d0 > 0.0 { 1.0 } else { -1.0 };
                            }
                            mesh.positions.push(pos);
                            mesh.normals.push(nrm);
                        }
                        mesh.indices.push(cache[key]);
                    }
                }
            }
        }
    }
    mesh
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn faces_are_outward_ccw() {
        for (fi, q) in faces().iter().enumerate() {
            let p = q.map(corner_offset);
            let e1 = [0, 1, 2].map(|i| p[1][i] - p[0][i]);
            let e2 = [0, 1, 2].map(|i| p[2][i] - p[0][i]);
            let n = cross_i(e1, e2);
            let axis = fi / 2;
            assert_eq!(n[axis], if fi % 2 == 1 { 1 } else { -1 });
        }
    }

    #[test]
    fn trivial_cases_are_empty_and_others_use_each_crossed_edge() {
        let t = tables();
        assert!(t.cases[0].is_empty());
        assert!(t.cases[255].is_empty());
        for case in 1..255usize {
            let tris = &t.cases[case];
            assert!(!tris.is_empty(), "case {case} produced no triangles");
            for (e, &(lower, axis)) in t.edges.iter().enumerate() {
                let upper = lower | (1 << axis);
                let crossed = ((case >> lower) & 1) != ((case >> upper) & 1);
                let used = tris.iter().flatten().any(|&x| x as usize == e);
                assert_eq!(crossed, used, "case {case} edge {e}");
            }
        }
    }

    #[test]
    fn single_corner_case_faces_away_from_solid() {
        // Only corner 0 (the origin) solid: the triangle must face (1,1,1).
        let mesh = mesh_region(
            |x, y, z| if (x, y, z) == (0, 0, 0) { 1.0 } else { -1.0 },
            [0, 0, 0],
            1,
            1.0,
        );
        assert_eq!(mesh.triangle_count(), 1);
        let [a, b, c] = [0, 1, 2].map(|i| mesh.positions[mesh.indices[i] as usize]);
        let n = cross_f(sub(b, a), sub(c, a));
        assert!(n[0] > 0.0 && n[1] > 0.0 && n[2] > 0.0, "normal {n:?}");
    }

    pub(crate) fn sub(a: [f32; 3], b: [f32; 3]) -> [f32; 3] {
        [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
    }

    pub(crate) fn cross_f(a: [f32; 3], b: [f32; 3]) -> [f32; 3] {
        [
            a[1] * b[2] - a[2] * b[1],
            a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0],
        ]
    }
}
