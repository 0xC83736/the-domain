//! Counts attempts per key in fixed windows: after `max` in one window, the
//! key is refused until the window ends.

use std::collections::HashMap;
use std::time::{Duration, Instant};

struct Window {
    count: u32,
    ends: Instant,
}

#[derive(Default)]
pub(crate) struct Limiter {
    windows: HashMap<String, Window>,
}

impl Limiter {
    /// How long until `key` may try again, if it has used up its `max`.
    pub fn blocked(&mut self, key: &str, max: u32) -> Option<Duration> {
        let now = Instant::now();
        let w = self.windows.get(key)?;
        if w.ends <= now {
            self.windows.remove(key);
            return None;
        }
        (w.count >= max).then(|| w.ends - now)
    }

    /// Counts one attempt by `key`.
    pub fn note(&mut self, key: &str, window: Duration) {
        let now = Instant::now();
        if self.windows.len() > 100_000 {
            self.windows.retain(|_, w| w.ends > now);
        }
        let w = self.windows.entry(key.to_owned()).or_insert(Window {
            count: 0,
            ends: now + window,
        });
        if w.ends <= now {
            *w = Window {
                count: 0,
                ends: now + window,
            };
        }
        w.count += 1;
    }

    pub fn clear(&mut self, key: &str) {
        self.windows.remove(key);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn keys_are_refused_after_max_in_a_window() {
        let mut l = Limiter::default();
        let w = Duration::from_secs(60);
        for _ in 0..3 {
            assert!(l.blocked("a", 3).is_none());
            l.note("a", w);
        }
        assert!(l.blocked("a", 3).unwrap() <= w);
        assert!(l.blocked("b", 3).is_none());
        l.clear("a");
        assert!(l.blocked("a", 3).is_none());

        let short = Duration::from_millis(20);
        l.note("c", short);
        assert!(l.blocked("c", 1).is_some());
        std::thread::sleep(short * 2);
        assert!(l.blocked("c", 1).is_none());
    }
}
