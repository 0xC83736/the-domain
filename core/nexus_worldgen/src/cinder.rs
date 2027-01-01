//! Cinderreach's land, worked out from a seed: a port of the client's
//! `FNexusCinderLayout` (plugins/NexusCore/.../NexusCinderLayout.cpp) so the
//! realm server knows the same ground the player walks on (ADR-039).
//!
//! The port follows the C++ line by line, including the engine helpers it
//! leans on ([`UeRandom`] is `FRandomStream`, [`perlin_1d`]/[`perlin_2d`] are
//! `FMath::PerlinNoise1D/2D`, single- or double-precision exactly where the
//! C++ is), so a seed gives the same layout on both sides. Sines, powers and
//! exponentials come from the platform's C runtime on both sides; on the same
//! platform the results are bit-identical, elsewhere they may differ in the
//! last bit, which moves the ground by far less than a millimetre.
//! `tests/cinder_golden.rs` checks this port against values dumped from the
//! C++ (`TheDomain.Cinder.LayoutGolden`).
//!
//! World frame, cm, Z up, the same as the client's.

use std::ops::{Add, Mul, Sub};

// ---------------------------------------------------------------------------
// Engine helpers, as Unreal Engine 5.8 has them.
// ---------------------------------------------------------------------------

/// `FRandomStream`.
#[derive(Clone, Debug)]
pub struct UeRandom {
    seed: u32,
}

impl UeRandom {
    pub fn new(seed: i32) -> Self {
        Self { seed: seed as u32 }
    }

    fn mutate(&mut self) {
        self.seed = self.seed.wrapping_mul(196_314_165).wrapping_add(907_633_515);
    }

    /// `FRand` / `GetFraction`: `[0, 1)`.
    pub fn frand(&mut self) -> f32 {
        self.mutate();
        f32::from_bits(0x3F80_0000 | (self.seed >> 9)) - 1.0
    }

    /// `FRandRange`: the bounds are widened to double, as the engine's are.
    pub fn frand_range(&mut self, min: f32, max: f32) -> f64 {
        let (min, max) = (f64::from(min), f64::from(max));
        min + (max - min) * f64::from(self.frand())
    }

    /// `RandRange`: `min..=max`.
    pub fn rand_range(&mut self, min: i32, max: i32) -> i32 {
        let range = max - min + 1;
        min + if range > 0 { (self.frand() * range as f32) as i32 } else { 0 }
    }
}

/// `HashCombineFast`.
pub fn hash_combine_fast(a: u32, b: u32) -> u32 {
    a ^ (b.wrapping_add(0x9e37_79b9).wrapping_add(a << 6).wrapping_add(a >> 2))
}

/// The seed a clock-driven Cinderreach uses for the period holding
/// `unix_seconds` (`ANexusCinderRealm::ChooseSeed`).
pub fn clock_seed(unix_seconds: i64, reshape_hours: i32) -> i32 {
    let period = unix_seconds / (i64::from(reshape_hours.max(1)) * 3600);
    // GetTypeHash(int64)
    let hash = (period as u32).wrapping_add(((period >> 32) as u32).wrapping_mul(23));
    (hash_combine_fast(hash, 0x4349_4E44) & 0x7FFF_FFFF) as i32
}

const PERMUTATION: [u8; 256] = [
    63, 9, 212, 205, 31, 128, 72, 59, 137, 203, 195, 170, 181, 115, 165, 40, 116, 139, 175, 225, 132, 99, 222, 2, 41, 15,
    197, 93, 169, 90, 228, 43, 221, 38, 206, 204, 73, 17, 97, 10, 96, 47, 32, 138, 136, 30, 219, 78, 224, 13, 193, 88, 134,
    211, 7, 112, 176, 19, 106, 83, 75, 217, 85, 0, 98, 140, 229, 80, 118, 151, 117, 251, 103, 242, 81, 238, 172, 82, 110, 4,
    227, 77, 243, 46, 12, 189, 34, 188, 200, 161, 68, 76, 171, 194, 57, 48, 247, 233, 51, 105, 5, 23, 42, 50, 216, 45, 239,
    148, 249, 84, 70, 125, 108, 241, 62, 66, 64, 240, 173, 185, 250, 49, 6, 37, 26, 21, 244, 60, 223, 255, 16, 145, 27, 109,
    58, 102, 142, 253, 120, 149, 160, 124, 156, 79, 186, 135, 127, 14, 121, 22, 65, 54, 153, 91, 213, 174, 24, 252, 131, 192,
    190, 202, 208, 35, 94, 231, 56, 95, 183, 163, 111, 147, 25, 67, 36, 92, 236, 71, 166, 1, 187, 100, 130, 143, 237, 178,
    158, 104, 184, 159, 177, 52, 214, 230, 119, 87, 114, 201, 179, 198, 3, 248, 182, 39, 11, 152, 196, 113, 20, 232, 69, 141,
    207, 234, 53, 86, 180, 226, 74, 150, 218, 29, 133, 8, 44, 123, 28, 146, 89, 101, 154, 220, 126, 155, 122, 210, 168, 254,
    162, 129, 33, 18, 209, 61, 191, 199, 157, 245, 55, 164, 167, 215, 246, 144, 107, 235,
];

fn perm(i: i32) -> i32 {
    i32::from(PERMUTATION[(i & 255) as usize])
}

fn perlin_curve(x: f32) -> f32 {
    x * x * x * (x * (x * 6.0 - 15.0) + 10.0)
}

fn lerp_f32(a: f32, b: f32, t: f32) -> f32 {
    a + t * (b - a)
}

fn grad1(hash: i32, x: f32) -> f32 {
    const SCALES: [f32; 16] = [
        -1.0, -0.875, -0.75, -0.625, -0.5, -0.375, -0.25, -0.125, 0.125, 0.25, 0.375, 0.5, 0.625, 0.75, 0.875, 1.0,
    ];
    SCALES[(hash & 15) as usize] * x
}

fn grad2(hash: i32, x: f32, y: f32) -> f32 {
    match hash & 7 {
        0 => x,
        1 => x + y,
        2 => y,
        3 => -x + y,
        4 => -x,
        5 => -x - y,
        6 => -y,
        _ => x - y,
    }
}

/// `FMath::PerlinNoise1D`.
pub fn perlin_1d(x: f32) -> f32 {
    let floor = x.floor();
    let xi = (floor as i32) & 255;
    let x = x - floor;
    let a = perm(xi);
    let b = perm(xi + 1);
    2.0 * lerp_f32(grad1(a, x), grad1(b, x - 1.0), perlin_curve(x))
}

