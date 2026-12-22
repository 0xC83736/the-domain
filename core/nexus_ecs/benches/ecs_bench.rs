//! ECS benchmarks — Phase 1 gate (asserted by `tools/benchmark/assert_ecs.py`):
//!   `spawn_despawn_1m`  spawn + despawn 1M entities                  < 50ms
//!   `query_100k`        query 100k entities with 3 components         < 2ms
//!
//! Ungated, tracked by the CI regression gate:
//!   `spawn_100k_with_3_components`  batch spawn with component data
//!   `insert_remove_10k`             archetype moves (add + remove a component)
//!   `spawn_100k_entity_count`       entity count lookup

use criterion::{black_box, criterion_group, criterion_main, BatchSize, Criterion};
use nexus_ecs::World;

#[derive(Clone, Copy)]
struct Position([f32; 3]);
#[derive(Clone, Copy)]
struct Velocity([f32; 3]);
#[derive(Clone, Copy)]
struct Health(f32);
#[derive(Clone, Copy)]
struct Stunned;

fn movers(n: usize) -> impl Iterator<Item = (Position, Velocity, Health)> {
    (0..n).map(|i| {
        let f = i as f32;
        (
            Position([f, 0.0, 0.0]),
            Velocity([1.0, 0.5, 0.25]),
            Health(100.0),
        )
    })
}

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
    world.spawn_batch(movers(100_000));
    c.bench_function("query_100k", |b| {
        b.iter(|| {
            let mut q = world.query::<(&mut Position, &Velocity, &Health)>();
            let mut n = 0usize;
            for (pos, vel, health) in q.iter() {
                if health.0 > 0.0 {
                    pos.0[0] += vel.0[0];
                    pos.0[1] += vel.0[1];
                    pos.0[2] += vel.0[2];
                }
                n += 1;
            }
            assert_eq!(black_box(n), 100_000);
        });
    });
}

fn bench_spawn_with_components(c: &mut Criterion) {
    c.bench_function("spawn_100k_with_3_components", |b| {
        b.iter(|| {
            let world = World::new();
            let es = world.spawn_batch(movers(100_000));
            black_box(es.len());
        });
    });
}

fn bench_insert_remove(c: &mut Criterion) {
    c.bench_function("insert_remove_10k", |b| {
        b.iter_batched(
            || {
                let world = World::new();
                let es = world.spawn_batch(movers(10_000));
                (world, es)
            },
            |(world, es)| {
                for &e in &es {
                    world.insert(e, (Stunned,));
                }
                for &e in &es {
                    black_box(world.remove::<Stunned>(e));
                }
            },
            BatchSize::LargeInput,
        );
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
    bench_spawn_with_components,
    bench_insert_remove,
    bench_entity_count
);
criterion_main!(benches);
