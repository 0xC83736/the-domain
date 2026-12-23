//! The realm-wide chunk grid: one spatial partition of a realm, in world
//! space, shared by everything that asks "what is near what" (ADR-009). The
//! realm server uses it for network area of interest; claim and density
//! caps key on it later.
//!
//! A realm chunk is a 16 m cube, the size of one sandbox chunk at the
//! 50 cm voxels the launch realms use, so a sandbox chunk at that voxel
//! size never straddles two realm chunks when its zone sits on the grid.
//! Positions are Unreal world units (cm).

/// Edge length of a realm chunk, in cm.
pub const REALM_CHUNK_CM: f32 = 1600.0;

/// A realm chunk's integer coordinates: world position / [`REALM_CHUNK_CM`],
/// rounded down.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub struct ChunkCoord {
    pub x: i32,
    pub y: i32,
    pub z: i32,
}

impl ChunkCoord {
    pub const fn new(x: i32, y: i32, z: i32) -> Self {
        Self { x, y, z }
    }

    /// The chunk holding a world position (cm). Non-finite coordinates
    /// count as 0; coordinates beyond the i32 range saturate.
    pub fn from_world(pos_cm: [f32; 3]) -> Self {
        let c = |v: f32| {
            if v.is_finite() {
                (v / REALM_CHUNK_CM).floor() as i32
            } else {
                0
            }
        };
        Self::new(c(pos_cm[0]), c(pos_cm[1]), c(pos_cm[2]))
    }

    /// The world position (cm) of the chunk's centre.
    pub fn centre(self) -> [f32; 3] {
        let c = |v: i32| (v as f32 + 0.5) * REALM_CHUNK_CM;
        [c(self.x), c(self.y), c(self.z)]
    }

    /// Distance in chunks along the furthest axis (Chebyshev distance).
    pub fn distance(self, other: Self) -> u32 {
        let d = |a: i32, b: i32| (a as i64 - b as i64).unsigned_abs();
        d(self.x, other.x)
            .max(d(self.y, other.y))
            .max(d(self.z, other.z))
            .min(u32::MAX as u64) as u32
    }

    /// Whether `other` lies in the cube of chunks `radius` around this one.
    pub fn within(self, other: Self, radius: u32) -> bool {
        self.distance(other) <= radius
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn world_positions_round_down() {
        assert_eq!(
            ChunkCoord::from_world([0.0, 1599.9, -0.1]),
            ChunkCoord::new(0, 0, -1)
        );
        assert_eq!(
            ChunkCoord::from_world([3200.0, -3200.0, 1600.0]),
            ChunkCoord::new(2, -2, 1)
        );
        assert_eq!(
            ChunkCoord::from_world([f32::NAN, f32::INFINITY, 1e30]),
            ChunkCoord::new(0, 0, i32::MAX)
        );
        assert_eq!(
            ChunkCoord::from_world(ChunkCoord::new(-3, 4, 0).centre()),
            ChunkCoord::new(-3, 4, 0)
        );
    }

    #[test]
    fn distance_is_the_furthest_axis() {
        let a = ChunkCoord::new(0, 0, 0);
        assert_eq!(a.distance(ChunkCoord::new(3, -5, 1)), 5);
        assert!(a.within(ChunkCoord::new(2, 2, 2), 2));
        assert!(!a.within(ChunkCoord::new(2, 3, 0), 2));
        assert_eq!(
            ChunkCoord::new(i32::MIN, 0, 0).distance(ChunkCoord::new(i32::MAX, 0, 0)),
            u32::MAX
        );
    }
}
