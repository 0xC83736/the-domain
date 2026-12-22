//! Archetype storage — contiguous component arrays grouped by type signature.
//!
//! Each unique set of component types forms one archetype.  Within an
//! archetype every component type has its own `Vec<u8>` column stored as
//! raw bytes; type safety is recovered at the query layer via generic
//! accessors.

use std::any::TypeId;
use std::collections::HashMap;

/// Opaque per-column byte storage.
///
/// Not yet wired into [`crate::world::World`] — Phase 1 Step 1 prompt
/// connects archetype storage to `World::spawn`/`despawn`.
#[allow(dead_code)]
pub(crate) struct Column {
    pub item_size: usize,
    pub data: Vec<u8>,
}

#[allow(dead_code)]
impl Column {
    pub fn new(item_size: usize) -> Self {
        Self {
            item_size,
            data: Vec::new(),
        }
    }

    pub fn push_raw(&mut self, bytes: &[u8]) {
        assert_eq!(bytes.len(), self.item_size);
        self.data.extend_from_slice(bytes);
    }

    pub fn len(&self) -> usize {
        self.data.len().checked_div(self.item_size).unwrap_or(0)
    }

    /// Pointer to the start of `row`, after checking that `T` has the
    /// column's item size, that `row` is in bounds and that the resulting
    /// pointer is suitably aligned for `T` (the backing `Vec<u8>` only
    /// guarantees 1-byte alignment).
    fn row_ptr<T: 'static>(&self, row: usize) -> *const u8 {
        assert_eq!(
            std::mem::size_of::<T>(),
            self.item_size,
            "Column: type size does not match column item size"
        );
        assert!(row < self.len(), "Column: row {row} out of bounds");
        let ptr = self.data.as_ptr().wrapping_add(row * self.item_size);
        assert!(
            ptr.align_offset(std::mem::align_of::<T>()) == 0,
            "Column: row {row} is not aligned for the requested type"
        );
        ptr
    }

    /// # Safety
    /// Caller must ensure `T` matches the type this column was created for
    /// (size, bounds and alignment are checked; bit validity is not).
    pub unsafe fn get<T: 'static>(&self, row: usize) -> &T {
        &*(self.row_ptr::<T>(row) as *const T)
    }

    /// # Safety
    /// Same constraint as [`Column::get`].
    pub unsafe fn get_mut<T: 'static>(&mut self, row: usize) -> &mut T {
        self.row_ptr::<T>(row);
        &mut *(self.data.as_mut_ptr().add(row * self.item_size) as *mut T)
    }
}

/// One archetype: a table where each row is an entity and each column is a component.
///
/// Not yet wired into [`crate::world::World`] — see [`Column`].
#[allow(dead_code)]
pub(crate) struct Archetype {
    pub type_ids: Vec<TypeId>,
    pub columns: HashMap<TypeId, Column>,
    /// Entity IDs stored at each row for reverse lookup.
    pub entities: Vec<crate::EntityId>,
}

#[allow(dead_code)]
impl Archetype {
    pub fn new(type_ids: Vec<TypeId>, item_sizes: &[(TypeId, usize)]) -> Self {
        let mut columns = HashMap::new();
        for &(tid, size) in item_sizes {
            columns.insert(tid, Column::new(size));
        }
        Self {
            type_ids,
            columns,
            entities: Vec::new(),
        }
    }

    pub fn row_count(&self) -> usize {
        self.entities.len()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::EntityId;

    #[test]
    fn column_push_and_get() {
        let mut c = Column::new(1);
        assert_eq!(c.len(), 0);
        for b in [10u8, 20, 30] {
            c.push_raw(&[b]);
        }
        assert_eq!(c.len(), 3);
        unsafe {
            assert_eq!(*c.get::<u8>(0), 10);
            assert_eq!(*c.get::<u8>(2), 30);
            *c.get_mut::<u8>(1) = 99;
            assert_eq!(*c.get::<u8>(1), 99);
        }
    }

    #[test]
    fn column_multi_byte_items() {
        let mut c = Column::new(3);
        c.push_raw(&[1, 2, 3]);
        c.push_raw(&[4, 5, 6]);
        assert_eq!(c.len(), 2);
        unsafe {
            assert_eq!(*c.get::<[u8; 3]>(1), [4, 5, 6]);
        }
    }

    #[test]
    #[should_panic]
    fn column_push_wrong_size_panics() {
        let mut c = Column::new(4);
        c.push_raw(&[1, 2]);
    }

    #[test]
    #[should_panic(expected = "out of bounds")]
    fn column_get_out_of_bounds_panics() {
        let mut c = Column::new(1);
        c.push_raw(&[1]);
        unsafe {
            let _ = c.get::<u8>(1);
        }
    }

    #[test]
    #[should_panic(expected = "type size")]
    fn column_get_wrong_type_size_panics() {
        let mut c = Column::new(1);
        c.push_raw(&[1]);
        unsafe {
            let _ = c.get::<u32>(0);
        }
    }

    #[test]
    fn zero_sized_column_has_len_zero() {
        let c = Column::new(0);
        assert_eq!(c.len(), 0);
    }

    #[test]
    fn archetype_new_creates_columns() {
        let ids = [(TypeId::of::<u32>(), 4), (TypeId::of::<u8>(), 1)];
        let a = Archetype::new(ids.iter().map(|&(t, _)| t).collect(), &ids);
        assert_eq!(a.type_ids.len(), 2);
        assert_eq!(a.columns.len(), 2);
        assert_eq!(a.columns[&TypeId::of::<u32>()].item_size, 4);
        assert_eq!(a.columns[&TypeId::of::<u8>()].item_size, 1);
        assert_eq!(a.row_count(), 0);
    }

    #[test]
    fn archetype_row_count_tracks_entities() {
        let mut a = Archetype::new(vec![], &[]);
        a.entities.push(EntityId::from_bits(1));
        a.entities.push(EntityId::from_bits(2));
        assert_eq!(a.row_count(), 2);
    }
}
