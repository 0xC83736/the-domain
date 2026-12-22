//! Deferred structural changes.
//!
//! A query (or component ref) holds the world's structure lock shared, so
//! spawning, despawning, inserting or removing from the same thread while
//! it is alive would wait on itself.  Record those changes in a
//! [`CommandBuffer`] during iteration and [`apply`](CommandBuffer::apply)
//! it afterwards:
//!
//! ```
//! use nexus_ecs::{CommandBuffer, Entity, World};
//! # struct Health(i32);
//! let world = World::new();
//! world.spawn_with((Health(0),));
//! world.spawn_with((Health(10),));
//!
//! let mut commands = CommandBuffer::new();
//! for (entity, health) in world.query::<(Entity, &Health)>().iter() {
//!     if health.0 <= 0 {
//!         commands.despawn(entity);
//!     }
//! }
//! commands.apply(&world);
//! assert_eq!(world.entity_count(), 1);
//! ```

use std::fmt;

use crate::bundle::Bundle;
use crate::component::Component;
use crate::entity::Entity;
use crate::world::World;

type Command = Box<dyn FnOnce(&World) + Send>;

/// An ordered list of structural changes to apply to a [`World`] later.
#[derive(Default)]
pub struct CommandBuffer {
    commands: Vec<Command>,
}

impl CommandBuffer {
    pub fn new() -> Self {
        Self::default()
    }

    /// Queue spawning an entity with `bundle`.
    pub fn spawn<B: Bundle>(&mut self, bundle: B) {
        self.commands.push(Box::new(move |world| {
            world.spawn_with(bundle);
        }));
    }

    /// Queue inserting `bundle` into `entity` (ignored if it is dead by then).
    pub fn insert<B: Bundle>(&mut self, entity: Entity, bundle: B) {
        self.commands.push(Box::new(move |world| {
            world.insert(entity, bundle);
        }));
    }

    /// Queue removing (and dropping) `entity`'s `T`, if it has one by then.
    pub fn remove<T: Component>(&mut self, entity: Entity) {
        self.commands.push(Box::new(move |world| {
            world.remove::<T>(entity);
        }));
    }

    /// Queue despawning `entity` (ignored if it is dead by then).
    pub fn despawn(&mut self, entity: Entity) {
        self.commands.push(Box::new(move |world| {
            world.despawn(entity);
        }));
    }

    pub fn len(&self) -> usize {
        self.commands.len()
    }

    pub fn is_empty(&self) -> bool {
        self.commands.is_empty()
    }

    /// Run every queued command against `world`, in order, leaving the
    /// buffer empty.  Must not be called while this thread holds a query or
    /// component ref on `world`.
    pub fn apply(&mut self, world: &World) {
        for command in self.commands.drain(..) {
            command(world);
        }
    }
}

impl fmt::Debug for CommandBuffer {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("CommandBuffer")
            .field("len", &self.commands.len())
            .finish()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[derive(Debug, PartialEq)]
    struct Hp(i32);
    struct Burning;

    #[test]
    fn commands_apply_in_order_after_iteration() {
        let world = World::new();
        let a = world.spawn_with((Hp(0),));
        let b = world.spawn_with((Hp(5),));
        let c = world.spawn_with((Hp(-3), Burning));

        let mut cmd = CommandBuffer::new();
        for (e, hp) in world.query::<(Entity, &Hp)>().iter() {
            if hp.0 <= 0 {
                cmd.despawn(e);
                cmd.spawn((Hp(100),)); // respawn a replacement
            } else {
                cmd.insert(e, (Burning,));
            }
        }
        cmd.remove::<Burning>(c); // c is despawned first: ignored
        assert_eq!(cmd.len(), 6);
        cmd.apply(&world);
        assert!(cmd.is_empty());

        assert!(!world.is_alive(a) && !world.is_alive(c));
        assert!(world.has::<Burning>(b));
        assert_eq!(world.entity_count(), 3);
        assert_eq!(
            world.query::<&Hp>().iter().filter(|h| h.0 == 100).count(),
            2
        );
    }

    #[test]
    fn command_buffer_is_send() {
        fn assert_send<T: Send>() {}
        assert_send::<CommandBuffer>();
    }
}