/// `FMath::PerlinNoise2D`.
pub fn perlin_2d(p: V2) -> f32 {
    let (x, y) = (p.x as f32, p.y as f32);
    let (xfl, yfl) = (x.floor(), y.floor());
    let xi = (xfl as i32) & 255;
    let yi = (yfl as i32) & 255;
    let (x, y) = (x - xfl, y - yfl);
    let (xm1, ym1) = (x - 1.0, y - 1.0);
    // The table is 256 repeated twice, so P[i] for i < 512 is P[i & 255].
    let aa = perm(xi) + yi;
    let ab = aa + 1;
    let ba = perm(xi + 1) + yi;
    let bb = ba + 1;
    let (u, v) = (perlin_curve(x), perlin_curve(y));
    lerp_f32(
        lerp_f32(grad2(perm(aa), x, y), grad2(perm(ba), xm1, y), u),
        lerp_f32(grad2(perm(ab), x, ym1), grad2(perm(bb), xm1, ym1), u),
        v,
    )
}

/// `FMath::SmoothStep`.
pub fn smooth(from: f64, to: f64, x: f64) -> f64 {
    if x < from {
        0.0
    } else if x >= to {
        1.0
    } else {
        let t = (x - from) / (to - from);
        t * t * (3.0 - 2.0 * t)
    }
}

fn lerp(a: f64, b: f64, t: f64) -> f64 {
    a + t * (b - a)
}

/// `FMath::RoundToInt32(double)`: halves round up.
fn round_to_i32(x: f64) -> i32 {
    ((x + x + 0.5).round_ties_even() as i32) >> 1
}

/// `FMath::CeilToInt32(double)`.
fn ceil_to_i32(x: f64) -> i32 {
    -(((-0.5 - (x + x)).round_ties_even() as i32) >> 1)
}

/// `UE_PI`, a float.
const PI_F: f32 = std::f32::consts::PI;

/// `FVector2D`.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct V2 {
    pub x: f64,
    pub y: f64,
}

impl V2 {
    pub const fn new(x: f64, y: f64) -> Self {
        Self { x, y }
    }
    fn dot(self, o: V2) -> f64 {
        self.x * o.x + self.y * o.y
    }
    fn size_sq(self) -> f64 {
        self.x * self.x + self.y * self.y
    }
    pub fn size(self) -> f64 {
        self.size_sq().sqrt()
    }
    pub fn dist(a: V2, b: V2) -> f64 {
        let (dx, dy) = (b.x - a.x, b.y - a.y);
        (dx * dx + dy * dy).sqrt()
    }
    /// `operator/(Scale)`: multiplies by the reciprocal, as the engine does.
    fn div(self, s: f64) -> V2 {
        self * (1.0 / s)
    }
    fn safe_normal(self) -> V2 {
        let sq = self.size_sq();
        if sq > 1.0e-8_f32 as f64 {
            self * (1.0 / sq.sqrt())
        } else {
            V2::default()
        }
    }
    fn rotated(self, deg: f64) -> V2 {
        let r = deg * (std::f64::consts::PI / 180.0);
        let (s, c) = (r.sin(), r.cos());
        V2::new(c * self.x - s * self.y, s * self.x + c * self.y)
    }
    fn lerp(a: V2, b: V2, t: f64) -> V2 {
        a + (b - a) * t
    }
}

impl Add for V2 {
    type Output = V2;
    fn add(self, o: V2) -> V2 {
        V2::new(self.x + o.x, self.y + o.y)
    }
}
impl Sub for V2 {
    type Output = V2;
    fn sub(self, o: V2) -> V2 {
        V2::new(self.x - o.x, self.y - o.y)
    }
}
impl Mul<f64> for V2 {
    type Output = V2;
    fn mul(self, s: f64) -> V2 {
        V2::new(self.x * s, self.y * s)
    }
}

/// `FVector2D(Rng.FRandRange(..), Rng.FRandRange(..))`: MSVC works out a
/// call's arguments last to first, so Y is drawn before X.
fn rand_pair(rng: &mut UeRandom, x: (f32, f32), y: (f32, f32)) -> V2 {
    let y = rng.frand_range(y.0, y.1);
    let x = rng.frand_range(x.0, x.1);
    V2::new(x, y)
}

// ---------------------------------------------------------------------------
// The layout.
// ---------------------------------------------------------------------------

pub const CELLS: i32 = 256;
pub const CELL_SIZE: f64 = 160.0;
pub const SIZE: f64 = CELLS as f64 * CELL_SIZE;
pub const MIN: V2 = V2::new(-11000.0, -20480.0);
pub const GATE_PAD: V2 = V2::new(-6600.0, 0.0);
pub const GATE_PAD_RADIUS: f64 = 2800.0;
pub const CAMP_RADIUS: f64 = 1500.0;

const RIVER_STEP: f64 = 400.0;
const LAVA_DEPTH: f64 = 120.0;
const RIM_WIDTH: f64 = 1800.0;
const LAVA_MARGIN: f64 = 4200.0;
/// Steepest ground counted as walkable.
pub const MAX_SLOPE: f64 = 0.84;
const RAVINE_STEP: f64 = 200.0;
const RAVINE_SLOPE: f64 = 0.42;
const WALL_WIDTH: f64 = 240.0;
const ROOF_THICKNESS: f64 = 280.0;
const SIDE: i32 = CELLS + 1;

#[derive(Clone, Debug, Default)]
pub struct Cone {
    pub centre: V2,
    pub radius: f64,
    pub height: f64,
    pub crater_radius: f64,
    pub crater_depth: f64,
}

#[derive(Clone, Debug, Default)]
pub struct River {
    pub points: Vec<V2>,
    pub level: Vec<f64>,
    pub half_width: Vec<f64>,
    pub ford: Vec<f64>,
}

#[derive(Clone, Debug, Default)]
pub struct Range {
    pub a: V2,
    pub b: V2,
    pub width: f64,
    pub height: f64,
}

#[derive(Clone, Debug, Default)]
pub struct Ravine {
    pub points: Vec<V2>,
    pub level: Vec<f64>,
    pub half_width: Vec<f64>,
    pub headroom: Vec<f64>,
    pub roofed: Vec<bool>,
    pub pass: bool,
}

impl Ravine {
    pub fn middle(&self) -> usize {
        self.points.len() / 2
    }
}

#[derive(Clone, Debug, Default)]
pub struct Lake {
    pub centre: V2,
    pub radius: f64,
    pub level: f64,
}

#[derive(Clone, Debug, Default)]
pub struct Prop {
    pub location: [f64; 3],
    pub size: f64,
    pub yaw: f64,
}

/// One Cinderreach. See the module doc.
#[derive(Clone, Debug)]
pub struct CinderLayout {
    pub seed: i32,
    pub cones: Vec<Cone>,
    pub rivers: Vec<River>,
    pub lakes: Vec<Lake>,
    pub ranges: Vec<Range>,
    pub ravines: Vec<Ravine>,
    pub camp: [f64; 3],
    pub camp_yaw: f64,
    pub loot: Vec<[f64; 3]>,
    pub columns: Vec<Prop>,
    pub boulders: Vec<Prop>,
    pub spikes: Vec<Prop>,
    /// `(CELLS + 1)^2` ground heights, X first.
    pub heights: Vec<f32>,
    /// The same before the ravines were cut.
    pub surface: Vec<f32>,
    pub cut: Vec<bool>,
    pub heat: Vec<f32>,
    /// The lava's surface, or `-f32::MAX` where there is none.
    pub lava_top: Vec<f32>,
    pub reachable: Vec<bool>,

