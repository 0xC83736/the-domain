//! C interface for Unreal: load a realm's collision and step a character
//! through it, so the game can compare this mover with its own
//! (`NexusPhysicsFFI.h`).

use crate::{step, CharacterState, CollisionWorld, MoveInput, MoveMode, MoveParams};

/// A character's state across the C boundary.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct NexusCharacterState {
    pub position: [f32; 3],
    pub velocity: [f32; 3],
    /// 0 walking, 1 falling, 2 gliding.
    pub mode: u8,
}

/// One tick of input across the C boundary.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct NexusMoveInput {
    pub direction: [f32; 2],
    /// Non-zero when jump was pressed this tick.
    pub jump: u8,
    /// Non-zero when jump is held this tick (gliding only — see
    /// `MoveInput::glide_held`).
    pub glide_held: u8,
}

/// Reads a collision document. Returns null if it is not valid; free the
/// result with [`nexus_physics_world_free`].
///
/// # Safety
/// `json` must point to `len` readable bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_physics_world_from_json(
    json: *const u8,
    len: usize,
) -> *mut CollisionWorld {
    if json.is_null() {
        return std::ptr::null_mut();
    }
    // SAFETY: the caller promises `len` readable bytes at `json`.
    let bytes = unsafe { std::slice::from_raw_parts(json, len) };
    let Ok(text) = std::str::from_utf8(bytes) else {
        return std::ptr::null_mut();
    };
    match CollisionWorld::from_json(text) {
        Ok(world) => Box::into_raw(Box::new(world)),
        Err(_) => std::ptr::null_mut(),
    }
}

/// # Safety
/// `world` must be null or come from [`nexus_physics_world_from_json`], and
/// not be used afterwards.
#[no_mangle]
pub unsafe extern "C" fn nexus_physics_world_free(world: *mut CollisionWorld) {
    if !world.is_null() {
        // SAFETY: allocated by `nexus_physics_world_from_json`.
        drop(unsafe { Box::from_raw(world) });
    }
}

/// # Safety
/// `world` must be null or a live world.
#[no_mangle]
pub unsafe extern "C" fn nexus_physics_world_shape_count(world: *const CollisionWorld) -> u32 {
    // SAFETY: null or live, per the contract.
    unsafe { world.as_ref() }.map_or(0, |w| w.len() as u32)
}

/// Fills `out` with Unreal's default movement tuning.
///
/// # Safety
/// `out` must be null or writable.
#[no_mangle]
pub unsafe extern "C" fn nexus_physics_default_params(out: *mut MoveParams) {
    if !out.is_null() {
        // SAFETY: writable, per the contract.
        unsafe { out.write(MoveParams::default()) };
    }
}

/// Advances `state` by `dt` seconds of `input`. Returns false and leaves
/// `state` alone if any pointer is null.
///
/// # Safety
/// Each pointer must be null or valid for its type; `world` must be live.
#[no_mangle]
pub unsafe extern "C" fn nexus_physics_step(
    world: *const CollisionWorld,
    params: *const MoveParams,
    state: *mut NexusCharacterState,
    input: *const NexusMoveInput,
    dt: f32,
) -> bool {
    // SAFETY: null or valid, per the contract.
    let (Some(world), Some(params), Some(state), Some(input)) = (unsafe {
        (
            world.as_ref(),
            params.as_ref(),
            state.as_mut(),
            input.as_ref(),
        )
    }) else {
        return false;
    };
    let before = CharacterState {
        position: state.position,
        velocity: state.velocity,
        mode: match state.mode {
            1 => MoveMode::Falling,
            2 => MoveMode::Gliding,
            _ => MoveMode::Walking,
        },
    };
    let after = step(
        world,
        params,
        &before,
        &MoveInput {
            direction: input.direction,
            jump: input.jump != 0,
            glide_held: input.glide_held != 0,
        },
        dt,
    );
    state.position = after.position;
    state.velocity = after.velocity;
    state.mode = after.mode as u8;
    true
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn steps_through_the_c_interface() {
        let json = br#"{"realm":"T","shapes":[{"actor":"F","box":{"centre":[0,0,-50],"half":[1000,1000,50]}}]}"#;
        unsafe {
            let world = nexus_physics_world_from_json(json.as_ptr(), json.len());
            assert!(!world.is_null());
            assert_eq!(nexus_physics_world_shape_count(world), 1);
            let mut params = MoveParams {
                capsule_radius: 0.0,
                ..Default::default()
            };
            nexus_physics_default_params(&mut params);
            let mut state = NexusCharacterState {
                position: [0.0, 0.0, 98.15],
                ..Default::default()
            };
            let input = NexusMoveInput {
                direction: [1.0, 0.0],
                jump: 0,
                glide_held: 0,
            };
            for _ in 0..30 {
                assert!(nexus_physics_step(
                    world,
                    &params,
                    &mut state,
                    &input,
                    1.0 / 30.0
                ));
            }
            assert!(state.position[0] > 400.0);
            assert_eq!(state.mode, 0);
            assert!(!nexus_physics_step(
                world,
                std::ptr::null(),
                &mut state,
                &input,
                0.1
            ));
            nexus_physics_world_free(world);
            assert!(nexus_physics_world_from_json(b"{".as_ptr(), 1).is_null());
        }
    }
}
