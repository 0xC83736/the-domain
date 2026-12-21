# ADR-004: WorldZoneRegistry and the realm manifest

**Status:** Accepted
**Date:** 2026-12-21

## Decision
A realm is **data, not architecture**. Each realm is one versioned, immutable
manifest (`ZoneProfile`, see `core/nexus_world/src/manifest.rs`) plus a content
package. The `WorldZoneRegistry` in `nexus_world` is the single source of truth
for gate slots, the Atlas, travel, budgets and moderation.

## Rules
1. **Immutable versions.** A published `(id, version)` never changes. Re-registering
   identical content is a no-op; different content is refused.
2. **Rollback is a pointer move.** The registry keeps an *active* version per realm;
   `set_active` moves it to any published version.
3. **Validated on entry.** Invalid manifests never enter the registry: id format,
   Nanite and SVO shares summing to 1, gravity range, caps greater than zero,
   declared VRAM under the 6144 MB ceiling, and a 150-avatar shard cap for
   creator-owned realms. Unknown manifest fields are rejected.
4. **Strings, not enums, for open sets.** `cluster`, `tags` and `lighting.preset`
   are strings so new clusters and presets need no code change.
5. **No realm-specific Concourse geometry.** A realm contributes a portal material,
   a name plate and a thumbnail only.
6. **Gate Halls.** One hall holds 12 gate slots. Hall count is derived from the
   realm count (6 realms: 1 hall, 36: 3, 100: 9, 300: 25). The Atlas lists every
   realm; halls showcase featured, new and seasonal ones.

## Consequences
- Adding the hundredth realm costs the same as adding the second.
- The Unreal side reads the same manifest; physics and caps come from the Rust
  `ZoneProfile` and are not hard-coded in Blueprints.
- Realm content loads only when a gate opens; empty realms cost only stored data.

## Not decided here
- Whether creator realms get a hall slot at launch or appear only in the Atlas.
- The Atlas ranking function (activity and friend presence are the starting signals).
- The FFI surface that exposes the registry to the `NexusCore` plugin.

## Tests
`core/nexus_world/src/tests.rs`: manifest round trip, malformed and unknown-field
rejection, each validation rule, immutability, rollback, and loading 300 realms.
