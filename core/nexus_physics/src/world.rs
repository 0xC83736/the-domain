//! The static collision of a realm, as `tools/setup/export_collision.py`
//! writes it from the Unreal level: boxes, spheres, capsules and convex
//! hulls in world space, in Unreal units (centimetres, Z up).

use parry3d::bounding_volume::{Aabb, BoundingVolume};
use parry3d::math::{Pose, Rotation, Vector};
use parry3d::query::{self, Ray, ShapeCastOptions};
use parry3d::shape::{Capsule, SharedShape};
use serde::Deserialize;
use std::collections::HashMap;

/// How far a sweep stops short of what it hits, so the next sweep starts
/// clear of it. Unreal pulls hits back by about the same.
pub const SKIN: f32 = 0.1;

/// Why a collision file could not be read.
#[derive(Debug, thiserror::Error)]
pub enum WorldError {
    #[error("collision file is not valid: {0}")]
    Json(#[from] serde_json::Error),
    #[error("shape {index} ({actor}) is degenerate")]
    Degenerate { index: usize, actor: String },
}

#[derive(Deserialize)]
struct FileDoc {
    #[serde(default)]
    realm: String,
    shapes: Vec<ShapeDoc>,
}

#[derive(Deserialize)]
struct ShapeDoc {
    #[serde(default)]
    actor: String,
    #[serde(flatten)]
    kind: KindDoc,
}

#[derive(Deserialize)]
#[serde(rename_all = "lowercase")]
enum KindDoc {
    Box {
        centre: [f32; 3],
        half: [f32; 3],
        #[serde(default = "identity_quat")]
        rot: [f32; 4],
    },
    Sphere {
        centre: [f32; 3],
        radius: f32,
    },
    Capsule {
        a: [f32; 3],
        b: [f32; 3],
        radius: f32,
    },
    Convex {
        points: Vec<[f32; 3]>,
    },
}

fn identity_quat() -> [f32; 4] {
    [0.0, 0.0, 0.0, 1.0]
}

fn v(p: [f32; 3]) -> Vector {
    Vector::new(p[0], p[1], p[2])
}

struct Collider {
    pose: Pose,
    shape: SharedShape,
    aabb: Aabb,
}

/// A capsule sweep that hit something.
#[derive(Clone, Copy, Debug)]
pub struct SweepHit {
    /// Fraction of the requested move that was made, 0 to 1.
    pub fraction: f32,
    /// Separating direction at the hit, pointing from the obstacle toward
    /// the capsule (Unreal's `Hit.Normal`).
    pub normal: Vector,
    /// The contact point in world space.
    pub point: Vector,
    /// Normal of the face that was hit (Unreal's `Hit.ImpactNormal`).
    pub impact_normal: Vector,
    /// Which collider was hit, for follow-up queries.
    pub collider: usize,
}

/// Every shape of a realm, ready for capsule sweeps: the level's static
/// collision, plus keyed shapes that can be replaced, such as the meshes of
/// sandbox terrain chunks.
#[derive(Default)]
pub struct CollisionWorld {
    realm: String,
    /// Empty slots are keyed shapes that were removed.
    colliders: Vec<Option<Collider>>,
    keyed: HashMap<u64, usize>,
    free: Vec<usize>,
}

impl CollisionWorld {
    /// Reads a `<Realm>.collision.json` document.
    pub fn from_json(text: &str) -> Result<Self, WorldError> {
        let doc: FileDoc = serde_json::from_str(text)?;
        let mut world = CollisionWorld {
            realm: doc.realm,
            colliders: Vec::with_capacity(doc.shapes.len()),
            ..Default::default()
        };
        for (index, s) in doc.shapes.into_iter().enumerate() {
            let (pose, shape) = match s.kind {
                KindDoc::Box { centre, half, rot } => (
                    Pose::from_parts(
                        v(centre),
                        Rotation::from_xyzw(rot[0], rot[1], rot[2], rot[3]).normalize(),
                    ),
                    Some(SharedShape::cuboid(half[0], half[1], half[2])),
                ),
                KindDoc::Sphere { centre, radius } => (
                    Pose::from_translation(v(centre)),
                    Some(SharedShape::ball(radius)),
                ),
                KindDoc::Capsule { a, b, radius } => (
                    Pose::IDENTITY,
                    Some(SharedShape::capsule(v(a), v(b), radius)),
                ),
                KindDoc::Convex { points } => {
                    let pts: Vec<Vector> = points.into_iter().map(v).collect();
                    (Pose::IDENTITY, SharedShape::convex_hull(&pts))
                }
            };
            let Some(shape) = shape else {
                return Err(WorldError::Degenerate {
                    index,
                    actor: s.actor,
                });
            };
            world.add(pose, shape);
        }
        Ok(world)
    }

