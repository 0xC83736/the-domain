//! Query API — iterate over entities possessing a specific component set.
//!
//! ```
//! use nexus_ecs::{World, Entity, Without};
//! # #[derive(Debug, PartialEq)] struct Position(f32);
//! # struct Velocity(f32);
//! # struct Frozen;
//! let world = World::new();
//! world.spawn_with((Position(0.0), Velocity(2.0)));
//! world.spawn_with((Position(5.0), Velocity(1.0), Frozen));
//!
//! for (pos, vel, _) in world.query::<(&mut Position, &Velocity, Without<Frozen>)>().iter() {
//!     pos.0 += vel.0;
//! }
//! let moved: Vec<f32> = world.query::<&Position>().iter().map(|p| p.0).collect();
//! assert!(moved.contains(&2.0) && moved.contains(&5.0));
//! ```
//!
//! A query term is `&T` (read), `&mut T` (write), `Option<&T>` /
//! `Option<&mut T>` (component if present), [`Entity`] (the entity's
//! handle), or the filters [`With<T>`] / [`Without<T>`]; tuples of up to 12
//! terms combine them.  Queries only ever visit entities that have at least
//! one component (component-less entities are tracked by the allocator
//! alone), so `query::<Entity>()` lists every entity *with components*.
//!
//! Access is checked at runtime, per component column: a query may run
//! alongside other queries and [`crate::Ref`]s (on any thread) as long as
//! none of them writes a column another one reads or writes.  A conflict
//! panics when the query is created, never silently aliases.

use std::any::{type_name, TypeId};
use std::marker::PhantomData;

use parking_lot::RwLockReadGuard;

use crate::archetype::Archetype;
use crate::component::Component;
use crate::entity::Entity;
use crate::world::Inner;

/// A set of components (and filters) a query fetches per entity.
///
/// Implemented for the query terms listed in the [module docs](self) and
/// tuples of them; not meant to be implemented outside this crate.
///
/// # Safety
/// `try_borrow` must claim (and `release` give back) every column that
/// `get` reads or writes, with the matching access mode.
pub unsafe trait Query {
    /// What the query yields for each matching entity.
    type Item<'w>;
    #[doc(hidden)]
    type Fetch: Copy;
    #[doc(hidden)]
    fn matches(archetype: &Archetype) -> bool;
    /// Claim this query's columns in a matching archetype.  On failure
    /// nothing remains claimed.
    #[doc(hidden)]
    fn try_borrow(archetype: &Archetype) -> bool;
    #[doc(hidden)]
    fn release(archetype: &Archetype);
    #[doc(hidden)]
    fn fetch(archetype: &Archetype) -> Self::Fetch;
    /// # Safety
    /// `fetch` must come from a matching archetype whose columns this query
    /// has borrowed for at least `'w`, and `row` must be in bounds.
    #[doc(hidden)]
    unsafe fn get<'w>(fetch: Self::Fetch, row: usize) -> Self::Item<'w>;
}

fn column_of<T: Component>(a: &Archetype) -> &crate::archetype::Column {
    a.column(TypeId::of::<T>())
        .expect("query term used on a non-matching archetype")
}

// SAFETY: claims T's column shared; `get` only reads it.
unsafe impl<T: Component> Query for &T {
    type Item<'w> = &'w T;
    type Fetch = *const T;
    fn matches(a: &Archetype) -> bool {
        a.has(TypeId::of::<T>())
    }
    fn try_borrow(a: &Archetype) -> bool {
        column_of::<T>(a).borrow.borrow()
    }
    fn release(a: &Archetype) {
        column_of::<T>(a).borrow.release()
    }
    fn fetch(a: &Archetype) -> *const T {
        column_of::<T>(a).as_ptr().cast()
    }
    unsafe fn get<'w>(fetch: *const T, row: usize) -> &'w T {
        &*fetch.add(row)
    }
}

// SAFETY: claims T's column exclusively; each row is yielded at most once
// per iteration, so the `&mut`s never alias.
unsafe impl<T: Component> Query for &mut T {
    type Item<'w> = &'w mut T;
    type Fetch = *mut T;
    fn matches(a: &Archetype) -> bool {
        a.has(TypeId::of::<T>())
    }
    fn try_borrow(a: &Archetype) -> bool {
        column_of::<T>(a).borrow.borrow_mut()
    }
    fn release(a: &Archetype) {
        column_of::<T>(a).borrow.release_mut()
    }
    fn fetch(a: &Archetype) -> *mut T {
        column_of::<T>(a).as_ptr().cast()
    }
    unsafe fn get<'w>(fetch: *mut T, row: usize) -> &'w mut T {
        &mut *fetch.add(row)
    }
}

