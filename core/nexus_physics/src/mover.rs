//! A capsule character mover that follows Unreal's
//! `UCharacterMovementComponent` (PhysWalking, PhysFalling, CalcVelocity,
//! StepUp, SlideAlongSurface, FindFloor) closely enough that the server and
//! the game agree on where a player ends up.

use crate::world::{CollisionWorld, SweepHit, SKIN};
use parry3d::math::Vector;
use parry3d::shape::Capsule;

/// Unreal keeps a walking character this far above the floor.
const MIN_FLOOR_DIST: f32 = 1.9;
const MAX_FLOOR_DIST: f32 = 2.4;
const BRAKE_TO_STOP_VELOCITY: f32 = 10.0;
const KINDA_SMALL: f32 = 1.0e-4;
const MIN_TICK_TIME: f32 = 1.0e-6;
/// Unreal's `MaxSimulationTimeStep` and `BrakingSubStepTime` defaults.
const MAX_SIM_STEP: f32 = 0.05;
const MAX_SIM_ITERATIONS: u32 = 8;
const BRAKING_SUB_STEP: f32 = 1.0 / 33.0;
/// How much thinner the floor-check capsule is.
const FLOOR_SWEEP_INSET: f32 = 0.5;

/// The tuning of one character, in Unreal's names and units. The defaults
/// are Unreal's, with this project's jump and air control. Realm files
/// (`core/nexus_server/realms/*.json`) set the fields that differ.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, serde::Deserialize)]
#[serde(default)]
pub struct MoveParams {
    pub capsule_radius: f32,
    /// Half the capsule's full height, hemispheres included (Unreal's).
    pub capsule_half_height: f32,
    pub max_walk_speed: f32,
    pub max_acceleration: f32,
    pub braking_deceleration_walking: f32,
    pub braking_deceleration_falling: f32,
    pub ground_friction: f32,
    pub braking_friction_factor: f32,
    pub falling_lateral_friction: f32,
    pub air_control: f32,
    pub air_control_boost_multiplier: f32,
    pub air_control_boost_velocity_threshold: f32,
    pub jump_z_velocity: f32,
    /// World gravity along Z, cm/s² (negative).
    pub gravity_z: f32,
    pub terminal_velocity: f32,
    pub max_step_height: f32,
    /// Cosine of the steepest walkable slope.
    pub walkable_floor_z: f32,
    /// Whether this realm's character can glide at all (Verdance; off for
    /// every other realm by default). `verdance-realm-system.md` §3 — a
    /// held-fall state, not a tuned `Falling` the way Regolith's jetpack
    /// hops are, since it needs a controlled descent rate *and* full
    /// lateral authority for as long as the hold lasts, which `Falling`'s
    /// existing knobs can't express without making every other realm's
    /// fall physics configurable in ways nothing else needs.
    #[serde(default)]
    pub glide_enabled: bool,
    /// Clamped vertical descent speed while gliding, cm/s (positive —
    /// subtracted from height each second, unlike `gravity_z` which is
    /// an acceleration). Only read when `glide_enabled`.
    #[serde(default)]
    pub glide_descent_rate: f32,
    /// Lateral speed cap while gliding, cm/s — can exceed `max_walk_speed`,
    /// since a glide is meant to cover ground fast. Only read when
    /// `glide_enabled`.
    #[serde(default)]
    pub glide_max_speed: f32,
    /// Lateral steering authority while gliding, same units/shape as
    /// `air_control` but deliberately its own field: a glide is meant to
    /// give near-full steering, which would be a strange default to also
    /// apply to an ordinary unheld fall. Only read when `glide_enabled`.
    #[serde(default)]
    pub glide_air_control: f32,
}

impl Default for MoveParams {
    fn default() -> Self {
        MoveParams {
            capsule_radius: 34.0,
            capsule_half_height: 96.0,
            max_walk_speed: 600.0,
            max_acceleration: 2048.0,
            braking_deceleration_walking: 2048.0,
            braking_deceleration_falling: 0.0,
            ground_friction: 8.0,
            braking_friction_factor: 2.0,
            falling_lateral_friction: 0.0,
            air_control: 0.35,
            air_control_boost_multiplier: 2.0,
            air_control_boost_velocity_threshold: 25.0,
            jump_z_velocity: 700.0,
            gravity_z: -980.0,
            terminal_velocity: 4000.0,
            max_step_height: 45.0,
            walkable_floor_z: 0.71,
            glide_enabled: false,
            glide_descent_rate: 0.0,
            glide_max_speed: 0.0,
            glide_air_control: 0.0,
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Default)]
#[repr(u8)]
pub enum MoveMode {
    #[default]
    Walking = 0,
    Falling = 1,
    /// A held-fall state only entered where `MoveParams::glide_enabled`
    /// — see `verdance-realm-system.md` §3.
    Gliding = 2,
}

/// Where a character is and how it is moving.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct CharacterState {
    /// Capsule centre.
    pub position: [f32; 3],
    pub velocity: [f32; 3],
    pub mode: MoveMode,
}

/// One tick of player input.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct MoveInput {
    /// Desired direction in world XY, length up to 1 (Unreal's input
    /// vector after `ConsumeInputVector`).
    pub direction: [f32; 2],
    /// Jump pressed this tick.
    pub jump: bool,
    /// Jump held this tick (as opposed to `jump`, which the mover also
    /// reads as a fresh press to trigger a takeoff). Entering/staying in
    /// `MoveMode::Gliding` while airborne reads this, never `jump` —
    /// see `verdance-realm-system.md` §3.1/§3.3.
    pub glide_held: bool,
}

