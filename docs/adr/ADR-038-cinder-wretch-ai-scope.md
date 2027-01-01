# ADR-038: Scope for Cinder Wretch AI

## Status
**Accepted, built in ADR-039.** The open questions were settled as follows:
player health moved to the server; terrain option B (a Rust port of the
layout) was taken now rather than later; the suggested numbers are used as
they stand; and wretches hunt as a pack. ADR-039 records what was built.

## Where things stand (after ADR-036/037)
| Piece | State |
|---|---|
| NPC spawn, health, death, respawn | Server. Done (ADR-020/030). |
| Aggro / lost aggro | Server, `update_npc_aggro`. Only runs inside `player_moved`, so a player standing still is never noticed and an NPC never notices on its own clock (ADR-029's stated limitation). `NpcAggroed`/`NpcLostAggro` notices exist; the client ignores them. |
| NPC movement | **None.** `NpcInstance.pos` only changes on respawn. |
| NPC attacks | **None.** |
| Player health | **Client only** (`UNexusHealthComponent`, used by lava). The server has no player health, damage, or death. |
| NPC position on the client | Replaced on every snapshot, not interpolated (ADR-031), then stood on the client's ground by a downward trace (ADR-036). |
| Terrain on the server | **None for Cinderreach.** Its land is generated on the client (`FNexusCinderLayout`, 847 lines of C++). Online, the seed is `floor(unix_time / (ReshapeHours*3600))`, which is deterministic, so the server could rebuild the same land, but nothing does. |
| Tick → client notices | `RealmState::tick` returns nothing, but `snapshots()` already returns `Vec<Outgoing>` every tick. That is the hook. |

## Proposed phases

### 1. Server brain: notice, chase, give up (M)
- Give each NPC a behaviour state: `Idle → Chase(target) → Attack(target) →
  Return → Idle`, kept in `RealmState` beside `npc_targets`, not in
  `nexus_combat` (the split ADR-029 chose).
- Move the aggro check into the tick at about 5 Hz. It reuses
  `resolve_detection_check` as it is, so standing still no longer hides a
  player, and `player_moved` stops doing AI work.
- Chase in XY: step toward the target at the enemy's speed each tick, stop
  at attack range, and turn back past a leash distance from the spawn point.
  `Return` walks home and heals to full, the usual anti-kite rule.
- New `EnemyDef` fields (serde default, so old files load): `move_speed_cm_s`,
  `attack_range_cm`, `attack_damage`, `attack_interval_s`, `leash_cm`.
- Rust tests: a state-machine unit test per transition, plus a round-trip
  test in which a wretch walks toward a stationary client over the real
  wire.

### 2. Bites: NPC damage to players (M)
- Server: in `Attack`, every `attack_interval_s` within range, emit
  `Notice::NpcAttacked { instance, target, damage }` to the AOI audience, so
  everyone sees the lunge and only the target takes damage.
- Client: the target calls `UNexusHealthComponent::Harm(damage)`, reusing the
  existing death and "wake at the gate" flow. Every viewer plays
  `A_CinderWretch_Attack` on that NPC.
- The server has to learn when a player died, to drop aggro on them. The
  smallest version is a `PlayerDied` request from the client, or reusing the
  existing travel/respawn move.
- Protocol version bump (new notice).

### 3. Client motion (S–M)
- NPC positions start changing continuously, so route `NpcSnapshot` through
  the same interpolation buffer players use (`RemoteView`), which ADR-031
  deferred until there was motion.
- Play walk while moving and idle when not (the Spider has `Walk`). Face the
  direction of travel, or the target while attacking. This replaces the
  cosmetic "face a player within 20 m" from ADR-036.
- Optional: show `NpcAggroed` with a small "!" over the wretch and a minimap
  tint.

### 4. Terrain: the big choice (S or L)
The server can't see Cinderreach's ground, so a chase is a straight line in
XY and the client stands the wretch on whatever is below.

- **A. Straight-line chase, client grounds it (S, recommended now).** It works
  on open ground, which is most of Cinderreach. Wretches walk through
  boulders and basalt columns, climb straight over ridges, and can end up on
  a cavern roof while the player is in the cavern. Lava doesn't matter for a
  fire creature. Leash and detection range keep it to short distances.
- **B. Port `FNexusCinderLayout` to Rust (`nexus_worldgen`) (L).** Same seed
  rule, so the server gets the real heightfield, lava, caverns and walls.
  That gives true NPC heights (so the ADR-037 horizontal-range workaround can
  go), line of sight for detection, steering or pathing around obstacles,
  correct spawn heights, and real movement validation for players in
  Cinderreach, which today is plausibility checks only. The risk is C++/Rust
  float determinism: it needs a cross-language golden test (the same seed
  gives the same heights at sample points), and the two copies must change
  together from then on.

Recommendation: build 1–3 on A, and take on B as its own project when
obstacle clipping becomes the most visible problem.

## Suggested first numbers (Cinder Wretch, Grunt)
| | |
|---|---|
| Speed | 380 cm/s (about a player's jog, so the player can escape by sprinting) |
| Detection | existing `aggro_range_cm` 1200 |
| Attack | 8 damage every 1.2 s within 180 cm (about 12 bites to kill a player at 100 HP) |
| Leash | 3000 cm from spawn; heals on return |

Slag Warden (Elite) uses the same loop with slower, harder numbers, for
example 260 cm/s and 22 damage every 2 s.

## Open questions
1. **Player health authority:** keep it on the client (the server sends
   damage, the client applies it, as lava does) for now, or move health to
   the server? Server authority is the "right" end state, but it touches
   lava, death, respawn and every future damage source. The recommendation
   is client-applied for phase 2, with a separate ADR for server authority.
2. **Terrain:** A now and B later, as recommended, or B first?
3. **Numbers:** are the figures above the right feel for a starter enemy?
4. **Group behaviour:** should a wretch that aggroes alert wretches near it
   (pack pull)? It's cheap to add in phase 1.
