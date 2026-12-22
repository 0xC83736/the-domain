//! Sparse voxel octree (SVO) holding one `f32` signed-density sample per
//! integer lattice point.
//!
//! # Data layout
//!
//! The tree covers a cube of `size³` samples, where `size` is a power of two
//! no smaller than [`BRICK`]. Every node is one of:
//!
//! - [`Node::Uniform`]: every sample inside the node's cube has the same
//!   value. Big solid or empty regions collapse to a single node, which is
//!   what makes the structure sparse.
//! - [`Node::Branch`]: eight equally sized children. Child `i` covers the
//!   octant whose offset is `(i & 1, (i >> 1) & 1, (i >> 2) & 1) * half`.
//! - [`Node::Brick`]: only at node size == [`BRICK`]; a dense `BRICK³` array
//!   in x-fastest order (`x + y * BRICK + z * BRICK²`).
//!
//! Samples outside the cube read back as the tree's `outside` value; writes
//! outside the cube are rejected.

use std::array;

/// Edge length (in samples) of a dense leaf brick.
pub const BRICK: u32 = 8;
const BRICK_VOL: usize = (BRICK * BRICK * BRICK) as usize;

#[derive(Clone, Debug)]
enum Node {
    Uniform(f32),
    Branch(Box<[Node; 8]>),
    Brick(Box<[f32; BRICK_VOL]>),
}

/// Node counts, mainly for tests and diagnostics.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct OctreeStats {
    pub branches: usize,
    pub bricks: usize,
    pub uniform: usize,
}

/// Sparse voxel octree of density samples. See the module docs for layout.
#[derive(Clone, Debug)]
pub struct Octree {
    root: Node,
    size: u32,
    outside: f32,
}

#[inline]
fn brick_index(x: u32, y: u32, z: u32) -> usize {
    (x + y * BRICK + z * BRICK * BRICK) as usize
}

#[inline]
fn child_index(x: u32, y: u32, z: u32, half: u32) -> usize {
    (x >= half) as usize | ((y >= half) as usize) << 1 | ((z >= half) as usize) << 2
}

impl Octree {
    /// An octree covering at least `min_size³` samples, all equal to `value`
    /// (which is also the value read back outside the cube).
    pub fn new(min_size: u32, value: f32) -> Self {
        Self {
            root: Node::Uniform(value),
            size: Self::size_for(min_size),
            outside: value,
        }
    }

    /// Builds a tree by sampling `f` at every lattice point `p` with
    /// `0 <= p < bounds` (per axis). Points outside `bounds` (but inside the
    /// power-of-two cube) get `outside`. Homogeneous regions are collapsed
    /// while building, so memory stays proportional to the surface area.
    pub fn from_fn<F>(min_size: u32, outside: f32, bounds: [i32; 3], mut f: F) -> Self
    where
        F: FnMut(i32, i32, i32) -> f32,
    {
        let size = Self::size_for(min_size);
        let root = build([0, 0, 0], size, outside, bounds, &mut f);
        Self {
            root,
            size,
            outside,
        }
    }

    fn size_for(min_size: u32) -> u32 {
        min_size.max(BRICK).next_power_of_two()
    }

    /// Edge length of the covered cube, in samples.
    pub fn size(&self) -> u32 {
        self.size
    }

    /// Value returned for lookups outside the covered cube.
    pub fn outside(&self) -> f32 {
        self.outside
    }

    fn in_bounds(&self, x: i32, y: i32, z: i32) -> bool {
        let s = self.size as i64;
        (0..s).contains(&(x as i64)) && (0..s).contains(&(y as i64)) && (0..s).contains(&(z as i64))
    }

    /// Reads the sample at `(x, y, z)`.
    pub fn get(&self, x: i32, y: i32, z: i32) -> f32 {
        if !self.in_bounds(x, y, z) {
            return self.outside;
        }
        let (mut x, mut y, mut z) = (x as u32, y as u32, z as u32);
        let mut node = &self.root;
        let mut half = self.size / 2;
        loop {
            match node {
                Node::Uniform(v) => return *v,
                Node::Brick(b) => return b[brick_index(x, y, z)],
                Node::Branch(children) => {
                    node = &children[child_index(x, y, z, half)];
                    x &= half - 1;
                    y &= half - 1;
                    z &= half - 1;
                    half /= 2;
                }
            }
        }
    }

