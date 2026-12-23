# ADR-012: Server collision and character movement

## Status
Accepted (part 1 of 2: collision and the mover. Part 2, [ADR-013](ADR-013-server-simulated-movement-and-server-owned-terrain.md), has the server simulate players with them and own the sandbox terrain.)

## Context
ADR-010 left the server unable to simulate characters because it had no collision. It checks the speed of each reported move and corrects teleports, but it can't tell when a player walks through a wall. Simulating from input needs two things in Rust: the levels' collision, and a character mover that agrees with Unreal's `UCharacterMovementComponent`. Without that agreement, the server would correct honest players. The master build reference names Rapier for physics.

## Decision

**Collision is exported from the levels.** `UNexusCollisionExport` walks every static mesh component in a level that blocks pawns. Pawns and sandbox zones are excluded: the zones' voxels come to the server from saved edits, in part 2. The exporter writes each mesh's simple collision in world space to `core/nexus_server/realms/<Realm>.collision.json`. The shapes are boxes (centre, half extents, rotation), spheres, capsules and convex hulls. Shapes that non-uniform scale would distort are written as hulls. Numbers are rounded to 0.01 cm, and shapes are sorted by actor and component name, so the files diff cleanly. `tools/setup/export_collision.py` regenerates both files. `TheDomain.Net.CollisionFiles` fails when a level and its file disagree, and fails on collision the server can't have, such as complex-as-simple meshes. The Concourse has 511 shapes and Regolith 85.

**parry3d, not all of Rapier.** The server needs shape casts against static geometry, and nothing that simulates rigid bodies. `nexus_physics` depends on `parry3d` 0.31, the collision library under Rapier. `CollisionWorld` holds the shapes with their bounding boxes. `sweep` casts the character's capsule and stops 0.1 cm short of what it hits, as Unreal does. It ignores a shape the capsule is already touching and is moving along or away from. `penetration` pushes an overlapping capsule out.

**A port of Unreal's movement, not an approximation.** `nexus_physics::step` follows `UCharacterMovementComponent` routine by routine:
- `CalcVelocity` and `ApplyVelocityBraking`, including braking sub-steps and the brake-to-stop speed.
- Walking along floors and ramps (`MoveAlongFloor`, `ComputeGroundMovementDelta`).
- `StepUp` up to the step height.
- `SlideAlongSurface` with `TwoWallAdjust`. While walking, walls stay vertical.
- `FindFloor`: a sweep within a step height, falling back to a line straight down, then snapping to 1.9–2.4 cm above the floor.
- `PhysFalling`: air control with its boost, gravity, terminal velocity, midpoint integration, landing and slope-boost limiting.
- Jumping, and simulation sub-steps of at most 0.05 s.

Walkability is judged by the face that was hit. At a box edge, that face is found by short ray casts beside the contact. As in Unreal, the edge of a step is stepped up rather than rolled over. Units are Unreal's (cm, Z up) and positions are the capsule centre. `MoveParams` carries the component's tuning, read from the character so the two can't drift apart. The capsule's half-height and radius come from the character too.

**Checked against Unreal itself.** `TheDomain.Physics.MatchesUnreal` drives the player's character in PIE on the Concourse through six scripted walks: across the plaza, off and back up its edge, along a shop wall, up the skywalk ramp, off the skywalk deck, and a long jump in Regolith's gravity. It ticks the movement component by hand at 60 Hz and steps the Rust mover with the same input, through `NexusPhysicsFFI.h`. Stepped from Unreal's state each frame, Rust lands within 0.4 cm of Unreal; the test allows 1 cm. Left to run on its own for a whole scenario, it stays within 1.2 cm; the test allows 5 cm.

## Alternatives considered
- **Full Rapier.** It brings rigid bodies, joints and a solver the server doesn't use. Its kinematic character controller also moves differently from Unreal's, so honest players would be corrected.
- **Unreal's dedicated server.** It would match exactly, but ADR-008 chose a headless Rust server for cost and scale, and that doesn't change for one subsystem.
- **Collision from the meshes' triangles.** It is heavier, and Unreal's characters collide with the simple shapes anyway.
- **Approximate movement with a generous tolerance.** A loose tolerance hides wall clipping, which is the reason to simulate at all. Porting Unreal's routines costs a few hundred lines and keeps the tolerance tight.

## Consequences
- The server can tell where a player can be. Part 2 (ADR-013) loads the sandbox voxels and saved edits, then has `player_moved` simulate from input in place of the speed checks.
- Level changes need `tools/setup/export_collision.py`. `TheDomain.Net.CollisionFiles`, in the Unreal test suite, catches a forgotten export.
- `nexus_physics` builds as a staticlib linked into NexusCore, like the other crates, and the game calls it only from the test.
- Regolith's ground is voxel terrain, which isn't in its collision file: the server builds it from the zone's seed and edit log (ADR-013). The comparison runs on the Concourse, and changes gravity and jump to Regolith's for one scenario.
- Moving platforms, crouching, swimming and root motion aren't ported. Nothing in the game uses them yet.