    noise_offset: V2,
    wind: V2,
    dune_height: f64,
    dune_length: f64,
    swell: f64,
    ruggedness: f64,
    mesa_height: f64,
}

impl Default for CinderLayout {
    fn default() -> Self {
        Self {
            seed: 0,
            cones: Vec::new(),
            rivers: Vec::new(),
            lakes: Vec::new(),
            ranges: Vec::new(),
            ravines: Vec::new(),
            camp: [0.0; 3],
            camp_yaw: 0.0,
            loot: Vec::new(),
            columns: Vec::new(),
            boulders: Vec::new(),
            spikes: Vec::new(),
            heights: Vec::new(),
            surface: Vec::new(),
            cut: Vec::new(),
            heat: Vec::new(),
            lava_top: Vec::new(),
            reachable: Vec::new(),
            noise_offset: V2::default(),
            wind: V2::new(1.0, 0.0),
            dune_height: 0.0,
            dune_length: 0.0,
            swell: 0.0,
            ruggedness: 0.0,
            mesa_height: 0.0,
        }
    }
}

/// Layered noise, about -1..1.
fn fbm(p: V2, scale: f64, octaves: i32) -> f64 {
    let (mut sum, mut amplitude, mut total) = (0.0, 1.0, 0.0);
    let mut at = p.div(scale);
    for _ in 0..octaves {
        sum += amplitude * f64::from(perlin_2d(at));
        total += amplitude;
        amplitude *= 0.5;
        at = at * 2.03 + V2::new(17.3, -9.1);
    }
    sum / total
}

fn edge_distance(p: V2) -> f64 {
    let inside = p - MIN;
    inside.x.min(inside.y).min((SIZE - inside.x).min(SIZE - inside.y))
}

fn segment_distance(p: V2, a: V2, b: V2) -> f64 {
    let ab = b - a;
    let t = ((p - a).dot(ab) / ab.size_sq().max(1.0)).clamp(0.0, 1.0);
    V2::dist(p, a + ab * t)
}

/// Lava's bed, then a lip just above the lava, then easing out to the ground.
fn bank(distance: f64, half_width: f64, level: f64, ford: f64, ground: f64) -> f64 {
    let bed = lerp(level - LAVA_DEPTH, level + 35.0, ford);
    let lip = level + 45.0;
    let lip_at = half_width + 200.0;
    if distance < lip_at {
        return lerp(bed, lip, smooth(half_width - 60.0, lip_at, distance));
    }
    let reach = 500.0 + 2.2 * (ground - lip).abs();
    lerp(lip, ground, smooth(lip_at, lip_at + reach, distance))
}

/// Nearest point of a polyline: (distance squared, segment, fraction along it).
fn nearest_on(points: &[V2], p: V2) -> (f64, usize, f64) {
    let (mut best, mut segment, mut along) = (f64::MAX, 0, 0.0);
    for i in 0..points.len().saturating_sub(1) {
        let a = points[i];
        let ab = points[i + 1] - a;
        let t = ((p - a).dot(ab) / ab.size_sq().max(1.0)).clamp(0.0, 1.0);
        let d = (p - a - ab * t).size_sq();
        if d < best {
            best = d;
            segment = i;
            along = t;
        }
    }
    (best, segment, along)
}

impl CinderLayout {
    /// The layout for `seed`, as the client builds it.
    pub fn generate(seed: i32) -> Self {
        let mut try_seed = seed;
        let mut layout = Self::default();
        for _ in 0..24 {
            let (built, ok) = Self::try_generate(try_seed);
            layout = built;
            if ok {
                break;
            }
            try_seed = (hash_combine_fast(try_seed as u32, 0x9E37_79B9) & 0x7FFF_FFFF) as i32;
        }
        layout.seed = seed;
        layout
    }

    pub fn index(x: i32, y: i32) -> usize {
        (x + y * SIDE) as usize
    }

    pub fn point_at(x: i32, y: i32) -> V2 {
        MIN + V2::new(f64::from(x), f64::from(y)) * CELL_SIZE
    }

    /// The ground at a world XY (clamped to the realm's edge); in a cavern, its floor.
    pub fn ground_at(&self, p: V2) -> f64 {
        height_in(&self.heights, p)
    }

    /// The ground as it was before the ravines were cut.
    pub fn surface_at(&self, p: V2) -> f64 {
        height_in(&self.surface, p)
    }

    fn on_ground(&self, p: V2) -> [f64; 3] {
        [p.x, p.y, self.ground_at(p)]
    }

    pub fn nearest_index(p: V2) -> usize {
        let inside = (p - MIN).div(CELL_SIZE);
        Self::index(round_to_i32(inside.x).clamp(0, CELLS), round_to_i32(inside.y).clamp(0, CELLS))
    }

    pub fn is_lava(&self, p: V2) -> bool {
        !self.lava_top.is_empty() && f64::from(self.lava_top[Self::nearest_index(p)]) > self.ground_at(p)
    }

    /// Whether someone whose feet are here stands in lava.
    pub fn is_in_lava(&self, feet: [f64; 3]) -> bool {
        !self.lava_top.is_empty() && feet[2] < f64::from(self.lava_top[Self::nearest_index(V2::new(feet[0], feet[1]))])
    }

    pub fn is_cut(&self, p: V2) -> bool {
        !self.cut.is_empty() && self.cut[Self::nearest_index(p)]
    }

    pub fn is_reachable(&self, p: V2) -> bool {
        !self.reachable.is_empty() && self.reachable[Self::nearest_index(p)]
    }

    fn camp2(&self) -> V2 {
        V2::new(self.camp[0], self.camp[1])
    }

    fn try_generate(seed: i32) -> (Self, bool) {
        let mut s = Self { seed, ..Self::default() };
        let ok = s.try_generate_inner();
        (s, ok)
    }