    /// Writes the sample at `(x, y, z)`, subdividing uniform nodes as needed.
    /// Returns `false` (and changes nothing) if the point is outside the cube.
    /// Call [`Octree::collapse`] after a batch of writes to re-merge regions
    /// that became homogeneous.
    pub fn set(&mut self, x: i32, y: i32, z: i32, value: f32) -> bool {
        if !self.in_bounds(x, y, z) {
            return false;
        }
        set_rec(
            &mut self.root,
            self.size,
            x as u32,
            y as u32,
            z as u32,
            value,
        );
        true
    }

    /// Merges every brick/branch whose samples are all equal back into a
    /// single uniform node.
    pub fn collapse(&mut self) {
        collapse_rec(&mut self.root);
    }

    /// Counts nodes by kind.
    pub fn stats(&self) -> OctreeStats {
        let mut s = OctreeStats::default();
        stats_rec(&self.root, &mut s);
        s
    }
}

fn set_rec(node: &mut Node, size: u32, x: u32, y: u32, z: u32, value: f32) {
    if let Node::Uniform(u) = *node {
        if u == value {
            return;
        }
        *node = if size == BRICK {
            Node::Brick(Box::new([u; BRICK_VOL]))
        } else {
            Node::Branch(Box::new(array::from_fn(|_| Node::Uniform(u))))
        };
    }
    match node {
        Node::Brick(b) => b[brick_index(x, y, z)] = value,
        Node::Branch(children) => {
            let half = size / 2;
            let m = half - 1;
            set_rec(
                &mut children[child_index(x, y, z, half)],
                half,
                x & m,
                y & m,
                z & m,
                value,
            );
        }
        Node::Uniform(_) => unreachable!("uniform node was subdivided above"),
    }
}

/// Returns `Some(v)` if the node is (now) uniform with value `v`.
fn collapse_rec(node: &mut Node) -> Option<f32> {
    let uniform = match node {
        Node::Uniform(v) => return Some(*v),
        Node::Brick(b) => {
            let v = b[0];
            b.iter().all(|&s| s == v).then_some(v)
        }
        Node::Branch(children) => {
            let mut vals = [None; 8];
            for (val, child) in vals.iter_mut().zip(children.iter_mut()) {
                *val = collapse_rec(child);
            }
            match vals[0] {
                Some(v) if vals.iter().all(|&o| o == Some(v)) => Some(v),
                _ => None,
            }
        }
    };
    if let Some(v) = uniform {
        *node = Node::Uniform(v);
    }
    uniform
}

fn stats_rec(node: &Node, s: &mut OctreeStats) {
    match node {
        Node::Uniform(_) => s.uniform += 1,
        Node::Brick(_) => s.bricks += 1,
        Node::Branch(children) => {
            s.branches += 1;
            children.iter().for_each(|c| stats_rec(c, s));
        }
    }
}

