//! Generated land, enemies that move and fight on their own, and the
//! players' health the server now counts (ADR-039).
//!
//! **Land.** A realm whose land the client generates from a seed
//! (Cinderreach, `FNexusCinderLayout`) gets the same land here from
//! `nexus_worldgen::cinder`, a line-for-line port checked against the C++.
//! The server picks the seed and sends it in `Welcome`, so both sides
//! stand on the same ground; it picks a new one (the clock rule the
//! client used offline) only while nobody is in the realm. NPCs stand on
//! it, walk over it (never into lava, never up a slope a player couldn't
//! climb) and need a clear line over it to see a player.
//!
//! **Enemies.** An enemy whose `EnemyDef` carries an
//! [`nexus_combat::EnemyAiDef`] is run a few times a second: idle until it
//! sees a player within `aggro_range_cm`, then it calls the same kind of
//! enemy within `pack_alert_radius_cm` onto that player, chases, strikes
//! while close enough, and gives up beyond `leash_cm` from where it
//! spawned, walking back and healing there. Being shot provokes it too.
//! Enemies without one keep the older, move-triggered aggro and never move.
//!
//! **Health.** Every player has health here (100, healing 4 a second after
//! 8 seconds unhurt, as the client's `UNexusHealthComponent` does). Enemy
//! strikes and `HarmSelf` (what only the client simulates: lava burns,
//! eruptions) take it off; at zero the player falls: the client puts them
//! back at the entrance and the server takes their next move as where
//! they now are.

use crate::{distance, Outgoing, RealmState};
use nexus_combat::{detection_profile_for_enemy, resolve_detection_check, EnemyAiDef, StealthProfile};
use nexus_net::{Notice, NpcInstanceId, PlayerId};
use nexus_world::ChunkCoord;
use nexus_worldgen::cinder::{clock_seed, CinderLayout, V2};

/// How often enemies think, a second.
pub const AI_HZ: f32 = 5.0;
/// A player's most health, and how it comes back (the client's numbers).
pub const PLAYER_MAX_HEALTH: f32 = 100.0;
pub const PLAYER_RECOVER_AFTER_S: f32 = 8.0;
pub const PLAYER_RECOVER_PER_S: f32 = 4.0;
/// Most a single `HarmSelf` may take: more than a player has.
pub const MAX_HARM_SELF: f32 = 1000.0;
/// How often healing is told to the player, a second.
const HEALTH_NOTICE_HZ: f64 = 4.0;
/// Enemies keep this far apart, cm.
const NPC_SPACING_CM: f32 = 110.0;
/// How much higher than its feet an enemy looks from, and a player is seen at, cm.
const EYE_HEIGHT_CM: f64 = 80.0;
/// A chase is dropped once the target is this many times the enemy's sight away.
const GIVE_UP_SIGHT_MULT: f32 = 2.0;
/// The first strike after closing in waits this long, s.
const WIND_UP_S: f64 = 0.4;
/// Home is reached within this, cm.
const HOME_CM: f32 = 60.0;
/// After a fall, moves are taken as they come for this long, s: those sent
/// before the client heard are still on their way.
pub const FALL_GRACE_S: f64 = 2.0;

/// Land generated from a seed, and when to pick the next one.
pub struct Land {
    pub layout: CinderLayout,
    /// Unix seconds when the realm started, for the clock rule; `None`
    /// keeps the seed it was given.
    clock_start_unix: Option<i64>,
    reshape_hours: i32,
}

/// What an enemy with an AI is doing.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Mode {
    Idle,
    /// After the target in `npc_targets`.
    Chase,
    /// Walking back to `home`, ignoring players, healing on arrival.
    Return,
}

#[derive(Clone, Copy, Debug)]
pub struct Brain {
    pub home: [f32; 3],
    pub mode: Mode,
    pub next_strike: f64,
    /// Whether it was within reach of its target last think.
    in_reach: bool,
    /// Shot (or called by a packmate that was): chases to the leash even if
    /// the shooter stands past sight, so it cannot be sniped from afar while
    /// it heals at home.
    provoked: bool,
}

/// A player's health as the server counts it.
#[derive(Clone, Copy, Debug)]
pub struct Vitals {
    pub health: f32,
    since_harm: f32,
    /// What the player was last told, and when.
    told: f32,
    told_at: f64,
}

