# ADR-039: Cinder Wretch AI, the server's copy of Cinderreach, and server-side player health

## Status
Accepted. Builds ADR-038 with the choices made on it: server-authoritative
player health, terrain option B, ADR-038's numbers, and pack aggro.

## Decisions

### 1. The server generates Cinderreach's land (`nexus_worldgen::cinder`)
- `FNexusCinderLayout` is ported line for line to Rust: `CinderLayout::generate(seed)`
  gives the same cones, rivers, lakes, ranges, ravines, camp, loot and props,
  plus the heightfield, lava, cut (cavern) and reachable masks.
- UE's maths is copied exactly where it feeds the result: `FRandomStream`,
  `PerlinNoise1D/2D` (float), `SmoothStep`, `HashCombineFast`,
  `RoundToInt32`/`CeilToInt32`, float `UE_PI`/`sinf`/`powf`, and MSVC's
  right-to-left order when two random draws are passed to one call. Where a
  call is not an argument list (`X.GetRotated(r1) * r2`), the left draw comes
  first.
- **Golden test across the two languages.** `TheDomain.World.CinderLayoutGolden`
  writes `core/nexus_worldgen/tests/data/cinder_golden.json` for four seeds
  and the clock seed; `cargo test -p nexus_worldgen --test cinder_golden`
  checks the Rust port against it (relative tolerance 0.01; in practice values
  differ only in the 17th digit). The UE test then compares against the file
  on every run. **Changing either copy means changing both, then rewriting the
  file with `-CinderGoldenWrite`.**
- The seed: the server uses the same clock rule as the client
  (`HashCombineFast(GetTypeHash(int64 period), 'CIND') & 0x7FFFFFFF`, one-hour
  periods) and sends the seed in `Welcome.layout_seed`. The client builds the
  server's seed when it has one and rebuilds (land, camp, loot) if the seed
  changes while it is in the realm. The server reshapes only when no player is
  in the realm. `--land-seed N` pins it; `--no-land` turns terrain off.

### 2. Enemy AI on the server (`nexus_server::npc_ai`)
- `EnemyDef.ai` (optional, serde default) holds `move_speed_cm_s`,
  `attack_range_cm`, `attack_damage`, `attack_interval_s`, `leash_cm` and
  `pack_alert_radius_cm`. Enemies without it keep the old aggro-only
  behaviour.
- A brain per NPC, `Idle → Chase → Return → Idle`, thinks at 5 Hz from the
  tick, so a player standing still is noticed. Detection is
  `resolve_detection_check` plus line of sight over the real ground.
- Chase steers around the ground (it tries turns of 0/±35/±70/±105°), keeps
  110 cm apart from other NPCs, never enters lava or impassable slopes, and
  stands on the terrain height. Within reach it winds up for 0.4 s, then bites
  every `attack_interval_s`.
- Giving up: past `leash_cm` from home, or past twice the aggro range from the
  target. An enemy that was **shot** (and the pack it called) ignores the
  second rule and comes as far as its leash, so it can't be sniped from past
  its sight while it heals at home after every shot. `Return` walks home and
  heals to full on arrival.
- **Pack:** when a wretch aggroes, idle enemies of the same kind within
  `pack_alert_radius_cm` (2500 cm for the wretch) aggro on the same player.
- NPCs spawn and respawn on land: snapped to the ground, moved to a reachable
  spot clear of lava within 30 m.
- Numbers (`Cinderreach.worldgen.json`): Cinder Wretch 380 cm/s, 8 damage
  every 1.2 s within 180 cm, leash 3000 cm, pack 2500 cm. Slag Warden
  260 cm/s, 22 damage every 2 s within 220 cm, leash 3000 cm, no pack.

### 3. Player health is the server's
- The server keeps health (100) for every player in a realm with AI, and
  regenerates 4/s after 8 s unharmed. It sends `PlayerHealth` (at most 4 Hz,
  at once on a change that matters).
- Bites are server damage. Damage only the client can see (lava, for now) is
  reported as `Request::HarmSelf { amount }` (capped at 1000, nonsense
  ignored; batched by the client every 0.25 s), so the server has the final
  word on all of it.
- At 0 the server sends `PlayerFell`, resets health, drops every enemy's
  aggro on that player and forgets where they are. For 2 s after that, any
  move the player reports is taken as a new placement: moves sent before
  their client heard they fell are still on the way, and without the grace
  the teleport back to the gate would be corrected.
- The client's `UNexusHealthComponent` becomes a display of the server's
  value while connected (`ApplyServerHealth`; `Harm` forwards to the server;
  no local regen), and falls back to local health offline.

### 4. Protocol 22
`Welcome.layout_seed`; `Request::HarmSelf`; notices `NpcAttacked`,
`PlayerHealth`, `PlayerFell`. FFI events `NPC_ATTACKED` (34), `PLAYER_HEALTH`
(35), `PLAYER_FELL` (36); `CONNECTED.code` is the layout seed.

### 5. Client
`ANexusRemoteNpc` glides to each new server position, faces its direction of
travel, plays walk while moving and idle when not, and plays the attack
animation (turned towards its target) on `NpcAttacked`.

## Consequences
- The ADR-037 horizontal hit range still stands. NPC heights are now correct,
  so it could become 3D, but that's a separate change.
- Player movement in Cinderreach is still only checked for plausibility. The
  server now has the ground, so checking against it is the obvious next step.
- No pathfinding: steering gets round boulders and ridges, not mazes. A
  wretch can be stuck behind a long wall; if so, it gives up at its leash.

## Tests
- Rust: `nexus_worldgen` cinder unit tests and the golden test; 8 `npc_ai`
  tests (standing on land, pack, bites, leash and heal, shot from afar,
  falling plus the move grace, regen, clock reshape).
- UE: `TheDomain.World.CinderLayoutGolden`; `TheDomain.Net.CinderWretchAi`
  (real server and land: the seed matches, NPCs stand on the ground, a wretch
  bites a walking player, the player falls and returns to the gate with no
  corrections; with rendering it saves `CinderWretchBite.png`).
  `TheDomain.Net.CinderNpcs` still passes with wretches that fight back.
