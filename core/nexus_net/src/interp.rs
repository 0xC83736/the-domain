//! Remote players, as the game shows them: interpolated between the last
//! snapshots a little behind the newest one (ADR-010). Remote players are
//! never predicted, so their cost stays flat however many are in view.

use crate::protocol::{MoveState, PlayerId, PlayerSnapshot};
use std::collections::{HashMap, VecDeque};

/// How far behind the newest snapshot remote players are shown, in
/// seconds: about three server ticks at 30 Hz, so one or two lost
/// snapshots don't make anyone stop.
pub const INTERP_DELAY: f64 = 0.1;

/// Samples older than this behind the render time are dropped (seconds).
const KEEP: f64 = 1.0;

#[derive(Default)]
pub struct RemoteView {
    latest: Option<f64>,
    render_time: f64,
    samples: HashMap<PlayerId, VecDeque<(f64, MoveState)>>,
    /// Each player's look hash, from the newest snapshot.
    looks: HashMap<PlayerId, u64>,
}

impl RemoteView {
    /// Takes a snapshot at server time `time`. Older or repeated snapshots
    /// (unreliable packets arrive out of order) are ignored. Players it
    /// doesn't list are gone.
    pub fn push(&mut self, time: f64, players: &[PlayerSnapshot]) {
        if self.latest.is_some_and(|t| time <= t) {
            return;
        }
        if self.latest.is_none() {
            self.render_time = time - INTERP_DELAY;
        }
        self.latest = Some(time);
        self.samples
            .retain(|id, _| players.iter().any(|p| p.player == *id));
        self.looks = players.iter().map(|p| (p.player, p.look)).collect();
        for p in players {
            let s = self.samples.entry(p.player).or_default();
            s.push_back((time, p.state));
            while s.len() > 2 && s[1].0 < self.render_time - KEEP {
                s.pop_front();
            }
        }
    }

    /// Moves the render time on by `dt` seconds, easing it toward
    /// `INTERP_DELAY` behind the newest snapshot.
    pub fn advance(&mut self, dt: f64) {
        let Some(latest) = self.latest else {
            return;
        };
        let target = latest - INTERP_DELAY;
        self.render_time += dt;
        self.render_time += (target - self.render_time) * (dt * 2.0).min(1.0);
        self.render_time = self.render_time.clamp(target - 0.25, latest);
    }

    pub fn clear(&mut self) {
        *self = Self::default();
    }

    /// Every remote player at the render time, ordered by id.
    pub fn sample(&self) -> Vec<PlayerSnapshot> {
        let t = self.render_time;
        let mut out: Vec<_> = self
            .samples
            .iter()
            .filter_map(|(id, s)| {
                let state = match s.iter().position(|(time, _)| *time > t) {
                    None => s.back()?.1,
                    Some(0) => s[0].1,
                    Some(i) => {
                        let (t0, a) = s[i - 1];
                        let (t1, b) = s[i];
                        lerp(&a, &b, ((t - t0) / (t1 - t0)) as f32)
                    }
                };
                Some(PlayerSnapshot {
                    player: *id,
                    state,
                    look: self.looks.get(id).copied().unwrap_or(0),
                })
            })
            .collect();
        out.sort_by_key(|p| p.player);
        out
    }
}

fn lerp(a: &MoveState, b: &MoveState, k: f32) -> MoveState {
    let mix = |x: [f32; 3], y: [f32; 3]| std::array::from_fn(|i| x[i] + (y[i] - x[i]) * k);
    // The short way round.
    let turn = (b.yaw - a.yaw + 540.0).rem_euclid(360.0) - 180.0;
    MoveState {
        pos: mix(a.pos, b.pos),
        vel: mix(a.vel, b.vel),
        yaw: a.yaw + turn * k,
        flags: b.flags,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn at(player: PlayerId, x: f32, yaw: f32) -> PlayerSnapshot {
        PlayerSnapshot {
            player,
            state: MoveState {
                pos: [x, 0.0, 0.0],
                yaw,
                ..Default::default()
            },
            look: player,
        }
    }

    #[test]
    fn shows_players_between_snapshots() {
        let mut v = RemoteView::default();
        v.push(1.0, &[at(7, 0.0, 0.0)]);
        v.push(1.1, &[at(7, 100.0, 0.0)]);
        // Render time starts INTERP_DELAY behind the first snapshot.
        assert_eq!(v.sample()[0].state.pos[0], 0.0);
        v.advance(0.15);
        let x = v.sample()[0].state.pos[0];
        assert!(x > 0.0 && x < 100.0, "{x}");
    }

    #[test]
    fn stale_snapshots_are_ignored_and_absent_players_are_gone() {
        let mut v = RemoteView::default();
        v.push(2.0, &[at(1, 0.0, 0.0), at(2, 0.0, 0.0)]);
        v.push(1.5, &[]); // late packet
        assert_eq!(v.sample().len(), 2);
        v.push(2.1, &[at(2, 10.0, 0.0)]);
        let ids: Vec<_> = v.sample().iter().map(|p| p.player).collect();
        assert_eq!(ids, vec![2]);
        assert_eq!(v.sample()[0].look, 2);
    }

    #[test]
    fn render_time_keeps_up_without_passing_the_newest_snapshot() {
        let mut v = RemoteView::default();
        let mut t = 0.0;
        for _ in 0..300 {
            t += 1.0 / 30.0;
            v.push(t, &[at(1, t as f32 * 600.0, 0.0)]);
            v.advance(1.0 / 30.0);
        }
        let lag = t - v.render_time;
        assert!((lag - INTERP_DELAY).abs() < 0.02, "lag {lag}");
        let x = v.sample()[0].state.pos[0] as f64;
        assert!((x - v.render_time * 600.0).abs() < 1.0);
    }

    #[test]
    fn yaw_turns_the_short_way() {
        let a = MoveState {
            yaw: 170.0,
            ..Default::default()
        };
        let b = MoveState {
            yaw: -170.0,
            ..Default::default()
        };
        let mid = lerp(&a, &b, 0.5).yaw;
        assert!((mid.rem_euclid(360.0) - 180.0).abs() < 0.01, "{mid}");
    }
}
