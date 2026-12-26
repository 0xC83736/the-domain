//! A flat, growable bitset keyed by [`NodeId`].
//!
//! Design-doc §4: with potentially hundreds of nodes across several trees
//! per player, and this needing to be checked on every ability-use and
//! stat-calc, a `Vec`/`HashSet` of unlocked node ids would cost a hash or a
//! linear scan per check. A bitset keeps both memory (one bit per node)
//! and lookup cost (one word read) flat regardless of how many nodes a
//! player has unlocked or how large a tree grows.

use crate::NodeId;

const BITS: usize = u64::BITS as usize;

/// One bit per [`NodeId`]. Grows on first set past its current capacity;
/// reading an unset or never-grown-to bit is simply `false`, never an
/// error — a fresh player's bitset starts empty and every node reads as
/// locked.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct NodeBitset {
    words: Vec<u64>,
}

impl NodeBitset {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn is_set(&self, node: NodeId) -> bool {
        let (word, bit) = Self::locate(node);
        self.words.get(word).is_some_and(|w| w & (1 << bit) != 0)
    }

    pub fn set(&mut self, node: NodeId) {
        let (word, bit) = Self::locate(node);
        if word >= self.words.len() {
            self.words.resize(word + 1, 0);
        }
        self.words[word] |= 1 << bit;
    }

    pub fn clear(&mut self, node: NodeId) {
        let (word, bit) = Self::locate(node);
        if let Some(w) = self.words.get_mut(word) {
            *w &= !(1 << bit);
        }
    }

    /// How many nodes are set — a linear scan over the words, not the
    /// node-id space, so it stays cheap even for a sparsely-populated
    /// large tree.
    pub fn count(&self) -> u32 {
        self.words.iter().map(|w| w.count_ones()).sum()
    }

    pub fn is_empty(&self) -> bool {
        self.words.iter().all(|w| *w == 0)
    }

    fn locate(node: NodeId) -> (usize, u32) {
        let node = node as usize;
        (node / BITS, (node % BITS) as u32)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn unset_bits_read_false_on_an_empty_bitset() {
        let b = NodeBitset::new();
        assert!(!b.is_set(0));
        assert!(!b.is_set(500));
    }

    #[test]
    fn set_then_is_set_round_trips_and_grows_as_needed() {
        let mut b = NodeBitset::new();
        b.set(0);
        b.set(63);
        b.set(64);
        b.set(500);
        assert!(b.is_set(0));
        assert!(b.is_set(63));
        assert!(b.is_set(64));
        assert!(b.is_set(500));
        assert!(!b.is_set(1));
        assert!(!b.is_set(499));
        assert_eq!(b.count(), 4);
    }

    #[test]
    fn clear_unsets_a_bit_and_is_harmless_on_an_unset_one() {
        let mut b = NodeBitset::new();
        b.set(10);
        b.clear(10);
        assert!(!b.is_set(10));
        b.clear(999); // never grown that far — must not panic
        assert!(b.is_empty());
    }

    #[test]
    fn is_empty_reflects_whether_any_bit_is_set() {
        let mut b = NodeBitset::new();
        assert!(b.is_empty());
        b.set(5);
        assert!(!b.is_empty());
        b.clear(5);
        assert!(b.is_empty());
    }
}