    /// Adds one shape, posed in world space.
    pub fn add(&mut self, pose: Pose, shape: SharedShape) {
        self.insert(pose, shape);
    }

    fn insert(&mut self, pose: Pose, shape: SharedShape) -> usize {
        let aabb = shape.compute_aabb(&pose);
        let c = Some(Collider { pose, shape, aabb });
        match self.free.pop() {
            Some(slot) => {
                self.colliders[slot] = c;
                slot
            }
            None => {
                self.colliders.push(c);
                self.colliders.len() - 1
            }
        }
    }

    /// Puts `shape` under `key`, replacing what was there; `None` removes
    /// it.
    pub fn set_keyed(&mut self, key: u64, shape: Option<(Pose, SharedShape)>) {
        if let Some(slot) = self.keyed.remove(&key) {
            self.colliders[slot] = None;
            self.free.push(slot);
        }
        if let Some((pose, shape)) = shape {
            let slot = self.insert(pose, shape);
            self.keyed.insert(key, slot);
        }
    }

    /// Adds a triangle mesh under `key` (replacing what was there), with
    /// its vertices relative to `origin`; an empty mesh removes it. Returns
    /// false if the mesh is malformed.
    pub fn set_keyed_mesh(
        &mut self,
        key: u64,
        origin: [f32; 3],
        vertices: &[[f32; 3]],
        indices: &[u32],
    ) -> bool {
        if indices.is_empty() {
            self.set_keyed(key, None);
            return true;
        }
        let verts = vertices.iter().map(|p| v(*p)).collect();
        let tris = indices.as_chunks::<3>().0.to_vec();
        match SharedShape::trimesh(verts, tris) {
            Ok(mesh) => {
                self.set_keyed(key, Some((Pose::from_translation(v(origin)), mesh)));
                true
            }
            Err(_) => {
                self.set_keyed(key, None);
                false
            }
        }
    }

    fn live(&self) -> impl Iterator<Item = (usize, &Collider)> {
        self.colliders
            .iter()
            .enumerate()
            .filter_map(|(i, c)| c.as_ref().map(|c| (i, c)))
    }

    pub fn realm(&self) -> &str {
        &self.realm
    }

    /// How many shapes there are.
    pub fn len(&self) -> usize {
        self.colliders.len() - self.free.len()
    }

    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }

    /// Sweeps `capsule`, centred at `from`, along `delta`; returns the first
    /// hit it would come within [`SKIN`] of. Shapes it already overlaps and
    /// moves away from are ignored.
    pub fn sweep(&self, capsule: &Capsule, from: Vector, delta: Vector) -> Option<SweepHit> {
        let start = Pose::from_translation(from);
        let mut bounds = capsule.aabb(&start);
        bounds.merge(&capsule.aabb(&Pose::from_translation(from + delta)));
        let bounds = bounds.loosened(SKIN * 2.0);
        let options = ShapeCastOptions {
            max_time_of_impact: 1.0,
            target_distance: SKIN,
            stop_at_penetration: false,
            compute_impact_geometry_on_penetration: true,
        };

        let mut best: Option<(f32, usize, query::ShapeCastHit)> = None;
        for (i, c) in self.live() {
            if !c.aabb.intersects(&bounds) {
                continue;
            }
            let Ok(Some(hit)) = query::cast_shapes(
                &start,
                delta,
                capsule,
                &c.pose,
                Vector::ZERO,
                c.shape.as_ref(),
                options,
            ) else {
                continue;
            };
            // Resting within the skin of something and moving along it or
            // away from it is not a hit.
            if hit.time_of_impact <= 0.0 && hit.normal1.dot(delta) <= 0.05 * delta.length() {
                continue;
            }
            if best.as_ref().is_none_or(|b| hit.time_of_impact < b.0) {
                best = Some((hit.time_of_impact, i, hit));
            }
        }

        let (fraction, collider, hit) = best?;
        // The capsule is unrotated, so its local frame is world space
        // shifted to where it stopped.
        let normal = -hit.normal1.normalize_or_zero();
        let point = from + delta * fraction + hit.witness1;
        let impact_normal = self.face_normal(collider, point, normal).unwrap_or(normal);
        Some(SweepHit {
            fraction,
            normal,
            point,
            impact_normal,
            collider,
        })
    }

    /// Normal of the face of `collider` under `point`, found by casting a
    /// short ray along `-towards`.
    pub fn face_normal(&self, collider: usize, point: Vector, towards: Vector) -> Option<Vector> {
        let c = self.colliders.get(collider)?.as_ref()?;
        let ray = Ray::new(point + towards * 1.0, -towards);
        c.shape
            .cast_ray_and_get_normal(&c.pose, &ray, 3.0, false)
            .map(|r| r.normal)
    }

    /// Normal of the first face straight below `point`, within `depth`.
    pub fn ground_normal(&self, collider: usize, point: Vector, depth: f32) -> Option<Vector> {
        let c = self.colliders.get(collider)?.as_ref()?;
        let ray = Ray::new(point + Vector::Z, -Vector::Z);
        c.shape
            .cast_ray_and_get_normal(&c.pose, &ray, 1.0 + depth, false)
            .map(|r| r.normal)
    }

    /// The first surface straight below `from` within `depth`: its
    /// distance and normal.
    pub fn ray_down(&self, from: Vector, depth: f32) -> Option<(f32, Vector)> {
        let ray = Ray::new(from, -Vector::Z);
        let mut best: Option<(f32, Vector)> = None;
        for (_, c) in self.live() {
            if c.aabb.mins.x > from.x
                || c.aabb.maxs.x < from.x
                || c.aabb.mins.y > from.y
                || c.aabb.maxs.y < from.y
                || c.aabb.mins.z > from.z
                || c.aabb.maxs.z < from.z - depth
            {
                continue;
            }
            if let Some(r) = c.shape.cast_ray_and_get_normal(&c.pose, &ray, depth, true) {
                if best.is_none_or(|b| r.time_of_impact < b.0) {
                    best = Some((r.time_of_impact, r.normal));
                }
            }
        }
        best
    }

    /// The deepest overlap of `capsule` at `at`: the direction to push it
    /// out and how far.
    pub fn penetration(&self, capsule: &Capsule, at: Vector) -> Option<(Vector, f32)> {
        let pose = Pose::from_translation(at);
        let bounds = capsule.aabb(&pose);
        let mut worst: Option<(Vector, f32)> = None;
        for (_, c) in self.live() {
            if !c.aabb.intersects(&bounds) {
                continue;
            }
            let Ok(Some(contact)) = query::contact(&pose, capsule, &c.pose, c.shape.as_ref(), 0.0)
            else {
                continue;
            };
            if contact.dist < 0.0 && worst.is_none_or(|w| -contact.dist > w.1) {
                worst = Some((-contact.normal1, -contact.dist));
            }
        }
        worst
    }
}