#[derive(Clone, Copy)]
struct Floor {
    /// Gap between the capsule bottom and the floor.
    dist: f32,
    normal: Vector,
}

struct Mover<'a> {
    world: &'a CollisionWorld,
    p: &'a MoveParams,
    capsule: Capsule,
    /// The capsule, a little thinner but with the same bottom, for floor
    /// checks: a wall it is resting against is not taken for the floor.
    floor_capsule: Capsule,
    pos: Vector,
    vel: Vector,
    accel: Vector,
    analog: f32,
    mode: MoveMode,
    floor: Option<Floor>,
}

/// Advances `state` by `dt` seconds of `input` through `world`.
pub fn step(
    world: &CollisionWorld,
    params: &MoveParams,
    state: &CharacterState,
    input: &MoveInput,
    dt: f32,
) -> CharacterState {
    let radius = params.capsule_radius.max(2.0 * FLOOR_SWEEP_INSET);
    let half_segment = (params.capsule_half_height - radius).max(0.0);
    let mut dir = Vector::new(input.direction[0], input.direction[1], 0.0);
    if !dir.is_finite() {
        dir = Vector::ZERO;
    }
    if dir.length() > 1.0 {
        dir = dir.normalize();
    }
    let mut m = Mover {
        world,
        p: params,
        capsule: Capsule::new_z(half_segment, radius),
        floor_capsule: Capsule::new_z(half_segment + FLOOR_SWEEP_INSET, radius - FLOOR_SWEEP_INSET),
        pos: Vector::from(state.position),
        vel: Vector::from(state.velocity),
        accel: dir * params.max_acceleration,
        analog: dir.length(),
        mode: state.mode,
        floor: None,
    };
    if dt.is_nan() || dt <= MIN_TICK_TIME || !m.pos.is_finite() {
        return *state;
    }
    if !m.vel.is_finite() {
        m.vel = Vector::ZERO;
    }

    m.depenetrate();
    if m.mode == MoveMode::Walking {
        m.floor = m.find_floor();
        if m.floor.is_none() {
            m.mode = MoveMode::Falling;
        }
    }
    if input.jump && m.mode == MoveMode::Walking {
        m.vel.z = m.vel.z.max(params.jump_z_velocity);
        m.mode = MoveMode::Falling;
        m.floor = None;
    }
    // Gliding is a held state entered/left only from `Falling` — never
    // trusted directly from `state.mode` or granted to a realm whose
    // `MoveParams` doesn't allow it (`glide_enabled` false means this
    // check can never fire, so a non-Verdance realm's character can
    // never reach `Gliding` regardless of what `glide_held` claims).
    // See `verdance-realm-system.md` §3.3.
    if m.mode == MoveMode::Falling && input.glide_held && params.glide_enabled {
        m.mode = MoveMode::Gliding;
    } else if m.mode == MoveMode::Gliding && (!input.glide_held || !params.glide_enabled) {
        m.mode = MoveMode::Falling;
    }

    let mut remaining = dt;
    let mut iterations = 0;
    while remaining >= MIN_TICK_TIME && iterations < MAX_SIM_ITERATIONS * 2 {
        iterations += 1;
        let tick = if remaining > MAX_SIM_STEP && iterations < MAX_SIM_ITERATIONS {
            MAX_SIM_STEP.min(remaining * 0.5)
        } else {
            remaining
        };
        remaining -= tick;
        // Each phase hands back the time it did not use, when it changed
        // mode part way.
        let unused = match m.mode {
            MoveMode::Walking => m.walk(tick),
            MoveMode::Falling => m.fall(tick),
            MoveMode::Gliding => m.glide(tick),
        };
        remaining += unused;
    }

    CharacterState {
        position: m.pos.into(),
        velocity: m.vel.into(),
        mode: m.mode,
    }
}

fn horizontal(v: Vector) -> Vector {
    Vector::new(v.x, v.y, 0.0)
}

fn plane_project(v: Vector, n: Vector) -> Vector {
    v - n * v.dot(n)
}