    fn try_generate_inner(&mut self) -> bool {
        let rng = &mut UeRandom::new(self.seed);
        self.noise_offset = rand_pair(rng, (-90000.0, 90000.0), (-90000.0, 90000.0));
        self.wind = V2::new(1.0, 0.0).rotated(rng.frand_range(0.0, 180.0));
        self.dune_height = rng.frand_range(30.0, 170.0);
        self.dune_length = rng.frand_range(280.0, 520.0);
        self.swell = rng.frand_range(500.0, 1300.0);
        self.ruggedness = rng.frand_range(300.0, 1300.0);
        // FMath::Max(0.f, double) picks the double overload.
        self.mesa_height = rng.frand_range(-400.0, 1100.0).max(0.0);

        let mut volcano = Cone {
            centre: rand_pair(rng, (6500.0, 20500.0), (-11500.0, 11500.0)),
            radius: rng.frand_range(6500.0, 9000.0),
            ..Cone::default()
        };
        volcano.height = volcano.radius * rng.frand_range(0.45, 0.68);
        volcano.crater_radius = rng.frand_range(900.0, 1500.0);
        volcano.crater_depth = rng.frand_range(500.0, 800.0);
        self.cones.push(volcano.clone());
        let mut left = rng.rand_range(1, 4);
        let mut attempt = 0;
        while left > 0 && attempt < 40 {
            let mut cone = Cone { radius: rng.frand_range(1600.0, 3200.0), ..Cone::default() };
            cone.height = cone.radius * rng.frand_range(0.3, 0.45);
            cone.crater_radius = cone.radius * 0.2;
            cone.crater_depth = cone.height * 0.25;
            cone.centre = MIN + rand_pair(rng, (4500.0, (SIZE - 4500.0) as f32), (4500.0, (SIZE - 4500.0) as f32));
            let clear = !self
                .cones
                .iter()
                .any(|other| V2::dist(cone.centre, other.centre) < cone.radius + other.radius * 0.9);
            if clear && V2::dist(cone.centre, GATE_PAD) > cone.radius + GATE_PAD_RADIUS + 1500.0 {
                self.cones.push(cone);
                left -= 1;
            }
            attempt += 1;
        }

        self.add_ranges(rng);
        if self.ranges.is_empty() {
            return false;
        }

        let mut camp_ok = false;
        let mut attempt = 0;
        while attempt < 200 && !camp_ok {
            let angle = rng.frand_range(-75.0, 75.0) * (std::f64::consts::PI / 180.0);
            let at = GATE_PAD + V2::new(angle.cos(), angle.sin()) * rng.frand_range(6000.0, 13000.0);
            camp_ok = edge_distance(at) > RIM_WIDTH + CAMP_RADIUS * 2.0
                && !self.cones.iter().any(|c| V2::dist(at, c.centre) < c.radius * 0.9 + CAMP_RADIUS)
                && !self.ranges.iter().any(|r| segment_distance(at, r.a, r.b) < r.width * 0.9 + CAMP_RADIUS);
            self.camp = [at.x, at.y, 0.0];
            attempt += 1;
        }
        if !camp_ok {
            return false;
        }
        self.camp[2] = self.base_height(self.camp2());
        self.camp_yaw = rng.frand_range(0.0, 360.0);

        let volcano = self.cones[0].clone();
        self.lakes.push(Lake {
            centre: volcano.centre,
            radius: volcano.crater_radius * 0.7,
            level: self.base_height(volcano.centre + V2::new(volcano.crater_radius, 0.0)) - volcano.crater_depth * 0.6,
        });
        let count = rng.rand_range(2, 6);
        let turn = rng.frand_range(0.0, 2.0 * PI_F);
        for river in 0..count {
            let angle = turn
                + 2.0 * f64::from(PI_F) * (f64::from(river) + rng.frand_range(-0.25, 0.25)) / f64::from(count);
            self.add_river(rng, angle);
        }
        if self.rivers.len() < 2 {
            return false;
        }

        self.shape_ground();
        for range in self.ranges.clone() {
            self.add_pass(rng, &range);
        }
        if self.ravines.is_empty() {
            return false;
        }
        let mut left = rng.rand_range(1, 3);
        let mut attempt = 0;
        while left > 0 && attempt < 60 {
            left -= i32::from(self.add_ravine(rng));
            attempt += 1;
        }
        self.cut_ravines();
        self.find_reachable();
        let open = self.reachable.iter().filter(|r| **r).count();
        if !self.is_reachable(self.camp2())
            || (open as f64) < self.reachable.len() as f64 * 0.35
            || !self.ravines.iter().any(|r| r.pass && self.is_reachable(r.points[r.middle()]))
        {
            return false;
        }
        self.place_loot(rng);
        self.place_props(rng);
        self.loot.len() >= 5
    }

    fn base_height(&self, p: V2) -> f64 {
        let n = p + self.noise_offset;
        let mut height = self.swell * fbm(n, 9000.0, 3);
        let badlands = smooth(-0.1, 0.35, fbm(n + V2::new(5100.0, 800.0), 11000.0, 2));
        let ridge = 1.0 - fbm(n - V2::new(2300.0, 7700.0), 3800.0, 3).abs();
        height += badlands * self.ruggedness * (ridge * ridge);
        height += (1.0 - badlands)
            * self.dune_height
            * (0.4 + 0.6 * smooth(-0.3, 0.3, fbm(n + V2::new(900.0, 4100.0), 7000.0, 2)))
            * ((p.dot(self.wind) + 1500.0 * fbm(n, 4000.0, 2)) / self.dune_length).sin();
        height += self.mesa_height
            * smooth(0.13, 0.21, fbm(n + V2::new(12700.0, -3300.0), 5200.0, 2))
            * (1.0 + 0.3 * smooth(0.27, 0.33, fbm(n + V2::new(12700.0, -3300.0), 5200.0, 2)));

        for range in &self.ranges {
            let bent = p + V2::new(fbm(n, 5200.0, 2), fbm(n + V2::new(-8800.0, 6100.0), 5200.0, 2)) * 1700.0;
            let out = segment_distance(bent, range.a, range.b) / range.width;
            if out < 1.0 {
                let up = (1.0 - out).powf(1.2);
                let crest = 1.0 - (2.6 * fbm(n + V2::new(3700.0, 9200.0), 3000.0, 4).abs()).min(1.0);
                height = lerp(height, height * 0.4, up) + range.height * up * (0.68 + 0.45 * crest);
            }
        }

        for cone in &self.cones {
            let out = p - cone.centre;
            let distance = out.size();
            if distance >= cone.radius {
                continue;
            }
            let up = (1.0 - distance / cone.radius).powf(1.45);
            let flank = (f64::from(PI_F) * (distance / cone.radius).clamp(0.0, 1.0)).sin();
            let gully = fbm(out.safe_normal() * 2.6 + cone.centre * 0.001, 1.0, 2);
            let mut shape = cone.height * (up + 0.10 * flank * gully);
            let lip = cone.height * (1.0 - cone.crater_radius / cone.radius).powf(1.45);
            if distance < cone.crater_radius {
                shape = lip - cone.crater_depth * (1.0 - smooth(0.35, 1.0, distance / cone.crater_radius));
            }
            height = lerp(height, height * 0.25, up) + shape;
        }

        height *= smooth(GATE_PAD_RADIUS, GATE_PAD_RADIUS + 2600.0, V2::dist(p, GATE_PAD));

        let edge = edge_distance(p);
        if edge < RIM_WIDTH {
            let up = smooth(0.0, 1.0, 1.0 - edge / RIM_WIDTH);
            height += up * (2600.0 + 900.0 * fbm(n, 1500.0, 3));
        }
        height
    }

