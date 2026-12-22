//! Archetype storage — contiguous component arrays grouped by type signature.
//!
//! Each unique set of component types forms one [`Archetype`]: a table whose
//! rows are entities and whose columns are component types.  Every column
//! is a type-erased, correctly aligned array of one component type (a
//! [`Column`]), so iterating a query walks plain contiguous memory.
//!
//! Columns carry an [`AtomicBorrow`] flag.  Queries and component refs take
//! the world's structure lock *shared*, then claim columns through these
//! flags: any number of readers, or one writer, per column.  Structural
//! changes (spawn, insert, remove, despawn) take the structure lock
//! *exclusively*, so they never overlap a live borrow.

use std::alloc::{self, Layout};
use std::any::TypeId;
use std::ptr::{self, NonNull};
use std::sync::atomic::{AtomicUsize, Ordering};

use crate::component::TypeInfo;
use crate::entity::Entity;

/// Runtime read/write borrow flag (one per column).
///
/// The high bit marks an exclusive borrow; the remaining bits count shared
/// borrows.
pub(crate) struct AtomicBorrow(AtomicUsize);

impl AtomicBorrow {
    const UNIQUE: usize = !(usize::MAX >> 1);

    const fn new() -> Self {
        Self(AtomicUsize::new(0))
    }

    /// Take a shared borrow.  Fails if the column is exclusively borrowed.
    pub fn borrow(&self) -> bool {
        let prev = self.0.fetch_add(1, Ordering::Acquire);
        if prev & Self::UNIQUE != 0 {
            self.0.fetch_sub(1, Ordering::Release);
            return false;
        }
        assert!(
            prev + 1 < Self::UNIQUE,
            "nexus_ecs: too many shared borrows of one column"
        );
        true
    }

    /// Take an exclusive borrow.  Fails if the column is borrowed at all.
    pub fn borrow_mut(&self) -> bool {
        self.0
            .compare_exchange(0, Self::UNIQUE, Ordering::Acquire, Ordering::Relaxed)
            .is_ok()
    }

    pub fn release(&self) {
        let prev = self.0.fetch_sub(1, Ordering::Release);
        debug_assert!(
            prev & !Self::UNIQUE != 0,
            "released an unheld shared borrow"
        );
    }

    pub fn release_mut(&self) {
        // fetch_and rather than store(0): a concurrent failed `borrow`
        // may have bumped the count transiently and will undo it itself.
        let prev = self.0.fetch_and(!Self::UNIQUE, Ordering::Release);
        debug_assert!(
            prev & Self::UNIQUE != 0,
            "released an unheld exclusive borrow"
        );
    }

    #[cfg(test)]
    fn is_free(&self) -> bool {
        self.0.load(Ordering::Acquire) == 0
    }
}

/// Type-erased, correctly aligned growable array of one component type.
///
/// Owns its values: they are dropped when removed with
/// [`Column::swap_remove_drop`] or when the column itself is dropped.
pub struct Column {
    info: TypeInfo,
    ptr: NonNull<u8>,
    len: usize,
    cap: usize,
    pub(crate) borrow: AtomicBorrow,
}

// SAFETY: a column only ever stores values of one `Component` type, and
// `Component: Send + Sync`.  Aliasing is governed by the world lock and the
// column's borrow flag.
unsafe impl Send for Column {}
unsafe impl Sync for Column {}

impl Column {
    pub(crate) fn new(info: TypeInfo) -> Self {
        let layout = info.layout();
        let (ptr, cap) = if layout.size() == 0 {
            // Zero-sized components never allocate; any aligned, non-null
            // pointer is valid for them.
            (Self::dangling(layout), usize::MAX)
        } else {
            (Self::dangling(layout), 0)
        };
        Self {
            info,
            ptr,
            len: 0,
            cap,
            borrow: AtomicBorrow::new(),
        }
    }

    fn dangling(layout: Layout) -> NonNull<u8> {
        // Aligned, non-null, never dereferenced for size > 0 until allocated.
        NonNull::new(ptr::without_provenance_mut(layout.align())).expect("alignment is non-zero")
    }

    #[inline]
    pub fn info(&self) -> TypeInfo {
        self.info
    }

    #[inline]
    pub fn len(&self) -> usize {
        self.len
    }

