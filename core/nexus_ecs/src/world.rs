//! The ECS World — the single source of truth for all game entities.
//!
//! The world owns the entity allocator and all archetype tables.  External
//! code interacts with it exclusively through the typed API; raw pointer
//! access is confined to the archetype and query layers.
//!
//! ## Concurrency model
//! Every method takes `&self`, so a world can be shared as `Arc<World>` (and
//! across the FFI boundary).  Internally one structure lock guards the
//! allocator and the archetype tables:
//! - **Structural changes** — [`spawn`](World::spawn),
//!   [`spawn_with`](World::spawn_with), [`insert`](World::insert),
//!   [`remove`](World::remove), [`despawn`](World::despawn) — take it
//!   exclusively.
//! - **Data access** — [`query`](World::query), [`get`](World::get),
//!   [`get_mut`](World::get_mut) — take it shared, then claim individual
//!   component columns through per-column borrow flags, so readers and
//!   writers of *different* components run in parallel, and a conflicting
//!   access panics instead of aliasing.
//!
//! A structural change from a thread that is still holding a query or
//! component ref would wait on itself forever; queue such changes in a
//! [`CommandBuffer`](crate::CommandBuffer) instead.  For the same reason,
//! component `Drop` impls run under the lock and must not call back into
//! the world.

use std::any::{type_name, TypeId};
use std::collections::HashMap;
use std::fmt;
use std::mem::MaybeUninit;
use std::ops::{Deref, DerefMut};
use std::ptr::NonNull;

use parking_lot::{RwLock, RwLockReadGuard};

use crate::archetype::{Archetype, AtomicBorrow};
use crate::bundle::{sorted_infos, Bundle};
use crate::component::{Component, TypeInfo};
use crate::entity::{Entity, EntityAllocator, EntityLocation};
use crate::query::{Query, QueryBorrow};

/// Index of the archetype with no components.  It never stores rows:
/// entities with no components exist only in the allocator (their location
/// says `EMPTY_ARCHETYPE`), which keeps bare spawn/despawn as cheap as the
/// allocator itself.  They therefore don't appear in queries, which can only
/// ever match entities that have components.
const EMPTY_ARCHETYPE: u32 = 0;

/// Location of every component-less entity.
const EMPTY_LOCATION: EntityLocation = EntityLocation {
    archetype: EMPTY_ARCHETYPE,
    row: 0,
};

/// Everything behind the world's structure lock.
pub(crate) struct Inner {
    entities: EntityAllocator,
    archetypes: Vec<Archetype>,
    /// Sorted component set -> archetype.
    by_types: HashMap<Box<[TypeId]>, u32>,
    /// Bundle type -> archetype holding exactly that bundle (spawn fast path).
    by_bundle: HashMap<TypeId, u32>,
    /// (source archetype, inserted bundle type) -> destination archetype.
    insert_edges: HashMap<(u32, TypeId), u32>,
    /// (source archetype, removed component type) -> destination archetype.
    remove_edges: HashMap<(u32, TypeId), u32>,
}

impl Inner {
    fn new() -> Self {
        let mut inner = Self {
            entities: EntityAllocator::new(),
            archetypes: Vec::new(),
            by_types: HashMap::new(),
            by_bundle: HashMap::new(),
            insert_edges: HashMap::new(),
            remove_edges: HashMap::new(),
        };
        let empty = inner.archetype_for(&[]);
        debug_assert_eq!(empty, EMPTY_ARCHETYPE);
        inner
    }

    pub(crate) fn archetypes(&self) -> &[Archetype] {
        &self.archetypes
    }

    /// Archetype for a sorted, duplicate-free component set (created on demand).
    fn archetype_for(&mut self, infos: &[TypeInfo]) -> u32 {
        let key: Box<[TypeId]> = infos.iter().map(TypeInfo::id).collect();
        if let Some(&index) = self.by_types.get(&key) {
            return index;
        }
        // u32::MAX is reserved to mark dead entity slots.
        let index = u32::try_from(self.archetypes.len())
            .ok()
            .filter(|&i| i < u32::MAX)
            .expect("nexus_ecs: too many archetypes");
        self.archetypes.push(Archetype::new(infos));
        self.by_types.insert(key, index);
        index
    }

    fn bundle_archetype<B: Bundle>(&mut self) -> u32 {
        if let Some(&index) = self.by_bundle.get(&TypeId::of::<B>()) {
            return index;
        }
        let index = self.archetype_for(&sorted_infos::<B>());
        self.by_bundle.insert(TypeId::of::<B>(), index);
        index
    }

    /// Archetype an entity of archetype `src` moves to when bundle `B` is
    /// inserted (equal to `src` if it already has every component of `B`).
    fn insert_target<B: Bundle>(&mut self, src: u32) -> u32 {
        let key = (src, TypeId::of::<B>());
        if let Some(&dst) = self.insert_edges.get(&key) {
            return dst;
        }
        let mut infos: Vec<TypeInfo> = self.archetypes[src as usize].type_infos().collect();
        infos.extend(sorted_infos::<B>());
        infos.sort();
        infos.dedup();
        let dst = self.archetype_for(&infos);
        self.insert_edges.insert(key, dst);
        dst
    }