// SAFETY: as `&T`, only where the column exists.
unsafe impl<T: Component> Query for Option<&T> {
    type Item<'w> = Option<&'w T>;
    type Fetch = Option<*const T>;
    fn matches(_: &Archetype) -> bool {
        true
    }
    fn try_borrow(a: &Archetype) -> bool {
        a.column(TypeId::of::<T>())
            .is_none_or(|c| c.borrow.borrow())
    }
    fn release(a: &Archetype) {
        if let Some(c) = a.column(TypeId::of::<T>()) {
            c.borrow.release()
        }
    }
    fn fetch(a: &Archetype) -> Option<*const T> {
        a.column(TypeId::of::<T>())
            .map(|c| c.as_ptr().cast_const().cast())
    }
    unsafe fn get<'w>(fetch: Option<*const T>, row: usize) -> Option<&'w T> {
        fetch.map(|p| &*p.add(row))
    }
}

// SAFETY: as `&mut T`, only where the column exists.
unsafe impl<T: Component> Query for Option<&mut T> {
    type Item<'w> = Option<&'w mut T>;
    type Fetch = Option<*mut T>;
    fn matches(_: &Archetype) -> bool {
        true
    }
    fn try_borrow(a: &Archetype) -> bool {
        a.column(TypeId::of::<T>())
            .is_none_or(|c| c.borrow.borrow_mut())
    }
    fn release(a: &Archetype) {
        if let Some(c) = a.column(TypeId::of::<T>()) {
            c.borrow.release_mut()
        }
    }
    fn fetch(a: &Archetype) -> Option<*mut T> {
        a.column(TypeId::of::<T>()).map(|c| c.as_ptr().cast())
    }
    unsafe fn get<'w>(fetch: Option<*mut T>, row: usize) -> Option<&'w mut T> {
        fetch.map(|p| &mut *p.add(row))
    }
}

// SAFETY: reads only the archetype's entity list, which can't change while
// the structure lock is held shared.
unsafe impl Query for Entity {
    type Item<'w> = Entity;
    type Fetch = *const Entity;
    fn matches(_: &Archetype) -> bool {
        true
    }
    fn try_borrow(_: &Archetype) -> bool {
        true
    }
    fn release(_: &Archetype) {}
    fn fetch(a: &Archetype) -> *const Entity {
        a.entities().as_ptr()
    }
    unsafe fn get<'w>(fetch: *const Entity, row: usize) -> Self::Item<'w> {
        *fetch.add(row)
    }
}

/// Filter: only entities that have component `T` (without fetching it).
pub struct With<T>(PhantomData<fn() -> T>);

/// Filter: only entities that do *not* have component `T`.
pub struct Without<T>(PhantomData<fn() -> T>);

// SAFETY: touches no column data.
unsafe impl<T: Component> Query for With<T> {
    type Item<'w> = ();
    type Fetch = ();
    fn matches(a: &Archetype) -> bool {
        a.has(TypeId::of::<T>())
    }
    fn try_borrow(_: &Archetype) -> bool {
        true
    }
    fn release(_: &Archetype) {}
    fn fetch(_: &Archetype) {}
    unsafe fn get<'w>(_: (), _: usize) -> Self::Item<'w> {}
}

// SAFETY: touches no column data.
unsafe impl<T: Component> Query for Without<T> {
    type Item<'w> = ();
    type Fetch = ();
    fn matches(a: &Archetype) -> bool {
        !a.has(TypeId::of::<T>())
    }
    fn try_borrow(_: &Archetype) -> bool {
        true
    }
    fn release(_: &Archetype) {}
    fn fetch(_: &Archetype) {}
    unsafe fn get<'w>(_: (), _: usize) -> Self::Item<'w> {}
}

macro_rules! impl_query_tuple {
    ($($Q:ident),*) => {
        // SAFETY: borrows/releases exactly the union of the members'
        // columns; a member conflicting with another (e.g. `(&mut A, &A)`)
        // fails `try_borrow`, which then rolls back.
        #[allow(non_snake_case, unused_variables, clippy::unused_unit)]
        unsafe impl<$($Q: Query),*> Query for ($($Q,)*) {
            type Item<'w> = ($($Q::Item<'w>,)*);
            type Fetch = ($($Q::Fetch,)*);
            fn matches(a: &Archetype) -> bool {
                true $(&& $Q::matches(a))*
            }
            fn try_borrow(a: &Archetype) -> bool {
                let borrows: &[fn(&Archetype) -> bool] = &[$($Q::try_borrow),*];
                let releases: &[fn(&Archetype)] = &[$($Q::release),*];
                for (i, borrow) in borrows.iter().enumerate() {
                    if !borrow(a) {
                        releases[..i].iter().for_each(|release| release(a));
                        return false;
                    }
                }
                true
            }
            fn release(a: &Archetype) {
                $($Q::release(a);)*
            }
            fn fetch(a: &Archetype) -> Self::Fetch {
                ($($Q::fetch(a),)*)
            }
            unsafe fn get<'w>(fetch: Self::Fetch, row: usize) -> Self::Item<'w> {
                let ($($Q,)*) = fetch;
                ($(<$Q as Query>::get($Q, row),)*)
            }
        }
    };
}