    #[inline]
    pub fn is_empty(&self) -> bool {
        self.len == 0
    }

    /// Base pointer of the array (valid for `len` items).
    #[inline]
    pub(crate) fn as_ptr(&self) -> *mut u8 {
        self.ptr.as_ptr()
    }

    /// Pointer to `row`.  `row` may equal `len` (one past the end).
    #[inline]
    pub(crate) fn ptr_at(&self, row: usize) -> *mut u8 {
        debug_assert!(row <= self.len);
        // SAFETY: row <= len <= cap, so the offset stays within (or one past)
        // the allocation; for ZSTs the offset is zero.
        unsafe { self.ptr.as_ptr().add(row * self.info.layout().size()) }
    }

    fn array_layout(&self, cap: usize) -> Layout {
        let item = self.info.layout();
        let size = item
            .size()
            .checked_mul(cap)
            .expect("nexus_ecs: column capacity overflow");
        Layout::from_size_align(size, item.align()).expect("nexus_ecs: column layout overflow")
    }

    pub(crate) fn reserve(&mut self, additional: usize) {
        let needed = self
            .len
            .checked_add(additional)
            .expect("nexus_ecs: column length overflow");
        if needed <= self.cap {
            return;
        }
        let new_cap = needed.max(self.cap.saturating_mul(2)).max(4);
        let new_layout = self.array_layout(new_cap);
        // SAFETY: size > 0 here (ZST columns have cap == usize::MAX), and
        // the old layout, when cap > 0, is exactly what we allocated before.
        let new_ptr = unsafe {
            if self.cap == 0 {
                alloc::alloc(new_layout)
            } else {
                alloc::realloc(
                    self.ptr.as_ptr(),
                    self.array_layout(self.cap),
                    new_layout.size(),
                )
            }
        };
        self.ptr = NonNull::new(new_ptr).unwrap_or_else(|| alloc::handle_alloc_error(new_layout));
        self.cap = new_cap;
    }

    /// Append the value at `src`, taking ownership of it.
    ///
    /// # Safety
    /// `src` must point to a valid value of this column's type, which the
    /// caller must not use or drop afterwards.
    pub(crate) unsafe fn push(&mut self, src: *const u8) {
        self.reserve(1);
        ptr::copy_nonoverlapping(src, self.ptr_at(self.len), self.info.layout().size());
        self.len += 1;
    }

    /// Move the last item into `row` (no-op if `row` is the last), shrinking
    /// the column by one.  The value previously at `row` must already have
    /// been moved out or dropped.
    unsafe fn fill_hole(&mut self, row: usize) {
        let last = self.len - 1;
        if row != last {
            ptr::copy_nonoverlapping(
                self.ptr_at(last),
                self.ptr_at(row),
                self.info.layout().size(),
            );
        }
        self.len = last;
    }

    /// Drop the value at `row` and swap the last value into its place.
    pub(crate) fn swap_remove_drop(&mut self, row: usize) {
        assert!(row < self.len, "Column: row {row} out of bounds");
        // SAFETY: row is in bounds and initialised; it is filled right after.
        unsafe {
            self.info.drop_in_place(self.ptr_at(row));
            self.fill_hole(row);
        }
    }

    /// Move the value at `row` to the end of `dst` (same component type)
    /// and swap the last value into its place.
    pub(crate) fn swap_remove_into(&mut self, row: usize, dst: &mut Column) {
        assert!(row < self.len, "Column: row {row} out of bounds");
        assert_eq!(
            self.info, dst.info,
            "Column: moving between different types"
        );
        // SAFETY: row is in bounds; ownership moves to dst, then the hole is filled.
        unsafe {
            dst.push(self.ptr_at(row));
            self.fill_hole(row);
        }
    }

    /// Move the value at `row` out into `out` and swap the last value into
    /// its place.
    ///
    /// # Safety
    /// `out` must be valid for writes of this column's type; the caller
    /// takes ownership of the written value.
    pub(crate) unsafe fn swap_remove_take(&mut self, row: usize, out: *mut u8) {
        assert!(row < self.len, "Column: row {row} out of bounds");
        ptr::copy_nonoverlapping(self.ptr_at(row), out, self.info.layout().size());
        self.fill_hole(row);
    }

