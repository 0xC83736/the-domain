# ADR-014: The gateway: accounts, sign-in and realm tickets

## Status
Accepted (networking slice 4, part 1; instances follow in part 2)

## Context
Realm servers let a player in with a netcode connect ticket (ADR-008), and the ticket's player id is who that player is to the server. Until now the only tickets were development ones, minted with a public key that anyone can use. With that key anyone can play as anyone. The master build reference puts a gateway in front of the realm servers: it authenticates players and hands them the address of a realm or instance. Players need accounts for that, and the reference leaves the sign-in method open. We chose accounts of our own, with name and password, and plan to add Steam sign-in later.

## Decision

**A new service, `nexus_gateway`, signs players in and mints tickets.** It is a separate crate and binary. It serves a small JSON API over HTTP (axum on tokio):

| Request | Answer |
|---|---|
| `POST /v1/accounts {name, password}` | `201 {player, name}` |
| `POST /v1/login {name, password}` | `200 {session, player, name, expires_in}` |
| `POST /v1/logout` (Bearer session) | `204` |
| `GET /v1/realms` | `{realms: [...]}` |
| `POST /v1/tickets {realm}` (Bearer session) | `{realm, address, ticket, player, expires_in}` |
| `GET /v1/health` | `{ok: true}` |

Errors look like `{error, message}`, where `error` is a stable code (`wrong_login`, `name_taken`, `too_many_attempts` with `retry_after`, `not_signed_in`, `unknown_realm`, …) and `message` is shown to players as written.

**Tickets.** A ticket is the same netcode connect token as before. It is minted with a 32-byte key that only the gateway and the realm servers hold: `nexus_gateway --new-key FILE` makes one, and both binaries read it with `--key-file`. The player id inside the ticket is the account id, so a realm server knows who someone is without asking the gateway. Each ticket names one server address and lasts 30 s. The gateway learns where each realm's server is from `--realm NAME=IP:PORT` or a `--realms-file`. `--dev` on both binaries still uses the public development key, for local play only.

**Accounts.** Accounts live in SQLite (`--db`, default `gateway-data/accounts.db` beside the executable). The `accounts` table holds an id, a display name and a key that is unique regardless of case. Passwords live apart from accounts, in `password_logins`, as Argon2id hashes (the argon2 crate's defaults: 19 MiB, 2 passes) with their own salt. A Steam sign-in will be another table linking a Steam id to an account id. Accounts, tickets and the realm servers won't change for it.

The rules:
- Names are 3–16 characters: letters, digits, `_` and `-`, starting with a letter.
- Passwords are 8–128 characters.
- A wrong name and a wrong password give the same answer and take the same time: an unknown name is checked against a decoy hash.

**Sessions.** A session is a random 32-byte token, held in the gateway's memory for 12 hours. A gateway restart signs everyone out. That is fine for one gateway, and it doesn't touch players already in a realm, whose tickets were already used.

**Limits.** These limits slow down password guessing and bulk account creation:
- After 5 failed sign-ins for a name, or 20 from one address, within 5 minutes, sign-ins are refused with `429` until the window ends. This applies even with the right password.
- One address may create at most 10 accounts an hour.
- Request bodies are capped at 4 KiB.

**Transport security.** Passwords arrive in the request body. The gateway listens only on loopback unless it is given `--allow-insecure-http`, which is meant for running behind a proxy that terminates TLS. The game logs a warning if it's pointed at plain `http://` on another machine.

**In the game.** `UNexusGatewaySubsystem` (a game-instance subsystem, using UE's HTTP module) signs up, signs in and out, and asks for tickets. Once a player is signed in, it follows them between realms. When they are in a realm whose server it isn't connected to (at start, or after portal travel), it asks for a ticket and connects `UNexusNetSubsystem` with it. In a realm no server runs, it leaves the previous realm's server and says so: "no server runs Concourse right now: playing offline". If a session has expired, the player is signed out and asked to sign in again. Answers to requests made before a sign-in or sign-out are ignored.

Ways to sign in:
- The pause menu's new **Account** page: name, password, gateway address, *Sign In* or *Create Account*. Signed in, it shows who you are and which realm server you are on, with *Sign Out*.
- Console commands: `nexus.Gateway <url>`, `nexus.SignUp`, `nexus.SignIn`, `nexus.SignOut` and `nexus.Join [realm]`.
- Command-line arguments: `-NexusGateway= -NexusUser= -NexusPassword=`. This is a development convenience, because a password on a command line is visible to other programs.

The development route (`-NexusServer`, `nexus.Connect`) is unchanged.

## Running it
```
nexus_gateway --new-key realm.key
nexus_server  --key-file realm.key --realm Regolith --port 5000
nexus_gateway --key-file realm.key --realm Regolith=127.0.0.1:5000
```
Then sign in from the pause menu (gateway `127.0.0.1:8080`).

## Testing
- `nexus_gateway` unit tests (5): passwords sign in and nothing else does; names are unique regardless of case; name and password rules; accounts survive a restart; the attempt limiter.
- `sign_in` (4 tests), over real HTTP against a real realm server that shares a test key:
  - a new account signs in, gets a ticket and is welcomed by the realm server as its own player id;
  - an unknown realm gets a 404, and after signing out the session gets no tickets;
  - the various wrong passwords, duplicate names, bad names, missing sessions and broken bodies each get their error code;
  - guessing is stopped after three tries, even with the right password, and bulk sign-ups are limited;
  - a ticket minted with any other key never gets in.
- `TheDomain.Net.Gateway`, in PIE against a real `nexus_gateway` and `nexus_server` sharing a key made for the run (no development key):
  - an unknown account is refused;
  - creating it signs in, and the game joins Regolith's server as the account's player id;
  - the pause menu's account page opens and Escape's back leaves it;
  - walking through the portal to the Concourse, which no server runs, leaves Regolith's server and says why;
  - after signing out, a wrong password is refused.

## Alternatives considered
- **Steam or Epic sign-in first.** These need a registered app id and the platform SDK in the game, and couldn't be built or tested yet. Our own accounts work today, and the separate login tables leave room for Steam.
- **OAuth (Google, Discord) through a browser.** It needs a registered app and a hand-off between the browser and the game. It can be revisited alongside Steam.
- **Sign-in over the realm servers' UDP transport.** netcode's connect tokens exist precisely so that authentication happens elsewhere. A separate HTTP service can be scaled, proxied and protected with TLS like any web service.
- **Signed JWTs instead of server-side sessions.** Sessions are only needed to fetch tickets from the same gateway, and an in-memory map can be revoked at once on sign-out. JWTs become useful if there are several gateways.
- **A JSON file for accounts.** SQLite gives unique names and atomic writes for free, and the `bundled` feature needs no system library.

## Consequences
- Realm servers can run without `--dev`: only players the gateway signed in can connect, as themselves.
- The key file is the root of trust. Anyone holding it can mint tickets for any player, so it must be kept like a password and replaced if it leaks; replacing it means restarting the gateway and the servers together.
- The realm list is static configuration. Allocating servers on demand comes with instances (part 2).
- Sessions and attempt counts live in memory and only work for one gateway. More gateways would need shared state.
- Behind a proxy, every request comes from the proxy's address, so the per-address limits would treat all players as one. The per-name limit still works. Honouring `X-Forwarded-For` from a trusted proxy is the fix when one is used.
- Argon2 hashing runs on tokio's blocking pool but holds the account database's lock, so sign-ins are handled one at a time (tens of milliseconds each). That is plenty for now.
- The player's display name isn't sent to the realm servers yet. Other players are still known by id.
