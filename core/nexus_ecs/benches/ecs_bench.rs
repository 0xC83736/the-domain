//! ECS benchmarks — Phase 1 gate (asserted by `tools/benchmark/assert_ecs.py`):
//!   `spawn_despawn_1m`  spawn + despawn 1M entities            < 50ms
//!   `query_100k`        query 100k entities                    < 2ms
//!
//! NOTE: component storage and the typed query API are not implemented yet
//! (Phase 1 Step 1).  Until they are, `query_100k` measures the closest
//! existing operation: a liveness lookup of every one of 100k entities
//! against the world's generation table.  Once `world.query::<(A, B, C)>()`
//! exists this bench must be switched to iterate 3 components.

use criterion::{black_box, criterion_group, criterion_main, Criterion};
use nexus_ecs::World;

fn bench_spawn_despawn(c: &mut Criterion) {
    c.bench_function("spawn_despawn_1m", |b| {
        b.iter(|| {
            let world = World::new();
            let entities: Vec<_> = (0..1_000_000).map(|_| world.spawn()).collect();
            assert_eq!(world.entity_count(), 1_000_000);
            for e in entities {
                world.despawn(black_box(e));
            }
            assert_eq!(world.entity_count(), 0);
        });
    });
}

fn bench_query_100k(c: &mut Criterion) {
    let world = World::new();
    let entities: Vec<_> = (0..100_000).map(|_| world.spawn()).collect();
    c.bench_function("query_100k", |b| {
        b.iter(|| {
            let alive = black_box(&entities)
                .iter()
                .filter(|&&e| world.is_alive(e))
                .count();
            assert_eq!(alive, 100_000);
        });
    });
}

fn bench_entity_count(c: &mut Criterion) {
    c.bench_function("spawn_100k_entity_count", |b| {
        let world = World::new();
        let _entities: Vec<_> = (0..100_000).map(|_| world.spawn()).collect();
        b.iter(|| {
            black_box(world.entity_count());
        });
    });
}

criterion_group!(
    benches,
    bench_spawn_despawn,
    bench_query_100k,
    bench_entity_count
);
criterion_main!(benches);