    /// Drop the value at `row` and move the value at `src` into its place.
    ///
    /// # Safety
    /// Same as [`Column::push`] for `src`.
    pub(crate) unsafe fn replace(&mut self, row: usize, src: *const u8) {
        assert!(row < self.len, "Column: row {row} out of bounds");
        let dst = self.ptr_at(row);
        self.info.drop_in_place(dst);
        ptr::copy_nonoverlapping(src, dst, self.info.layout().size());
    }

    /// Typed shared access to `row` (bounds and type checked).
    pub fn get<T: 'static>(&self, row: usize) -> &T {
        assert_eq!(self.info.id(), TypeId::of::<T>(), "Column: wrong type");
        assert!(row < self.len, "Column: row {row} out of bounds");
        // SAFETY: the type matches, the row is initialised and the storage
        // is aligned for T by construction.
        unsafe { &*self.ptr_at(row).cast::<T>() }
    }

    /// Typed exclusive access to `row` (bounds and type checked).
    pub fn get_mut<T: 'static>(&mut self, row: usize) -> &mut T {
        assert_eq!(self.info.id(), TypeId::of::<T>(), "Column: wrong type");
        assert!(row < self.len, "Column: row {row} out of bounds");
        // SAFETY: as in `get`, plus `&mut self` guarantees exclusivity.
        unsafe { &mut *self.ptr_at(row).cast::<T>() }
    }
}

impl Drop for Column {
    fn drop(&mut self) {
        for row in 0..self.len {
            // SAFETY: rows 0..len are initialised and dropped exactly once.
            unsafe { self.info.drop_in_place(self.ptr_at(row)) };
        }
        if self.info.layout().size() != 0 && self.cap != 0 {
            // SAFETY: allocated in `reserve` with exactly this layout.
            unsafe { alloc::dealloc(self.ptr.as_ptr(), self.array_layout(self.cap)) };
        }
    }
}

/// One archetype: a table where each row is an entity and each column is a
/// component type.  Columns are kept sorted by `TypeId`.
pub struct Archetype {
    types: Box<[TypeId]>,
    columns: Box<[Column]>,
    entities: Vec<Entity>,
}

impl Archetype {
    /// Create an archetype for `infos`, which must be sorted and free of
    /// duplicates.
    pub(crate) fn new(infos: &[TypeInfo]) -> Self {
        debug_assert!(infos.windows(2).all(|w| w[0] < w[1]));
        Self {
            types: infos.iter().map(TypeInfo::id).collect(),
            columns: infos.iter().map(|&i| Column::new(i)).collect(),
            entities: Vec::new(),
        }
    }

    /// The component types of this archetype, sorted by `TypeId`.
    #[inline]
    pub fn types(&self) -> &[TypeId] {
        &self.types
    }

