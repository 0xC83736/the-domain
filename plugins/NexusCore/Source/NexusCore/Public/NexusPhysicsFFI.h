#pragma once

#include "CoreMinimal.h"
#include <cstdint>

/**
 * C ABI of the Rust collision and character mover (core/nexus_physics/src/
 * ffi.rs, ADR-012). The realm server moves characters with it; the game
 * keeps Unreal's own movement and uses this only to check that the two
 * agree (TheDomain.Physics.MatchesUnreal).
 *
 * Ownership: nexus_physics_world_from_json -> owned world, release with
 * nexus_physics_world_free. Every function is null-safe.
 */
extern "C"
{
    /** Opaque Rust nexus_physics::CollisionWorld. */
    struct NexusCollisionWorld;

    /** nexus_physics::MoveParams: UCharacterMovementComponent's tuning. */
    struct NexusMoveParams
    {
        float CapsuleRadius;
        float CapsuleHalfHeight;
        float MaxWalkSpeed;
        float MaxAcceleration;
        float BrakingDecelerationWalking;
        float BrakingDecelerationFalling;
        float GroundFriction;
        float BrakingFrictionFactor;
        float FallingLateralFriction;
        float AirControl;
        float AirControlBoostMultiplier;
        float AirControlBoostVelocityThreshold;
        float JumpZVelocity;
        float GravityZ;
        float TerminalVelocity;
        float MaxStepHeight;
        float WalkableFloorZ;
    };

    struct NexusCharacterState
    {
        float Position[3]; // capsule centre
        float Velocity[3];
        uint8_t Mode; // 0 walking, 1 falling
    };

    struct NexusMoveInput
    {
        float Direction[2]; // world XY, length up to 1
        uint8_t Jump;       // pressed this tick
    };

    NexusCollisionWorld* nexus_physics_world_from_json(const uint8_t* Json, size_t Len);
    void nexus_physics_world_free(NexusCollisionWorld* World);
    uint32_t nexus_physics_world_shape_count(const NexusCollisionWorld* World);
    void nexus_physics_default_params(NexusMoveParams* Out);
    bool nexus_physics_step(const NexusCollisionWorld* World, const NexusMoveParams* Params,
                            NexusCharacterState* State, const NexusMoveInput* Input, float Dt);
}
