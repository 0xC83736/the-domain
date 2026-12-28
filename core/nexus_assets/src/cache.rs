//! A byte-capped LRU cache of already-read asset bytes.
//!
//! Capacity is a total byte budget (512 MB by default for the sandbox
//! chunk cache, per the original Phase 1 asset-pipeline brief), not an
//! entry count: assets vary wildly in size, so an entry-count cap would
//! let a handful of huge assets starve everything else.

use lru::LruCache;
use std::path::PathBuf;
use std::sync::Arc;

pub struct AssetCache {
    // `lru`'s `LruCache` needs a capacity even when unused for entry-count
    // eviction; eviction here is driven entirely by `cap_bytes` instead; see `insert`.
    entries: LruCache<PathBuf, Arc<Vec<u8>>>,
    cap_bytes: u64,
    used_bytes: u64,
}

impl AssetCache {
    pub fn new(cap_bytes: u64) -> Self {
        Self {
            entries: LruCache::unbounded(),
            cap_bytes,
            used_bytes: 0,
        }
    }

    pub fn cap_bytes(&self) -> u64 {
        self.cap_bytes
    }

    pub fn used_bytes(&self) -> u64 {
        self.used_bytes
    }

    pub fn len(&self) -> usize {
        self.entries.len()
    }

    pub fn is_empty(&self) -> bool {
        self.entries.is_empty()
    }

    /// Looks up `key`, promoting it to most-recently-used on a hit.
    pub fn get(&mut self, key: &PathBuf) -> Option<Arc<Vec<u8>>> {
        self.entries.get(key).cloned()
    }

    /// Inserts `bytes` under `key`, evicting least-recently-used entries
    /// (oldest first) until the cache fits within `cap_bytes`.
    ///
    /// `bytes.len()` must already be `<= cap_bytes` — the caller checks
    /// this once, against the uncached source size, and returns
    /// `AssetError::TooLarge` itself rather than having a single
    /// over-budget asset silently evict everything else and still not fit.
    pub fn insert(&mut self, key: PathBuf, bytes: Arc<Vec<u8>>) {
        debug_assert!(bytes.len() as u64 <= self.cap_bytes);
        // Re-inserting an already-cached key (a race between two concurrent
        // misses for the same asset — see `StreamingManager::fetch`) must
        // not double-count its bytes.
        if let Some(old) = self.entries.pop(&key) {
            self.used_bytes -= old.len() as u64;
        }
        self.used_bytes += bytes.len() as u64;
        self.entries.put(key, bytes);
        while self.used_bytes > self.cap_bytes {
            match self.entries.pop_lru() {
                Some((_, evicted)) => self.used_bytes -= evicted.len() as u64,
                // Can't happen: insert already checked bytes.len() <= cap_bytes.
                None => break,
            }
        }
    }

    /// Drops `key` from the cache, if present.
    pub fn remove(&mut self, key: &PathBuf) {
        if let Some(old) = self.entries.pop(key) {
            self.used_bytes -= old.len() as u64;
        }
    }

    #[cfg(test)]
    pub fn contains(&self, key: &PathBuf) -> bool {
        self.entries.peek(key).is_some()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn bytes(n: usize) -> Arc<Vec<u8>> {
        Arc::new(vec![0u8; n])
    }

    #[test]
    fn hits_promote_and_misses_return_none() {
        let mut cache = AssetCache::new(1024);
        assert!(cache.get(&PathBuf::from("a")).is_none());
        cache.insert(PathBuf::from("a"), bytes(10));
        assert_eq!(cache.get(&PathBuf::from("a")).unwrap().len(), 10);
        assert_eq!(cache.used_bytes(), 10);
        assert_eq!(cache.len(), 1);
    }

    #[test]
    fn eviction_drops_the_least_recently_used_until_it_fits() {
        let mut cache = AssetCache::new(25);
        cache.insert(PathBuf::from("a"), bytes(10));
        cache.insert(PathBuf::from("b"), bytes(10));
        // Touch "a" so "b" becomes the least-recently-used.
        cache.get(&PathBuf::from("a"));
        cache.insert(PathBuf::from("c"), bytes(10)); // 10+10+10 = 30 > 25
        assert!(cache.contains(&PathBuf::from("a")));
        assert!(!cache.contains(&PathBuf::from("b")));
        assert!(cache.contains(&PathBuf::from("c")));
        assert!(cache.used_bytes() <= 25);
    }

    #[test]
    fn re_inserting_the_same_key_does_not_double_count_bytes() {
        let mut cache = AssetCache::new(1024);
        cache.insert(PathBuf::from("a"), bytes(10));
        cache.insert(PathBuf::from("a"), bytes(10));
        assert_eq!(cache.used_bytes(), 10);
        assert_eq!(cache.len(), 1);
    }
}