    fn add_river(&mut self, rng: &mut UeRandom, angle: f64) {
        let volcano = self.cones[0].clone();
        let mut river = River::default();
        let mut heading = V2::new(angle.cos(), angle.sin());
        let mut at = volcano.centre + heading * (volcano.crater_radius * 1.15);
        let mut level = self.base_height(at) - 40.0;
        let wide = rng.frand_range(230.0, 380.0);
        let length = rng.frand_range(16000.0, 30000.0);
        let ford_every = rng.frand_range(3200.0, 4600.0);
        let wander_phase = rng.frand_range(0.0, 1000.0);
        let pond_radius = rng.frand_range(700.0, 1300.0);
        let mut joined: Option<(usize, usize)> = None;
        let camp = self.camp2();

        let mut along = 0.0;
        while along < length {
            river.points.push(at);
            level = level.min(self.base_height(at) - 40.0);
            river.level.push(level);
            river.half_width.push(
                wide * (0.6 + 0.4 * smooth(0.0, 6000.0, along))
                    * (1.0 + 0.25 * f64::from(perlin_1d((wander_phase + along / 1700.0) as f32))),
            );
            let from_ford = ((along % ford_every) - ford_every * 0.5).abs();
            let off_volcano = V2::dist(at, volcano.centre) > volcano.radius * 0.6;
            river.ford.push(if off_volcano { 1.0 - smooth(350.0, 800.0, from_ford) } else { 0.0 });

            if along > 3000.0 {
                'others: for (other, each) in self.rivers.iter().enumerate() {
                    for (point, q) in each.points.iter().enumerate() {
                        if V2::dist(at, *q) < 1500.0 {
                            joined = Some((other, point));
                            break 'others;
                        }
                    }
                }
            }
            if joined.is_some() {
                break;
            }

            let e = 300.0;
            let downhill = V2::new(
                self.base_height(at - V2::new(e, 0.0)) - self.base_height(at + V2::new(e, 0.0)),
                self.base_height(at - V2::new(0.0, e)) - self.base_height(at + V2::new(0.0, e)),
            );
            let mut want = heading + downhill.div(2.0 * e) * 0.9;
            want = want.rotated(35.0 * f64::from(perlin_1d((wander_phase + along / 2600.0) as f32)));
            let mut avoid = |from: V2, within: f64| {
                let away = at - from;
                let close = 1.0 - away.size() / within;
                if close > 0.0 {
                    want = want + away.safe_normal() * close * 5.0;
                }
            };
            avoid(GATE_PAD, GATE_PAD_RADIUS + 4500.0);
            avoid(camp, CAMP_RADIUS + 3000.0);
            heading = (heading + want.safe_normal() * 0.55).safe_normal();
            let next = at + heading * RIVER_STEP;
            if edge_distance(next) < LAVA_MARGIN
                || V2::dist(next, GATE_PAD) < GATE_PAD_RADIUS + 2600.0
                || V2::dist(next, camp) < CAMP_RADIUS + 1300.0
                || self.base_height(next) > level + 1300.0
                || self.ranges.iter().any(|r| segment_distance(next, r.a, r.b) < r.width * 0.85)
            {
                break;
            }
            at = next;
            along += RIVER_STEP;
        }
        if river.points.len() < 12 {
            return;
        }

