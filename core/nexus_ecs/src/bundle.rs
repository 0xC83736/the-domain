//! Bundles: statically typed groups of components, inserted together.
//!
//! Any tuple of up to 12 distinct [`Component`] types is a bundle, e.g.
//! `(Position, Velocity)` or `(Health,)`.  The empty tuple `()` is the empty
//! bundle.  A single component is written as a one-element tuple because
//! every `'static + Send + Sync` type (tuples included) is itself a
//! component.

use crate::component::{Component, TypeInfo};

/// A group of components moved into the world together.
///
/// # Safety
/// `type_infos` must describe exactly the values `put` hands out, in the
/// same order, and `put` must hand each value out exactly once, giving up
/// ownership of it (the callee moves the bytes out).
pub unsafe trait Bundle: Send + Sync + 'static {
    /// Metadata for each component, in tuple order.
    fn type_infos() -> Vec<TypeInfo>;

    /// Move each component out: `f` receives a pointer to the value (valid
    /// only for the duration of the call) and must take ownership of it by
    /// copying its bytes.
    fn put(self, f: impl FnMut(*mut u8, TypeInfo));
}

macro_rules! impl_bundle {
    ($($T:ident),*) => {
        // SAFETY: infos and `put` both follow tuple order, and every element
        // is forgotten after its bytes are handed to `f`.
        unsafe impl<$($T: Component),*> Bundle for ($($T,)*) {
            fn type_infos() -> Vec<TypeInfo> {
                vec![$(TypeInfo::of::<$T>()),*]
            }

            #[allow(non_snake_case, unused_mut, unused_variables)]
            fn put(self, mut f: impl FnMut(*mut u8, TypeInfo)) {
                let ($(mut $T,)*) = self;
                $(
                    f((&mut $T as *mut $T).cast::<u8>(), TypeInfo::of::<$T>());
                    std::mem::forget($T);
                )*
            }
        }
    };
}

impl_bundle!();
impl_bundle!(A);
impl_bundle!(A, B);
impl_bundle!(A, B, C);
impl_bundle!(A, B, C, D);
impl_bundle!(A, B, C, D, E);
impl_bundle!(A, B, C, D, E, F);
impl_bundle!(A, B, C, D, E, F, G);
impl_bundle!(A, B, C, D, E, F, G, H);
impl_bundle!(A, B, C, D, E, F, G, H, I);
impl_bundle!(A, B, C, D, E, F, G, H, I, J);
impl_bundle!(A, B, C, D, E, F, G, H, I, J, K);
impl_bundle!(A, B, C, D, E, F, G, H, I, J, K, L);

/// Sorted component metadata for bundle `B`.
///
/// # Panics
/// If `B` names the same component type twice.
pub(crate) fn sorted_infos<B: Bundle>() -> Vec<TypeInfo> {
    let mut infos = B::type_infos();
    infos.sort();
    if let Some(w) = infos.windows(2).find(|w| w[0] == w[1]) {
        panic!(
            "nexus_ecs: bundle contains component `{}` more than once",
            w[0].name()
        );
    }
    infos
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::any::TypeId;

    #[test]
    fn tuple_infos_follow_tuple_order() {
        let infos = <(u8, String, f64)>::type_infos();
        let ids: Vec<_> = infos.iter().map(TypeInfo::id).collect();
        assert_eq!(
            ids,
            [
                TypeId::of::<u8>(),
                TypeId::of::<String>(),
                TypeId::of::<f64>()
            ]
        );
        assert!(<()>::type_infos().is_empty());
    }

    #[test]
    fn put_hands_out_each_value_once() {
        let mut seen = Vec::new();
        (7u32, "hi".to_string()).put(|ptr, info| unsafe {
            if info.id() == TypeId::of::<u32>() {
                seen.push(format!("u32={}", ptr.cast::<u32>().read()));
            } else {
                seen.push(format!("string={}", ptr.cast::<String>().read()));
            }
        });
        assert_eq!(seen, ["u32=7", "string=hi"]);
    }

    #[test]
    fn sorted_infos_are_sorted() {
        let infos = sorted_infos::<(u64, u8, i32, String)>();
        assert!(infos.windows(2).all(|w| w[0] < w[1]));
    }

    #[test]
    #[should_panic(expected = "more than once")]
    fn duplicate_component_in_bundle_panics() {
        sorted_infos::<(u32, f32, u32)>();
    }
}
