//! XP & leveling (design doc §2). This is the "second entry point" the
//! progression doc deliberately deferred: `skills-progression-system.md`
//! §4 treats XP gain and level-up as "existing/assumed gameplay systems
//! feeding `PlayerProgressionComponent.xp`/`level`" and only specifies
//! what happens *after* a level crosses a threshold. [`LevelTable`] and
//! [`apply_xp_gain`] are that concrete source.

use nexus_progression::ProgressionStore;
use std::collections::HashMap;

/// A static, data-driven `level -> xp_required` table plus a per-level
/// milestone bonus — never a hardcoded formula, so tuning the curve is a
/// data edit, not a recompile (design doc §2).
#[derive(Debug, Default)]
pub struct LevelTable {
    /// `thresholds[i]` is the XP required to advance from level `i + 1`
    /// to level `i + 2`. An empty slot (table "runs out") means the
    /// level cap question (design doc §7) is answered by this table
    /// simply having no further entry — XP keeps accumulating but no
    /// further level-up fires.
    thresholds: Vec<u64>,
    /// Bonus skill points on top of `base_points_per_level`, keyed by
    /// the level just reached — the milestone table the progression doc
    /// refers to as "bonus points from milestone quests."
    milestones: HashMap<u32, u32>,
    base_points_per_level: u32,
}

impl LevelTable {
    pub fn new(base_points_per_level: u32) -> Self {
        Self {
            thresholds: Vec::new(),
            milestones: HashMap::new(),
            base_points_per_level,
        }
    }

    /// Appends the next level's threshold. Thresholds must be given in
    /// level order starting from level 1 — `with_threshold` called once
    /// sets the XP needed to go from level 1 to level 2, called again
    /// sets level 2 to level 3, and so on.
    pub fn with_threshold(mut self, xp_required: u64) -> Self {
        self.thresholds.push(xp_required);
        self
    }

    pub fn with_milestone(mut self, level: u32, bonus_points: u32) -> Self {
        self.milestones.insert(level, bonus_points);
        self
    }

    /// XP required to advance away from `level`, or `None` once the
    /// table runs out (the level cap, by construction rather than a
    /// special-cased field).
    fn xp_required_from(&self, level: u32) -> Option<u64> {
        self.thresholds
            .get((level.checked_sub(1)?) as usize)
            .copied()
    }

    fn points_for_reaching(&self, level: u32) -> u32 {
        self.base_points_per_level + self.milestones.get(&level).copied().unwrap_or(0)
    }
}

/// What a single `apply_xp_gain` call settled.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct LevelUpOutcome {
    pub new_xp: u64,
    pub new_level: u32,
    pub levels_gained: u32,
    pub skill_points_awarded: u32,
}

/// Credits `amount` XP to `player` and resolves as many level-ups as the
/// new total crosses, in one call — a quest turn-in granting enough XP
/// to cross two thresholds at once awards both levels' skill points
/// immediately, not one per server tick.
///
/// This function, not `nexus_progression`, owns the level table and the
/// decision of *when* a level-up happens; `nexus_progression::grant_level`
/// still owns writing the result (and its own skill-point audit entry) —
/// same split as `nexus_quests` owning quest state while reward
/// settlement itself immediately calls into `nexus_economy::apply`.
pub fn apply_xp_gain(
    progression: &mut ProgressionStore,
    table: &LevelTable,
    player: u64,
    amount: u64,
) -> LevelUpOutcome {
    let new_xp = progression.credit_xp(player, amount);
    let mut level = progression.progression(player).level;
    let mut levels_gained = 0u32;
    let mut points_awarded = 0u32;

    while let Some(required) = table.xp_required_from(level) {
        if new_xp < required {
            break;
        }
        level += 1;
        levels_gained += 1;
        points_awarded += table.points_for_reaching(level);
    }

    if levels_gained > 0 {
        // Infallible here: `level` only ever increases in this loop, and
        // ProgressionStore::grant_level only rejects a level going
        // backwards.
        progression
            .grant_level(player, level, points_awarded)
            .expect("level only increases in apply_xp_gain's own loop");
    }

    LevelUpOutcome {
        new_xp,
        new_level: level,
        levels_gained,
        skill_points_awarded: points_awarded,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use nexus_progression::SkillTreeTable;

    fn table() -> LevelTable {
        LevelTable::new(1)
            .with_threshold(100) // level 1 -> 2
            .with_threshold(250) // level 2 -> 3
            .with_milestone(2, 2) // level 2 is a milestone: +2 bonus points
    }

    fn store() -> ProgressionStore {
        ProgressionStore::new(SkillTreeTable::build(vec![]).unwrap())
    }

    #[test]
    fn xp_below_threshold_grants_no_level() {
        let mut store = store();
        let outcome = apply_xp_gain(&mut store, &table(), 1, 40);
        assert_eq!(
            outcome,
            LevelUpOutcome {
                new_xp: 40,
                new_level: 1,
                levels_gained: 0,
                skill_points_awarded: 0
            }
        );
        assert_eq!(store.progression(1).skill_points_total, 0);
    }

    #[test]
    fn crossing_one_threshold_awards_base_plus_milestone_points() {
        let mut store = store();
        let outcome = apply_xp_gain(&mut store, &table(), 1, 100);
        assert_eq!(outcome.new_level, 2);
        assert_eq!(outcome.levels_gained, 1);
        assert_eq!(outcome.skill_points_awarded, 3); // 1 base + 2 milestone
        assert_eq!(store.progression(1).skill_points_total, 3);
    }

    #[test]
    fn a_single_grant_crossing_two_thresholds_awards_both_levels_at_once() {
        let mut store = store();
        let outcome = apply_xp_gain(&mut store, &table(), 1, 400);
        assert_eq!(outcome.new_level, 3);
        assert_eq!(outcome.levels_gained, 2);
        // level 2: 1 base + 2 milestone = 3; level 3: 1 base + 0 = 1
        assert_eq!(outcome.skill_points_awarded, 4);
    }

    #[test]
    fn xp_past_the_table_s_last_threshold_still_accumulates_with_no_further_level() {
        let mut store = store();
        apply_xp_gain(&mut store, &table(), 1, 400); // reaches level 3, table has no 3rd threshold
        let outcome = apply_xp_gain(&mut store, &table(), 1, 10_000);
        assert_eq!(outcome.new_level, 3);
        assert_eq!(outcome.levels_gained, 0);
        assert_eq!(outcome.new_xp, 10_400);
    }

    #[test]
    fn two_separate_grants_crossing_the_same_threshold_match_one_combined_grant() {
        let mut store_a = store();
        apply_xp_gain(&mut store_a, &table(), 1, 60);
        apply_xp_gain(&mut store_a, &table(), 1, 60);

        let mut store_b = store();
        apply_xp_gain(&mut store_b, &table(), 1, 120);

        assert_eq!(store_a.progression(1).level, store_b.progression(1).level);
        assert_eq!(
            store_a.progression(1).skill_points_total,
            store_b.progression(1).skill_points_total
        );
    }
}