    /// Archetype an entity of archetype `src` (which has `removed`) moves to
    /// when `removed` is taken away.
    fn remove_target(&mut self, src: u32, removed: TypeId) -> u32 {
        let key = (src, removed);
        if let Some(&dst) = self.remove_edges.get(&key) {
            return dst;
        }
        let infos: Vec<TypeInfo> = self.archetypes[src as usize]
            .type_infos()
            .filter(|i| i.id() != removed)
            .collect();
        let dst = self.archetype_for(&infos);
        self.remove_edges.insert(key, dst);
        dst
    }

    /// Allocate an entity in archetype `arch`, filling its row with `bundle`
    /// (whose components must be exactly the archetype's).
    fn spawn_in<B: Bundle>(&mut self, arch: u32, bundle: B) -> Entity {
        if arch == EMPTY_ARCHETYPE {
            // Only the empty bundle maps here; there is nothing to store.
            debug_assert!(B::type_infos().is_empty());
            return self.entities.allocate_at(EMPTY_LOCATION);
        }
        let archetype = &mut self.archetypes[arch as usize];
        let entity = self.entities.allocate_at(EntityLocation {
            archetype: arch,
            row: archetype.len() as u32,
        });
        let row = archetype.push_entity(entity);
        bundle.put(|ptr, info| {
            let column = archetype
                .column_mut(info.id())
                .expect("bundle archetype has a column for every bundle component");
            // SAFETY: `put` hands over ownership of a valid value of this type.
            unsafe { column.push(ptr) };
        });
        debug_assert_eq!(row, archetype.len() - 1);
        archetype.assert_consistent();
        entity
    }

    /// Move `entity`'s row from archetype `src` to `dst`, which must have a
    /// superset of `src`'s components minus (optionally) `taken`.  The
    /// `taken` component, if any, is moved into `out` instead.  Returns the
    /// entity's new row; columns of `dst` that `src` lacks are left for the
    /// caller to fill.
    ///
    /// # Safety
    /// If `taken` is `Some(t)`, `out` must be valid for a write of type `t`.
    unsafe fn move_row(
        &mut self,
        entity: Entity,
        loc: EntityLocation,
        dst: u32,
        taken: Option<TypeId>,
        out: *mut u8,
    ) -> usize {
        if loc.archetype == EMPTY_ARCHETYPE {
            // No source row: the entity had no components.
            debug_assert!(taken.is_none());
            let dst_arch = &mut self.archetypes[dst as usize];
            let new_row = dst_arch.push_entity(entity);
            self.entities.set_location(
                entity.index(),
                EntityLocation {
                    archetype: dst,
                    row: new_row as u32,
                },
            );
            return new_row;
        }
        let row = loc.row as usize;
        let (src_arch, dst_arch) =
            two_mut(&mut self.archetypes, loc.archetype as usize, dst as usize);
        for column in src_arch.columns_mut() {
            let id = column.info().id();
            if Some(id) == taken {
                column.swap_remove_take(row, out);
            } else {
                let target = dst_arch
                    .column_mut(id)
                    .expect("destination archetype keeps every moved component");
                column.swap_remove_into(row, target);
            }
        }
        if let Some(moved) = src_arch.swap_remove_entity(row) {
            self.entities.set_location(moved.index(), loc);
        }
        src_arch.assert_consistent();
        if dst == EMPTY_ARCHETYPE {
            // Last component removed: the entity no longer occupies a row.
            self.entities.set_location(entity.index(), EMPTY_LOCATION);
            return 0;
        }
        let new_row = dst_arch.push_entity(entity);
        self.entities.set_location(
            entity.index(),
            EntityLocation {
                archetype: dst,
                row: new_row as u32,
            },
        );
        new_row
    }
}

/// Mutable references to two distinct elements of a slice.
fn two_mut<T>(items: &mut [T], a: usize, b: usize) -> (&mut T, &mut T) {
    assert_ne!(a, b, "two_mut: indices must differ");
    if a < b {
        let (left, right) = items.split_at_mut(b);
        (&mut left[a], &mut right[0])
    } else {
        let (left, right) = items.split_at_mut(a);
        (&mut right[0], &mut left[b])
    }
}

/// The central ECS world.  Share it as an `Arc<World>`.
pub struct World {
    inner: RwLock<Inner>,
}

impl World {
    /// Create an empty world.
    pub fn new() -> Self {
        Self {
            inner: RwLock::new(Inner::new()),
        }
    }

    /// Create an empty world with room for `capacity` component-less
    /// entities before its tables need to reallocate.
    pub fn with_capacity(capacity: usize) -> Self {
        let world = Self::new();
        world.inner.write().entities.reserve(capacity);
        world
    }

    // ── Entities ──────────────────────────────────────────────────────────

    /// Spawn a new entity with no components.
    pub fn spawn(&self) -> Entity {
        self.inner.write().spawn_in(EMPTY_ARCHETYPE, ())
    }

