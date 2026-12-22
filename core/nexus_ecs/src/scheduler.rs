//! System scheduler with explicit dependency ordering.
//!
//! Systems declare the names of the systems they must run after.  The
//! scheduler builds a DAG and runs systems in a topological order
//! (insertion order breaks ties).  Parallel dispatch via rayon is pending
//! (Phase 1 Step 1 prompt); execution is currently sequential.

use std::collections::HashMap;

/// A registered system: a boxed function plus its dependency metadata.
pub struct SystemDescriptor {
    pub name: &'static str,
    /// Names of systems that must run before this one.
    pub dependencies: Vec<&'static str>,
    pub run: Box<dyn Fn() + Send + Sync>,
}

/// Reasons a set of systems cannot be scheduled.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum ScheduleError {
    #[error("system `{0}` is registered more than once")]
    DuplicateSystem(&'static str),
    #[error("system `{system}` depends on unknown system `{dependency}`")]
    MissingDependency {
        system: &'static str,
        dependency: &'static str,
    },
    #[error("dependency cycle among systems {0:?}")]
    Cycle(Vec<&'static str>),
}

/// Topological-sort-based scheduler.
pub struct Scheduler {
    systems: Vec<SystemDescriptor>,
}

impl Scheduler {
    pub fn new() -> Self {
        Self {
            systems: Vec::new(),
        }
    }

    pub fn add_system(&mut self, desc: SystemDescriptor) {
        self.systems.push(desc);
    }

    /// Compute the order in which systems will run: every system runs after
    /// all of its dependencies; otherwise registration order is preserved.
    pub fn execution_order(&self) -> Result<Vec<&'static str>, ScheduleError> {
        Ok(self
            .sorted_indices()?
            .into_iter()
            .map(|i| self.systems[i].name)
            .collect())
    }

    /// Execute one tick: run all systems respecting dependency order.
    ///
    /// Returns an error (and runs nothing) if the dependency graph is
    /// invalid.
    pub fn run_tick(&self) -> Result<(), ScheduleError> {
        // Phase 1 Step 1 prompt adds rayon dispatch of independent systems.
        for i in self.sorted_indices()? {
            (self.systems[i].run)();
        }
        Ok(())
    }

    /// Kahn's algorithm; ready systems are taken lowest-index first so the
    /// result is deterministic and stable with respect to registration.
    fn sorted_indices(&self) -> Result<Vec<usize>, ScheduleError> {
        let n = self.systems.len();
        let mut by_name = HashMap::with_capacity(n);
        for (i, s) in self.systems.iter().enumerate() {
            if by_name.insert(s.name, i).is_some() {
                return Err(ScheduleError::DuplicateSystem(s.name));
            }
        }

        let mut in_degree = vec![0usize; n];
        let mut dependents = vec![Vec::new(); n];
        for (i, s) in self.systems.iter().enumerate() {
            for &dep in &s.dependencies {
                let &d = by_name.get(dep).ok_or(ScheduleError::MissingDependency {
                    system: s.name,
                    dependency: dep,
                })?;
                dependents[d].push(i);
                in_degree[i] += 1;
            }
        }

        let mut ready: std::collections::BTreeSet<usize> =
            (0..n).filter(|&i| in_degree[i] == 0).collect();
        let mut order = Vec::with_capacity(n);
        while let Some(i) = ready.pop_first() {
            order.push(i);
            for &j in &dependents[i] {
                in_degree[j] -= 1;
                if in_degree[j] == 0 {
                    ready.insert(j);
                }
            }
        }

        if order.len() != n {
            let stuck = (0..n)
                .filter(|&i| in_degree[i] > 0)
                .map(|i| self.systems[i].name)
                .collect();
            return Err(ScheduleError::Cycle(stuck));
        }
        Ok(order)
    }
}

impl Default for Scheduler {
    fn default() -> Self {
        Self::new()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use parking_lot::Mutex;
    use std::sync::Arc;

    type Log = Arc<Mutex<Vec<&'static str>>>;

    fn system(log: &Log, name: &'static str, deps: &[&'static str]) -> SystemDescriptor {
        let log = Arc::clone(log);
        SystemDescriptor {
            name,
            dependencies: deps.to_vec(),
            run: Box::new(move || log.lock().push(name)),
        }
    }

    #[test]
    fn empty_scheduler_runs_nothing() {
        let s = Scheduler::default();
        assert_eq!(s.execution_order().unwrap(), Vec::<&str>::new());
        s.run_tick().unwrap();
    }

    #[test]
    fn independent_systems_run_in_registration_order() {
        let log = Log::default();
        let mut s = Scheduler::new();
        for name in ["a", "b", "c"] {
            s.add_system(system(&log, name, &[]));
        }
        s.run_tick().unwrap();
        assert_eq!(*log.lock(), ["a", "b", "c"]);
    }

    #[test]
    fn dependencies_run_first_even_if_registered_later() {
        let log = Log::default();
        let mut s = Scheduler::new();
        s.add_system(system(&log, "render", &["physics"]));
        s.add_system(system(&log, "physics", &["input"]));
        s.add_system(system(&log, "input", &[]));
        s.run_tick().unwrap();
        assert_eq!(*log.lock(), ["input", "physics", "render"]);
    }

    #[test]
    fn diamond_dependencies_respected() {
        let log = Log::default();
        let mut s = Scheduler::new();
        s.add_system(system(&log, "d", &["b", "c"]));
        s.add_system(system(&log, "c", &["a"]));
        s.add_system(system(&log, "b", &["a"]));
        s.add_system(system(&log, "a", &[]));
        assert_eq!(s.execution_order().unwrap(), ["a", "c", "b", "d"]);
        s.run_tick().unwrap();
        s.run_tick().unwrap();
        assert_eq!(*log.lock(), ["a", "c", "b", "d", "a", "c", "b", "d"]);
    }

    #[test]
    fn cycle_is_reported_and_nothing_runs() {
        let log = Log::default();
        let mut s = Scheduler::new();
        s.add_system(system(&log, "free", &[]));
        s.add_system(system(&log, "x", &["y"]));
        s.add_system(system(&log, "y", &["x"]));
        assert_eq!(s.run_tick(), Err(ScheduleError::Cycle(vec!["x", "y"])));
        assert!(log.lock().is_empty());
    }

    #[test]
    fn self_dependency_is_a_cycle() {
        let log = Log::default();
        let mut s = Scheduler::new();
        s.add_system(system(&log, "x", &["x"]));
        assert_eq!(s.execution_order(), Err(ScheduleError::Cycle(vec!["x"])));
    }

    #[test]
    fn missing_dependency_is_reported() {
        let log = Log::default();
        let mut s = Scheduler::new();
        s.add_system(system(&log, "a", &["ghost"]));
        assert_eq!(
            s.run_tick(),
            Err(ScheduleError::MissingDependency {
                system: "a",
                dependency: "ghost"
            })
        );
        assert!(log.lock().is_empty());
    }

    #[test]
    fn duplicate_system_name_is_reported() {
        let log = Log::default();
        let mut s = Scheduler::new();
        s.add_system(system(&log, "a", &[]));
        s.add_system(system(&log, "a", &[]));
        assert_eq!(s.run_tick(), Err(ScheduleError::DuplicateSystem("a")));
    }
}
