//! Async asset streaming: reads assets off disk on a bounded worker pool
//! and caches the bytes under a hard byte budget (see [`crate::cache`]).
//!
//! Nothing here is Unreal-specific — it's a plain Rust async file-backed
//! cache. A C ABI / `UNexusAssetSubsystem` bridge is a later addition once
//! the UE side actually needs to pull chunk data through it; see this
//! crate's doc comment.

use crate::cache::AssetCache;
use std::path::{Component, Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::Arc;
use tokio::sync::{Mutex, Semaphore};

#[derive(Debug, thiserror::Error)]
pub enum AssetError {
    #[error("asset path must be relative and contain no `..` or root components, got {0:?}")]
    InvalidPath(PathBuf),
    #[error("asset {path:?} is {len} bytes, over the {cap}-byte cache budget")]
    TooLarge { path: PathBuf, len: u64, cap: u64 },
    #[error("reading {path:?}: {source}")]
    Io {
        path: PathBuf,
        #[source]
        source: std::io::Error,
    },
}

/// Point-in-time counters, mainly for tests and future telemetry.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct StreamingStats {
    pub hits: u64,
    pub misses: u64,
    pub cached_entries: usize,
    pub cached_bytes: u64,
}

/// Streams assets from `root` on disk, caching bytes under `cap_bytes`.
///
/// Concurrent reads are bounded to `workers` in-flight disk operations —
/// the "4-worker pool" the asset pipeline was originally specced with —
/// so a burst of cache misses (e.g. streaming in a fresh area) can't flood
/// the OS with unbounded concurrent file reads.
///
/// Two concurrent first-time fetches of the *same* uncached asset may both
/// miss and both read it once each, rather than one waiting on the
/// other's read: a documented, harmless duplicate-read race, not a
/// correctness issue (both reads return the same bytes; the second
/// insert just doesn't double-count — see `AssetCache::insert`).
pub struct StreamingManager {
    root: PathBuf,
    cache: Mutex<AssetCache>,
    permits: Semaphore,
    hits: AtomicU64,
    misses: AtomicU64,
}

impl StreamingManager {
    pub fn new(root: impl Into<PathBuf>, cap_bytes: u64, workers: usize) -> Self {
        Self {
            root: root.into(),
            cache: Mutex::new(AssetCache::new(cap_bytes)),
            permits: Semaphore::new(workers.max(1)),
            hits: AtomicU64::new(0),
            misses: AtomicU64::new(0),
        }
    }

    /// Rejects anything that isn't a plain relative path within `root`:
    /// no absolute paths, no `..`, no `.`-only components. This is the
    /// same shape of check a future UGC glTF-ingest validator needs at
    /// its boundary, kept here since it's this crate's only path input.
    fn validate_key(relative_path: &str) -> Result<PathBuf, AssetError> {
        let p = Path::new(relative_path);
        let bad =
            p.components().any(|c| !matches!(c, Component::Normal(_))) || p.as_os_str().is_empty();
        if bad {
            return Err(AssetError::InvalidPath(p.to_path_buf()));
        }
        Ok(p.to_path_buf())
    }

    /// Fetches `relative_path`'s bytes, from cache or from disk under
    /// `root`, returning a reference-counted, read-only, shareable buffer.
    pub async fn fetch(&self, relative_path: &str) -> Result<Arc<Vec<u8>>, AssetError> {
        let key = Self::validate_key(relative_path)?;

        {
            let mut cache = self.cache.lock().await;
            if let Some(bytes) = cache.get(&key) {
                self.hits.fetch_add(1, Ordering::Relaxed);
                return Ok(bytes);
            }
        }

        let _permit = self
            .permits
            .acquire()
            .await
            .expect("semaphore is never closed");
        let full_path = self.root.join(&key);
        tracing::debug!(path = %full_path.display(), "asset cache miss, reading from disk");
        let bytes = tokio::fs::read(&full_path)
            .await
            .map_err(|source| AssetError::Io {
                path: key.clone(),
                source,
            })?;

        let cap = {
            let cache = self.cache.lock().await;
            cache.cap_bytes()
        };
        if bytes.len() as u64 > cap {
            return Err(AssetError::TooLarge {
                path: key,
                len: bytes.len() as u64,
                cap,
            });
        }

        let bytes = Arc::new(bytes);
        {
            let mut cache = self.cache.lock().await;
            cache.insert(key, bytes.clone());
        }
        self.misses.fetch_add(1, Ordering::Relaxed);
        Ok(bytes)
    }

    /// Drops `relative_path` from the cache, if present, so the next
    /// `fetch` re-reads it from disk. For a UGC/asset-ingest path that
    /// just replaced a file on disk out from under a stale cache entry.
    pub async fn invalidate(&self, relative_path: &str) {
        if let Ok(key) = Self::validate_key(relative_path) {
            let mut cache = self.cache.lock().await;
            // `AssetCache` has no direct remove; re-inserting empty bytes
            // then relying on the next real fetch to overwrite it would
            // misreport size, so this goes through the one eviction path
            // `pop_lru`/`get` can't express — hence the small cache-level
            // `remove` below instead of threading one through `insert`.
            cache.remove(&key);
        }
    }

