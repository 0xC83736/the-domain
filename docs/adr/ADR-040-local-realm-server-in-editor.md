# ADR-040: Cinderreach starts its own local server when played in the editor

## Status
Accepted.

## Context
Cinderreach's enemies exist only on the realm server (ADR-031/039). Pressing
Play in the editor started no server, so the realm looked empty unless
someone started `nexus_server` by hand and typed `nexus.Connect`. That was
easy to miss and made the wretches look broken.

## Decision
- `UNexusNetSubsystem::StartLocalServer(Realm, Port)` launches the repo's
  `target/release/nexus_server.exe --realm <Realm> --port <Port> --dev
  --no-save --worldgen-file core/nexus_server/realms/<Realm>.worldgen.json`,
  hidden. `StopLocalServer` ends it, and so does the end of the game.
- `ANexusCinderRealm` (with `bLocalServerInEditor`, default on;
  `LocalServerPort`, default 5700) starts it in `BeginPlay` when all of these
  hold:
  - it's an editor build (`WITH_EDITOR`), in PIE or `-game`;
  - no automation test is running (the tests start their own servers);
  - the game isn't connected, and no `-NexusServer=` was given.
  It joins with a development ticket, retrying every 2 s up to 10 times;
  after that it logs a warning and plays offline.
- On `EndPlay` it disconnects and stops the server, so Cinderreach's enemies
  don't follow the player into the next level.

## Consequences
- In the editor, Cinderreach always runs the real server loop: server land
  seed, server health, wretch AI.
- `build.bat` must have built the server (it does: cargo runs first).
- Packaged builds are unaffected; they will get their server from the gateway.
