//! The ECS World — the single source of truth for all game entities.
//!
//! The world owns the entity allocator, all archetype tables, and the
//! system scheduler.  External code interacts with it exclusively through
//! the typed API; raw pointer access is confined to the archetype layer.

use parking_lot::RwLock;

use crate::archetype::Archetype;
use crate::entity::{Entity, EntityAllocator};

/// Location of an entity within an archetype table.
///
/// Not yet used — Phase 1 Step 1 prompt wires archetype storage into
/// `World::spawn`/`despawn`, at which point entities get real locations.
#[derive(Clone, Copy)]
#[allow(dead_code)]
struct EntityLocation {
    archetype_index: usize,
    row: usize,
}

/// The central ECS world.  Cheap to clone as an `Arc<World>`.
pub struct World {
    entities: RwLock<EntityAllocator>,
    #[allow(dead_code)]
    archetypes: RwLock<Vec<Archetype>>,
}

impl World {
    /// Create an empty world.
    pub fn new() -> Self {
        Self {
            entities: RwLock::new(EntityAllocator::new()),
            archetypes: RwLock::new(Vec::new()),
        }
    }

    /// Create an empty world with room for `capacity` entities before the
    /// generation table needs to reallocate.
    pub fn with_capacity(capacity: usize) -> Self {
        let world = Self::new();
        world.entities.write().reserve(capacity);
        world
    }

    /// Spawn a new entity.  Returns its [`Entity`] handle.
    ///
    /// Components are added via builder pattern after spawn (Phase 1 Step 1
    /// prompt implements `world.spawn().insert(comp)` syntax).
    pub fn spawn(&self) -> Entity {
        self.entities.write().allocate()
    }

    /// Despawn an entity, freeing its slot for future reuse.
    ///
    /// Any stale [`Entity`] handles pointing at this slot become invalid.
    /// Returns `true` if the entity was alive and has been despawned;
    /// despawning a stale, already-despawned or unknown handle is a no-op
    /// that returns `false`.
    pub fn despawn(&self, entity: Entity) -> bool {
        self.entities.write().free(entity)
    }

    /// Returns `true` if the entity is currently alive.
    pub fn is_alive(&self, entity: Entity) -> bool {
        self.entities.read().is_alive(entity)
    }

    /// Total number of live entities.
    pub fn entity_count(&self) -> usize {
        self.entities.read().len()
    }
}

impl Default for World {
    fn default() -> Self {
        Self::new()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::EntityId;
    use std::collections::HashSet;
    use std::sync::Arc;

    #[test]
    fn empty_world_has_no_entities() {
        let world = World::new();
        assert_eq!(world.entity_count(), 0);
        assert!(!world.is_alive(EntityId::from_bits(0)));
        assert!(!world.is_alive(EntityId::INVALID));
        let d = World::default();
        assert_eq!(d.entity_count(), 0);
    }

    #[test]
    fn despawn_on_empty_world_is_noop() {
        let world = World::new();
        assert!(!world.despawn(EntityId::from_bits(0)));
        assert!(!world.despawn(EntityId::INVALID));
        assert_eq!(world.entity_count(), 0);
        // The bogus despawns must not have polluted the free list.
        let e = world.spawn();
        assert_eq!(e.index(), 0);
        assert_eq!(e.generation(), 0);
    }

    #[test]
    fn spawn_makes_entity_alive_and_counted() {
        let world = World::new();
        let e = world.spawn();
        assert!(world.is_alive(e));
        assert_eq!(world.entity_count(), 1);
    }

    #[test]
    fn spawned_entities_are_unique() {
        let world = World::new();
        let ids: HashSet<_> = (0..1000).map(|_| world.spawn()).collect();
        assert_eq!(ids.len(), 1000);
        assert_eq!(world.entity_count(), 1000);
    }

    #[test]
    fn despawn_removes_entity() {
        let world = World::new();
        let a = world.spawn();
        let b = world.spawn();
        assert!(world.despawn(a));
        assert!(!world.is_alive(a));
        assert!(world.is_alive(b));
        assert_eq!(world.entity_count(), 1);
    }

    #[test]
    fn double_despawn_is_noop() {
        let world = World::new();
        let a = world.spawn();
        let _b = world.spawn();
        assert!(world.despawn(a));
        assert!(!world.despawn(a));
        assert_eq!(world.entity_count(), 1);
        // A double despawn used to push the index onto the free list twice,
        // causing two live entities to share one index.
        let c = world.spawn();
        let d = world.spawn();
        assert_ne!(c.index(), d.index());
        assert!(world.is_alive(c) && world.is_alive(d));
        assert_eq!(world.entity_count(), 3);
    }

    #[test]
    fn index_reuse_rejects_stale_handle() {
        let world = World::new();
        let old = world.spawn();
        world.despawn(old);
        let new = world.spawn();
        assert_eq!(new.index(), old.index());
        assert_ne!(new.generation(), old.generation());
        assert_ne!(new, old);
        assert!(world.is_alive(new));
        assert!(!world.is_alive(old));
        // Despawning via the stale handle must not kill the new occupant.
        assert!(!world.despawn(old));
        assert!(world.is_alive(new));
        assert_eq!(world.entity_count(), 1);
    }

    #[test]
    fn repeated_reuse_keeps_increasing_generation() {
        let world = World::new();
        let mut handles = Vec::new();
        for _ in 0..10 {
            let e = world.spawn();
            handles.push(e);
            world.despawn(e);
        }
        for (gen, e) in handles.iter().enumerate() {
            assert_eq!(e.index(), 0);
            assert_eq!(e.generation(), gen as u32);
            assert!(!world.is_alive(*e));
        }
    }

    #[test]
    fn spawn_despawn_all_returns_to_empty() {
        let world = World::with_capacity(10_000);
        let es: Vec<_> = (0..10_000).map(|_| world.spawn()).collect();
        assert_eq!(world.entity_count(), 10_000);
        for e in &es {
            assert!(world.despawn(*e));
        }
        assert_eq!(world.entity_count(), 0);
        assert!(es.iter().all(|e| !world.is_alive(*e)));
        // All indices are recycled before any new index is minted.
        let again: Vec<_> = (0..10_000).map(|_| world.spawn()).collect();
        assert!(again
            .iter()
            .all(|e| e.index() < 10_000 && e.generation() == 1));
    }

    #[test]
    fn concurrent_spawn_produces_unique_ids() {
        let world = Arc::new(World::new());
        let threads: Vec<_> = (0..8)
            .map(|_| {
                let w = Arc::clone(&world);
                std::thread::spawn(move || (0..1000).map(|_| w.spawn()).collect::<Vec<_>>())
            })
            .collect();
        let all: HashSet<_> = threads
            .into_iter()
            .flat_map(|t| t.join().unwrap())
            .collect();
        assert_eq!(all.len(), 8000);
        assert_eq!(world.entity_count(), 8000);
    }

    #[test]
    fn concurrent_despawn_of_same_entity_succeeds_once() {
        let world = Arc::new(World::new());
        let e = world.spawn();
        let wins: usize = (0..8)
            .map(|_| {
                let w = Arc::clone(&world);
                std::thread::spawn(move || w.despawn(e))
            })
            .collect::<Vec<_>>()
            .into_iter()
            .map(|t| t.join().unwrap() as usize)
            .sum();
        assert_eq!(wins, 1);
        assert_eq!(world.entity_count(), 0);
    }

    #[test]
    fn world_is_send_and_sync() {
        fn assert_send_sync<T: Send + Sync>() {}
        assert_send_sync::<World>();
    }
}