    pub async fn stats(&self) -> StreamingStats {
        let cache = self.cache.lock().await;
        StreamingStats {
            hits: self.hits.load(Ordering::Relaxed),
            misses: self.misses.load(Ordering::Relaxed),
            cached_entries: cache.len(),
            cached_bytes: cache.used_bytes(),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    fn manager(dir: &tempfile::TempDir, cap_bytes: u64, workers: usize) -> StreamingManager {
        StreamingManager::new(dir.path(), cap_bytes, workers)
    }

    #[tokio::test]
    async fn a_fetch_reads_once_and_is_served_from_cache_after() {
        let dir = tempfile::tempdir().unwrap();
        fs::write(dir.path().join("rock.bin"), vec![7u8; 100]).unwrap();
        let mgr = manager(&dir, 1024, 4);

        let a = mgr.fetch("rock.bin").await.unwrap();
        assert_eq!(a.len(), 100);
        let stats = mgr.stats().await;
        assert_eq!((stats.hits, stats.misses), (0, 1));

        let b = mgr.fetch("rock.bin").await.unwrap();
        assert_eq!(b, a);
        let stats = mgr.stats().await;
        assert_eq!((stats.hits, stats.misses), (1, 1));
    }

    #[tokio::test]
    async fn an_asset_over_the_cache_budget_is_refused() {
        let dir = tempfile::tempdir().unwrap();
        fs::write(dir.path().join("huge.bin"), vec![0u8; 100]).unwrap();
        let mgr = manager(&dir, 50, 4);
        let err = mgr.fetch("huge.bin").await.unwrap_err();
        assert!(matches!(
            err,
            AssetError::TooLarge {
                len: 100,
                cap: 50,
                ..
            }
        ));
    }

    #[tokio::test]
    async fn a_missing_file_reports_io_error() {
        let dir = tempfile::tempdir().unwrap();
        let mgr = manager(&dir, 1024, 4);
        assert!(matches!(
            mgr.fetch("nope.bin").await,
            Err(AssetError::Io { .. })
        ));
    }

    #[tokio::test]
    async fn traversal_and_absolute_paths_are_rejected() {
        let dir = tempfile::tempdir().unwrap();
        let mgr = manager(&dir, 1024, 4);
        for bad in ["../secret", "/etc/passwd", "", "a/../../b", "."] {
            assert!(
                matches!(mgr.fetch(bad).await, Err(AssetError::InvalidPath(_))),
                "expected {bad:?} to be rejected"
            );
        }
    }

    #[tokio::test]
    async fn eviction_keeps_total_cached_bytes_within_budget() {
        let dir = tempfile::tempdir().unwrap();
        for name in ["a.bin", "b.bin", "c.bin"] {
            fs::write(dir.path().join(name), vec![0u8; 40]).unwrap();
        }
        let mgr = manager(&dir, 100, 4); // fits ~2 of these at once
        for name in ["a.bin", "b.bin", "c.bin"] {
            mgr.fetch(name).await.unwrap();
        }
        let stats = mgr.stats().await;
        assert!(stats.cached_bytes <= 100, "{stats:?}");
        assert!(stats.cached_entries <= 2, "{stats:?}");
    }

    #[tokio::test]
    async fn invalidate_forces_a_fresh_read() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("mesh.bin");
        fs::write(&path, vec![1u8; 10]).unwrap();
        let mgr = manager(&dir, 1024, 4);
        assert_eq!(*mgr.fetch("mesh.bin").await.unwrap(), vec![1u8; 10]);

        fs::write(&path, vec![2u8; 10]).unwrap();
        // Still cached: re-fetch sees the stale bytes.
        assert_eq!(*mgr.fetch("mesh.bin").await.unwrap(), vec![1u8; 10]);

        mgr.invalidate("mesh.bin").await;
        assert_eq!(*mgr.fetch("mesh.bin").await.unwrap(), vec![2u8; 10]);
    }

    #[tokio::test]
    async fn concurrent_fetches_of_many_assets_all_succeed() {
        let dir = tempfile::tempdir().unwrap();
        for i in 0..16 {
            fs::write(dir.path().join(format!("a{i}.bin")), vec![i as u8; 16]).unwrap();
        }
        let mgr = Arc::new(manager(&dir, 4096, 4));
        let mut tasks = Vec::new();
        for i in 0..16 {
            let mgr = mgr.clone();
            tasks.push(tokio::spawn(async move {
                mgr.fetch(&format!("a{i}.bin")).await.unwrap()
            }));
        }
        for (i, t) in tasks.into_iter().enumerate() {
            assert_eq!(*t.await.unwrap(), vec![i as u8; 16]);
        }
    }
}