impl Vitals {
    fn full() -> Self {
        Self {
            health: PLAYER_MAX_HEALTH,
            since_harm: PLAYER_RECOVER_AFTER_S,
            told: -1.0,
            told_at: f64::MIN,
        }
    }
}

fn to_v2(p: [f32; 3]) -> V2 {
    V2::new(f64::from(p[0]), f64::from(p[1]))
}

fn flat_distance(a: [f32; 3], b: [f32; 3]) -> f32 {
    ((a[0] - b[0]).powi(2) + (a[1] - b[1]).powi(2)).sqrt()
}

impl RealmState {
    /// Gives this realm the Cinderreach land for `seed` (ADR-039). NPCs
    /// already spawned are moved onto it.
    pub fn with_land(mut self, seed: i32) -> Self {
        self.land = Some(Land {
            layout: CinderLayout::generate(seed),
            clock_start_unix: None,
            reshape_hours: 1,
        });
        self.settle_all_npcs();
        self
    }

    /// Gives this realm the Cinderreach land the clock picks at `now_unix`,
    /// and a new one every `reshape_hours` while nobody is in the realm,
    /// the rule the client uses offline (`ANexusCinderRealm::ChooseSeed`).
    pub fn with_clock_land(self, now_unix: i64, reshape_hours: i32) -> Self {
        let mut realm = self.with_land(clock_seed(now_unix, reshape_hours));
        if let Some(land) = &mut realm.land {
            land.clock_start_unix = Some(now_unix);
            land.reshape_hours = reshape_hours;
        }
        realm
    }

    /// The generated land, if this realm has one.
    pub fn land(&self) -> Option<&CinderLayout> {
        self.land.as_ref().map(|l| &l.layout)
    }

    /// A player's health as the server counts it.
    pub fn player_health(&self, player: PlayerId) -> Option<f32> {
        self.vitals.get(&player).map(|v| v.health)
    }

    /// What an NPC with an AI is doing, and where it calls home.
    pub fn npc_brain(&self, npc: NpcInstanceId) -> Option<Brain> {
        self.npc_brains.get(&npc).copied()
    }