impl_query_tuple!();
impl_query_tuple!(A);
impl_query_tuple!(A, B);
impl_query_tuple!(A, B, C);
impl_query_tuple!(A, B, C, D);
impl_query_tuple!(A, B, C, D, E);
impl_query_tuple!(A, B, C, D, E, F);
impl_query_tuple!(A, B, C, D, E, F, G);
impl_query_tuple!(A, B, C, D, E, F, G, H);
impl_query_tuple!(A, B, C, D, E, F, G, H, I);
impl_query_tuple!(A, B, C, D, E, F, G, H, I, J);
impl_query_tuple!(A, B, C, D, E, F, G, H, I, J, K);
impl_query_tuple!(A, B, C, D, E, F, G, H, I, J, K, L);

/// A live query: holds the world's structure lock (shared) and this
/// query's column borrows until dropped.  Obtain with [`crate::World::query`].
///
/// While it is alive, structural changes to the world (spawn, despawn,
/// insert, remove) from the *same thread* would deadlock — queue them in a
/// [`crate::CommandBuffer`] and apply it after the query is dropped.
pub struct QueryBorrow<'w, Q: Query> {
    world: RwLockReadGuard<'w, Inner>,
    _query: PhantomData<fn() -> Q>,
}

impl<'w, Q: Query> QueryBorrow<'w, Q> {
    pub(crate) fn new(world: RwLockReadGuard<'w, Inner>) -> Self {
        let archetypes = world.archetypes();
        for (i, a) in archetypes.iter().enumerate() {
            if Q::matches(a) && !Q::try_borrow(a) {
                for earlier in archetypes[..i].iter().filter(|a| Q::matches(a)) {
                    Q::release(earlier);
                }
                panic!(
                    "nexus_ecs: query `{}` conflicts with a component borrow that is still \
                     alive (another query or Ref/RefMut writes a column this query uses, or \
                     the query itself names a component both mutably and immutably)",
                    type_name::<Q>()
                );
            }
        }
        Self {
            world,
            _query: PhantomData,
        }
    }

    /// Iterate over all matching entities.
    pub fn iter(&mut self) -> QueryIter<'_, Q> {
        QueryIter {
            archetypes: self.world.archetypes().iter(),
            fetch: None,
            row: 0,
            len: 0,
        }
    }

    /// Number of matching entities.
    pub fn count(&self) -> usize {
        self.world
            .archetypes()
            .iter()
            .filter(|a| Q::matches(a))
            .map(Archetype::len)
            .sum()
    }
}

impl<'w, 'q, Q: Query> IntoIterator for &'q mut QueryBorrow<'w, Q> {
    type Item = Q::Item<'q>;
    type IntoIter = QueryIter<'q, Q>;
    fn into_iter(self) -> Self::IntoIter {
        self.iter()
    }
}

impl<Q: Query> Drop for QueryBorrow<'_, Q> {
    fn drop(&mut self) {
        for a in self.world.archetypes().iter().filter(|a| Q::matches(a)) {
            Q::release(a);
        }
    }
}

/// Iterator over a [`QueryBorrow`]'s matching entities.
pub struct QueryIter<'q, Q: Query> {
    archetypes: std::slice::Iter<'q, Archetype>,
    fetch: Option<Q::Fetch>,
    row: usize,
    len: usize,
}

impl<'q, Q: Query> Iterator for QueryIter<'q, Q> {
    type Item = Q::Item<'q>;

    #[inline]
    fn next(&mut self) -> Option<Self::Item> {
        loop {
            if let Some(fetch) = self.fetch {
                if self.row < self.len {
                    let row = self.row;
                    self.row += 1;
                    // SAFETY: the archetype matched, its columns are borrowed
                    // by the QueryBorrow this iterator mutably borrows, and
                    // row < len.  Each row is yielded once.
                    return Some(unsafe { Q::get(fetch, row) });
                }
            }
            let archetype = self.archetypes.next()?;
            if Q::matches(archetype) && !archetype.is_empty() {
                self.fetch = Some(Q::fetch(archetype));
                self.row = 0;
                self.len = archetype.len();
            } else {
                self.fetch = None;
            }
        }
    }

    fn size_hint(&self) -> (usize, Option<usize>) {
        let here = if self.fetch.is_some() {
            self.len - self.row
        } else {
            0
        };
        let rest: usize = self
            .archetypes
            .clone()
            .filter(|a| Q::matches(a))
            .map(Archetype::len)
            .sum();
        (here + rest, Some(here + rest))
    }
}

impl<Q: Query> ExactSizeIterator for QueryIter<'_, Q> {}