    pub(crate) fn type_infos(&self) -> impl Iterator<Item = TypeInfo> + '_ {
        self.columns.iter().map(Column::info)
    }

    #[inline]
    pub fn len(&self) -> usize {
        self.entities.len()
    }

    #[inline]
    pub fn is_empty(&self) -> bool {
        self.entities.is_empty()
    }

    #[inline]
    pub fn entities(&self) -> &[Entity] {
        &self.entities
    }

    #[inline]
    pub fn has(&self, id: TypeId) -> bool {
        self.column_index(id).is_some()
    }

    #[inline]
    fn column_index(&self, id: TypeId) -> Option<usize> {
        self.types.binary_search(&id).ok()
    }

    #[inline]
    pub fn column(&self, id: TypeId) -> Option<&Column> {
        self.column_index(id).map(|i| &self.columns[i])
    }

    #[inline]
    pub(crate) fn column_mut(&mut self, id: TypeId) -> Option<&mut Column> {
        self.column_index(id).map(|i| &mut self.columns[i])
    }

    pub(crate) fn columns_mut(&mut self) -> &mut [Column] {
        &mut self.columns
    }

    pub(crate) fn reserve(&mut self, additional: usize) {
        self.entities.reserve(additional);
        for c in self.columns.iter_mut() {
            c.reserve(additional);
        }
    }

    /// Append `entity` as a new row; returns the row.  Its components must
    /// be pushed onto every column before the archetype is next observed.
    pub(crate) fn push_entity(&mut self, entity: Entity) -> usize {
        self.entities.push(entity);
        self.entities.len() - 1
    }

    /// Swap-remove the entity at `row` (component columns are handled by
    /// the caller).  Returns the entity that moved into `row`, if any.
    pub(crate) fn swap_remove_entity(&mut self, row: usize) -> Option<Entity> {
        self.entities.swap_remove(row);
        self.entities.get(row).copied()
    }

    /// Remove `row` entirely, dropping its components.  Returns the entity
    /// that moved into `row`, if any.
    pub(crate) fn remove_row(&mut self, row: usize) -> Option<Entity> {
        for c in self.columns.iter_mut() {
            c.swap_remove_drop(row);
        }
        self.swap_remove_entity(row)
    }

    /// Debug check that every column has exactly one value per entity.
    pub(crate) fn assert_consistent(&self) {
        for c in self.columns.iter() {
            debug_assert_eq!(
                c.len(),
                self.entities.len(),
                "nexus_ecs: column `{}` out of sync with its archetype",
                c.info().name()
            );
        }
    }

    #[cfg(test)]
    pub(crate) fn all_columns_free(&self) -> bool {
        self.columns.iter().all(|c| c.borrow.is_free())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::mem::ManuallyDrop;
    use std::sync::atomic::AtomicUsize;
    use std::sync::Arc;

    fn push<T: 'static + Send + Sync>(c: &mut Column, v: T) {
        let v = ManuallyDrop::new(v);
        unsafe { c.push((&*v as *const T).cast()) };
    }

    #[derive(Clone)]
    struct Counted(Arc<AtomicUsize>);
    impl Drop for Counted {
        fn drop(&mut self) {
            self.0.fetch_add(1, Ordering::SeqCst);
        }
    }

    #[test]
    fn column_push_and_get() {
        let mut c = Column::new(TypeInfo::of::<u8>());
        assert!(c.is_empty());
        for b in [10u8, 20, 30] {
            push(&mut c, b);
        }
        assert_eq!(c.len(), 3);
        assert_eq!(*c.get::<u8>(0), 10);
        assert_eq!(*c.get::<u8>(2), 30);
        *c.get_mut::<u8>(1) = 99;
        assert_eq!(*c.get::<u8>(1), 99);
    }

    #[test]
    fn column_storage_is_aligned_for_type() {
        #[repr(align(64))]
        struct Big(#[allow(dead_code)] u8);
        let mut c = Column::new(TypeInfo::of::<Big>());
        for i in 0..20 {
            push(&mut c, Big(i));
            assert_eq!(c.ptr_at(i as usize) as usize % 64, 0);
        }
    }

    #[test]
    fn column_grows_and_keeps_values() {
        let mut c = Column::new(TypeInfo::of::<u64>());
        for i in 0..10_000u64 {
            push(&mut c, i * 3);
        }
        assert!((0..10_000).all(|i| *c.get::<u64>(i) == i as u64 * 3));
    }

    #[test]
    fn column_heap_values_survive_reallocation() {
        let mut c = Column::new(TypeInfo::of::<String>());
        for i in 0..1000 {
            push(&mut c, format!("value-{i}"));
        }
        assert_eq!(c.get::<String>(0), "value-0");
        assert_eq!(c.get::<String>(999), "value-999");
    }

    #[test]
    fn column_zero_sized_type() {
        struct Tag;
        let mut c = Column::new(TypeInfo::of::<Tag>());
        for _ in 0..100 {
            push(&mut c, Tag);
        }
        assert_eq!(c.len(), 100);
        c.swap_remove_drop(5);
        assert_eq!(c.len(), 99);
        let _: &Tag = c.get(98);
    }

    #[test]
    fn column_swap_remove_drop_moves_last_and_drops_once() {
        let drops = Arc::new(AtomicUsize::new(0));
        let mut c = Column::new(TypeInfo::of::<(u32, Counted)>());
        for i in 0..3 {
            push(&mut c, (i, Counted(drops.clone())));
        }
        c.swap_remove_drop(0);
        assert_eq!(drops.load(Ordering::SeqCst), 1);
        assert_eq!(c.len(), 2);
        assert_eq!(c.get::<(u32, Counted)>(0).0, 2);
        assert_eq!(c.get::<(u32, Counted)>(1).0, 1);
        drop(c);
        assert_eq!(
            drops.load(Ordering::SeqCst),
            3,
            "remaining values dropped with column"
        );
    }

    #[test]
    fn column_swap_remove_into_moves_without_dropping() {
        let drops = Arc::new(AtomicUsize::new(0));
        let info = TypeInfo::of::<Counted>();
        let (mut a, mut b) = (Column::new(info), Column::new(info));
        push(&mut a, Counted(drops.clone()));
        push(&mut a, Counted(drops.clone()));
        a.swap_remove_into(0, &mut b);
        assert_eq!((a.len(), b.len()), (1, 1));
        assert_eq!(drops.load(Ordering::SeqCst), 0);
        drop(a);
        drop(b);
        assert_eq!(drops.load(Ordering::SeqCst), 2);
    }

    #[test]
    fn column_take_and_replace() {
        let mut c = Column::new(TypeInfo::of::<String>());
        push(&mut c, "a".to_string());
        push(&mut c, "b".to_string());
        let new = ManuallyDrop::new("B".to_string());
        unsafe { c.replace(1, (&*new as *const String).cast()) };
        assert_eq!(c.get::<String>(1), "B");
        let mut out = std::mem::MaybeUninit::<String>::uninit();
        unsafe { c.swap_remove_take(0, out.as_mut_ptr().cast()) };
        assert_eq!(unsafe { out.assume_init() }, "a");
        assert_eq!(c.get::<String>(0), "B");
    }

    #[test]
    #[should_panic(expected = "out of bounds")]
    fn column_get_out_of_bounds_panics() {
        let mut c = Column::new(TypeInfo::of::<u8>());
        push(&mut c, 1u8);
        let _ = c.get::<u8>(1);
    }

    #[test]
    #[should_panic(expected = "wrong type")]
    fn column_get_wrong_type_panics() {
        let mut c = Column::new(TypeInfo::of::<u8>());
        push(&mut c, 1u8);
        let _ = c.get::<i8>(0);
    }

    #[test]
    fn borrow_flags_allow_many_readers_or_one_writer() {
        let b = AtomicBorrow::new();
        assert!(b.borrow());
        assert!(b.borrow());
        assert!(!b.borrow_mut(), "writer must wait for readers");
        b.release();
        b.release();
        assert!(b.borrow_mut());
        assert!(!b.borrow(), "reader must not see a writer's column");
        assert!(!b.borrow_mut());
        b.release_mut();
        assert!(b.is_free());
        assert!(b.borrow());
        b.release();
    }

    #[test]
    fn archetype_columns_are_sorted_and_found() {
        let mut infos = vec![
            TypeInfo::of::<u32>(),
            TypeInfo::of::<u8>(),
            TypeInfo::of::<f64>(),
        ];
        infos.sort();
        let a = Archetype::new(&infos);
        assert!(a.types().windows(2).all(|w| w[0] < w[1]));
        assert!(a.has(TypeId::of::<u8>()) && a.has(TypeId::of::<f64>()));
        assert!(!a.has(TypeId::of::<i64>()));
        assert_eq!(
            a.column(TypeId::of::<u32>())
                .unwrap()
                .info()
                .layout()
                .size(),
            4
        );
        assert!(a.is_empty());
    }

    #[test]
    fn archetype_remove_row_reports_moved_entity() {
        let mut infos = vec![TypeInfo::of::<u32>()];
        infos.sort();
        let mut a = Archetype::new(&infos);
        for i in 0..3u32 {
            a.push_entity(Entity::from_bits(i as u64));
            push(a.column_mut(TypeId::of::<u32>()).unwrap(), i * 10);
        }
        assert_eq!(a.remove_row(0), Some(Entity::from_bits(2)));
        assert_eq!(a.entities(), &[Entity::from_bits(2), Entity::from_bits(1)]);
        assert_eq!(*a.column(TypeId::of::<u32>()).unwrap().get::<u32>(0), 20);
        assert_eq!(a.remove_row(1), None, "removing the last row moves nothing");
        a.assert_consistent();
    }
}
