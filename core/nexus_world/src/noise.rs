//! Tiny deterministic 2-D value noise + fBm used for procedural terrain.
//! Dependency-free so the staticlib stays lean; quality is "good enough
//! rolling hills", not a replacement for `nexus_worldgen`.

/// Hash a lattice point to `[0, 1)`. SplitMix64 finaliser.
fn hash01(seed: u64, x: i32, y: i32) -> f32 {
    let mut h = seed
        ^ (x as u32 as u64).wrapping_mul(0x9E37_79B9_7F4A_7C15)
        ^ (y as u32 as u64).wrapping_mul(0xC2B2_AE3D_27D4_EB4F);
    h ^= h >> 30;
    h = h.wrapping_mul(0xBF58_476D_1CE4_E5B9);
    h ^= h >> 27;
    h = h.wrapping_mul(0x94D0_49BB_1331_11EB);
    h ^= h >> 31;
    (h >> 40) as f32 / (1u64 << 24) as f32
}

fn smooth(t: f32) -> f32 {
    t * t * (3.0 - 2.0 * t)
}

/// Smoothly interpolated value noise in `[-1, 1]`.
pub fn value_noise(seed: u64, x: f32, y: f32) -> f32 {
    let (x0, y0) = (x.floor(), y.floor());
    let (ix, iy) = (x0 as i32, y0 as i32);
    let (tx, ty) = (smooth(x - x0), smooth(y - y0));
    let a = hash01(seed, ix, iy);
    let b = hash01(seed, ix + 1, iy);
    let c = hash01(seed, ix, iy + 1);
    let d = hash01(seed, ix + 1, iy + 1);
    let top = a + (b - a) * tx;
    let bottom = c + (d - c) * tx;
    (top + (bottom - top) * ty) * 2.0 - 1.0
}

/// Fractal Brownian motion: `octaves` layers of value noise, each at twice
/// the frequency and half the amplitude of the previous. Output roughly in
/// `[-1, 1]`.
pub fn fbm(seed: u64, x: f32, y: f32, octaves: u32) -> f32 {
    let (mut sum, mut amp, mut freq, mut norm) = (0.0, 1.0, 1.0, 0.0);
    for o in 0..octaves {
        let s = seed.wrapping_add((o as u64).wrapping_mul(0x632B_E59B_D9B4_E019));
        sum += amp * value_noise(s, x * freq, y * freq);
        norm += amp;
        amp *= 0.5;
        freq *= 2.0;
    }
    if norm > 0.0 {
        sum / norm
    } else {
        0.0
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn deterministic_and_bounded() {
        for i in 0..1000 {
            let (x, y) = (i as f32 * 0.37, i as f32 * -0.91);
            let v = fbm(42, x, y, 4);
            assert_eq!(v, fbm(42, x, y, 4));
            assert!((-1.0..=1.0).contains(&v), "{v}");
        }
    }

    #[test]
    fn seed_changes_output() {
        let differs = (0..100).any(|i| {
            let x = i as f32 * 1.3;
            fbm(1, x, x, 4) != fbm(2, x, x, 4)
        });
        assert!(differs);
    }
}