        if let Some((other, point)) = joined {
            let into = &self.rivers[other];
            let meets = into.level[point];
            for each in &mut river.level {
                *each = each.max(meets);
            }
            river.points.push(into.points[point]);
            river.level.push(meets);
            let last_width = *river.half_width.last().unwrap();
            river.half_width.push(last_width);
            *river.ford.last_mut().unwrap() = 0.0;
            river.ford.push(0.0);
        } else {
            let end = *river.points.last().unwrap();
            let room = (V2::dist(end, camp) - CAMP_RADIUS - 600.0).min(V2::dist(end, GATE_PAD) - GATE_PAD_RADIUS - 1200.0);
            *river.ford.last_mut().unwrap() = 0.0;
            self.lakes.push(Lake {
                centre: end,
                radius: pond_radius.min(room).clamp(400.0, 1300.0),
                level: *river.level.last().unwrap(),
            });
        }
        self.rivers.push(river);
    }

    fn shape_ground(&mut self) {
        let n = (SIDE * SIDE) as usize;
        self.heights = vec![0.0; n];
        self.heat = vec![0.0; n];
        self.lava_top = vec![0.0; n];
        let camp = self.camp2();
        let camp_z = self.camp[2];
        let no_lava = -f64::from(f32::MAX);
        for y in 0..SIDE {
            for x in 0..SIDE {
                let p = Self::point_at(x, y);
                let mut height = self.base_height(p);
                let mut near = f64::MAX;
                let mut top = no_lava;

                height = lerp(camp_z, height, smooth(CAMP_RADIUS, CAMP_RADIUS + 1200.0, V2::dist(p, camp)));

                for river in &self.rivers {
                    let (best, segment, along) = nearest_on(&river.points, p);
                    let best = best.sqrt();
                    let level = lerp(river.level[segment], river.level[segment + 1], along);
                    let half = lerp(river.half_width[segment], river.half_width[segment + 1], along);
                    let ford = lerp(river.ford[segment], river.ford[segment + 1], along);
                    let shaped = bank(best, half, level, ford, height);
                    height = if top > no_lava { height.min(shaped) } else { shaped };
                    near = near.min(best - half + 250.0 * ford);
                    if best < half + 60.0 {
                        top = top.max(level);
                    }
                }
                for lake in &self.lakes {
                    let d = V2::dist(p, lake.centre);
                    let shaped = bank(d, lake.radius, lake.level, 0.0, height);
                    height = if top > no_lava { height.min(shaped) } else { shaped };
                    near = near.min(d - lake.radius);
                    if d < lake.radius + 60.0 {
                        top = top.max(lake.level);
                    }
                }

                height = lerp(camp_z, height, smooth(CAMP_RADIUS, CAMP_RADIUS + 600.0, V2::dist(p, camp)));
                height *= smooth(GATE_PAD_RADIUS, GATE_PAD_RADIUS + 600.0, V2::dist(p, GATE_PAD));

                let i = Self::index(x, y);
                self.heights[i] = height as f32;
                self.heat[i] = (-near.max(0.0) / 420.0).exp() as f32;
                self.lava_top[i] = top as f32;
            }
        }
        self.surface = self.heights.clone();
    }

    fn add_ranges(&mut self, rng: &mut UeRandom) {
        let volcano = self.cones[0].clone();
        let mut left = rng.rand_range(1, 3);
        let mut attempt = 0;
        while left > 0 && attempt < 120 {
            attempt += 1;
            let mut range = Range { width: rng.frand_range(3600.0, 5400.0), ..Range::default() };
            range.height = range.width * rng.frand_range(0.72, 1.0);
            // `Unit.GetRotated(FRandRange) * FRandRange`: the left-hand side is drawn first.
            let along = V2::new(1.0, 0.0).rotated(rng.frand_range(0.0, 180.0));
            let along = along * rng.frand_range(3000.0, 8000.0);
            let centre = MIN + rand_pair(rng, (6500.0, (SIZE - 6500.0) as f32), (6500.0, (SIZE - 6500.0) as f32));
            range.a = centre - along;
            range.b = centre + along;
            if edge_distance(range.a).min(edge_distance(range.b)) < 1500.0
                || segment_distance(volcano.centre, range.a, range.b) < volcano.radius * 0.75 + range.width * 0.8
                || segment_distance(GATE_PAD, range.a, range.b) < GATE_PAD_RADIUS + range.width + 1500.0
                || self
                    .ranges
                    .iter()
                    .any(|o| V2::dist(centre, (o.a + o.b) * 0.5) < range.width + o.width + 1500.0)
            {
                continue;
            }
            let mut cone = self.cones.len() - 1;
            while cone > 0 {
                if segment_distance(self.cones[cone].centre, range.a, range.b)
                    < range.width * 0.8 + self.cones[cone].radius * 0.6
                {
                    self.cones.remove(cone);
                }
                cone -= 1;
            }
            self.ranges.push(range);
            left -= 1;
        }
    }

    fn is_clear(&self, points: &[V2], half_width: f64) -> bool {
        let wide = half_width + WALL_WIDTH;
        let camp = self.camp2();
        for &p in points {
            if edge_distance(p) < RIM_WIDTH + wide
                || V2::dist(p, GATE_PAD) < GATE_PAD_RADIUS + wide + 1200.0
                || V2::dist(p, camp) < CAMP_RADIUS + wide + 800.0
            {
                return false;
            }
            if self.cones.iter().any(|c| V2::dist(p, c.centre) < c.radius * 0.7 + wide) {
                return false;
            }
            if self.lakes.iter().any(|l| V2::dist(p, l.centre) < l.radius + wide + 700.0) {
                return false;
            }
            for river in &self.rivers {
                for (i, q) in river.points.iter().enumerate() {
                    if V2::dist(p, *q) < river.half_width[i] + wide + 800.0 {
                        return false;
                    }
                }
            }
            for other in &self.ravines {
                for i in (0..other.points.len()).step_by(2) {
                    if V2::dist(p, other.points[i]) < other.half_width[i] + WALL_WIDTH + wide + 700.0 {
                        return false;
                    }
                }
            }
        }
        true
    }

    fn set_floor(&self, ravine: &mut Ravine, want: &[f64]) {
        let last = ravine.points.len() - 1;
        let step = RAVINE_STEP * RAVINE_SLOPE;
        let first = self.surface_at(ravine.points[0]);
        let end = self.surface_at(ravine.points[last]);
        ravine.level.resize(last + 1, 0.0);
        for i in 0..=last {
            let ramp = want[i].max(first - step * i as f64).max(end - step * (last - i) as f64);
            ravine.level[i] = self.surface_at(ravine.points[i]).min(ramp);
        }
        for i in 1..=last {
            ravine.level[i] = ravine.level[i].min(ravine.level[i - 1] + step);
        }
        for i in (0..last).rev() {
            ravine.level[i] = ravine.level[i].min(ravine.level[i + 1] + step);
        }
    }

    fn rock_over(&self, ravine: &Ravine, i: usize) -> f64 {
        let next = ravine.points[(i + 1).min(ravine.points.len() - 1)];
        let prev = ravine.points[i.saturating_sub(1)];
        let way = (next - prev).safe_normal();
        let side = V2::new(-way.y, way.x) * ravine.half_width[i];
        let mut lowest = f64::MAX;
        for across in [-1.0, -0.5, 0.0, 0.5, 1.0] {
            lowest = lowest.min(self.surface_at(ravine.points[i] + side * across));
        }
        lowest
    }

    fn add_pass(&mut self, rng: &mut UeRandom, range: &Range) -> bool {
        let spine = (range.b - range.a).safe_normal();
        for _ in 0..60 {
            let mut pass = Ravine { pass: true, ..Ravine::default() };
            // double(FRandRange(..)) is already a double.
            let centre = V2::lerp(range.a, range.b, rng.frand_range(0.1, 0.9));
            let way = V2::new(-spine.y, spine.x).rotated(rng.frand_range(-30.0, 30.0));
            let side = V2::new(-way.y, way.x);
            let reach = range.width * rng.frand_range(0.95, 1.15) + 700.0;
            let narrow = rng.frand_range(390.0, 480.0);
            let chamber = rng.frand_range(450.0, 850.0);
            let sway = rng.frand_range(700.0, 1500.0);
            let phase = rng.frand_range(0.0, 1000.0);
            let half = ceil_to_i32(reach / RAVINE_STEP);
            for i in -half..=half {
                let out = f64::from(i) / f64::from(half);
                let turn = sway
                    * (1.0 - out * out)
                    * 2.0
                    * f64::from(perlin_1d((phase + f64::from(i) * RAVINE_STEP / 4600.0) as f32));
                pass.points.push(centre + way * (f64::from(i) * RAVINE_STEP) + side * turn);
                let x = f64::from(i) * RAVINE_STEP / 1100.0;
                pass.half_width.push(narrow + chamber * (-(x * x)).exp());
            }
            if !self.is_clear(&pass.points, narrow) {
                continue;
            }
            let last = pass.points.len() - 1;
            let from = self.surface_at(pass.points[0]);
            let to = self.surface_at(pass.points[last]);
            let want: Vec<f64> = (0..=last)
                .map(|i| {
                    // FMath::Sin(PI * I / Last): float all the way.
                    let s = (PI_F * i as f32 / last as f32).sin();
                    lerp(from, to, i as f64 / last as f64) - 250.0 * f64::from(s)
                })
                .collect();
            self.set_floor(&mut pass, &want);

            let mut longest = 0;
            let mut run = 0;
            for i in 0..=last {
                pass.headroom.push(330.0 + 0.6 * pass.half_width[i]);
                let roofed = self.rock_over(&pass, i) > pass.level[i] + pass.headroom[i] + ROOF_THICKNESS;
                pass.roofed.push(roofed);
                run = if roofed { run + 1 } else { 0 };
                longest = longest.max(run);
            }
            if longest >= 12 && pass.roofed[pass.middle()] {
                self.ravines.push(pass);
                return true;
            }
        }
        false
    }

    fn add_ravine(&mut self, rng: &mut UeRandom) -> bool {
        let mut ravine = Ravine::default();
        let mut at = MIN + rand_pair(rng, (3000.0, (SIZE - 3000.0) as f32), (3000.0, (SIZE - 3000.0) as f32));
        let course = rng.frand_range(0.0, 360.0);
        let phase = rng.frand_range(0.0, 1000.0);
        let wide = rng.frand_range(400.0, 680.0);
        let depth = rng.frand_range(1000.0, 2100.0);
        let count = round_to_i32(rng.frand_range(8500.0, 16000.0) / RAVINE_STEP);
        for i in 0..count {
            ravine.points.push(at);
            let fi = f64::from(i);
            ravine
                .half_width
                .push(wide * (1.0 + 0.3 * f64::from(perlin_1d((phase + 50.0 + fi * RAVINE_STEP / 1300.0) as f32))));
            let bend = 110.0 * f64::from(perlin_1d((phase + fi * RAVINE_STEP / 4200.0) as f32));
            at = at + V2::new(1.0, 0.0).rotated(course + bend) * RAVINE_STEP;
        }
        if !self.is_clear(&ravine.points, wide) {
            return false;
        }

        let count_u = count as usize;
        let mut want = Vec::with_capacity(count_u);
        for i in 0..count {
            let mut sum = 0.0;
            let mut samples = 0;
            let mut near = (i - 8).max(0);
            while near <= (count - 1).min(i + 8) {
                sum += self.surface_at(ravine.points[near as usize]);
                near += 2;
                samples += 1;
            }
            want.push(sum / f64::from(samples) - depth);
        }
        self.set_floor(&mut ravine, &want);

        let mut deep = 0;
        for i in 0..count_u {
            let under = self.rock_over(&ravine, i) - ravine.level[i];
            deep += i32::from(under > 700.0);
            ravine.headroom.push((under - ROOF_THICKNESS - 40.0).clamp(0.0, 1500.0));
            ravine.roofed.push(false);
        }
        if f64::from(deep) < f64::from(count) * 0.4 {
            return false;
        }
        let mut bridge = rng.rand_range(1, 3);
        while bridge > 0 {
            let first = rng.rand_range(count / 4, count * 3 / 4);
            let long = rng.rand_range(3, 6);
            let mut fits = true;
            for i in (first - 3)..=(first + long + 3) {
                fits &= i >= 0
                    && (i as usize) < ravine.headroom.len()
                    && ravine.headroom[i as usize] > 420.0
                    && !ravine.roofed[i as usize];
            }
            if fits {
                for i in first..first + long {
                    ravine.roofed[i as usize] = true;
                }
            }
            bridge -= 1;
        }
        self.ravines.push(ravine);
        true
    }

    fn cut_ravines(&mut self) {
        self.cut = vec![false; self.heights.len()];
        for r in 0..self.ravines.len() {
            let ravine = &self.ravines[r];
            let (mut lo, mut hi) = (ravine.points[0], ravine.points[0]);
            for p in &ravine.points {
                lo = V2::new(lo.x.min(p.x), lo.y.min(p.y));
                hi = V2::new(hi.x.max(p.x), hi.y.max(p.y));
            }
            let widest = ravine.half_width.iter().copied().fold(f64::MIN, f64::max);
            let grow = widest + WALL_WIDTH + 200.0;
            let (lo, hi) = (lo - V2::new(grow, grow), hi + V2::new(grow, grow));
            for i in 0..self.heights.len() {
                let p = Self::point_at(i as i32 % SIDE, i as i32 / SIDE);
                if !(p.x > lo.x && p.x < hi.x && p.y > lo.y && p.y < hi.y) {
                    continue;
                }
                let (best, segment, along) = nearest_on(&ravine.points, p);
                let best = best.sqrt();
                let half = lerp(ravine.half_width[segment], ravine.half_width[segment + 1], along);
                let level = lerp(ravine.level[segment], ravine.level[segment + 1], along);
                if best > half + WALL_WIDTH || f64::from(self.heights[i]) <= level {
                    continue;
                }
                self.heights[i] =
                    lerp(level, f64::from(self.heights[i]), smooth(half, half + WALL_WIDTH, best)) as f32;
                self.cut[i] = true;
                let warm = if ravine.roofed[segment] && ravine.pass { 0.3 } else { 0.0 };
                let glow = (warm + 0.5 * smooth(half - 380.0, half, best)) as f32
                    * (1.0_f32 - 0.6_f32 * smooth(half, half + WALL_WIDTH, best) as f32);
                self.heat[i] = self.heat[i].max(glow);
            }
        }
    }

    fn find_reachable(&mut self) {
        self.reachable = vec![false; self.heights.len()];
        let start = Self::nearest_index(GATE_PAD);
        let mut open = vec![start];
        self.reachable[start] = true;
        let h = &self.heights;
        while let Some(from) = open.pop() {
            let (x, y) = (from as i32 % SIDE, from as i32 / SIDE);
            for (dx, dy) in [(1, 0), (-1, 0), (0, 1), (0, -1)] {
                let (nx, ny) = (x + dx, y + dy);
                if nx < 2 || ny < 2 || nx > CELLS - 2 || ny > CELLS - 2 {
                    continue;
                }
                let to = Self::index(nx, ny);
                let slope_x = f64::from(h[Self::index(nx + 1, ny)] - h[Self::index(nx - 1, ny)]) / (2.0 * CELL_SIZE);
                let slope_y = f64::from(h[Self::index(nx, ny + 1)] - h[Self::index(nx, ny - 1)]) / (2.0 * CELL_SIZE);
                if !self.reachable[to]
                    && self.lava_top[to] < h[to]
                    && slope_x * slope_x + slope_y * slope_y < MAX_SLOPE * MAX_SLOPE
                    && f64::from((h[to] - h[from]).abs()) < MAX_SLOPE * CELL_SIZE
                {
                    self.reachable[to] = true;
                    open.push(to);
                }
            }
        }
    }

    fn place_loot(&mut self, rng: &mut UeRandom) {
        let volcano = self.cones[0].clone();
        let mut highest: Option<usize> = None;
        for i in 0..self.heights.len() {
            let p = Self::point_at(i as i32 % SIDE, i as i32 / SIDE);
            if self.reachable[i]
                && V2::dist(p, volcano.centre) < volcano.radius
                && highest.map_or(true, |h| self.heights[i] > self.heights[h])
            {
                highest = Some(i);
            }
        }
        if let Some(h) = highest {
            let spot = self.on_ground(Self::point_at(h as i32 % SIDE, h as i32 / SIDE));
            self.loot.push(spot);
        }
        for r in 0..self.ravines.len() {
            let p = self.ravines[r].points[self.ravines[r].middle()];
            if self.is_reachable(p) && !self.is_lava(p) {
                let spot = self.on_ground(p);
                self.loot.push(spot);
            }
        }
        let wanted = self.loot.len() as i32 + rng.rand_range(5, 8);
        let mut attempt = 0;
        while attempt < 600 && (self.loot.len() as i32) < wanted {
            attempt += 1;
            // PointAt(RandRange, RandRange): the second argument is drawn first.
            let y = rng.rand_range(8, CELLS - 8);
            let x = rng.rand_range(8, CELLS - 8);
            let p = Self::point_at(x, y);
            if self.is_reachable(p)
                && V2::dist(p, GATE_PAD) > GATE_PAD_RADIUS + 1500.0
                && V2::dist(p, self.camp2()) > CAMP_RADIUS + 500.0
                && !self.loot.iter().any(|o| V2::dist(p, V2::new(o[0], o[1])) < 4500.0)
            {
                let spot = self.on_ground(p);
                self.loot.push(spot);
            }
        }
    }

    #[allow(clippy::too_many_arguments)]
    fn scatter(
        &self,
        rng: &mut UeRandom,
        out: &mut Vec<Prop>,
        count: i32,
        clear: f64,
        min_size: f64,
        max_size: f64,
        min_heat: f64,
        in_ravines: bool,
    ) {
        let mut attempt = 0;
        while attempt < count * 12 && (out.len() as i32) < count {
            attempt += 1;
            let p = MIN + rand_pair(rng, (1500.0, (SIZE - 1500.0) as f32), (1500.0, (SIZE - 1500.0) as f32));
            let hot = f64::from(self.heat[Self::nearest_index(p)]);
            if self.is_lava(p)
                || (!in_ravines && self.is_cut(p))
                || hot > 0.75
                || hot < min_heat
                || V2::dist(p, GATE_PAD) < GATE_PAD_RADIUS + clear
                || V2::dist(p, self.camp2()) < CAMP_RADIUS + clear
                || self.loot.iter().any(|s| V2::dist(p, V2::new(s[0], s[1])) < clear + 150.0)
            {
                continue;
            }
            let big = f64::from(rng.frand().powf(2.5));
            out.push(Prop { location: self.on_ground(p), size: lerp(min_size, max_size, big), yaw: rng.frand_range(0.0, 360.0) });
        }
    }

    fn place_props(&mut self, rng: &mut UeRandom) {
        let mut columns = Vec::new();
        let mut boulders = Vec::new();
        let mut spikes = Vec::new();
        let n = rng.rand_range(12, 22);
        self.scatter(rng, &mut columns, n, 600.0, 260.0, 620.0, 0.0, false);
        let n = rng.rand_range(110, 190);
        self.scatter(rng, &mut boulders, n, 200.0, 45.0, 330.0, 0.0, false);
        let n = rng.rand_range(30, 70);
        self.scatter(rng, &mut spikes, n, 250.0, 120.0, 520.0, 0.12, true);
        self.columns = columns;
        self.boulders = boulders;
        self.spikes = spikes;
    }

    /// Whether the straight line from `a` to `b` (both in world cm) clears the
    /// ground, sampled every half cell. For line-of-sight checks.
    pub fn line_clear(&self, a: [f64; 3], b: [f64; 3]) -> bool {
        let (from, to) = (V2::new(a[0], a[1]), V2::new(b[0], b[1]));
        let steps = ((V2::dist(from, to) / (CELL_SIZE * 0.5)).ceil() as i32).max(1);
        for s in 1..steps {
            let t = f64::from(s) / f64::from(steps);
            let p = V2::lerp(from, to, t);
            let z = lerp(a[2], b[2], t);
            // Cavern roofs are not counted: seen from outside they are a
            // mountain, and the line would have met the mountain first.
            if self.ground_at(p) > z {
                return false;
            }
        }
        true
    }

    /// Whether a walker can step from `a` to `b` (world XY, a short step):
    /// within the realm, off the lava, and not up or down a slope too steep.
    pub fn can_step(&self, a: V2, b: V2) -> bool {
        let inside = b - MIN;
        if inside.x < 2.0 * CELL_SIZE
            || inside.y < 2.0 * CELL_SIZE
            || inside.x > SIZE - 2.0 * CELL_SIZE
            || inside.y > SIZE - 2.0 * CELL_SIZE
        {
            return false;
        }
        if self.is_lava(b) {
            return false;
        }
        let run = V2::dist(a, b).max(1.0);
        (self.ground_at(b) - self.ground_at(a)).abs() / run < MAX_SLOPE * 1.2 || self.ground_at(b) < self.ground_at(a)
    }
}

