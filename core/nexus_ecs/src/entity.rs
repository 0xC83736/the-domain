//! Entity identity with generation counters.
//!
//! An [`EntityId`] is a 64-bit value encoding both a dense index and a
//! generation counter.  When an entity is despawned, the generation of its
//! slot is incremented so any stale handles pointing at the old slot are
//! immediately invalid — no ABA aliasing is possible (until the 32-bit
//! generation counter of a single slot wraps around).

/// Packed entity ID: upper 32 bits = generation, lower 32 bits = index.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct EntityId(u64);

impl EntityId {
    /// Sentinel value that never names a live entity.  Returned across the
    /// FFI boundary when no entity could be produced (e.g. a null world).
    ///
    /// The allocator never hands out index `u32::MAX`, so this value can
    /// never collide with a real entity.
    pub const INVALID: EntityId = EntityId(u64::MAX);

    #[inline]
    pub fn index(self) -> u32 {
        self.0 as u32
    }
    #[inline]
    pub fn generation(self) -> u32 {
        (self.0 >> 32) as u32
    }
    #[inline]
    pub(crate) fn new(index: u32, generation: u32) -> Self {
        Self(((generation as u64) << 32) | index as u64)
    }

    /// Pack into the 64-bit wire representation used across the FFI boundary.
    #[inline]
    pub fn to_bits(self) -> u64 {
        self.0
    }

    /// Unpack from the 64-bit wire representation used across the FFI boundary.
    #[inline]
    pub fn from_bits(bits: u64) -> Self {
        Self(bits)
    }
}

/// A live entity handle.  Cheaply copyable; validity checked against the
/// world's generation table on every access.
pub type Entity = EntityId;

/// Per-index bookkeeping in the generation table.
#[derive(Clone, Copy)]
struct Slot {
    /// Generation of the entity currently (or next) occupying this index.
    generation: u32,
    alive: bool,
}

/// Entity allocator and generation table.  Used internally by
/// [`crate::World`], which guards it with a lock.
///
/// Liveness is tracked here (rather than inferred from which handles were
/// handed out) so that despawning a stale or already-dead handle is a no-op
/// instead of pushing a duplicate index onto the free list.
pub(crate) struct EntityAllocator {
    slots: Vec<Slot>,
    /// Indices of dead slots available for reuse.
    free: Vec<u32>,
    alive: usize,
}

impl EntityAllocator {
    /// Highest index the allocator will ever hand out (exclusive).  Index
    /// `u32::MAX` is reserved so that [`EntityId::INVALID`] is never live.
    const MAX_INDEX: u32 = u32::MAX;

    pub fn new() -> Self {
        Self {
            slots: Vec::new(),
            free: Vec::new(),
            alive: 0,
        }
    }

    /// Allocate a fresh entity, reusing a freed index (with a newer
    /// generation) when one is available.
    pub fn allocate(&mut self) -> EntityId {
        if let Some(index) = self.free.pop() {
            let slot = &mut self.slots[index as usize];
            debug_assert!(!slot.alive);
            slot.alive = true;
            self.alive += 1;
            EntityId::new(index, slot.generation)
        } else {
            let index = u32::try_from(self.slots.len())
                .ok()
                .filter(|&i| i < Self::MAX_INDEX)
                .expect("nexus_ecs: entity index space exhausted");
            self.slots.push(Slot {
                generation: 0,
                alive: true,
            });
            self.alive += 1;
            EntityId::new(index, 0)
        }
    }

    /// Free a live entity.  Returns `false` (and does nothing) if the handle
    /// is stale, already freed, or was never allocated.
    pub fn free(&mut self, entity: EntityId) -> bool {
        if !self.is_alive(entity) {
            return false;
        }
        let slot = &mut self.slots[entity.index() as usize];
        slot.alive = false;
        // bump generation so old handles are dead
        slot.generation = slot.generation.wrapping_add(1);
        self.free.push(entity.index());
        self.alive -= 1;
        true
    }

    #[inline]
    pub fn is_alive(&self, entity: EntityId) -> bool {
        self.slots
            .get(entity.index() as usize)
            .is_some_and(|s| s.alive && s.generation == entity.generation())
    }

    /// Number of live entities.
    #[inline]
    pub fn len(&self) -> usize {
        self.alive
    }

    /// Reserve capacity for at least `additional` more entity slots.
    pub fn reserve(&mut self, additional: usize) {
        self.slots.reserve(additional);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn entity_id_packs_index_and_generation() {
        let id = EntityId::new(0xDEAD_BEEF, 0x1234_5678);
        assert_eq!(id.index(), 0xDEAD_BEEF);
        assert_eq!(id.generation(), 0x1234_5678);
        assert_eq!(id.to_bits(), 0x1234_5678_DEAD_BEEF);
    }

    #[test]
    fn entity_id_bits_round_trip() {
        for &(i, g) in &[(0, 0), (1, 0), (0, 1), (u32::MAX - 1, u32::MAX), (42, 7)] {
            let id = EntityId::new(i, g);
            assert_eq!(EntityId::from_bits(id.to_bits()), id);
        }
    }

    #[test]
    fn invalid_sentinel_is_all_ones() {
        assert_eq!(EntityId::INVALID.to_bits(), u64::MAX);
        assert_eq!(EntityId::INVALID.index(), u32::MAX);
    }

    #[test]
    fn allocator_hands_out_sequential_indices() {
        let mut a = EntityAllocator::new();
        let ids: Vec<_> = (0..5).map(|_| a.allocate()).collect();
        for (i, id) in ids.iter().enumerate() {
            assert_eq!(id.index(), i as u32);
            assert_eq!(id.generation(), 0);
            assert!(a.is_alive(*id));
        }
        assert_eq!(a.len(), 5);
    }

    #[test]
    fn allocator_reuses_index_with_bumped_generation() {
        let mut a = EntityAllocator::new();
        let e0 = a.allocate();
        let _e1 = a.allocate();
        assert!(a.free(e0));
        let reused = a.allocate();
        assert_eq!(reused.index(), e0.index());
        assert_eq!(reused.generation(), e0.generation() + 1);
        assert!(a.is_alive(reused));
        assert!(!a.is_alive(e0), "stale handle must be rejected");
    }

    #[test]
    fn allocator_double_free_is_rejected() {
        let mut a = EntityAllocator::new();
        let e = a.allocate();
        assert!(a.free(e));
        assert!(!a.free(e));
        assert_eq!(a.len(), 0);
        // Only one reuse of the index must be possible.
        let r1 = a.allocate();
        let r2 = a.allocate();
        assert_eq!(r1.index(), e.index());
        assert_ne!(r2.index(), e.index());
    }

    #[test]
    fn allocator_rejects_unknown_and_forged_handles() {
        let mut a = EntityAllocator::new();
        assert!(!a.is_alive(EntityId::new(0, 0)));
        assert!(!a.free(EntityId::new(0, 0)));
        let e = a.allocate();
        let forged = EntityId::new(e.index(), e.generation() + 1);
        assert!(!a.is_alive(forged));
        assert!(!a.free(forged));
        assert!(!a.is_alive(EntityId::INVALID));
        assert!(!a.free(EntityId::INVALID));
        assert_eq!(a.len(), 1);
    }

    #[test]
    fn allocator_generation_wraps() {
        let mut a = EntityAllocator::new();
        let e = a.allocate();
        a.slots[0].generation = u32::MAX;
        let e_max = EntityId::new(e.index(), u32::MAX);
        assert!(a.free(e_max));
        let wrapped = a.allocate();
        assert_eq!(wrapped.generation(), 0);
        assert!(!a.is_alive(e_max));
    }
}
