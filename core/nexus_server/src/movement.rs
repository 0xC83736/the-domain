//! Movement rules. With a realm's collision the server replays players'
//! input through the mover and allows reports within `tolerance_cm` of
//! where it got (ADR-012). Without it, or when input is missing, it falls
//! back to plausibility (ADR-010): could the reported move have happened in
//! the time since the last accepted one?

use nexus_net::MoveState;
use serde::Deserialize;

/// How fast a character may go in a realm. Generous on purpose: the check
/// stops teleports and speed hacks, not players moving a bit oddly.
#[derive(Clone, Copy, Debug, Deserialize, PartialEq)]
#[serde(default)]
pub struct MoveRules {
    /// Fastest horizontal speed, cm/s (walking is 600; this leaves room
    /// for launches and slopes).
    pub max_speed_cm_s: f32,
    /// Fastest climb, cm/s (a jump starts at 700, less on Regolith).
    pub max_rise_cm_s: f32,
    /// Fastest fall, cm/s (Unreal's terminal velocity is 4000).
    pub max_fall_cm_s: f32,
    /// Allowed on top of every check, cm (jitter, rounding, step-ups).
    pub slack_cm: f32,
    /// Time stood still that counts toward the next move, at most, s; so
    /// waiting doesn't bank a teleport.
    pub max_elapsed_s: f32,
    /// Farthest a reported position may be from the server's simulation
    /// before the player is corrected, cm.
    pub tolerance_cm: f32,
    /// Input time a player may send beyond the real time that has passed,
    /// s (their clock and ours tick at slightly different moments).
    pub input_slack_s: f32,
}

impl Default for MoveRules {
    fn default() -> Self {
        Self {
            max_speed_cm_s: 1200.0,
            max_rise_cm_s: 1500.0,
            max_fall_cm_s: 6000.0,
            slack_cm: 150.0,
            max_elapsed_s: 0.5,
            tolerance_cm: 30.0,
            input_slack_s: 0.25,
        }
    }
}

impl MoveRules {
    /// Could a character get from `from` to `to` in `elapsed` seconds?
    pub fn allows(&self, from: &MoveState, to: &MoveState, elapsed: f32) -> bool {
        if !finite(to) {
            return false;
        }
        let t = elapsed.clamp(0.0, self.max_elapsed_s);
        let [dx, dy, dz] = std::array::from_fn(|i| to.pos[i] - from.pos[i]);
        dx.hypot(dy) <= self.max_speed_cm_s * t + self.slack_cm
            && dz <= self.max_rise_cm_s * t + self.slack_cm
            && -dz <= self.max_fall_cm_s * t + self.slack_cm
    }
}

pub fn finite(m: &MoveState) -> bool {
    m.pos.iter().chain(&m.vel).all(|v| v.is_finite()) && m.yaw.is_finite()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn at(x: f32, z: f32) -> MoveState {
        MoveState {
            pos: [x, 0.0, z],
            ..Default::default()
        }
    }

    #[test]
    fn walking_and_falling_are_allowed() {
        let r = MoveRules::default();
        assert!(r.allows(&at(0.0, 0.0), &at(20.0, 0.0), 1.0 / 30.0));
        assert!(r.allows(&at(0.0, 0.0), &at(600.0, 0.0), 0.5));
        assert!(r.allows(&at(0.0, 1000.0), &at(0.0, 0.0), 0.3));
    }

    #[test]
    fn teleports_and_speed_hacks_are_not() {
        let r = MoveRules::default();
        assert!(!r.allows(&at(0.0, 0.0), &at(5000.0, 0.0), 0.1));
        assert!(!r.allows(&at(0.0, 0.0), &at(0.0, 2000.0), 0.1));
        // Standing still for a minute doesn't bank a teleport.
        assert!(!r.allows(&at(0.0, 0.0), &at(5000.0, 0.0), 60.0));
        assert!(!r.allows(&at(0.0, 0.0), &at(f32::NAN, 0.0), 0.1));
    }
}