/// `HeightIn`: the same two triangles per cell the client's mesh has.
fn height_in(grid: &[f32], p: V2) -> f64 {
    if grid.is_empty() {
        return 0.0;
    }
    let inside = (p - MIN).div(CELL_SIZE);
    let x = inside.x.clamp(0.0, f64::from(CELLS) - 0.001);
    let y = inside.y.clamp(0.0, f64::from(CELLS) - 0.001);
    let (ix, iy) = (x.floor() as i32, y.floor() as i32);
    let (fx, fy) = (x - f64::from(ix), y - f64::from(iy));
    let g = |x: i32, y: i32| f64::from(grid[CinderLayout::index(x, y)]);
    let (a, b, c, d) = (g(ix, iy), g(ix + 1, iy), g(ix, iy + 1), g(ix + 1, iy + 1));
    if fx + fy <= 1.0 {
        a + (b - a) * fx + (c - a) * fy
    } else {
        d + (c - d) * (1.0 - fx) + (b - d) * (1.0 - fy)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn random_stream_matches_the_engine() {
        // FRandomStream(0): Seed' = 907633515; 907633515 >> 9 = 1772721.
        let mut rng = UeRandom::new(0);
        let expected = f32::from_bits(0x3F80_0000 | (907_633_515u32 >> 9)) - 1.0;
        assert_eq!(rng.frand(), expected);
        let mut a = UeRandom::new(42);
        let mut b = UeRandom::new(42);
        for _ in 0..100 {
            let v = a.rand_range(1, 4);
            assert!((1..=4).contains(&v));
            assert_eq!(v, b.rand_range(1, 4));
        }
    }

    #[test]
    fn rounding_matches_the_engine() {
        assert_eq!(round_to_i32(2.5), 3);
        assert_eq!(round_to_i32(-2.5), -2);
        assert_eq!(round_to_i32(1.49), 1);
        assert_eq!(ceil_to_i32(1.2), 2);
        assert_eq!(ceil_to_i32(-1.2), -1);
        assert_eq!(ceil_to_i32(3.0), 3);
    }

    #[test]
    fn perlin_is_zero_on_the_lattice_and_bounded() {
        assert_eq!(perlin_2d(V2::new(3.0, 7.0)), 0.0);
        assert_eq!(perlin_1d(5.0), 0.0);
        for i in 0..1000 {
            let v = perlin_2d(V2::new(i as f64 * 0.137, i as f64 * -0.291));
            assert!(v.abs() <= 1.0);
        }
    }

    #[test]
    fn a_layout_is_crossable_and_flat_at_the_gate() {
        let layout = CinderLayout::generate(7);
        assert_eq!(layout.seed, 7);
        assert!(layout.loot.len() >= 5);
        assert!(!layout.rivers.is_empty());
        assert_eq!(layout.ground_at(GATE_PAD), 0.0);
        assert!(layout.is_reachable(GATE_PAD));
        assert!(layout.is_reachable(V2::new(layout.camp[0], layout.camp[1])));
        assert_eq!(layout.heights.len(), (SIDE * SIDE) as usize);
    }

    #[test]
    fn the_same_seed_gives_the_same_land() {
        let a = CinderLayout::generate(1234);
        let b = CinderLayout::generate(1234);
        assert_eq!(a.heights, b.heights);
        assert_eq!(a.loot, b.loot);
    }

    #[test]
    fn clock_seed_changes_each_period() {
        let a = clock_seed(1_800_000_000, 1);
        assert_eq!(a, clock_seed(1_800_000_000 + 10, 1));
        assert_ne!(a, clock_seed(1_800_000_000 + 3600, 1));
        assert!(a >= 0);
    }
}