fn build<F>(origin: [i32; 3], size: u32, outside: f32, bounds: [i32; 3], f: &mut F) -> Node
where
    F: FnMut(i32, i32, i32) -> f32,
{
    if (0..3).any(|a| origin[a] >= bounds[a]) {
        return Node::Uniform(outside);
    }
    if size == BRICK {
        let mut b = Box::new([0.0f32; BRICK_VOL]);
        let n = BRICK as i32;
        for z in 0..n {
            for y in 0..n {
                for x in 0..n {
                    let (gx, gy, gz) = (origin[0] + x, origin[1] + y, origin[2] + z);
                    let inside = gx < bounds[0] && gy < bounds[1] && gz < bounds[2];
                    b[brick_index(x as u32, y as u32, z as u32)] =
                        if inside { f(gx, gy, gz) } else { outside };
                }
            }
        }
        let v = b[0];
        return if b.iter().all(|&s| s == v) {
            Node::Uniform(v)
        } else {
            Node::Brick(b)
        };
    }
    let half = size / 2;
    let h = half as i32;
    let children: [Node; 8] = array::from_fn(|i| {
        let o = [
            origin[0] + (i as i32 & 1) * h,
            origin[1] + ((i as i32 >> 1) & 1) * h,
            origin[2] + ((i as i32 >> 2) & 1) * h,
        ];
        build(o, half, outside, bounds, f)
    });
    if let Node::Uniform(v) = children[0] {
        if children
            .iter()
            .all(|c| matches!(c, Node::Uniform(u) if *u == v))
        {
            return Node::Uniform(v);
        }
    }
    Node::Branch(Box::new(children))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn size_is_power_of_two_at_least_brick() {
        assert_eq!(Octree::new(1, 0.0).size(), BRICK);
        assert_eq!(Octree::new(33, 0.0).size(), 64);
        assert_eq!(Octree::new(64, 0.0).size(), 64);
    }

    #[test]
    fn insert_then_lookup() {
        let mut t = Octree::new(64, -1.0);
        let points = [
            (0, 0, 0),
            (63, 63, 63),
            (5, 40, 17),
            (31, 32, 33),
            (8, 8, 8),
        ];
        for (i, &(x, y, z)) in points.iter().enumerate() {
            assert!(t.set(x, y, z, i as f32 + 0.5));
        }
        for (i, &(x, y, z)) in points.iter().enumerate() {
            assert_eq!(t.get(x, y, z), i as f32 + 0.5);
        }
        // Untouched neighbours keep the fill value.
        assert_eq!(t.get(1, 0, 0), -1.0);
        assert_eq!(t.get(62, 63, 63), -1.0);
    }

    #[test]
    fn outside_reads_default_and_rejects_writes() {
        let mut t = Octree::new(16, 3.0);
        assert_eq!(t.get(-1, 0, 0), 3.0);
        assert_eq!(t.get(0, 16, 0), 3.0);
        assert!(!t.set(16, 0, 0, 1.0));
        assert!(!t.set(0, 0, -5, 1.0));
        assert_eq!(t.stats().bricks, 0);
    }

    #[test]
    fn single_write_is_sparse_and_collapses_back() {
        let mut t = Octree::new(256, 0.0);
        t.set(100, 200, 50, 1.0);
        let s = t.stats();
        assert_eq!(s.bricks, 1);
        // 256 -> 128 -> 64 -> 32 -> 16 -> 8: five levels of branches.
        assert_eq!(s.branches, 5);
        t.set(100, 200, 50, 0.0);
        t.collapse();
        assert_eq!(
            t.stats(),
            OctreeStats {
                branches: 0,
                bricks: 0,
                uniform: 1
            }
        );
    }

    #[test]
    fn from_fn_matches_function_and_respects_bounds() {
        let f = |x: i32, y: i32, z: i32| (x * 7 + y * 3 - z) as f32;
        let t = Octree::from_fn(20, -9.0, [20, 18, 13], f);
        for z in 0..t.size() as i32 {
            for y in 0..t.size() as i32 {
                for x in 0..t.size() as i32 {
                    let expected = if x < 20 && y < 18 && z < 13 {
                        f(x, y, z)
                    } else {
                        -9.0
                    };
                    assert_eq!(t.get(x, y, z), expected, "at {x},{y},{z}");
                }
            }
        }
    }

    #[test]
    fn from_fn_collapses_homogeneous_regions() {
        // Half-space: z < 16 solid, everything else empty.
        let t = Octree::from_fn(
            64,
            -1.0,
            [64, 64, 64],
            |_, _, z| {
                if z < 16 {
                    1.0
                } else {
                    -1.0
                }
            },
        );
        assert_eq!(t.stats().bricks, 0, "axis-aligned split needs no bricks");
        assert_eq!(t.get(10, 10, 15), 1.0);
        assert_eq!(t.get(10, 10, 16), -1.0);
    }
}
