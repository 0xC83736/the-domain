//! # nexus_ecs
//!
//! Archetype-based Entity Component System for The Domain.
//!
//! ```
//! use nexus_ecs::{World, Without};
//! struct Position(f32, f32);
//! struct Velocity(f32, f32);
//! struct Anchored;
//!
//! let world = World::new();
//! let ship = world.spawn_with((Position(0.0, 0.0), Velocity(1.0, 0.5)));
//! world.spawn_with((Position(5.0, 5.0), Velocity(1.0, 0.0), Anchored));
//!
//! // A movement system: every un-anchored mover advances by its velocity.
//! for (pos, vel, _) in world.query::<(&mut Position, &Velocity, Without<Anchored>)>().iter() {
//!     pos.0 += vel.0;
//!     pos.1 += vel.1;
//! }
//! assert_eq!(world.get::<Position>(ship).unwrap().0, 1.0);
//!
//! world.insert(ship, (Anchored,));
//! assert!(world.has::<Anchored>(ship));
//! ```
//!
//! ## Design principles
//! - Data-oriented: components packed contiguously by archetype for cache efficiency
//! - Thread-safe: any number of systems may query concurrently; component
//!   access is checked per column at runtime (conflicts panic, never alias),
//!   structural changes are exclusive
//! - No runtime reflection: component types resolved at compile time via generics
//! - Generation counters on entity IDs prevent ABA aliasing after despawn

pub mod archetype;
pub mod bundle;
pub mod command;
pub mod component;
pub mod entity;
pub mod ffi;
pub mod query;
pub mod scheduler;
pub mod world;

pub use bundle::Bundle;
pub use command::CommandBuffer;
pub use component::{Component, TypeInfo};
pub use entity::{Entity, EntityId};
pub use query::{Query, QueryBorrow, QueryIter, With, Without};
pub use scheduler::{ScheduleError, Scheduler, SystemDescriptor};
pub use world::{Ref, RefMut, World};
