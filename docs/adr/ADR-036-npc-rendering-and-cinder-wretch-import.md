# ADR-036: Rendering server NPCs in UE5, and importing the Cinder Wretch's model

## Status
Accepted. Closes the UE5-side follow-ups of ADR-031 (an actor per
`nexus_net_remote_npcs` entry) and ADR-032 (import the chosen model and
key it by `enemy_id`).

## Context
Playtesting Cinderreach after PRs #91–#101: lava burns worked, but no Cinder
Wretch was ever seen. ADR-031/032 had delivered only the server and data
halves. The server spawned, aggroed and killed NPCs, and the client received
them in every snapshot, but no code read `nexus_net_remote_npcs`, there was no
NPC actor class, and the Easy Enemy Pack had never been downloaded.

## Decision
- **`ANexusRemoteNpc`** (NexusCore): a plain `AActor` (not a Character,
  since NPCs have no movement yet) with a skeletal `Body`, a placeholder cone
  for enemies with no model, and an overhead name and health bar that turn to
  face the camera. The bar uses the unlit `M_AvatarGlow`, because the lit shape
  material went black when the sun was behind it.
  - **Ground snap**: the server places every NPC at a flat
    `npcs.bounds.height` (500 cm), and Cinderreach's land is generated on
    the client (`FNexusCinderLayout`), not on the server. So the actor stands on
    the highest WorldStatic hit below the server's XY. This is a
    client-side presentation fix only. The server's notion of position,
    used for range checks, is unchanged.
  - It turns to face a local player within 20 m (cosmetic; still no AI
    movement), plays its hit animation when its health drops, and plays its
    death animation on `NEXUS_NET_EVENT_NPC_KILLED`, then destroys itself.
- **`UNexusNetSubsystem`** mirrors its remote-player sync:
  `SyncRemoteNpcs` spawns, updates and removes actors each connected tick,
  and `NpcKilled` handles the kill event. Killed instances are held in
  `DeadNpcs` until the snapshot stops listing them, so a late snapshot can't
  revive a corpse.
- **`enemy_id -> look` table**: `UNexusNetSubsystem::NpcLooks`
  (`Config=Game`, in `DefaultGame.ini`) instead of a DataTable asset. It can
  be edited and diffed without the editor, and it stays client-only, as
  ADR-032 required. Enemy 202 (Slag Warden) has an entry with no mesh yet, so
  it shows as a grey placeholder.
- **Model: the Spider** from Quaternius' Easy Enemy Pack (CC0). Its black
  body and red eyes read as volcanic, and it ships Idle, Walk, Attack, Death
  and Jump animations. It is imported headless by
  `tools/setup/import_cinder_wretch.py` (source FBX and licence in
  `tools/asset-gen/enemies/quaternius_easy_enemy/`) as `SK_CinderWretch` and
  `A_CinderWretch_*`. The raw model is about 6 m across, so it uses
  `MeshScale=0.4` (about 2.4 m across, 80 cm tall). Its front is +Y, so it
  uses `MeshYaw=-90`. Attack doubles as the hit reaction.

## Testing
New `TheDomain.Net.CinderNpcs` (PIE against a real
`nexus_server --realm Cinderreach --worldgen-file …`): all 11 worldgen NPCs
appear; each wretch wears the model, animates, is named, and stands off
the server's flat height; a second raw client's `ResolveHit` lowers its
health bar; a killing blow plays the death and removes it. When run with
rendering on, it also saves `Saved/Screenshots/CinderWretch.png`, which was
used to check facing, scale and the bar.

## Not done
- **Players can't hit NPCs from the game yet.** Nothing in the UE client
  sends `ResolveHit` (the test uses a raw client). Wiring
  `UNexusWeaponComponent` to it is the next step.
- NPCs only exist online. Plain PIE has no server, so no enemies.
- Slag Warden's model (ADR-034) is not imported.
