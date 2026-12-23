# ADR-007: Player avatars

## Status
Accepted

## Context
Every player was the same white mannequin. Players need a look of their own that follows them between realms, without waiting for character art or for `nexus_net`. Whatever describes the look has to be small enough to send to other players later.

## Decision

### Types (NexusCore plugin)
| Type | Role |
|---|---|
| `FNexusAvatarAppearance` | A plain struct: body (`Manny` or `Quinn`), suit, trim and accent colours, finish (`Matte` or `Metallic`), height (0.9 to 1.1), headgear (`None`, `Helmet`, `Antenna`) and backpack (`None`, `Pack`, `Jetpack`). It saves to and loads from JSON, clamps bad values (`Sanitize`), and makes random looks from the editor's palette. |
| `UNexusAvatarComponent` | Sits on the character and applies an appearance. It also loads and saves the local player's profile and opens the avatar editor. |
| `SNexusAvatarEditor` | The editor panel (Slate). Every choice applies at once; Randomise, Done, Escape, P or the gamepad's B button close it. |

### Applying an appearance
- **Body**: every skeletal mesh on the owner that uses Manny or Quinn gets the chosen one. That covers the body and its first-person copy, which share the mannequin skeleton and animation blueprints.
- **Paint**: a dynamic material instance per slot. The torso (slot 1) gets the suit colour and slot 0 (head and legs) the trim, through the mannequin material's `Paint Tint`. `LogoTint` takes the accent; `MetalPaintMetallic` and `MetalPaintRoughness` set the finish.
- **Height**: the body mesh's scale. Its origin is at the feet, so they stay on the ground. The capsule is not resized; at plus or minus 10 % the difference does not show.
- **Headgear and backpacks**: engine basic shapes attached to the `head` and `spine_05` bones. Offsets are written in the mesh's own space from each bone's reference position, so they don't depend on which way bone axes point. The glowing parts use `M_AvatarGlow`. The parts copy the body's owner visibility, so in first person they are hidden from their owner along with the body.

### Profile
- The local player's look is saved to `Saved/Avatar/Avatar.json` when the editor closes. It is loaded when the player's pawn begins play, or when it is possessed if it was spawned mid-game. The look therefore survives realm travel and restarts.
- A missing or unreadable profile leaves the component's default look. Unknown fields or values are ignored and out-of-range numbers are clamped, so an older or hand-edited file still loads.

### Editor
- `IA_Avatar` (P, gamepad View button) toggles it. `tools/setup/setup_avatar.py` creates the action, its mappings and `M_AvatarGlow`, and wires them into `/Game/player`.
- Opening it switches to third person, turns the camera boom round to face the avatar, shows the mouse cursor and gives the panel input focus. The terrain tool hides its brush while the editor is open. Closing it puts the camera back, returns input to the game and saves the profile.

## Consequences
- `TheDomain.Player.AvatarAppearance` covers the JSON round trip and clamping. `TheDomain.Player.Avatar` covers dressing, first-person visibility, opening and closing the editor, saving, and keeping the look after travelling to Regolith.
- Other players will see each other's looks once `nexus_net` replicates `FNexusAvatarAppearance`. The component's `SetAppearance` is the single entry point a replicated property's notify can call. The server should sanitize what clients send, as `FromJson` does.
- Headgear and backpacks are placeholders built from basic shapes. Real art can replace them per option without changing the appearance format.
- Movement animations are still the mannequin's Earth-gravity set. Low-gravity locomotion needs new animation assets and is a separate piece of work.