    /// Spawn a new entity with the components in `bundle`, e.g.
    /// `world.spawn_with((Position(0.0), Velocity(1.0)))`.
    ///
    /// # Panics
    /// If the bundle names a component type twice.
    pub fn spawn_with<B: Bundle>(&self, bundle: B) -> Entity {
        let mut inner = self.inner.write();
        let arch = inner.bundle_archetype::<B>();
        inner.spawn_in(arch, bundle)
    }

    /// Spawn one entity per bundle, taking the structure lock once.
    pub fn spawn_batch<B: Bundle>(&self, bundles: impl IntoIterator<Item = B>) -> Vec<Entity> {
        let bundles = bundles.into_iter();
        let mut inner = self.inner.write();
        let arch = inner.bundle_archetype::<B>();
        let (lower, _) = bundles.size_hint();
        inner.archetypes[arch as usize].reserve(lower);
        inner.entities.reserve(lower);
        bundles.map(|b| inner.spawn_in(arch, b)).collect()
    }

    /// Despawn an entity, dropping its components and freeing its slot for
    /// future reuse.
    ///
    /// Any stale [`Entity`] handles pointing at this slot become invalid.
    /// Returns `true` if the entity was alive and has been despawned;
    /// despawning a stale, already-despawned or unknown handle is a no-op
    /// that returns `false`.
    pub fn despawn(&self, entity: Entity) -> bool {
        let mut guard = self.inner.write();
        let inner = &mut *guard;
        let Some(loc) = inner.entities.free_with_location(entity) else {
            return false;
        };
        if loc.archetype != EMPTY_ARCHETYPE {
            let archetype = &mut inner.archetypes[loc.archetype as usize];
            if let Some(moved) = archetype.remove_row(loc.row as usize) {
                inner.entities.set_location(moved.index(), loc);
            }
        }
        true
    }

    /// Returns `true` if the entity is currently alive.
    pub fn is_alive(&self, entity: Entity) -> bool {
        self.inner.read_recursive().entities.is_alive(entity)
    }

    /// Total number of live entities.
    pub fn entity_count(&self) -> usize {
        self.inner.read_recursive().entities.len()
    }

    /// Number of distinct component sets that have been used so far.
    pub fn archetype_count(&self) -> usize {
        self.inner.read_recursive().archetypes.len()
    }

    // ── Components ────────────────────────────────────────────────────────

    /// Add the components in `bundle` to `entity`, replacing (and dropping)
    /// any it already has.  Returns `false`, dropping `bundle`, if the
    /// entity is not alive.
    ///
    /// # Panics
    /// If the bundle names a component type twice.
    pub fn insert<B: Bundle>(&self, entity: Entity, bundle: B) -> bool {
        let mut guard = self.inner.write();
        let inner = &mut *guard;
        let Some(loc) = inner.entities.location(entity) else {
            drop(guard); // drop the bundle outside the lock
            return false;
        };
        let dst = inner.insert_target::<B>(loc.archetype);
        let (archetype, row) = if dst == loc.archetype {
            (&mut inner.archetypes[dst as usize], loc.row as usize)
        } else {
            // SAFETY: nothing is taken, so `out` is unused.
            let row = unsafe { inner.move_row(entity, loc, dst, None, std::ptr::null_mut()) };
            (&mut inner.archetypes[dst as usize], row)
        };
        bundle.put(|ptr, info| {
            let column = archetype
                .column_mut(info.id())
                .expect("insert target has every bundle component");
            // SAFETY: `put` hands over ownership of a valid value of this
            // type; a column already holding this row gets it replaced, one
            // that the entity didn't have yet gets it appended at `row`.
            unsafe {
                if column.len() > row {
                    column.replace(row, ptr);
                } else {
                    column.push(ptr);
                }
            }
        });
        archetype.assert_consistent();
        true
    }

    /// Remove component `T` from `entity` and return it.  Returns `None` if
    /// the entity is not alive or has no `T`.
    pub fn remove<T: Component>(&self, entity: Entity) -> Option<T> {
        let mut guard = self.inner.write();
        let inner = &mut *guard;
        let loc = inner.entities.location(entity)?;
        let id = TypeId::of::<T>();
        if !inner.archetypes[loc.archetype as usize].has(id) {
            return None;
        }
        let dst = inner.remove_target(loc.archetype, id);
        let mut out = MaybeUninit::<T>::uninit();
        // SAFETY: `out` is valid for a write of `T`, the taken type.
        unsafe {
            inner.move_row(entity, loc, dst, Some(id), out.as_mut_ptr().cast());
        }
        inner.archetypes[dst as usize].assert_consistent();
        drop(guard);
        // SAFETY: `move_row` moved the entity's `T` into `out`.
        Some(unsafe { out.assume_init() })
    }

    /// Returns `true` if `entity` is alive and has component `T`.
    pub fn has<T: Component>(&self, entity: Entity) -> bool {
        let inner = self.inner.read_recursive();
        inner
            .entities
            .location(entity)
            .is_some_and(|loc| inner.archetypes[loc.archetype as usize].has(TypeId::of::<T>()))
    }