impl Mover<'_> {
    fn walkable(&self, n: Vector) -> bool {
        n.z >= self.p.walkable_floor_z
    }

    fn half_height(&self) -> f32 {
        self.capsule.half_height() + self.capsule.radius
    }

    /// Sweeps the capsule along `delta`, moving it as far as it goes.
    fn sweep_move(&mut self, delta: Vector) -> Option<SweepHit> {
        if delta.length_squared() < 1.0e-8 {
            return None;
        }
        let hit = self.world.sweep(&self.capsule, self.pos, delta);
        let fraction = hit.map_or(1.0, |h| h.fraction);
        self.pos += delta * fraction;
        hit
    }

    fn depenetrate(&mut self) {
        for _ in 0..4 {
            let Some((dir, depth)) = self.world.penetration(&self.capsule, self.pos) else {
                return;
            };
            self.pos += dir * (depth + SKIN);
        }
    }

    /// The floor under the capsule, if it is walkable and within a step.
    /// Like Unreal's `ComputeFloorDist`, a sweep that lands on something
    /// too steep falls back to a line straight down from the centre.
    fn find_floor(&self) -> Option<Floor> {
        let reach = self.p.max_step_height.max(0.0) + MAX_FLOOR_DIST;
        let down = Vector::new(0.0, 0.0, -reach);
        let hit = self.world.sweep(&self.floor_capsule, self.pos, down)?;
        let normal = self.floor_normal(&hit);
        if self.walkable(normal) {
            return Some(Floor {
                dist: hit.fraction * reach + SKIN,
                normal,
            });
        }
        let half = self.half_height();
        let (t, n) = self.world.ray_down(self.pos, half + reach)?;
        (self.walkable(n) && t - half <= reach).then_some(Floor {
            dist: (t - half).max(0.0),
            normal: Vector::Z,
        })
    }

    /// The surface normal under a downward hit: the face straight below
    /// the contact, looked for a little to either side of it so that a box
    /// edge reports the top it supports the capsule with.
    fn floor_normal(&self, hit: &SweepHit) -> Vector {
        let toward_axis = horizontal(self.pos - hit.point).normalize_or_zero();
        let mut best: Option<Vector> = None;
        for side in [0.5, -0.5] {
            let probe = hit.point + toward_axis * side;
            if let Some(n) = self.world.ground_normal(hit.collider, probe, 2.0) {
                if best.is_none_or(|b| n.z > b.z) {
                    best = Some(n);
                }
            }
        }
        best.unwrap_or(hit.impact_normal)
    }

    fn is_landing_spot(&self, hit: &SweepHit) -> bool {
        let lower_hemisphere_z = self.pos.z - self.capsule.half_height();
        hit.point.z < lower_hemisphere_z && self.walkable(self.floor_normal(hit))
    }

    /// Unreal's `CalcVelocity` for the horizontal velocity.
    fn calc_velocity(
        &mut self,
        dt: f32,
        accel: Vector,
        friction: f32,
        braking_decel: f32,
        max_speed: f32,
    ) {
        let max_input_speed = max_speed * self.analog;
        let zero_accel = accel.length_squared() < 1.0e-8;
        let over_max = self.vel.length_squared() > (max_speed * 1.01).powi(2);

        if zero_accel || over_max {
            let old = self.vel;
            self.apply_braking(dt, friction, braking_decel);
            if over_max && self.vel.length_squared() < max_speed * max_speed && accel.dot(old) > 0.0
            {
                self.vel = old.normalize_or_zero() * max_speed;
            }
        } else {
            let accel_dir = accel.normalize_or_zero();
            let speed = self.vel.length();
            self.vel -= (self.vel - accel_dir * speed) * (dt * friction).min(1.0);
        }

        if !zero_accel {
            let cap = if self.vel.length_squared() > (max_input_speed * 1.01).powi(2) {
                self.vel.length()
            } else {
                max_input_speed
            };
            self.vel += accel * dt;
            self.vel = self.vel.clamp_length_max(cap);
        }
    }

    /// Unreal's `ApplyVelocityBraking`.
    fn apply_braking(&mut self, dt: f32, friction: f32, braking_decel: f32) {
        if self.vel.length_squared() < 1.0e-12 || dt < MIN_TICK_TIME {
            return;
        }
        let friction = (friction * self.p.braking_friction_factor.max(0.0)).max(0.0);
        let braking_decel = braking_decel.max(0.0);
        if friction == 0.0 && braking_decel == 0.0 {
            return;
        }
        let old = self.vel;
        let rev_accel = -self.vel.normalize_or_zero() * braking_decel;
        let max_step = BRAKING_SUB_STEP.clamp(1.0 / 75.0, 1.0 / 20.0);
        let mut remaining = dt;
        while remaining >= MIN_TICK_TIME {
            let t = if remaining > max_step && friction != 0.0 {
                max_step.min(remaining * 0.5)
            } else {
                remaining
            };
            remaining -= t;
            self.vel += (self.vel * -friction + rev_accel) * t;
            if self.vel.dot(old) <= 0.0 {
                self.vel = Vector::ZERO;
                return;
            }
        }
        let speed2 = self.vel.length_squared();
        if speed2 <= KINDA_SMALL
            || (braking_decel != 0.0 && speed2 <= BRAKE_TO_STOP_VELOCITY * BRAKE_TO_STOP_VELOCITY)
        {
            self.vel = Vector::ZERO;
        }
    }

    /// Unreal's `ComputeGroundMovementDelta`: follow a walkable ramp while
    /// keeping the horizontal speed.
    fn ramp_delta(&self, delta: Vector, normal: Vector) -> Vector {
        if normal.z < 1.0 - KINDA_SMALL && normal.z > KINDA_SMALL && self.walkable(normal) {
            let z = -horizontal(delta).dot(normal) / normal.z;
            Vector::new(delta.x, delta.y, z)
        } else {
            delta
        }
    }

    /// One walking tick; returns time left over if the character started
    /// falling.
    fn walk(&mut self, dt: f32) -> f32 {
        self.vel.z = 0.0;
        let accel = horizontal(self.accel);
        self.calc_velocity(
            dt,
            accel,
            self.p.ground_friction,
            self.p.braking_deceleration_walking,
            self.p.max_walk_speed,
        );
        let old = self.pos;
        let delta = self.vel * dt;
        if delta.length_squared() > 1.0e-8 {
            self.move_along_floor(delta);
        }

        match self.find_floor() {
            Some(floor) => {
                if floor.dist < MIN_FLOOR_DIST || floor.dist > MAX_FLOOR_DIST {
                    let target = 0.5 * (MIN_FLOOR_DIST + MAX_FLOOR_DIST);
                    self.sweep_move(Vector::new(0.0, 0.0, target - floor.dist));
                }
                self.floor = Some(floor);
                self.vel = horizontal(self.pos - old) / dt;
                0.0
            }
            None => {
                // Walked off a ledge: fall for the part of the move that
                // was left.
                self.mode = MoveMode::Falling;
                self.floor = None;
                let wanted = delta.length();
                let done = horizontal(self.pos - old).length();
                if wanted < KINDA_SMALL {
                    0.0
                } else {
                    dt * (1.0 - (done / wanted).min(1.0))
                }
            }
        }
    }

    fn move_along_floor(&mut self, delta: Vector) {
        let floor_normal = self.floor.map_or(Vector::Z, |f| f.normal);
        let ramp = self.ramp_delta(delta, floor_normal);
        let Some(mut hit) = self.sweep_move(ramp) else {
            return;
        };
        let mut left = 1.0 - hit.fraction;

        // Walked into a walkable slope: follow it. As in Unreal, that is
        // judged by the face that was hit, so the edge of a step is stepped
        // up rather than rolled over.
        if hit.fraction > 0.0 && hit.normal.z > KINDA_SMALL && self.walkable(hit.impact_normal) {
            let again = self.ramp_delta(delta * left, hit.impact_normal);
            match self.sweep_move(again) {
                None => return,
                Some(h) => {
                    left *= 1.0 - h.fraction;
                    hit = h;
                }
            }
        }

        let rest = horizontal(delta) * left;
        if self.step_up(rest, &hit) {
            return;
        }
        self.slide(delta, left, &hit, true);
    }

    /// Unreal's `StepUp`: lift by the step height, move, put back down.
    fn step_up(&mut self, delta: Vector, hit: &SweepHit) -> bool {
        if delta.length_squared() < 1.0e-6 || self.p.max_step_height <= 0.0 {
            return false;
        }
        // Only for things the lower half of the capsule runs into.
        if hit.point.z > self.pos.z + self.capsule.half_height() {
            return false;
        }
        let saved = self.pos;
        let floor_dist = self.floor.map_or(MIN_FLOOR_DIST, |f| f.dist);
        let floor_z = self.pos.z - self.half_height() - floor_dist;

        let up = self.p.max_step_height;
        self.sweep_move(Vector::new(0.0, 0.0, up));
        let raised = self.pos.z - saved.z;

        let forward_from = self.pos;
        if let Some(h) = self.sweep_move(delta) {
            if h.fraction <= 0.0 {
                self.pos = saved;
                return false;
            }
            self.slide(delta, 1.0 - h.fraction, &h, true);
        }
        if horizontal(self.pos - forward_from).length_squared() < 1.0e-4 {
            self.pos = saved;
            return false;
        }

        let down = Vector::new(0.0, 0.0, -(raised + MAX_FLOOR_DIST));
        if let Some(h) = self.sweep_move(down) {
            if h.point.z - floor_z > self.p.max_step_height {
                self.pos = saved;
                return false;
            }
            let n = self.floor_normal(&h);
            if !self.walkable(n) && delta.dot(n) < 0.0 {
                self.pos = saved;
                return false;
            }
        }
        true
    }

    /// The normal to slide along: walls stay vertical while walking so the
    /// character doesn't climb them or push into the floor.
    fn slide_normal(&self, hit: &SweepHit, walking: bool) -> Vector {
        let n = hit.normal;
        if walking && ((n.z > 0.0 && !self.walkable(n)) || n.z < -KINDA_SMALL) {
            let flat = horizontal(n).normalize_or_zero();
            if flat != Vector::ZERO {
                return flat;
            }
        }
        n
    }

    /// Unreal's `ComputeSlideVector` with its slope-boost guard for falling.
    fn slide_vector(&self, delta: Vector, time: f32, normal: Vector, walking: bool) -> Vector {
        let mut out = plane_project(delta, normal) * time;
        if !walking && out.z > 0.0 {
            let max_z = delta.z * time;
            if out.z - max_z > KINDA_SMALL {
                if max_z > 0.0 {
                    out *= max_z / out.z;
                } else {
                    out = horizontal(out);
                }
            }
        }
        out
    }

    /// Unreal's `SlideAlongSurface` and `TwoWallAdjust`. Returns the hit
    /// that ended the slide, if any.
    fn slide(
        &mut self,
        delta: Vector,
        time: f32,
        hit: &SweepHit,
        walking: bool,
    ) -> Option<SweepHit> {
        let n = self.slide_normal(hit, walking);
        let slide = self.slide_vector(delta, time, n, walking);
        if slide.dot(delta) <= 0.0 {
            return None;
        }
        let h2 = self.sweep_move(slide)?;
        let n2 = self.slide_normal(&h2, walking);
        let left = slide * (1.0 - h2.fraction);
        let mut adjusted = if n.dot(n2) <= 0.0 {
            // A crease: run along it.
            let along = n.cross(n2).normalize_or_zero();
            along * left.dot(along)
        } else {
            plane_project(left, n2)
        };
        if walking {
            adjusted.z = adjusted.z.min(0.0).max(left.z.min(0.0));
        }
        if adjusted.dot(delta) > 0.0 {
            return self.sweep_move(adjusted).or(Some(h2));
        }
        Some(h2)
    }

    /// One falling tick; returns time left over after landing.
    fn fall(&mut self, dt: f32) -> f32 {
        let old_vel = self.vel;

        let mut accel = horizontal(self.accel);
        if accel.length_squared() > 0.0 {
            let mut control = self.p.air_control;
            if control != 0.0
                && horizontal(self.vel).length_squared()
                    < self.p.air_control_boost_velocity_threshold.powi(2)
            {
                control = (self.p.air_control_boost_multiplier * control).min(1.0);
            }
            accel *= control;
        }
        self.vel.z = 0.0;
        self.calc_velocity(
            dt,
            accel,
            self.p.falling_lateral_friction,
            self.p.braking_deceleration_falling,
            self.p.max_walk_speed,
        );
        self.vel.z = old_vel.z;

        self.vel.z += self.p.gravity_z * dt;
        if self.p.terminal_velocity > 0.0 {
            self.vel = self.vel.clamp_length_max(self.p.terminal_velocity);
        }

        let delta = (old_vel + self.vel) * 0.5 * dt;
        let Some(hit) = self.sweep_move(delta) else {
            return 0.0;
        };
        if self.is_landing_spot(&hit) {
            return self.land(dt * (1.0 - hit.fraction));
        }

        // Slide along what was hit; the velocity follows the slide, as in
        // Unreal, so a slope can't launch the character upward.
        let left = 1.0 - hit.fraction;
        let slide = self.slide_vector(delta, left, hit.normal, false);
        if left * dt > KINDA_SMALL {
            let along = slide / (left * dt);
            self.vel = Vector::new(along.x, along.y, along.z.min(self.vel.z.max(0.0)));
        }
        if let Some(h2) = self.slide(delta, left, &hit, false) {
            if self.is_landing_spot(&h2) {
                return self.land(0.0);
            }
            let into = self.vel.dot(h2.normal);
            if into < 0.0 {
                self.vel -= h2.normal * into;
            }
        }
        0.0
    }

    /// One gliding tick; returns time left over after landing. Shares
    /// `fall`'s structure (lateral control, sweep, slide, land-detection)
    /// but swaps gravity-driven vertical acceleration for a clamped
    /// descent rate and uses the glide-specific lateral cap/control
    /// instead of `air_control`/`max_walk_speed` — `verdance-realm-system.md`
    /// §3.2/§3.3. Entry/exit between this and `Falling` is decided by the
    /// caller (`step`), never here.
    fn glide(&mut self, dt: f32) -> f32 {
        let old_vel = self.vel;

        let mut accel = horizontal(self.accel);
        if accel.length_squared() > 0.0 {
            accel *= self.p.glide_air_control.clamp(0.0, 1.0);
        }
        self.vel.z = 0.0;
        self.calc_velocity(
            dt,
            accel,
            self.p.falling_lateral_friction,
            self.p.braking_deceleration_falling,
            self.p.glide_max_speed,
        );
        self.vel.z = old_vel.z;

        // Clamped descent, not acceleration: ease the vertical speed
        // toward `-glide_descent_rate` over the tick rather than snapping
        // to it, so entering a glide still feels continuous.
        let target_z = -self.p.glide_descent_rate.max(0.0);
        let ease = (dt * 4.0).min(1.0);
        self.vel.z += (target_z - self.vel.z) * ease;

        let delta = (old_vel + self.vel) * 0.5 * dt;
        let Some(hit) = self.sweep_move(delta) else {
            return 0.0;
        };
        if self.is_landing_spot(&hit) {
            return self.land(dt * (1.0 - hit.fraction));
        }

        let left = 1.0 - hit.fraction;
        let slide = self.slide_vector(delta, left, hit.normal, false);
        if left * dt > KINDA_SMALL {
            let along = slide / (left * dt);
            self.vel = Vector::new(along.x, along.y, along.z.min(self.vel.z.max(0.0)));
        }
        if let Some(h2) = self.slide(delta, left, &hit, false) {
            if self.is_landing_spot(&h2) {
                return self.land(0.0);
            }
            let into = self.vel.dot(h2.normal);
            if into < 0.0 {
                self.vel -= h2.normal * into;
            }
        }
        0.0
    }

    fn land(&mut self, unused: f32) -> f32 {
        match self.find_floor() {
            Some(floor) => {
                self.mode = MoveMode::Walking;
                self.floor = Some(floor);
                self.vel.z = 0.0;
                unused
            }
            None => 0.0,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const DT: f32 = 1.0 / 60.0;

    /// A 100 m floor with its top at z = 0.
    fn floor_json(extra: &str) -> String {
        format!(
            r#"{{"realm":"Test","shapes":[
            {{"actor":"Floor","box":{{"centre":[0,0,-50],"half":[5000,5000,50]}}}}{extra}]}}"#
        )
    }

    fn standing(p: &MoveParams, x: f32, y: f32, floor_z: f32) -> CharacterState {
        CharacterState {
            position: [x, y, floor_z + p.capsule_half_height + 2.15],
            ..Default::default()
        }
    }

    fn run(
        world: &CollisionWorld,
        p: &MoveParams,
        mut s: CharacterState,
        input: MoveInput,
        secs: f32,
    ) -> CharacterState {
        let ticks = (secs / DT).round() as usize;
        for i in 0..ticks {
            let mut inp = input;
            inp.jump = input.jump && i == 0;
            s = step(world, p, &s, &inp, DT);
        }
        s
    }

    const FORWARD: MoveInput = MoveInput {
        direction: [1.0, 0.0],
        jump: false,
        glide_held: false,
    };

    #[test]
    fn reads_the_exported_files() {
        for realm in ["Concourse", "Regolith"] {
            let path = format!(
                "{}/../nexus_server/realms/{realm}.collision.json",
                env!("CARGO_MANIFEST_DIR")
            );
            let text = std::fs::read_to_string(&path).unwrap();
            let w = CollisionWorld::from_json(&text).unwrap();
            assert_eq!(w.realm(), realm);
            assert!(w.len() > 50, "{realm} has {} shapes", w.len());
        }
    }

    #[test]
    fn stands_still_on_the_floor() {
        let w = CollisionWorld::from_json(&floor_json("")).unwrap();
        let p = MoveParams::default();
        let s0 = standing(&p, 0.0, 0.0, 0.0);
        let s = run(&w, &p, s0, MoveInput::default(), 1.0);
        assert_eq!(s.mode, MoveMode::Walking);
        assert!((s.position[2] - s0.position[2]).abs() < 0.3, "{:?}", s);
        assert_eq!(s.velocity, [0.0; 3]);
    }

    #[test]
    fn walks_at_max_speed_and_brakes() {
        let w = CollisionWorld::from_json(&floor_json("")).unwrap();
        let p = MoveParams::default();
        let s = run(&w, &p, standing(&p, 0.0, 0.0, 0.0), FORWARD, 1.0);
        assert!((s.velocity[0] - 600.0).abs() < 1.0, "{:?}", s.velocity);
        // 600 cm/s reached in ~0.3 s.
        assert!(
            s.position[0] > 480.0 && s.position[0] < 600.0,
            "{:?}",
            s.position
        );
        let stopped = run(&w, &p, s, MoveInput::default(), 0.5);
        assert_eq!(stopped.velocity, [0.0; 3]);
        let braking = stopped.position[0] - s.position[0];
        assert!(braking > 10.0 && braking < 120.0, "braked over {braking}");
    }

    #[test]
    fn slides_along_a_wall() {
        // A wall across +X at x = 300.
        let wall = r#",{"actor":"Wall","box":{"centre":[350,0,200],"half":[50,2000,200]}}"#;
        let w = CollisionWorld::from_json(&floor_json(wall)).unwrap();
        let p = MoveParams::default();
        let diagonal = MoveInput {
            direction: [std::f32::consts::FRAC_1_SQRT_2; 2],
            jump: false,
            glide_held: false,
        };
        let s = run(&w, &p, standing(&p, 0.0, 0.0, 0.0), diagonal, 2.0);
        assert!(
            s.position[0] <= 300.0 - p.capsule_radius + 0.5,
            "{:?}",
            s.position
        );
        assert!(
            s.position[0] > 300.0 - p.capsule_radius - 1.0,
            "{:?}",
            s.position
        );
        assert!(s.position[1] > 500.0, "slid along: {:?}", s.position);
        assert_eq!(s.mode, MoveMode::Walking);
    }

    #[test]
    fn steps_up_low_ledges_but_not_high_ones() {
        for (height, climbs) in [(20.0, true), (40.0, true), (60.0, false)] {
            let ledge = format!(
                r#",{{"actor":"Step","box":{{"centre":[1200,0,{}],"half":[1000,1000,{}]}}}}"#,
                height / 2.0,
                height / 2.0
            );
            let w = CollisionWorld::from_json(&floor_json(&ledge)).unwrap();
            let p = MoveParams::default();
            let s = run(&w, &p, standing(&p, 0.0, 0.0, 0.0), FORWARD, 1.5);
            let feet = s.position[2] - p.capsule_half_height;
            if climbs {
                assert!(s.position[0] > 400.0, "{height}: {:?}", s.position);
                assert!(
                    (feet - height - 2.15).abs() < 0.6,
                    "{height}: feet at {feet}"
                );
            } else {
                assert!(
                    s.position[0] < 200.0 - p.capsule_radius + 1.0,
                    "{height}: {:?}",
                    s.position
                );
                assert!((feet - 2.15).abs() < 0.6, "{height}: feet at {feet}");
            }
            assert_eq!(s.mode, MoveMode::Walking, "{height}");
        }
    }

    fn ramp_json(degrees: f32) -> String {
        // A long slab tilted about Y, rising along +X from x = 200.
        let a = degrees.to_radians();
        let half = [1000.0, 1000.0, 10.0];
        let (s, c) = (a * 0.5).sin_cos();
        // Rotation about -Y lifts +X.
        let rot = [0.0, -s, 0.0, c];
        let centre = [
            200.0 + half[0] * a.cos() + half[2] * a.sin(),
            0.0,
            half[0] * a.sin() - half[2] * a.cos(),
        ];
        format!(
            r#",{{"actor":"Ramp","box":{{"centre":[{},{},{}],"half":[{},{},{}],"rot":[{},{},{},{}]}}}}"#,
            centre[0],
            centre[1],
            centre[2],
            half[0],
            half[1],
            half[2],
            rot[0],
            rot[1],
            rot[2],
            rot[3]
        )
    }

    #[test]
    fn walks_up_gentle_ramps_only() {
        let p = MoveParams::default();
        for (deg, climbs) in [(20.0f32, true), (40.0, true), (55.0, false)] {
            let w = CollisionWorld::from_json(&floor_json(&ramp_json(deg))).unwrap();
            let s = run(&w, &p, standing(&p, 0.0, 0.0, 0.0), FORWARD, 2.0);
            if climbs {
                let along = s.position[0] - 200.0;
                assert!(along > 400.0, "{deg}: {:?}", s.position);
                let expect_feet = along * deg.to_radians().tan();
                let feet = s.position[2] - p.capsule_half_height;
                assert!(
                    feet > expect_feet - 40.0 && feet < expect_feet + 40.0,
                    "{deg}: feet {feet}, ramp {expect_feet}"
                );
            } else {
                assert!(s.position[0] < 260.0, "{deg}: {:?}", s.position);
            }
        }
    }

    #[test]
    fn jumps_to_the_expected_height_and_lands() {
        let w = CollisionWorld::from_json(&floor_json("")).unwrap();
        for scale in [1.0f32, 0.17] {
            let p = MoveParams {
                gravity_z: -980.0 * scale,
                jump_z_velocity: if scale < 1.0 { 420.0 } else { 700.0 },
                ..Default::default()
            };
            let start = standing(&p, 0.0, 0.0, 0.0);
            let apex_time = p.jump_z_velocity / -p.gravity_z;
            let jump = MoveInput {
                direction: [0.0, 0.0],
                jump: true,
                glide_held: false,
            };
            let mut s = start;
            let mut top = s.position[2];
            let mut t = 0.0;
            let mut landed_at = None;
            for i in 0..(10.0 * apex_time / DT) as usize {
                let inp = MoveInput {
                    jump: i == 0,
                    ..jump
                };
                s = step(&w, &p, &s, &inp, DT);
                t += DT;
                top = top.max(s.position[2]);
                if i > 2 && s.mode == MoveMode::Walking && landed_at.is_none() {
                    landed_at = Some(t);
                }
            }
            let expect = p.jump_z_velocity.powi(2) / (2.0 * -p.gravity_z);
            let rise = top - start.position[2];
            assert!(
                (rise - expect).abs() < expect * 0.02,
                "{scale}: rose {rise}, expected {expect}"
            );
            let landed = landed_at.expect("landed");
            assert!(
                (landed - 2.0 * apex_time).abs() < 0.05,
                "{scale}: landed at {landed}"
            );
            assert!((s.position[2] - start.position[2]).abs() < 0.5);
        }
    }

    #[test]
    fn walks_off_a_ledge_and_falls() {
        // A platform 300 cm up, ending at x = 200.
        let shelf = r#",{"actor":"Shelf","box":{"centre":[-800,0,150],"half":[1000,1000,150]}}"#;
        let w = CollisionWorld::from_json(&floor_json(shelf)).unwrap();
        let p = MoveParams::default();
        let s = run(&w, &p, standing(&p, 0.0, 0.0, 300.0), FORWARD, 0.6);
        assert_eq!(s.mode, MoveMode::Falling, "{:?}", s);
        let s = run(&w, &p, s, MoveInput::default(), 1.5);
        assert_eq!(s.mode, MoveMode::Walking);
        let feet = s.position[2] - p.capsule_half_height;
        assert!((feet - 2.15).abs() < 0.6, "feet at {feet}");
        assert!(s.position[0] > 200.0 + p.capsule_radius);
    }

    #[test]
    fn stops_under_a_ceiling() {
        // A ceiling 250 cm up.
        let ceiling = r#",{"actor":"Ceiling","box":{"centre":[0,0,300],"half":[2000,2000,50]}}"#;
        let w = CollisionWorld::from_json(&floor_json(ceiling)).unwrap();
        let p = MoveParams::default();
        let jump = MoveInput {
            direction: [0.0, 0.0],
            jump: true,
            glide_held: false,
        };
        let mut s = standing(&p, 0.0, 0.0, 0.0);
        let mut top = 0.0f32;
        for i in 0..120 {
            let inp = MoveInput {
                jump: i == 0,
                ..jump
            };
            s = step(&w, &p, &s, &inp, DT);
            top = top.max(s.position[2] + p.capsule_half_height);
        }
        assert!(top <= 250.0 + 0.01, "head reached {top}");
        assert_eq!(s.mode, MoveMode::Walking);
    }

    #[test]
    fn pushes_out_of_overlaps() {
        let w = CollisionWorld::from_json(&floor_json("")).unwrap();
        let p = MoveParams::default();
        let mut s = standing(&p, 0.0, 0.0, 0.0);
        s.position[2] -= 20.0;
        let s = step(&w, &p, &s, &MoveInput::default(), DT);
        let feet = s.position[2] - p.capsule_half_height;
        assert!((0.0..3.0).contains(&feet), "feet at {feet}");
    }

    #[test]
    fn crosses_the_concourse_floor() {
        let path = format!(
            "{}/../nexus_server/realms/Concourse.collision.json",
            env!("CARGO_MANIFEST_DIR")
        );
        let w = CollisionWorld::from_json(&std::fs::read_to_string(path).unwrap()).unwrap();
        let p = MoveParams::default();
        // Drop in from above the spawn and walk a while; whatever the
        // layout, the character must end up standing, not falling forever.
        let s0 = CharacterState {
            position: [0.0, 0.0, 400.0],
            ..Default::default()
        };
        let s = run(&w, &p, s0, MoveInput::default(), 3.0);
        assert_eq!(s.mode, MoveMode::Walking, "{:?}", s);
        let s = run(&w, &p, s, FORWARD, 3.0);
        assert!(s.position[2] > -1000.0, "{:?}", s);
    }

    #[test]
    fn walks_on_a_keyed_triangle_mesh_until_it_is_removed() {
        let mut w = CollisionWorld::default();
        // A 40 m square of two triangles, its corner at (-2000, -2000, 0).
        let verts = [
            [0.0, 0.0, 0.0],
            [4000.0, 0.0, 0.0],
            [4000.0, 4000.0, 0.0],
            [0.0, 4000.0, 0.0],
        ];
        assert!(w.set_keyed_mesh(7, [-2000.0, -2000.0, 0.0], &verts, &[0, 1, 2, 0, 2, 3]));
        assert_eq!(w.len(), 1);
        let p = MoveParams::default();
        let s = run(&w, &p, standing(&p, 0.0, 0.0, 0.0), FORWARD, 1.0);
        assert_eq!(s.mode, MoveMode::Walking, "{s:?}");
        assert!(s.position[0] > 400.0);
        let feet = s.position[2] - p.capsule_half_height;
        assert!((feet - 2.15).abs() < 0.6, "feet at {feet}");

        w.set_keyed_mesh(7, [0.0; 3], &[], &[]);
        assert!(w.is_empty());
        let s = step(&w, &p, &s, &MoveInput::default(), DT);
        assert_eq!(s.mode, MoveMode::Falling);
    }

    const GLIDE: MoveInput = MoveInput {
        direction: [1.0, 0.0],
        jump: false,
        glide_held: true,
    };

    fn glide_params() -> MoveParams {
        MoveParams {
            glide_enabled: true,
            glide_descent_rate: 200.0,
            glide_max_speed: 900.0,
            glide_air_control: 1.0,
            ..Default::default()
        }
    }

    #[test]
    fn glides_only_from_falling_and_only_when_glide_enabled() {
        // A platform 300 cm up, ending at x = 200 (same ledge as
        // `walks_off_a_ledge_and_falls`).
        let shelf = r#",{"actor":"Shelf","box":{"centre":[-800,0,150],"half":[1000,1000,150]}}"#;
        let w = CollisionWorld::from_json(&floor_json(shelf)).unwrap();
        let p = glide_params();

        // Standing on the platform: glide_held does nothing while grounded.
        let s = run(&w, &p, standing(&p, 0.0, 0.0, 300.0), GLIDE, 0.1);
        assert_eq!(s.mode, MoveMode::Walking, "{s:?}");

        // Without glide_enabled, walking off the ledge while holding glide
        // never leaves Falling.
        let np = MoveParams::default();
        let s = run(&w, &np, standing(&np, 0.0, 0.0, 300.0), GLIDE, 0.6);
        assert_eq!(s.mode, MoveMode::Falling, "{s:?}");
    }

    #[test]
    fn glide_held_in_midair_enters_and_releasing_it_returns_to_falling() {
        let shelf = r#",{"actor":"Shelf","box":{"centre":[-800,0,150],"half":[1000,1000,150]}}"#;
        let w = CollisionWorld::from_json(&floor_json(shelf)).unwrap();
        let p = glide_params();

        // Walk off the ledge while holding glide: Falling becomes Gliding.
        let s = run(&w, &p, standing(&p, 0.0, 0.0, 300.0), GLIDE, 0.6);
        assert_eq!(s.mode, MoveMode::Gliding, "{s:?}");

        // Releasing glide_held mid-air returns to ordinary Falling, not
        // Walking, since there is no floor underneath.
        let s = step(&w, &p, &s, &MoveInput::default(), DT);
        assert_eq!(s.mode, MoveMode::Falling, "{s:?}");
    }

    #[test]
    fn glide_descent_rate_is_clamped_and_lateral_speed_caps_at_glide_max_speed() {
        // Open air, far above any floor.
        let w = CollisionWorld::from_json(&floor_json("")).unwrap();
        let p = glide_params();
        let s0 = CharacterState {
            position: [0.0, 0.0, 100_000.0],
            mode: MoveMode::Gliding,
            ..Default::default()
        };
        let s = run(&w, &p, s0, GLIDE, 4.0);
        assert_eq!(s.mode, MoveMode::Gliding, "{s:?}");
        assert!(
            (s.velocity[2] - -p.glide_descent_rate).abs() < 1.0,
            "descent settled at {}, expected {}",
            s.velocity[2],
            -p.glide_descent_rate
        );
        let lateral = s.velocity[0].hypot(s.velocity[1]);
        assert!(
            (lateral - p.glide_max_speed).abs() < 1.0,
            "lateral speed {lateral}, expected {}",
            p.glide_max_speed
        );
    }

    #[test]
    fn gliding_into_the_floor_lands_like_falling() {
        let w = CollisionWorld::from_json(&floor_json("")).unwrap();
        let p = glide_params();
        let s0 = CharacterState {
            position: [0.0, 0.0, 2000.0],
            mode: MoveMode::Gliding,
            ..Default::default()
        };
        // No lateral input: a straight-down glide onto the floor, so the
        // lateral cap (tested separately above) doesn't carry it past the
        // (finite) floor's edge before it lands.
        let straight_down = MoveInput {
            direction: [0.0, 0.0],
            jump: false,
            glide_held: true,
        };
        let s = run(&w, &p, s0, straight_down, 15.0);
        assert_eq!(s.mode, MoveMode::Walking, "{s:?}");
        let feet = s.position[2] - p.capsule_half_height;
        assert!((feet - 2.15).abs() < 0.6, "feet at {feet}");
    }
}
