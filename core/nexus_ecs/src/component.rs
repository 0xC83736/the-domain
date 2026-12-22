//! Component marker trait and the type-erased metadata archetype storage needs.

use std::alloc::Layout;
use std::any::TypeId;
use std::cmp::Ordering;

/// Marker trait for component types.
///
/// Implemented automatically for any `'static + Send + Sync` type.
/// Components must be `Send + Sync` so that systems can run on any thread.
pub trait Component: 'static + Send + Sync {}
impl<T: 'static + Send + Sync> Component for T {}

/// Type-erased description of a component type: identity, memory layout and
/// how to drop a value in place.  Archetype columns are built from these.
#[derive(Clone, Copy, Debug)]
pub struct TypeInfo {
    id: TypeId,
    layout: Layout,
    drop: unsafe fn(*mut u8),
    name: &'static str,
}

impl TypeInfo {
    /// Metadata for component type `T`.
    pub fn of<T: Component>() -> Self {
        unsafe fn drop_ptr<T>(ptr: *mut u8) {
            ptr.cast::<T>().drop_in_place();
        }
        Self {
            id: TypeId::of::<T>(),
            layout: Layout::new::<T>(),
            drop: drop_ptr::<T>,
            name: std::any::type_name::<T>(),
        }
    }

    #[inline]
    pub fn id(&self) -> TypeId {
        self.id
    }

    #[inline]
    pub fn layout(&self) -> Layout {
        self.layout
    }

    #[inline]
    pub fn name(&self) -> &'static str {
        self.name
    }

    /// Drop the value at `ptr` in place.
    ///
    /// # Safety
    /// `ptr` must point to a valid, initialised value of this type, which
    /// must not be used (or dropped) again afterwards.
    #[inline]
    pub(crate) unsafe fn drop_in_place(&self, ptr: *mut u8) {
        (self.drop)(ptr)
    }
}

// Identity is the TypeId alone; ordering by it gives every component set a
// canonical (sorted) order, which is how archetypes are keyed.
impl PartialEq for TypeInfo {
    fn eq(&self, other: &Self) -> bool {
        self.id == other.id
    }
}
impl Eq for TypeInfo {}
impl PartialOrd for TypeInfo {
    fn partial_cmp(&self, other: &Self) -> Option<Ordering> {
        Some(self.cmp(other))
    }
}
impl Ord for TypeInfo {
    fn cmp(&self, other: &Self) -> Ordering {
        self.id.cmp(&other.id)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn is_component<T: Component>() {}

    #[test]
    fn plain_data_types_are_components() {
        #[allow(dead_code)]
        struct Position(f32, f32, f32);
        is_component::<Position>();
        is_component::<u64>();
        is_component::<glam::Vec3>();
        is_component::<String>();
    }

    #[test]
    fn type_info_reports_layout_and_identity() {
        let a = TypeInfo::of::<u64>();
        assert_eq!(a.layout(), Layout::new::<u64>());
        assert_eq!(a.id(), TypeId::of::<u64>());
        assert!(a.name().contains("u64"));
        assert_eq!(a, TypeInfo::of::<u64>());
        assert_ne!(a, TypeInfo::of::<u32>());
    }

    #[test]
    fn type_info_drop_runs_destructor() {
        use std::sync::atomic::{AtomicUsize, Ordering};
        static DROPS: AtomicUsize = AtomicUsize::new(0);
        struct D;
        impl Drop for D {
            fn drop(&mut self) {
                DROPS.fetch_add(1, Ordering::SeqCst);
            }
        }
        let mut v = std::mem::ManuallyDrop::new(D);
        unsafe { TypeInfo::of::<D>().drop_in_place((&mut *v as *mut D).cast()) };
        assert_eq!(DROPS.load(Ordering::SeqCst), 1);
    }
}
