# ADR-016: `nexus_assets` streaming manager

## Status
Accepted (streaming/cache core only — see Context for what's out of scope)

## Context
`nexus_assets` has sat as a Phase 1 stub since the project began (P1-005: "Asset pipeline — Nanite ingest and async streaming manager"). Its acceptance criteria named four things: an async streaming manager with a bounded worker pool and an LRU byte-capped cache; a `nexus_ugc_ingest` crate for glTF validation; a Python CI validation script; and a streaming benchmark. Of these, the streaming manager and cache are a self-contained, well-specified piece that needs nothing else to exist first. The other three are either a different concern (glTF/UGC content validation belongs with the Backlot/UGC design work once that's scoped, not bolted onto a cache) or tooling outside this crate's scope (the CI script).

## Decision

**`StreamingManager::fetch(path)` is the one entry point.** It validates `path` as a plain relative path under `root` (no absolute paths, no `..`, no empty/`.`-only components — the same boundary check a future UGC validator needs, kept here since it's this crate's only path input), checks the cache, and on a miss reads the file with `tokio::fs::read` while holding a permit from a `Semaphore` sized to `workers` (default: the 4-worker pool the original brief specced) so a burst of misses can't flood the OS with unbounded concurrent reads.

**`AssetCache` caps total cached bytes, not entry count** (`cache.rs`). Assets vary wildly in size (a texture vs. a 50-byte data table), so an entry-count cap would let a handful of huge assets starve everything else; a byte budget (512 MB, matching the original brief's sandbox-chunk-cache figure, is the caller's choice via `cap_bytes`) is what the brief actually asked for. Eviction pops least-recently-used entries (`lru::LruCache`, used purely for its ordering — capacity itself is unbounded and byte eviction is manual) until the cache fits. An asset larger than the whole budget is refused outright (`AssetError::TooLarge`) rather than silently evicting everything else and still not fitting.

**Two concurrent first-time fetches of the same uncached key may both miss and both read the file once each.** This is a documented, harmless race (both reads return identical bytes off disk; the second cache insert just doesn't double-count, since `AssetCache::insert` subtracts any existing entry's bytes before re-adding) rather than a single-flight de-duplication mechanism. Single-flight would need a per-key in-flight-request map and real complexity for a case (two tasks racing to stream in literally the same never-before-seen asset at the same instant) that costs at most one duplicate disk read when it happens.

**No C ABI / `UNexusAssetSubsystem` bridge yet.** There is no concrete UE-side caller today: Nanite/static-mesh content already streams through Unreal's own asset system, and this crate is for data a future UGC pipeline or `nexus_worldgen` realm-creation tool would hand to the engine — neither exists yet. Add the FFI when a real caller does, the same reasoning `nexus_worldgen` (ADR-015) uses.

**`nexus_ugc_ingest` and the Python CI script are out of scope here**, left for the Backlot/UGC design work (`implementation-roadmap.md` §4's backlog) to pick up, since glTF validation is a content-safety concern with its own design questions (size/poly-count/UV limits, script rejection) that don't belong folded into a generic byte cache.

## Testing
- `cache`: a hit promotes and returns bytes; a miss returns `None`; inserting past the byte budget evicts least-recently-used entries until it fits; re-inserting an already-cached key doesn't double-count its bytes.
- `manager`: a fetch reads once from disk and is served from cache after; an asset over the cache budget is refused with `TooLarge`; a missing file reports `AssetError::Io`; path traversal, absolute paths, and empty/`.`-only paths are all rejected; eviction keeps total cached bytes within budget across several fetches; `invalidate` forces a fresh read of a file that changed on disk; sixteen concurrent fetches of distinct assets, bounded by a 4-permit semaphore, all succeed with the right bytes.

## Alternatives considered
- **An entry-count-capped cache (e.g. `lru::LruCache::new(N)`).** Rejected per the brief's own framing: it names a *byte* budget (512 MB), and asset sizes vary too widely for an entry count to approximate that meaningfully.
- **Single-flight de-duplication for concurrent same-key misses.** Rejected for now as unneeded complexity — see Decision. Worth revisiting only if duplicate reads of the same asset become a measured problem, not speculatively.
- **A C ABI from the start, mirroring `nexus_world`/`nexus_net`.** Rejected: those crates built FFI because `NexusCore` already calls into them. Nothing calls into `nexus_assets` yet, so a bridge now would be guessing at a shape with no real caller to validate it against.
