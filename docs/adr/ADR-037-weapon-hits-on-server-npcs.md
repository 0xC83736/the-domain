# ADR-037: Player weapon hits on server NPCs, and a horizontal range check

## Status
Accepted. Closes ADR-036's "players can't hit NPCs from the game yet".

## Context
After ADR-036, Cinderreach's NPCs were visible but could not be hurt from
the game. `UNexusWeaponComponent` only applied local `ApplyPointDamage`, and
nothing in the UE client sent `ResolveHit`. Two more things stood in the way:
- `ANexusRemoteNpc` had no collision, so shots and swings passed through it.
- `nexus_combat::validate_hit` measured 3D distance. Worldgen spawns every
  NPC at its area's flat `bounds.height` (500 cm in Cinderreach), while the
  client stands it on the ground it generates itself. A player next to a
  wretch is therefore hundreds of cm away from it vertically, so every melee
  hit would be refused.

## Decision
- **Hitbox**: `ANexusRemoteNpc::Hitbox`, a capsule with the `Pawn` profile,
  which is what the weapon's traces and sweeps already look for. It is sized
  from the look (`FNexusNpcLook::HitRadius`, `Height`) and switched off when
  the NPC dies.
- **Routing**: `UNexusWeaponComponent::StrikeActor` sends a hit on an
  `ANexusRemoteNpc` to `UNexusNetSubsystem::RequestNpcHit` instead of
  applying damage. Nothing is decided locally. The result shows through
  the snapshot's health fraction and `NPC_KILLED` (ADR-031/036), and
  `OnNpcHit`/`OnNpcHitRefused` report the answer.
  - Damage type comes from the weapon style: melee → Slash, firearm →
    Pierce. `FNexusWeaponStats` has no damage-type field yet; add one when
    a weapon needs something else.
  - Reach sent = weapon range + the NPC's hit radius + 100 cm, because the
    server measures centre to centre and may lag behind where the player is.
    `range_cm` is still client-supplied, as before this change.
- **Server range check is horizontal** (`validate_hit`). The stored NPC
  height isn't where the NPC stands in a realm whose ground is generated on
  the client, so vertical distance only produced false refusals. Vertical
  reach is left to the client's trace against the NPC it shows.
- The melee swing's "not through walls" check now aims at the centre of the
  hit component rather than the actor's location. An NPC's actor location
  is at its feet, which a slope can hide. For characters nothing changes,
  because the capsule centre is the actor location.

## Testing
- `nexus_combat`:
  `range_is_measured_horizontally_so_a_flat_spawn_height_doesnt_refuse_hits`.
  `cargo test --workspace` passes.
- `TheDomain.Net.CinderNpcs` is extended. The player equips the M1911, loads
  it and fires from the gate at the nearest wretch in sight (43 m in the run).
  Server-resolved hits of 34 took it from 90 to 56 to 22 to dead, and it
  played its death.
- `TheDomain.Player.Weapons` still passes, including the knife.

## Not done
- No hit marker or damage numbers. The health bar is the only feedback.
- NPCs don't fight back (no NPC AI tick).
- Kill XP, level-ups and loot drops are sent by the server, but the UE
  client doesn't show them yet.