    /// Shared access to `entity`'s `T`, or `None` if the entity is not alive
    /// or has no `T`.
    ///
    /// # Panics
    /// If that component is currently borrowed mutably (by a query or
    /// [`RefMut`]).
    pub fn get<T: Component>(&self, entity: Entity) -> Option<Ref<'_, T>> {
        let guard = self.inner.read_recursive();
        let (ptr, flag) = {
            let loc = guard.entities.location(entity)?;
            let column = guard.archetypes[loc.archetype as usize].column(TypeId::of::<T>())?;
            if !column.borrow.borrow() {
                panic!(
                    "nexus_ecs: component `{}` of {entity:?} is already borrowed mutably",
                    type_name::<T>()
                );
            }
            (
                NonNull::new(column.ptr_at(loc.row as usize).cast::<T>()).expect("non-null column"),
                NonNull::from(&column.borrow),
            )
        };
        Some(Ref {
            ptr,
            flag,
            _guard: guard,
        })
    }

    /// Exclusive access to `entity`'s `T`, or `None` if the entity is not
    /// alive or has no `T`.
    ///
    /// # Panics
    /// If that component is currently borrowed at all (by a query, [`Ref`]
    /// or [`RefMut`]).
    pub fn get_mut<T: Component>(&self, entity: Entity) -> Option<RefMut<'_, T>> {
        let guard = self.inner.read_recursive();
        let (ptr, flag) = {
            let loc = guard.entities.location(entity)?;
            let column = guard.archetypes[loc.archetype as usize].column(TypeId::of::<T>())?;
            if !column.borrow.borrow_mut() {
                panic!(
                    "nexus_ecs: component `{}` of {entity:?} is already borrowed",
                    type_name::<T>()
                );
            }
            (
                NonNull::new(column.ptr_at(loc.row as usize).cast::<T>()).expect("non-null column"),
                NonNull::from(&column.borrow),
            )
        };
        Some(RefMut {
            ptr,
            flag,
            _guard: guard,
        })
    }

    // ── Queries ───────────────────────────────────────────────────────────

    /// Borrow every entity matching `Q`; iterate with
    /// [`QueryBorrow::iter`].  See the [`query`](crate::query) module.
    ///
    /// # Panics
    /// If `Q` writes a component that another live query or ref reads or
    /// writes, reads one that is being written, or names the same
    /// component both mutably and immutably.
    pub fn query<Q: Query>(&self) -> QueryBorrow<'_, Q> {
        QueryBorrow::new(self.inner.read_recursive())
    }

    #[cfg(test)]
    pub(crate) fn all_columns_free(&self) -> bool {
        self.inner
            .read_recursive()
            .archetypes
            .iter()
            .all(Archetype::all_columns_free)
    }
}

impl Default for World {
    fn default() -> Self {
        Self::new()
    }
}

impl fmt::Debug for World {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        let inner = self.inner.read_recursive();
        f.debug_struct("World")
            .field("entities", &inner.entities.len())
            .field("archetypes", &inner.archetypes.len())
            .finish()
    }
}

/// Shared borrow of one component, from [`World::get`].
pub struct Ref<'w, T> {
    ptr: NonNull<T>,
    flag: NonNull<AtomicBorrow>,
    _guard: RwLockReadGuard<'w, Inner>,
}

impl<T> Deref for Ref<'_, T> {
    type Target = T;
    fn deref(&self) -> &T {
        // SAFETY: the column is borrowed shared and the structure lock held
        // for as long as this Ref lives, so the value can't move or change.
        unsafe { self.ptr.as_ref() }
    }
}

impl<T> Drop for Ref<'_, T> {
    fn drop(&mut self) {
        // SAFETY: the flag lives in a column kept alive by `_guard`, which
        // is dropped after this.
        unsafe { self.flag.as_ref().release() }
    }
}

impl<T: fmt::Debug> fmt::Debug for Ref<'_, T> {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        (**self).fmt(f)
    }
}

/// Exclusive borrow of one component, from [`World::get_mut`].
pub struct RefMut<'w, T> {
    ptr: NonNull<T>,
    flag: NonNull<AtomicBorrow>,
    _guard: RwLockReadGuard<'w, Inner>,
}

impl<T> Deref for RefMut<'_, T> {
    type Target = T;
    fn deref(&self) -> &T {
        // SAFETY: see `Ref`; the borrow is exclusive.
        unsafe { self.ptr.as_ref() }
    }
}

impl<T> DerefMut for RefMut<'_, T> {
    fn deref_mut(&mut self) -> &mut T {
        // SAFETY: the column is borrowed exclusively by this RefMut.
        unsafe { self.ptr.as_mut() }
    }
}

impl<T> Drop for RefMut<'_, T> {
    fn drop(&mut self) {
        // SAFETY: as for `Ref`.
        unsafe { self.flag.as_ref().release_mut() }
    }
}

