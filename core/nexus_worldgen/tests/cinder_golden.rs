//! The Rust port of Cinderreach's layout against the client's C++
//! (`FNexusCinderLayout`): `tests/data/cinder_golden.json` is written by the
//! UE automation test `TheDomain.World.CinderLayoutGolden`, which also checks
//! the C++ still gives it. See ADR-039.

use nexus_worldgen::cinder::{clock_seed, CinderLayout, Prop};
use serde_json::Value;

/// Sines, powers and exponentials come from each platform's C runtime, so
/// off Windows the last bit can differ; this is far below a millimetre.
const TOLERANCE: f64 = 0.01;

fn golden() -> Value {
    let text = include_str!("data/cinder_golden.json");
    serde_json::from_str(text).expect("golden file parses")
}

fn nums(v: &Value) -> Vec<f64> {
    v.as_array().unwrap().iter().map(|x| x.as_f64().unwrap()).collect()
}

fn close(what: &str, want: &[f64], got: &[f64]) {
    assert_eq!(want.len(), got.len(), "{what}: length");
    for (i, (w, g)) in want.iter().zip(got).enumerate() {
        assert!((w - g).abs() <= TOLERANCE * w.abs().max(1.0), "{what}[{i}]: C++ {w}, Rust {g}");
    }
}

fn props(what: &str, want: &Value, got: &[Prop]) {
    let want = want.as_array().unwrap();
    assert_eq!(want.len(), got.len(), "{what}: count");
    for (i, (w, g)) in want.iter().zip(got).enumerate() {
        close(
            &format!("{what}[{i}]"),
            &nums(w),
            &[g.location[0], g.location[1], g.location[2], g.size, g.yaw],
        );
    }
}

#[test]
fn clock_rule_matches_the_client() {
    let g = golden();
    let unix = g["clock_unix"].as_i64().unwrap();
    assert_eq!(i64::from(clock_seed(unix, 1)), g["clock_seed"].as_i64().unwrap());
}

#[test]
fn every_golden_seed_gives_the_clients_land() {
    let g = golden();
    for want in g["layouts"].as_array().unwrap() {
        let seed = want["seed"].as_i64().unwrap() as i32;
        let got = CinderLayout::generate(seed);
        let at = |what: &str| format!("seed {seed}: {what}");

        let cones = want["cones"].as_array().unwrap();
        assert_eq!(cones.len(), got.cones.len(), "{}", at("cone count"));
        for (i, (w, c)) in cones.iter().zip(&got.cones).enumerate() {
            close(
                &at(&format!("cone {i}")),
                &nums(w),
                &[c.centre.x, c.centre.y, c.radius, c.height, c.crater_radius, c.crater_depth],
            );
        }
        let ranges = want["ranges"].as_array().unwrap();
        assert_eq!(ranges.len(), got.ranges.len(), "{}", at("range count"));
        for (i, (w, r)) in ranges.iter().zip(&got.ranges).enumerate() {
            close(
                &at(&format!("range {i}")),
                &nums(w),
                &[r.a.x, r.a.y, r.b.x, r.b.y, r.width, r.height],
            );
        }
        close(
            &at("camp"),
            &nums(&want["camp"]),
            &[got.camp[0], got.camp[1], got.camp[2], got.camp_yaw],
        );
        let river_points: Vec<f64> = got.rivers.iter().map(|r| r.points.len() as f64).collect();
        close(&at("river points"), &nums(&want["river_points"]), &river_points);
        let lakes = want["lakes"].as_array().unwrap();
        assert_eq!(lakes.len(), got.lakes.len(), "{}", at("lake count"));
        for (i, (w, l)) in lakes.iter().zip(&got.lakes).enumerate() {
            close(&at(&format!("lake {i}")), &nums(w), &[l.centre.x, l.centre.y, l.radius, l.level]);
        }
        let ravines = want["ravines"].as_array().unwrap();
        assert_eq!(ravines.len(), got.ravines.len(), "{}", at("ravine count"));
        for (i, (w, r)) in ravines.iter().zip(&got.ravines).enumerate() {
            let roofed = r.roofed.iter().filter(|x| **x).count();
            close(
                &at(&format!("ravine {i}")),
                &nums(w),
                &[r.points.len() as f64, f64::from(u8::from(r.pass)), roofed as f64],
            );
        }
        let loot: Vec<f64> = got.loot.iter().flatten().copied().collect();
        let want_loot: Vec<f64> = want["loot"].as_array().unwrap().iter().flat_map(nums).collect();
        close(&at("loot"), &want_loot, &loot);
        props(&at("columns"), &want["columns"], &got.columns);
        props(&at("boulders"), &want["boulders"], &got.boulders);
        props(&at("spikes"), &want["spikes"], &got.spikes);

        let reached = got.reachable.iter().filter(|x| **x).count();
        let cut = got.cut.iter().filter(|x| **x).count();
        let lava = got.lava_top.iter().filter(|x| **x > -f32::MAX).count();
        let heat: f64 = got.heat.iter().map(|h| f64::from(*h)).sum();
        assert_eq!(want["reachable"].as_u64().unwrap() as usize, reached, "{}", at("reachable"));
        assert_eq!(want["cut"].as_u64().unwrap() as usize, cut, "{}", at("cut"));
        assert_eq!(want["lava"].as_u64().unwrap() as usize, lava, "{}", at("lava"));
        close(&at("heat sum"), &[want["heat_sum"].as_f64().unwrap()], &[heat]);

        let stride = want["height_stride"].as_u64().unwrap() as usize;
        let heights: Vec<f64> = got.heights.iter().step_by(stride).map(|h| f64::from(*h)).collect();
        close(&at("heights"), &nums(&want["heights"]), &heights);
    }
}