    /// `pos` put on the land, if there is land: on the ground, and if that
    /// is lava or can't be walked to, the nearest spot within 30 m that
    /// can. Without land, `pos` as it is.
    pub(crate) fn settle(&self, pos: [f32; 3]) -> [f32; 3] {
        let Some(land) = self.land() else {
            return pos;
        };
        let at = to_v2(pos);
        let ok = |p: V2| land.is_reachable(p) && !land.is_lava(p);
        let mut best = at;
        if !ok(at) {
            'search: for ring in 1..=20 {
                let r = f64::from(ring) * 150.0;
                let steps = 8 * ring;
                for s in 0..steps {
                    let a = std::f64::consts::TAU * f64::from(s) / f64::from(steps);
                    let p = V2::new(at.x + r * a.cos(), at.y + r * a.sin());
                    if ok(p) {
                        best = p;
                        break 'search;
                    }
                }
            }
        }
        [best.x as f32, best.y as f32, land.ground_at(best) as f32]
    }

    /// Moves every NPC, and its home, onto the land.
    pub(crate) fn settle_all_npcs(&mut self) {
        if self.land.is_none() {
            return;
        }
        let spots: Vec<(NpcInstanceId, [f32; 3])> = self
            .combat
            .instances()
            .map(|n| {
                let home = self.npc_brains.get(&n.instance_id).map_or(n.pos, |b| b.home);
                (n.instance_id, self.settle(home))
            })
            .collect();
        for (id, pos) in spots {
            self.combat.move_npc(id, pos, ChunkCoord::from_world(pos));
            if let Some(brain) = self.npc_brains.get_mut(&id) {
                brain.home = pos;
                brain.mode = Mode::Idle;
            }
        }
        self.npc_targets.retain(|id, _| !self.npc_brains.contains_key(id));
    }

    fn ai_of(&self, npc: NpcInstanceId) -> Option<EnemyAiDef> {
        let n = self.combat.instance(npc)?;
        self.combat.enemies().get(n.enemy_id)?.ai.clone()
    }

    /// Whether `player` can be seen from an enemy standing at `from`.
    fn can_see(&self, from: [f32; 3], player: [f32; 3]) -> bool {
        match self.land() {
            Some(land) => land.line_clear(
                [f64::from(from[0]), f64::from(from[1]), f64::from(from[2]) + EYE_HEIGHT_CM],
                [f64::from(player[0]), f64::from(player[1]), f64::from(player[2]) + EYE_HEIGHT_CM * 0.5],
            ),
            None => true,
        }
    }

    /// Starts `npc` after `target`, telling everyone near it; `false` if
    /// it was already after someone, returning home, or has no AI.
    fn aggro(&mut self, npc: NpcInstanceId, target: PlayerId, provoked: bool) -> bool {
        let Some(brain) = self.npc_brains.get_mut(&npc) else {
            return false;
        };
        if brain.mode != Mode::Idle {
            return false;
        }
        brain.mode = Mode::Chase;
        brain.in_reach = false;
        brain.provoked = provoked;
        self.npc_targets.insert(npc, target);
        if let Some(n) = self.combat.instance(npc) {
            self.pending.push(Outgoing {
                to: self.audience(n.chunk),
                notice: Notice::NpcAggroed {
                    instance: npc,
                    enemy_id: n.enemy_id,
                    target,
                },
            });
        }
        true
    }

    /// `npc` aggroes on `target` and calls its pack (ADR-038's pack
    /// mentality): idle enemies of the same kind within its
    /// `pack_alert_radius_cm` join in.
    fn aggro_with_pack(&mut self, npc: NpcInstanceId, target: PlayerId, provoked: bool) {
        if !self.aggro(npc, target, provoked) {
            return;
        }
        let (Some(me), Some(ai)) = (self.combat.instance(npc), self.ai_of(npc)) else {
            return;
        };
        if ai.pack_alert_radius_cm <= 0.0 {
            return;
        }
        let (kind, at) = (me.enemy_id, me.pos);
        let pack: Vec<NpcInstanceId> = self
            .combat
            .instances()
            .filter(|o| {
                o.instance_id != npc && o.enemy_id == kind && flat_distance(o.pos, at) <= ai.pack_alert_radius_cm
            })
            .map(|o| o.instance_id)
            .collect();
        for other in pack {
            self.aggro(other, target, provoked);
        }
    }

    /// A player hit `npc`: an idle enemy with an AI comes for them, pack and all.
    pub(crate) fn provoke(&mut self, npc: NpcInstanceId, attacker: PlayerId) {
        self.ensure_brain(npc);
        self.aggro_with_pack(npc, attacker, true);
    }

    fn ensure_brain(&mut self, npc: NpcInstanceId) {
        if self.npc_brains.contains_key(&npc) || self.ai_of(npc).is_none() {
            return;
        }
        if let Some(n) = self.combat.instance(npc) {
            self.npc_brains.insert(
                npc,
                Brain {
                    home: n.pos,
                    mode: Mode::Idle,
                    next_strike: 0.0,
                    in_reach: false,
                    provoked: false,
                },
            );
        }
    }

    /// Where a killed NPC comes back: its home, if it had one.
    pub(crate) fn respawn_spot(&self, npc: NpcInstanceId, fallback: [f32; 3]) -> [f32; 3] {
        self.npc_brains.get(&npc).map_or(fallback, |b| b.home)
    }

    /// Stops `npc` chasing and sends it home, telling everyone near it.
    fn give_up(&mut self, npc: NpcInstanceId) {
        self.npc_targets.remove(&npc);
        if let Some(brain) = self.npc_brains.get_mut(&npc) {
            brain.mode = Mode::Return;
        }
        if let Some(n) = self.combat.instance(npc) {
            self.pending.push(Outgoing {
                to: self.audience(n.chunk),
                notice: Notice::NpcLostAggro {
                    instance: npc,
                    enemy_id: n.enemy_id,
                },
            });
        }
    }

    /// One step of `npc` from `from` towards `to`, `step` cm long, turning
    /// aside for lava and cliffs and keeping off other enemies. `None` if
    /// there is no way on.
    fn step_towards(&self, npc: NpcInstanceId, from: [f32; 3], to: [f32; 3], step: f32) -> Option<[f32; 3]> {
        let (dx, dy) = (to[0] - from[0], to[1] - from[1]);
        let length = (dx * dx + dy * dy).sqrt();
        if length < 1.0 {
            return None;
        }
        let step = step.min(length);
        let (ux, uy) = (dx / length, dy / length);
        for turn in [0.0f32, 35.0, -35.0, 70.0, -70.0, 105.0, -105.0] {
            let (s, c) = turn.to_radians().sin_cos();
            let (vx, vy) = (ux * c - uy * s, ux * s + uy * c);
            let mut next = [from[0] + vx * step, from[1] + vy * step, from[2]];
            // Keep apart from the others.
            for other in self.combat.instances() {
                if other.instance_id == npc {
                    continue;
                }
                let (ox, oy) = (next[0] - other.pos[0], next[1] - other.pos[1]);
                let d = (ox * ox + oy * oy).sqrt();
                if d < NPC_SPACING_CM && d > 0.01 {
                    let push = (NPC_SPACING_CM - d) * 0.5;
                    next[0] += ox / d * push;
                    next[1] += oy / d * push;
                }
            }
            match self.land() {
                Some(land) => {
                    if land.can_step(to_v2(from), to_v2(next)) {
                        next[2] = land.ground_at(to_v2(next)) as f32;
                        return Some(next);
                    }
                }
                None => return Some(next),
            }
        }
        None
    }

    /// Runs every enemy that has an AI, at [`AI_HZ`] (called from `tick`).
    pub(crate) fn think(&mut self, dt: f32) {
        self.ai_accum += dt;
        let period = 1.0 / AI_HZ;
        // Never more than a second's worth at once: a stall is not replayed.
        self.ai_accum = self.ai_accum.min(1.0);
        while self.ai_accum >= period {
            self.ai_accum -= period;
            self.think_once(period);
        }
    }

    fn think_once(&mut self, dt: f32) {
        // Brains for new spawns; none for the dead.
        let ids: Vec<NpcInstanceId> = self.combat.instances().map(|n| n.instance_id).collect();
        for id in &ids {
            self.ensure_brain(*id);
        }
        self.npc_brains.retain(|id, _| self.combat.instance(*id).is_some());
        let mut ids: Vec<NpcInstanceId> = self.npc_brains.keys().copied().collect();
        ids.sort_unstable();
        let now = self.clock;

        for npc in ids {
            let (Some(ai), Some(n)) = (self.ai_of(npc), self.combat.instance(npc).cloned()) else {
                continue;
            };
            let brain = self.npc_brains[&npc];
            match brain.mode {
                Mode::Idle => {
                    let Some(detection) = detection_profile_for_enemy(self.combat.enemies(), n.enemy_id) else {
                        continue;
                    };
                    let mut seen: Vec<(f32, PlayerId)> = self
                        .players
                        .iter()
                        .filter(|(id, _)| self.vitals.get(id).is_some_and(|v| v.health > 0.0))
                        .filter(|(_, p)| {
                            resolve_detection_check(
                                &detection,
                                n.pos,
                                [1.0, 0.0, 0.0],
                                &StealthProfile::UNSTEALTHED,
                                p.state.pos,
                                now as u64,
                            )
                        })
                        .filter(|(_, p)| self.can_see(n.pos, p.state.pos))
                        .map(|(id, p)| (distance(n.pos, p.state.pos), *id))
                        .collect();
                    seen.sort_by(|a, b| a.0.total_cmp(&b.0).then(a.1.cmp(&b.1)));
                    if let Some((_, target)) = seen.first() {
                        self.aggro_with_pack(npc, *target, false);
                    }
                }
                Mode::Chase => {
                    let target = self.npc_targets.get(&npc).copied();
                    let target_pos = target.and_then(|t| self.players.get(&t)).map(|p| p.state.pos);
                    let (Some(target), Some(target_pos)) = (target, target_pos) else {
                        self.give_up(npc);
                        continue;
                    };
                    if flat_distance(n.pos, brain.home) > ai.leash_cm
                        || (!brain.provoked
                            && flat_distance(n.pos, target_pos) > self.aggro_range(n.enemy_id) * GIVE_UP_SIGHT_MULT)
                    {
                        self.give_up(npc);
                        continue;
                    }
                    let reach = flat_distance(n.pos, target_pos);
                    if reach <= ai.attack_range_cm && (target_pos[2] - n.pos[2]).abs() < 300.0 {
                        let brain = self.npc_brains.get_mut(&npc).expect("listed above");
                        if !brain.in_reach {
                            brain.in_reach = true;
                            brain.next_strike = brain.next_strike.max(now + WIND_UP_S);
                        }
                        if now >= brain.next_strike {
                            brain.next_strike = now + f64::from(ai.attack_interval_s);
                            self.pending.push(Outgoing {
                                to: self.audience(n.chunk),
                                notice: Notice::NpcAttacked {
                                    instance: npc,
                                    enemy_id: n.enemy_id,
                                    target,
                                    damage: ai.attack_damage,
                                },
                            });
                            self.harm_player(target, ai.attack_damage);
                        }
                    } else {
                        if let Some(brain) = self.npc_brains.get_mut(&npc) {
                            brain.in_reach = false;
                        }
                        // Close in to just inside reach.
                        let gap = (reach - ai.attack_range_cm * 0.8).max(0.0);
                        if let Some(next) = self.step_towards(npc, n.pos, target_pos, (ai.move_speed_cm_s * dt).min(gap)) {
                            self.combat.move_npc(npc, next, ChunkCoord::from_world(next));
                        }
                    }
                }
                Mode::Return => {
                    if flat_distance(n.pos, brain.home) <= HOME_CM.max(ai.move_speed_cm_s * dt) {
                        let home = brain.home;
                        self.combat.move_npc(npc, home, ChunkCoord::from_world(home));
                        self.combat.restore_npc_health(npc);
                        if let Some(brain) = self.npc_brains.get_mut(&npc) {
                            brain.mode = Mode::Idle;
                        }
                        continue;
                    }
                    let next = self
                        .step_towards(npc, n.pos, brain.home, ai.move_speed_cm_s * dt)
                        // Stuck on the way back: it is home in spirit.
                        .unwrap_or(brain.home);
                    self.combat.move_npc(npc, next, ChunkCoord::from_world(next));
                }
            }
        }
    }

    fn aggro_range(&self, enemy_id: nexus_combat::EnemyId) -> f32 {
        self.combat.enemies().get(enemy_id).map_or(0.0, |d| d.aggro_range_cm)
    }

    /// A player the server has just placed: the first time, full health, told at once.
    pub(crate) fn player_arrived(&mut self, player: PlayerId) {
        if !self.vitals.contains_key(&player) {
            self.vitals.insert(player, Vitals::full());
            self.tell_health(player, true);
        }
    }

    /// Takes `amount` off `player`'s health; at zero they fall.
    pub(crate) fn harm_player(&mut self, player: PlayerId, amount: f32) {
        if !(amount.is_finite() && amount > 0.0) {
            return;
        }
        let Some(vitals) = self.vitals.get_mut(&player) else {
            return;
        };
        vitals.health = (vitals.health - amount.min(MAX_HARM_SELF)).max(0.0);
        vitals.since_harm = 0.0;
        if vitals.health > 0.0 {
            self.tell_health(player, true);
            return;
        }
        // Fell: back to full, and put back where they came in by their
        // client. Enemies after them go home; their next move places them.
        *vitals = Vitals::full();
        self.players.remove(&player);
        self.fell_until.insert(player, self.clock + FALL_GRACE_S);
        let chasing: Vec<NpcInstanceId> = self
            .npc_targets
            .iter()
            .filter(|(_, t)| **t == player)
            .map(|(n, _)| *n)
            .collect();
        for npc in chasing {
            if self.npc_brains.contains_key(&npc) {
                self.give_up(npc);
            } else {
                self.npc_targets.remove(&npc);
            }
        }
        self.pending.push(Outgoing {
            to: vec![player],
            notice: Notice::PlayerFell,
        });
        self.tell_health(player, true);
    }

    /// Heals, and tells players their health when it has changed (at once
    /// if `now`, else a few times a second).
    pub(crate) fn tick_vitals(&mut self, dt: f32) {
        let mut ids: Vec<PlayerId> = self.vitals.keys().copied().collect();
        ids.sort_unstable();
        for id in ids {
            let v = self.vitals.get_mut(&id).expect("listed above");
            v.since_harm += dt;
            if v.since_harm > PLAYER_RECOVER_AFTER_S && v.health < PLAYER_MAX_HEALTH {
                v.health = (v.health + PLAYER_RECOVER_PER_S * dt).min(PLAYER_MAX_HEALTH);
            }
            self.tell_health(id, false);
        }
    }

    fn tell_health(&mut self, player: PlayerId, now: bool) {
        let clock = self.clock;
        let Some(v) = self.vitals.get_mut(&player) else {
            return;
        };
        let due = now || clock - v.told_at >= 1.0 / HEALTH_NOTICE_HZ;
        if v.health == v.told || !due {
            return;
        }
        v.told = v.health;
        v.told_at = clock;
        self.pending.push(Outgoing {
            to: vec![player],
            notice: Notice::PlayerHealth {
                health: v.health,
                max_health: PLAYER_MAX_HEALTH,
            },
        });
    }

    /// A new seed from the clock, if it has moved on and nobody is here.
    pub(crate) fn maybe_reshape_land(&mut self) {
        if !self.players.is_empty() {
            return;
        }
        let Some(land) = &self.land else {
            return;
        };
        let Some(start) = land.clock_start_unix else {
            return;
        };
        let seed = clock_seed(start + self.clock as i64, land.reshape_hours);
        if seed == land.layout.seed {
            return;
        }
        let hours = land.reshape_hours;
        self.land = Some(Land {
            layout: CinderLayout::generate(seed),
            clock_start_unix: Some(start),
            reshape_hours: hours,
        });
        self.settle_all_npcs();
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{RealmDef, WorldgenDef};
    use nexus_combat::EnemyTable;
    use nexus_net::{DamageType, MoveReport, MoveState, Realm, Request, Response};
    use std::time::Duration;

    const WRETCH: u32 = 201;
    const WARDEN: u32 = 202;
    /// Seed 7's gate pad: flat at 0 for 28 m round (-6600, 0), so what
    /// happens there is about the AI, not the terrain.
    const GATE: [f32; 3] = [-6600.0, 0.0, 0.0];

    fn at(dx: f32, dy: f32) -> [f32; 3] {
        [GATE[0] + dx, GATE[1] + dy, 0.0]
    }

    /// Cinderreach's real enemies and seed 7's land, nobody spawned.
    fn cinderreach() -> RealmState {
        let wg = WorldgenDef::from_json(include_str!("../realms/Cinderreach.worldgen.json")).unwrap();
        let defs = wg.npcs.unwrap().enemy_defs;
        RealmState::new(RealmDef::builtin("Cinderreach"))
            .with_interest_radius(4)
            .with_enemies(EnemyTable::build(defs).unwrap())
            .with_land(7)
    }

    fn spawn(r: &mut RealmState, enemy: u32, pos: [f32; 3]) -> NpcInstanceId {
        r.spawn_npc(enemy, ChunkCoord::from_world(pos), pos).unwrap()
    }

    /// Puts player `p` at `pos`, as the tests in lib.rs do.
    fn put(r: &mut RealmState, p: PlayerId, pos: [f32; 3]) {
        if let Some(x) = r.players.get_mut(&p) {
            x.state.pos = pos;
        }
        let report = MoveReport {
            state: MoveState { pos, ..Default::default() },
            first_frame: 0,
            inputs: &[],
        };
        r.player_moved(p, &report).expect("placed");
    }

    /// Runs the realm for `seconds`, returning every notice it raised.
    fn run(r: &mut RealmState, seconds: f32) -> Vec<Outgoing> {
        let mut out = Vec::new();
        for _ in 0..(seconds * 30.0) as usize {
            r.tick(Duration::from_secs_f32(1.0 / 30.0));
            out.extend(r.snapshots().1);
        }
        out
    }

    fn aggroed(out: &[Outgoing]) -> Vec<NpcInstanceId> {
        out.iter()
            .filter_map(|o| match o.notice {
                Notice::NpcAggroed { instance, .. } => Some(instance),
                _ => None,
            })
            .collect()
    }

    fn pos_of(r: &RealmState, npc: NpcInstanceId) -> [f32; 3] {
        r.combat.instance(npc).unwrap().pos
    }

    #[test]
    fn enemies_stand_on_the_land_and_never_in_lava() {
        let mut r = cinderreach();
        let land = r.land().unwrap().clone();
        // Spawn points all over, as the worldgen recipe's are.
        let mut ids = Vec::new();
        for i in 0..40 {
            let p = [-8000.0 + 700.0 * (i % 10) as f32, -8000.0 + 4000.0 * (i / 10) as f32, 500.0];
            ids.push(spawn(&mut r, WRETCH, p));
        }
        for id in ids {
            let p = pos_of(&r, id);
            let v = V2::new(f64::from(p[0]), f64::from(p[1]));
            assert!((f64::from(p[2]) - land.ground_at(v)).abs() < 1.0, "{p:?} is not on the ground");
            assert!(!land.is_lava(v), "{p:?} is in lava");
            assert!(land.is_reachable(v), "{p:?} can't be walked to");
        }
        assert_eq!(r.layout_seed(), 7);
    }

    #[test]
    fn a_wretch_that_sees_a_player_calls_its_pack_but_not_a_loner_far_off() {
        let mut r = cinderreach();
        let first = spawn(&mut r, WRETCH, at(1000.0, 0.0));
        let near = spawn(&mut r, WRETCH, at(1000.0, 1800.0)); // 18 m from the first, 26 m from the player
        let far = spawn(&mut r, WRETCH, at(1000.0, -2700.0)); // 27 m from the first: out of call
        let warden = spawn(&mut r, WARDEN, at(1000.0, 600.0)); // another kind: not in the pack
        put(&mut r, 1, GATE);
        let out = run(&mut r, 0.5);
        let mut got = aggroed(&out);
        got.sort_unstable();
        // The warden sees the player itself (16 m sight), the far wretch doesn't.
        let mut want = vec![first, near, warden];
        want.sort_unstable();
        assert_eq!(got, want);
        assert!(!got.contains(&far));
        assert_eq!(r.npc_targets.get(&near), Some(&1));
    }

    #[test]
    fn a_wretch_closes_in_and_bites_every_1_2_seconds() {
        let mut r = cinderreach();
        let wretch = spawn(&mut r, WRETCH, at(1000.0, 0.0));
        put(&mut r, 1, GATE);
        let out = run(&mut r, 6.0);
        // It came to the player...
        assert!(flat_distance(pos_of(&r, wretch), GATE) <= 180.0);
        // ...and bit: 8 each, the first after closing 820 cm at 380 cm/s.
        let bites = out
            .iter()
            .filter(|o| matches!(o.notice, Notice::NpcAttacked { damage, target: 1, .. } if damage == 8.0))
            .count();
        assert!((2..=4).contains(&bites), "{bites} bites");
        assert_eq!(r.player_health(1), Some(PLAYER_MAX_HEALTH - 8.0 * bites as f32));
        let told: Vec<f32> = out
            .iter()
            .filter(|o| o.to == vec![1])
            .filter_map(|o| match o.notice {
                Notice::PlayerHealth { health, .. } => Some(health),
                _ => None,
            })
            .collect();
        assert_eq!(told.first(), Some(&PLAYER_MAX_HEALTH), "told on arrival");
        assert_eq!(told.last().copied(), r.player_health(1));
    }

    #[test]
    fn a_wretch_gives_up_past_its_leash_walks_home_and_heals() {
        let mut r = cinderreach();
        let home = at(1000.0, 0.0);
        let wretch = spawn(&mut r, WRETCH, home);
        put(&mut r, 1, at(0.0, 0.0));
        // Shot once: hurt, and after the shooter.
        let (resp, _) = r.handle(
            1,
            &Request::ResolveHit {
                target: wretch,
                damage: 30.0,
                range_cm: 5000.0,
                damage_type: DamageType::Pierce,
            },
        );
        assert!(matches!(resp, Response::HitResolved { .. }), "{resp:?}");
        assert!(r.combat.instance(wretch).unwrap().health < 90.0);
        assert_eq!(r.npc_brain(wretch).unwrap().mode, Mode::Chase);
        // The player keeps running away, just ahead of it, along the pad.
        let mut gave_up = false;
        for step in 1..=60 {
            let lead = pos_of(&r, wretch);
            put(&mut r, 1, [lead[0] - 600.0, 0.0, 0.0]);
            let out = run(&mut r, 0.2);
            if out.iter().any(|o| matches!(o.notice, Notice::NpcLostAggro { instance, .. } if instance == wretch)) {
                gave_up = true;
                assert!(step > 3);
                break;
            }
        }
        assert!(gave_up, "never gave up");
        assert!(flat_distance(pos_of(&r, wretch), home) > 3000.0 - 100.0);
        assert_eq!(r.npc_brain(wretch).unwrap().mode, Mode::Return);
        run(&mut r, 12.0);
        assert!(flat_distance(pos_of(&r, wretch), home) < 1.0);
        assert_eq!(r.npc_brain(wretch).unwrap().mode, Mode::Idle);
        assert_eq!(r.combat.instance(wretch).unwrap().health, 90.0);
    }

    #[test]
    fn a_wretch_shot_from_past_its_sight_still_comes_to_its_leash() {
        let mut r = cinderreach();
        let home = at(1000.0, 0.0);
        let wretch = spawn(&mut r, WRETCH, home);
        // Twice its sight and more away: were it to give up at once, it
        // would heal at home after every shot and never die.
        put(&mut r, 1, at(-3600.0, 0.0));
        let (resp, _) = r.handle(
            1,
            &Request::ResolveHit {
                target: wretch,
                damage: 30.0,
                range_cm: 5000.0,
                damage_type: DamageType::Pierce,
            },
        );
        assert!(matches!(resp, Response::HitResolved { .. }), "{resp:?}");
        let out = run(&mut r, 3.0);
        assert!(!out.iter().any(|o| matches!(o.notice, Notice::NpcLostAggro { instance, .. } if instance == wretch)));
        assert_eq!(r.npc_brain(wretch).unwrap().mode, Mode::Chase);
        assert!(flat_distance(pos_of(&r, wretch), home) > 900.0, "it barely came");
        assert!(r.combat.instance(wretch).unwrap().health < 90.0, "it healed");
        // Past its leash it turns back all the same.
        run(&mut r, 8.0);
        assert_ne!(r.npc_brain(wretch).unwrap().mode, Mode::Chase);
    }

    #[test]
    fn a_player_who_runs_out_of_health_falls_and_is_full_again() {
        let mut r = cinderreach();
        let wretch = spawn(&mut r, WRETCH, at(1000.0, 0.0));
        put(&mut r, 1, GATE);
        // Lava, says their client: nonsense is ignored, real harm counts.
        for bad in [-5.0, f32::NAN, f32::INFINITY, 0.0] {
            assert_eq!(r.handle(1, &Request::HarmSelf { amount: bad }).0, Response::Ok);
        }
        assert_eq!(r.player_health(1), Some(PLAYER_MAX_HEALTH));
        r.handle(1, &Request::HarmSelf { amount: 95.0 });
        assert_eq!(r.player_health(1), Some(5.0));
        let out = run(&mut r, 5.0);
        assert!(out.iter().any(|o| o.to == vec![1] && o.notice == Notice::PlayerFell));
        assert_eq!(r.player_health(1), Some(PLAYER_MAX_HEALTH));
        // The wretch lost them and goes home; their next move places them.
        assert!(out.iter().any(|o| matches!(o.notice, Notice::NpcLostAggro { instance, .. } if instance == wretch)));
        assert!(r.players.get(&1).is_none());
        put(&mut r, 1, GATE);
        // Fall again, at once: lava past bearing.
        r.handle(1, &Request::HarmSelf { amount: 1000.0 });
        assert!(r.players.get(&1).is_none());
        // A move sent before their client heard still lands where they fell;
        // the next, from the entrance far off, is taken too, not corrected.
        put(&mut r, 1, at(1000.0, 0.0));
        let report = MoveReport {
            state: MoveState { pos: at(-2000.0, 0.0), ..Default::default() },
            first_frame: 0,
            inputs: &[],
        };
        assert!(r.player_moved(1, &report).is_ok(), "the move from the entrance was refused");
        assert_eq!(r.position(1), Some(at(-2000.0, 0.0)));
        // Once the moment has passed, moves are judged again.
        run(&mut r, FALL_GRACE_S as f32 + 0.1);
        let jump = MoveReport {
            state: MoveState { pos: at(-2000.0, 9000.0), ..Default::default() },
            first_frame: 0,
            inputs: &[],
        };
        assert!(r.player_moved(1, &jump).is_err(), "a teleport long after the fall was allowed");
    }

    #[test]
    fn health_comes_back_after_eight_quiet_seconds() {
        let mut r = cinderreach();
        put(&mut r, 1, GATE);
        r.handle(1, &Request::HarmSelf { amount: 40.0 });
        run(&mut r, 7.5);
        assert_eq!(r.player_health(1), Some(60.0));
        run(&mut r, 5.5);
        let h = r.player_health(1).unwrap();
        assert!((77.0..=83.0).contains(&h), "{h}");
    }

    #[test]
    fn the_clock_picks_the_clients_seed_and_reshapes_only_when_empty() {
        let hour = 1_800_000_000 / 3600 * 3600;
        let mut r = RealmState::new(RealmDef::builtin("Cinderreach")).with_clock_land(hour + 3590, 1);
        let first = r.layout_seed();
        assert_eq!(first as i32, clock_seed(hour, 1));
        put(&mut r, 1, GATE);
        r.tick(Duration::from_secs(20)); // into the next hour, someone here
        assert_eq!(r.layout_seed(), first);
        r.player_left(1);
        r.tick(Duration::from_millis(10));
        assert_eq!(r.layout_seed() as i32, clock_seed(hour + 3600, 1));
    }
}