impl<T: fmt::Debug> fmt::Debug for RefMut<'_, T> {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        (**self).fmt(f)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::query::{With, Without};
    use crate::EntityId;
    use std::collections::{HashMap, HashSet};
    use std::panic::{catch_unwind, AssertUnwindSafe};
    use std::sync::atomic::{AtomicUsize, Ordering};
    use std::sync::Arc;

    // ── Entity lifecycle (pre-component behaviour, must not regress) ─────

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

    // ── Components ────────────────────────────────────────────────────────

    #[derive(Debug, Clone, Copy, PartialEq)]
    struct Pos(f32, f32);
    #[derive(Debug, Clone, Copy, PartialEq)]
    struct Vel(f32, f32);
    #[derive(Debug, Clone, PartialEq)]
    struct Name(String);
    #[derive(Debug, Clone, Copy, PartialEq)]
    struct Frozen;

    /// Counts drops, to prove components are dropped exactly once.
    #[derive(Debug)]
    struct Tracked(Arc<AtomicUsize>);
    impl Drop for Tracked {
        fn drop(&mut self) {
            self.0.fetch_add(1, Ordering::SeqCst);
        }
    }

    #[test]
    fn spawn_with_components_and_get_them_back() {
        let world = World::new();
        let e = world.spawn_with((Pos(1.0, 2.0), Name("crate".into())));
        assert!(world.is_alive(e));
        assert_eq!(*world.get::<Pos>(e).unwrap(), Pos(1.0, 2.0));
        assert_eq!(world.get::<Name>(e).unwrap().0, "crate");
        assert!(world.get::<Vel>(e).is_none());
        assert!(world.has::<Pos>(e) && !world.has::<Vel>(e));
    }

    #[test]
    fn get_mut_changes_are_visible() {
        let world = World::new();
        let e = world.spawn_with((Pos(0.0, 0.0),));
        world.get_mut::<Pos>(e).unwrap().0 = 9.0;
        assert_eq!(world.get::<Pos>(e).unwrap().0, 9.0);
    }

    #[test]
    fn stale_and_unknown_handles_have_no_components() {
        let world = World::new();
        let e = world.spawn_with((Pos(0.0, 0.0),));
        world.despawn(e);
        let reused = world.spawn_with((Pos(5.0, 5.0),));
        assert_eq!(reused.index(), e.index());
        assert!(
            world.get::<Pos>(e).is_none(),
            "stale handle must not see new occupant"
        );
        assert!(!world.has::<Pos>(e));
        assert!(world.get_mut::<Pos>(EntityId::INVALID).is_none());
        assert!(world.remove::<Pos>(e).is_none());
        assert_eq!(world.get::<Pos>(reused).unwrap().0, 5.0);
    }

    #[test]
    fn same_bundle_shares_one_archetype() {
        let world = World::new();
        let before = world.archetype_count();
        for i in 0..100 {
            world.spawn_with((Pos(i as f32, 0.0), Vel(0.0, 0.0)));
            world.spawn_with((Vel(0.0, 0.0), Pos(i as f32, 0.0))); // order irrelevant
        }
        assert_eq!(world.archetype_count(), before + 1);
    }

    #[test]
    fn insert_adds_component_and_keeps_existing_ones() {
        let world = World::new();
        let e = world.spawn_with((Pos(1.0, 1.0),));
        assert!(world.insert(e, (Vel(2.0, 0.0), Name("mover".into()))));
        assert_eq!(*world.get::<Pos>(e).unwrap(), Pos(1.0, 1.0));
        assert_eq!(*world.get::<Vel>(e).unwrap(), Vel(2.0, 0.0));
        assert_eq!(world.get::<Name>(e).unwrap().0, "mover");
    }

    #[test]
    fn insert_existing_component_replaces_and_drops_old_value() {
        let drops = Arc::new(AtomicUsize::new(0));
        let world = World::new();
        let e = world.spawn_with((Tracked(drops.clone()), Pos(0.0, 0.0)));
        let archetypes = world.archetype_count();
        assert!(world.insert(e, (Tracked(drops.clone()),)));
        assert_eq!(drops.load(Ordering::SeqCst), 1, "old value dropped");
        assert_eq!(
            world.archetype_count(),
            archetypes,
            "no archetype move needed"
        );
        // Mixed: one existing (replaced) and one new component.
        assert!(world.insert(e, (Tracked(drops.clone()), Vel(1.0, 1.0))));
        assert_eq!(drops.load(Ordering::SeqCst), 2);
        assert!(world.has::<Vel>(e));
        world.despawn(e);
        assert_eq!(drops.load(Ordering::SeqCst), 3);
    }

    #[test]
    fn insert_on_dead_entity_returns_false_and_drops_bundle() {
        let drops = Arc::new(AtomicUsize::new(0));
        let world = World::new();
        let e = world.spawn();
        world.despawn(e);
        assert!(!world.insert(e, (Tracked(drops.clone()),)));
        assert_eq!(drops.load(Ordering::SeqCst), 1);
    }

    #[test]
    fn insert_into_bare_entity() {
        let world = World::new();
        let e = world.spawn();
        assert!(world.insert(e, (Pos(3.0, 4.0),)));
        assert_eq!(*world.get::<Pos>(e).unwrap(), Pos(3.0, 4.0));
    }

    #[test]
    fn remove_returns_value_and_keeps_the_rest() {
        let world = World::new();
        let e = world.spawn_with((Pos(1.0, 0.0), Name("n".into()), Vel(0.0, 1.0)));
        assert_eq!(world.remove::<Name>(e), Some(Name("n".into())));
        assert!(!world.has::<Name>(e));
        assert_eq!(*world.get::<Pos>(e).unwrap(), Pos(1.0, 0.0));
        assert_eq!(*world.get::<Vel>(e).unwrap(), Vel(0.0, 1.0));
        assert_eq!(world.remove::<Name>(e), None, "already removed");
        assert_eq!(world.remove::<Pos>(e), Some(Pos(1.0, 0.0)));
        assert_eq!(world.remove::<Vel>(e), Some(Vel(0.0, 1.0)));
        assert!(
            world.is_alive(e),
            "an entity with no components is still alive"
        );
    }

    #[test]
    fn entity_can_go_bare_and_back() {
        let world = World::new();
        let keep = world.spawn_with((Pos(7.0, 7.0),));
        let e = world.spawn_with((Pos(1.0, 1.0),));
        assert_eq!(world.remove::<Pos>(e), Some(Pos(1.0, 1.0)));
        assert!(world.is_alive(e));
        assert_eq!(world.query::<Entity>().iter().collect::<Vec<_>>(), [keep]);
        assert!(world.insert(e, (Vel(2.0, 2.0),)));
        assert_eq!(*world.get::<Vel>(e).unwrap(), Vel(2.0, 2.0));
        assert_eq!(world.get::<Pos>(keep).unwrap().0, 7.0);
        assert!(world.despawn(e));
        let bare = world.spawn();
        assert!(world.despawn(bare));
        assert_eq!(world.entity_count(), 1);
    }

    #[test]
    fn moving_one_entity_keeps_its_neighbours_addressable() {
        // Archetype moves swap-remove rows; the entity swapped into the hole
        // must have its location updated.
        let world = World::new();
        let es: Vec<_> = (0..10)
            .map(|i| world.spawn_with((Pos(i as f32, 0.0),)))
            .collect();
        world.insert(es[0], (Vel(0.0, 0.0),));
        world.remove::<Pos>(es[3]);
        world.despawn(es[5]);
        for (i, &e) in es.iter().enumerate() {
            match i {
                3 => assert!(world.get::<Pos>(e).is_none()),
                5 => assert!(!world.is_alive(e)),
                _ => assert_eq!(world.get::<Pos>(e).unwrap().0, i as f32, "entity {i}"),
            }
        }
    }

    #[test]
    fn despawn_and_world_drop_drop_every_component_once() {
        let drops = Arc::new(AtomicUsize::new(0));
        let world = World::new();
        let es: Vec<_> = (0..10)
            .map(|_| world.spawn_with((Tracked(drops.clone()),)))
            .collect();
        for e in &es[..4] {
            world.despawn(*e);
        }
        assert_eq!(drops.load(Ordering::SeqCst), 4);
        world.remove::<Tracked>(es[4]); // returned value dropped here
        assert_eq!(drops.load(Ordering::SeqCst), 5);
        drop(world);
        assert_eq!(drops.load(Ordering::SeqCst), 10);
    }

    #[test]
    fn zero_sized_and_heap_components() {
        let world = World::new();
        let e = world.spawn_with((Frozen, Name("ice".repeat(100))));
        assert!(world.has::<Frozen>(e));
        assert_eq!(world.get::<Name>(e).unwrap().0.len(), 300);
        assert_eq!(world.remove::<Frozen>(e), Some(Frozen));
        assert_eq!(world.get::<Name>(e).unwrap().0.len(), 300);
    }

    #[test]
    #[should_panic(expected = "more than once")]
    fn duplicate_bundle_component_panics() {
        World::new().spawn_with((Pos(0.0, 0.0), Pos(1.0, 1.0)));
    }

    #[test]
    fn spawn_batch_spawns_all() {
        let world = World::new();
        let es = world.spawn_batch((0..1000).map(|i| (Pos(i as f32, 0.0), Vel(1.0, 0.0))));
        assert_eq!(es.len(), 1000);
        assert_eq!(world.entity_count(), 1000);
        assert_eq!(world.get::<Pos>(es[999]).unwrap().0, 999.0);
    }

    // ── Queries ───────────────────────────────────────────────────────────

    fn sample_world() -> World {
        let world = World::new();
        world.spawn_with((Pos(0.0, 0.0), Vel(1.0, 0.0)));
        world.spawn_with((Pos(10.0, 0.0), Vel(0.0, 1.0), Frozen));
        world.spawn_with((Pos(20.0, 0.0),));
        world.spawn_with((Vel(5.0, 5.0),));
        world.spawn();
        world
    }

    #[test]
    fn query_visits_every_matching_entity_across_archetypes() {
        let world = sample_world();
        assert_eq!(world.query::<&Pos>().count(), 3);
        assert_eq!(world.query::<&Vel>().iter().count(), 3);
        assert_eq!(world.query::<(&Pos, &Vel)>().iter().count(), 2);
        assert_eq!(
            world.query::<Entity>().iter().count(),
            4,
            "every entity with components; the bare one has no row"
        );
        assert_eq!(world.entity_count(), 5);
        let mut xs: Vec<f32> = world.query::<&Pos>().iter().map(|p| p.0).collect();
        xs.sort_by(f32::total_cmp);
        assert_eq!(xs, [0.0, 10.0, 20.0]);
    }

    #[test]
    fn query_with_and_without_filters() {
        let world = sample_world();
        assert_eq!(world.query::<(&Pos, With<Vel>)>().iter().count(), 2);
        assert_eq!(world.query::<(&Pos, Without<Vel>)>().iter().count(), 1);
        assert_eq!(
            world
                .query::<(&Pos, &Vel, Without<Frozen>)>()
                .iter()
                .count(),
            1
        );
        assert_eq!(world.query::<(Entity, With<Frozen>)>().iter().count(), 1);
    }

    #[test]
    fn optional_query_terms() {
        let world = sample_world();
        let mut seen: Vec<(f32, bool)> = world
            .query::<(&Pos, Option<&Vel>)>()
            .iter()
            .map(|(p, v)| (p.0, v.is_some()))
            .collect();
        seen.sort_by(|a, b| a.0.total_cmp(&b.0));
        assert_eq!(seen, [(0.0, true), (10.0, true), (20.0, false)]);
        for (_, vel) in world.query::<(&Pos, Option<&mut Vel>)>().iter() {
            if let Some(v) = vel {
                v.0 = -1.0;
            }
        }
        assert_eq!(
            world.query::<&Vel>().iter().filter(|v| v.0 == -1.0).count(),
            2
        );
    }

    #[test]
    fn mutable_query_writes_persist() {
        let world = sample_world();
        for (pos, vel, _) in world.query::<(&mut Pos, &Vel, Without<Frozen>)>().iter() {
            pos.0 += vel.0;
            pos.1 += vel.1;
        }
        let moved: Vec<Pos> = world.query::<&Pos>().iter().copied().collect();
        assert!(moved.contains(&Pos(1.0, 0.0)), "unfrozen mover advanced");
        assert!(moved.contains(&Pos(10.0, 0.0)), "frozen mover untouched");
    }

    #[test]
    fn query_yields_entity_handles_that_resolve() {
        let world = sample_world();
        let found: Vec<Entity> = world
            .query::<(Entity, &Pos)>()
            .iter()
            .map(|(e, _)| e)
            .collect();
        for e in found {
            assert!(world.has::<Pos>(e));
            assert!(
                world.get::<Pos>(e).is_some(),
                "shared get alongside nothing"
            );
        }
    }

    #[test]
    fn size_hint_is_exact() {
        let world = sample_world();
        let mut q = world.query::<&Pos>();
        let mut it = q.iter();
        assert_eq!(it.len(), 3);
        it.next();
        assert_eq!(it.len(), 2);
    }

    #[test]
    fn parallel_readers_and_disjoint_writers_coexist() {
        let world = sample_world();
        let reads = world.query::<&Pos>();
        let more_reads = world.query::<(&Pos, Option<&Frozen>)>();
        let disjoint_write = world.query::<&mut Vel>();
        let pos_ref = world.get::<Pos>(
            world
                .query::<(Entity, With<Pos>)>()
                .iter()
                .next()
                .unwrap()
                .0,
        );
        drop((reads, more_reads, disjoint_write, pos_ref));
        assert!(world.all_columns_free());
    }

    fn panics(f: impl FnOnce()) -> bool {
        catch_unwind(AssertUnwindSafe(f)).is_err()
    }

    #[test]
    fn conflicting_access_panics_and_leaks_no_borrows() {
        let world = sample_world();
        let e = world
            .query::<(Entity, With<Pos>)>()
            .iter()
            .next()
            .unwrap()
            .0;

        assert!(
            panics(|| drop(world.query::<(&mut Pos, &Pos)>())),
            "self-conflict"
        );
        assert!(
            panics(|| drop(world.query::<(&Vel, &mut Pos, &mut Pos)>())),
            "double write"
        );
        assert!(world.all_columns_free(), "rolled back after failed borrow");

        {
            let _writer = world.query::<&mut Pos>();
            assert!(panics(|| drop(world.query::<&Pos>())), "read while written");
            assert!(panics(|| drop(world.get::<Pos>(e))), "get while written");
            let _ok = world.query::<&Vel>(); // different column: fine
        }
        {
            let _reader = world.get::<Pos>(e).unwrap();
            assert!(
                panics(|| drop(world.get_mut::<Pos>(e))),
                "get_mut while read"
            );
            assert!(
                panics(|| drop(world.query::<&mut Pos>())),
                "write while read"
            );
            let _also_reading = world.query::<&Pos>();
        }
        assert!(world.all_columns_free());
        // Everything usable again.
        assert_eq!(world.query::<&mut Pos>().iter().count(), 3);
    }

    #[test]
    fn queries_from_many_threads() {
        let world = Arc::new(World::new());
        world.spawn_batch((0..10_000).map(|i| (Pos(i as f32, 0.0), Vel(1.0, 1.0))));
        let threads: Vec<_> = (0..4)
            .map(|t| {
                let w = Arc::clone(&world);
                std::thread::spawn(move || {
                    if t == 0 {
                        // One writer of Vel alongside readers of Pos.
                        for v in w.query::<&mut Vel>().iter() {
                            v.0 = 2.0;
                        }
                        0.0
                    } else {
                        w.query::<&Pos>().iter().map(|p| p.0 as f64).sum::<f64>()
                    }
                })
            })
            .collect();
        let sums: Vec<f64> = threads.into_iter().map(|t| t.join().unwrap()).collect();
        let expected = (0..10_000).map(|i| i as f64).sum::<f64>();
        assert!(sums[1..].iter().all(|&s| s == expected));
        assert!(world.query::<&Vel>().iter().all(|v| v.0 == 2.0));
    }

    // ── Randomised model check ───────────────────────────────────────────

    /// Drives random spawns/inserts/removes/despawns and checks the world
    /// against a plain HashMap model after every step.
    #[test]
    fn random_operations_match_model() {
        #[derive(Default, Clone, Debug, PartialEq)]
        struct Model {
            pos: Option<Pos>,
            vel: Option<Vel>,
            name: Option<Name>,
        }
        let world = World::new();
        let mut model: HashMap<Entity, Model> = HashMap::new();
        let mut dead: Vec<Entity> = Vec::new();
        let mut rng = 0x2545_F491_4F6C_DD1Du64;
        let mut next = |n: u64| {
            rng ^= rng << 13;
            rng ^= rng >> 7;
            rng ^= rng << 17;
            rng % n
        };

        for step in 0..5000u32 {
            let live: Vec<Entity> = model.keys().copied().collect();
            let pick = |r: u64| live[(r % live.len().max(1) as u64) as usize];
            let f = step as f32;
            match next(8) {
                0 | 1 => {
                    let m = Model {
                        pos: (next(2) == 0).then_some(Pos(f, 0.0)),
                        vel: (next(2) == 0).then_some(Vel(0.0, f)),
                        name: None,
                    };
                    let e = match (m.pos, m.vel) {
                        (Some(p), Some(v)) => world.spawn_with((p, v)),
                        (Some(p), None) => world.spawn_with((p,)),
                        (None, Some(v)) => world.spawn_with((v,)),
                        (None, None) => world.spawn(),
                    };
                    model.insert(e, m);
                }
                2 if !live.is_empty() => {
                    let e = pick(next(1 << 30));
                    assert!(world.insert(e, (Name(format!("n{step}")),)));
                    model.get_mut(&e).unwrap().name = Some(Name(format!("n{step}")));
                }
                3 if !live.is_empty() => {
                    let e = pick(next(1 << 30));
                    assert!(world.insert(e, (Pos(-f, -f), Vel(f, f))));
                    let m = model.get_mut(&e).unwrap();
                    m.pos = Some(Pos(-f, -f));
                    m.vel = Some(Vel(f, f));
                }
                4 if !live.is_empty() => {
                    let e = pick(next(1 << 30));
                    let m = model.get_mut(&e).unwrap();
                    assert_eq!(world.remove::<Pos>(e), m.pos.take());
                }
                5 if !live.is_empty() => {
                    let e = pick(next(1 << 30));
                    let m = model.get_mut(&e).unwrap();
                    assert_eq!(world.remove::<Name>(e), m.name.take());
                }
                6 if !live.is_empty() => {
                    let e = pick(next(1 << 30));
                    assert!(world.despawn(e));
                    model.remove(&e);
                    dead.push(e);
                }
                _ => {
                    for (p, v) in world.query::<(&mut Pos, &Vel)>().iter() {
                        p.0 += v.0;
                    }
                    for m in model.values_mut() {
                        if let (Some(p), Some(v)) = (&mut m.pos, &m.vel) {
                            p.0 += v.0;
                        }
                    }
                }
            }

            if step % 50 == 0 || step == 4999 {
                assert_eq!(world.entity_count(), model.len());
                for (&e, m) in &model {
                    assert_eq!(world.get::<Pos>(e).map(|r| *r), m.pos, "pos of {e:?}");
                    assert_eq!(world.get::<Vel>(e).map(|r| *r), m.vel, "vel of {e:?}");
                    assert_eq!(
                        world.get::<Name>(e).map(|r| r.clone()),
                        m.name,
                        "name of {e:?}"
                    );
                }
                for &e in &dead {
                    assert!(!world.is_alive(e));
                }
                let queried: usize = world.query::<(&Pos, &Vel)>().count();
                let expected = model
                    .values()
                    .filter(|m| m.pos.is_some() && m.vel.is_some())
                    .count();
                assert_eq!(queried, expected);
                let with_components = model
                    .values()
                    .filter(|m| m.pos.is_some() || m.vel.is_some() || m.name.is_some())
                    .count();
                assert_eq!(world.query::<Entity>().iter().count(), with_components);
            }
        }
        assert!(world.all_columns_free());
    }
}
