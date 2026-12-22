//! C ABI bridge consumed by the NexusCore UE5 plugin
//! (`plugins/NexusCore/Source/NexusCore/Private/NexusWorldSubsystem.cpp`).
//!
//! The UE5 side holds `World` only behind an opaque pointer; it never
//! inspects its layout, so `World` itself needs no `#[repr(C)]`.
//!
//! Every entry point tolerates a null `world` pointer: spawning on a null
//! world yields [`EntityId::INVALID`] (`u64::MAX`, i.e. `-1` once the UE side
//! casts it to `int64`), and the other calls are no-ops returning zero.

use crate::entity::EntityId;
use crate::world::World;

#[no_mangle]
pub extern "C" fn nexus_world_create() -> *mut World {
    Box::into_raw(Box::new(World::new()))
}

/// # Safety
/// `world` must be null or a pointer previously returned by
/// [`nexus_world_create`] and not already passed to this function.
#[no_mangle]
pub unsafe extern "C" fn nexus_world_destroy(world: *mut World) {
    if !world.is_null() {
        drop(Box::from_raw(world));
    }
}

/// Spawn an entity.  Returns `u64::MAX` ([`EntityId::INVALID`]) if `world`
/// is null.
///
/// # Safety
/// `world` must be null or a valid pointer returned by [`nexus_world_create`].
#[no_mangle]
pub unsafe extern "C" fn nexus_world_spawn(world: *mut World) -> u64 {
    match world.as_ref() {
        Some(w) => w.spawn().to_bits(),
        None => EntityId::INVALID.to_bits(),
    }
}

/// Despawn an entity.  Unknown, stale or already-despawned IDs (and a null
/// `world`) are ignored.
///
/// # Safety
/// `world` must be null or a valid pointer returned by [`nexus_world_create`].
#[no_mangle]
pub unsafe extern "C" fn nexus_world_despawn(world: *mut World, entity_id: u64) {
    if let Some(w) = world.as_ref() {
        w.despawn(EntityId::from_bits(entity_id));
    }
}

/// Number of live entities, saturating at `u32::MAX`.  Returns 0 if `world`
/// is null.
///
/// # Safety
/// `world` must be null or a valid pointer returned by [`nexus_world_create`].
#[no_mangle]
pub unsafe extern "C" fn nexus_world_entity_count(world: *mut World) -> u32 {
    match world.as_ref() {
        Some(w) => u32::try_from(w.entity_count()).unwrap_or(u32::MAX),
        None => 0,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ptr;

    /// Owns an FFI world for the duration of a test.
    struct FfiWorld(*mut World);
    impl FfiWorld {
        fn new() -> Self {
            let p = nexus_world_create();
            assert!(!p.is_null());
            Self(p)
        }
    }
    impl Drop for FfiWorld {
        fn drop(&mut self) {
            unsafe { nexus_world_destroy(self.0) }
        }
    }

    #[test]
    fn create_destroy_round_trip() {
        let w = nexus_world_create();
        assert!(!w.is_null());
        unsafe {
            assert_eq!(nexus_world_entity_count(w), 0);
            nexus_world_destroy(w);
        }
    }

    #[test]
    fn destroy_null_is_noop() {
        unsafe { nexus_world_destroy(ptr::null_mut()) };
    }

    #[test]
    fn null_world_calls_are_safe() {
        unsafe {
            assert_eq!(nexus_world_spawn(ptr::null_mut()), u64::MAX);
            nexus_world_despawn(ptr::null_mut(), 0);
            nexus_world_despawn(ptr::null_mut(), u64::MAX);
            assert_eq!(nexus_world_entity_count(ptr::null_mut()), 0);
        }
    }

    #[test]
    fn spawn_despawn_updates_count() {
        let w = FfiWorld::new();
        unsafe {
            let a = nexus_world_spawn(w.0);
            let b = nexus_world_spawn(w.0);
            assert_ne!(a, b);
            assert_ne!(a, u64::MAX);
            assert_eq!(nexus_world_entity_count(w.0), 2);
            nexus_world_despawn(w.0, a);
            assert_eq!(nexus_world_entity_count(w.0), 1);
            nexus_world_despawn(w.0, b);
            assert_eq!(nexus_world_entity_count(w.0), 0);
        }
    }

    #[test]
    fn ffi_ids_match_rust_handles() {
        let w = FfiWorld::new();
        unsafe {
            let bits = nexus_world_spawn(w.0);
            let id = EntityId::from_bits(bits);
            assert!((*w.0).is_alive(id));
            assert_eq!(id.to_bits(), bits);
        }
    }

    #[test]
    fn invalid_and_stale_ids_are_ignored() {
        let w = FfiWorld::new();
        unsafe {
            let a = nexus_world_spawn(w.0);
            nexus_world_despawn(w.0, u64::MAX);
            nexus_world_despawn(w.0, 12_345);
            nexus_world_despawn(w.0, a | (7 << 32)); // wrong generation
            assert_eq!(nexus_world_entity_count(w.0), 1);

            nexus_world_despawn(w.0, a);
            nexus_world_despawn(w.0, a); // double despawn
            assert_eq!(nexus_world_entity_count(w.0), 0);

            // Recycled slot gets a new ID; the stale one cannot kill it.
            let b = nexus_world_spawn(w.0);
            assert_ne!(a, b);
            assert_eq!(a as u32, b as u32, "index should be recycled");
            nexus_world_despawn(w.0, a);
            assert_eq!(nexus_world_entity_count(w.0), 1);
        }
    }

    #[test]
    fn independent_worlds_do_not_share_state() {
        let w1 = FfiWorld::new();
        let w2 = FfiWorld::new();
        unsafe {
            for _ in 0..3 {
                nexus_world_spawn(w1.0);
            }
            nexus_world_spawn(w2.0);
            assert_eq!(nexus_world_entity_count(w1.0), 3);
            assert_eq!(nexus_world_entity_count(w2.0), 1);
        }
    }
}
