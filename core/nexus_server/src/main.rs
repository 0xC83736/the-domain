//! nexus_server: runs one realm.
//!
//! ```text
//! nexus_server --realm Regolith --port 5000 --dev
//! ```
//!
//! ```text
//! --realm NAME     realm id (default Regolith)
//! --port N         UDP port (default 5000; 0 picks a free one)
//! --bind IP        address to listen on (default 127.0.0.1)
//! --public IP      address players reach it at (default: the bind address)
//! --realm-file F   the realm's layout (JSON, see realms/); default: the
//!                  built-in file for --realm
//! --collision-file F  the realm's static collision (JSON, see realms/);
//!                  default: the built-in file for --realm. Without
//!                  collision, moves are only checked for plausibility
//! --worldgen-file F  optional ore/NPC generation recipes plus real loot/
//!                  chest content (JSON, `nexus_server::WorldgenDef`) to
//!                  install and run once at startup via
//!                  `RealmState::populate_ore_deposits`/`populate_npc_spawns`;
//!                  with none given, a realm starts with no generated ore
//!                  deposits, NPCs, loot tables or chests, same as before
//!                  this flag existed. The `ore` section's `ore_defs` (if
//!                  any) are installed via `RealmState::with_ore_table`
//!                  before any deposits are placed, and the `npcs`
//!                  section's `enemy_defs` (if any) are installed via
//!                  `RealmState::with_enemies` before any spawn points
//!                  are placed, so a dig or a kill actually resolves to a
//!                  real item/enemy instead of silently yielding or
//!                  spawning nothing. `loot_tables`/`chests` are
//!                  installed independently via `RealmState::with_loot_tables`/
//!                  `with_chests`. `nodes`/`creatures`
//!                  (gathering-harvesting-system.md) follow the identical
//!                  pattern: each section's own `node_defs`/`creature_defs`
//!                  (if any) install via `RealmState::with_resource_nodes`/
//!                  `with_creatures` before that section's placements run,
//!                  so a harvest resolves to a real loot table instead of
//!                  silently finding no catalog entry
//! --skill-tree-file F  optional override of the global skill tree
//!                  (JSON, a bare array of `nexus_progression::SkillNodeDef`
//!                  — see `nexus_server::builtin_skill_tree`). Unlike
//!                  every flag above, this is never realm-scoped: with no
//!                  override, every realm — whichever `--realm` was
//!                  given — loads the exact same built-in table via
//!                  `RealmState::with_skill_tree`, always, with no flag
//!                  needed. There is deliberately no "per-realm skill
//!                  tree" — skills-progression-system.md §1: "a player's
//!                  unlocked nodes are a property of the player, not the
//!                  realm they're standing in."
//! --land-seed N   build the realm's generated land from seed N (ADR-039).
//!                  Cinderreach has generated land by default, its seed
//!                  picked by the clock (a new one each hour while nobody
//!                  is in it), as the client does offline; the seed goes
//!                  to every player in Welcome
//! --no-land        no generated land, even for Cinderreach
//! --data-dir DIR   where sandbox edits are saved (default
//!                  realm-data/<realm> beside the executable)
//! --no-save        keep edits in memory only (tests)
//! --verbose        print each correction
//! --interest-radius N  how far players hear about changes, in 16 m
//!                  realm chunks (default 8)
//! --dev            accept tickets minted with the public development key
//! --dev-bots N     add N stand-in players walking circles in the realm's
//!                  first zone (or at the origin), to see remote players
//!                  without a second machine
//! --key-file PATH  32-byte ticket key shared with the gateway
//! --max-players N  default 64
//! ```
//!
//! Prints "nexus_server: listening on ADDR" once ready.

use nexus_claims::OreTable;
use nexus_combat::EnemyTable;
use nexus_net::{NetServer, DEV_KEY};
use nexus_server::{
    builtin_collision, chest::ChestTable, default_data_dir, fast_travel::FastTravelTable,
    harvest::CreatureTable, harvest::ResourceNodeTable, loot::LootTable, CollisionWorld, RealmDef,
    RealmState, WorldgenDef, DEFAULT_INTEREST_RADIUS,
};
use std::net::{IpAddr, SocketAddr};
use std::path::PathBuf;
use std::time::{Duration, Instant};

/// Server ticks per second.
const TICK_HZ: u32 = 30;
/// How often changed edit logs are written.
const SAVE_EVERY: Duration = Duration::from_secs(2);

fn main() {
    if let Err(e) = run() {
        eprintln!("nexus_server: {e}");
        std::process::exit(1);
    }
}

fn run() -> Result<(), String> {
    let mut realm_id = "Regolith".to_owned();
    let mut port: u16 = 5000;
    let mut bind: IpAddr = [127, 0, 0, 1].into();
    let mut public: Option<IpAddr> = None;
    let mut realm_file: Option<String> = None;
    let mut radius = DEFAULT_INTEREST_RADIUS;
    let mut key: Option<[u8; 32]> = None;
    let mut max_players = 64usize;
    let mut bots = 0usize;
    let mut collision_file: Option<String> = None;
    let mut worldgen_file: Option<String> = None;
    let mut skill_tree_file: Option<String> = None;
    let mut data_dir: Option<PathBuf> = None;
    let mut save = true;
    let mut verbose = false;
    let mut land_seed: Option<i32> = None;
    let mut no_land = false;

    let mut args = std::env::args().skip(1);
    while let Some(arg) = args.next() {
        let mut value = || args.next().ok_or_else(|| format!("{arg} needs a value"));
        match arg.as_str() {
            "--realm" => realm_id = value()?,
            "--port" => port = value()?.parse().map_err(|e| format!("--port: {e}"))?,
            "--bind" => bind = value()?.parse().map_err(|e| format!("--bind: {e}"))?,
            "--public" => public = Some(value()?.parse().map_err(|e| format!("--public: {e}"))?),
            "--realm-file" => realm_file = Some(value()?),
            "--collision-file" => collision_file = Some(value()?),
            "--worldgen-file" => worldgen_file = Some(value()?),
            "--skill-tree-file" => skill_tree_file = Some(value()?),
            "--data-dir" => data_dir = Some(value()?.into()),
            "--no-save" => save = false,
            "--land-seed" => {
                land_seed = Some(value()?.parse().map_err(|e| format!("--land-seed: {e}"))?)
            }
            "--no-land" => no_land = true,
            "--verbose" => verbose = true,
            "--interest-radius" => {
                radius = value()?
                    .parse()
                    .map_err(|e| format!("--interest-radius: {e}"))?
            }
            "--max-players" => {
                max_players = value()?
                    .parse()
                    .map_err(|e| format!("--max-players: {e}"))?
            }
            "--dev" => key = Some(DEV_KEY),
            "--dev-bots" => bots = value()?.parse().map_err(|e| format!("--dev-bots: {e}"))?,
            "--key-file" => {
                let bytes = std::fs::read(value()?).map_err(|e| format!("--key-file: {e}"))?;
                key = Some(
                    bytes
                        .try_into()
                        .map_err(|_| "--key-file must hold exactly 32 bytes".to_owned())?,
                );
            }
            other => return Err(format!("unknown argument {other}")),
        }
    }
    let key = key.ok_or("give --key-file, or --dev for local development")?;
    let def = match realm_file {
        Some(path) => {
            let text =
                std::fs::read_to_string(&path).map_err(|e| format!("--realm-file {path}: {e}"))?;
            RealmDef::from_json(&text).map_err(|e| format!("--realm-file {path}: {e}"))?
        }
        None => RealmDef::builtin(&realm_id),
    };
    let realm_id = def.realm.clone();
    let collision = match collision_file {
        Some(path) => {
            let text = std::fs::read_to_string(&path)
                .map_err(|e| format!("--collision-file {path}: {e}"))?;
            Some(
                CollisionWorld::from_json(&text)
                    .map_err(|e| format!("--collision-file {path}: {e}"))?,
            )
        }
        None => builtin_collision(&realm_id),
    };
    let worldgen = match worldgen_file {
        Some(path) => {
            let text = std::fs::read_to_string(&path)
                .map_err(|e| format!("--worldgen-file {path}: {e}"))?;
            Some(
                WorldgenDef::from_json(&text)
                    .map_err(|e| format!("--worldgen-file {path}: {e}"))?,
            )
        }
        None => None,
    };
    // Never realm-scoped, unlike everything else parsed above: the same
    // table loads for every `--realm`, always (see
    // `nexus_server::builtin_skill_tree`'s doc comment for why).
    let skill_tree = match skill_tree_file {
        Some(path) => {
            let text = std::fs::read_to_string(&path)
                .map_err(|e| format!("--skill-tree-file {path}: {e}"))?;
            nexus_server::skill_tree_from_json(&text)
                .map_err(|e| format!("--skill-tree-file {path}: {e}"))?
        }
        None => nexus_server::builtin_skill_tree(),
    };
    let zones: Vec<_> = def.zones.iter().map(|z| z.id.clone()).collect();

    let mut server = NetServer::bind(
        SocketAddr::new(bind, port),
        SocketAddr::new(public.unwrap_or(bind), port),
        key,
        max_players,
    )
    .map_err(|e| e.to_string())?;
    // Bots walk round the middle of the first zone: at its floor, or
    // dropped from its top onto the terrain if the server has collision.
    let simulates = collision.is_some();
    let centre = def.zones.first().map_or([0.0; 3], |z| {
        let mut c = z.cell_centre([z.cells[0] / 2, z.cells[1] / 2, 0]);
        c[0] -= z.cell_cm / 2.0;
        c[1] -= z.cell_cm / 2.0;
        if simulates {
            c[2] = z.origin_cm[2] + z.cells[2] as f32 * z.cell_cm;
        }
        c
    });
    let skill_tree_node_count = skill_tree.len();
    let mut realm = RealmState::new(def)
        .with_interest_radius(radius)
        .with_verbose(verbose)
        .with_skill_tree(skill_tree);
    println!(
        "nexus_server: loaded the global skill tree ({skill_tree_node_count} nodes — identical for every realm)"
    );
    if let Some(world) = collision {
        realm = realm.with_collision(world);
    }
    if save {
        let dir = data_dir.unwrap_or_else(|| default_data_dir(&realm_id));
        println!("nexus_server: saving edits in {}", dir.display());
        realm = realm.with_data_dir(dir);
    }
    if let Some(wg) = &worldgen {
        if let Some(ore) = &wg.ore {
            if !ore.ore_defs.is_empty() {
                let n = ore.ore_defs.len();
                realm = realm.with_ore_table(
                    OreTable::build(ore.ore_defs.clone())
                        .map_err(|e| format!("--worldgen-file: ore_defs: {e}"))?,
                );
                println!("nexus_server: worldgen installed {n} ore definition(s)");
            }
            let n = realm
                .populate_ore_deposits(wg.seed, &ore.bounds, &ore.recipes)
                .map_err(|e| format!("--worldgen-file: ore recipes: {e}"))?;
            println!("nexus_server: worldgen placed {n} ore deposit(s)");
        }
        if let Some(npcs) = &wg.npcs {
            if !npcs.enemy_defs.is_empty() {
                let n = npcs.enemy_defs.len();
                realm = realm.with_enemies(
                    EnemyTable::build(npcs.enemy_defs.clone())
                        .map_err(|e| format!("--worldgen-file: enemy_defs: {e}"))?,
                );
                println!("nexus_server: worldgen installed {n} enemy definition(s)");
            }
            let n = realm
                .populate_npc_spawns(wg.seed, &npcs.bounds, &npcs.recipe)
                .map_err(|e| format!("--worldgen-file: npc recipe: {e}"))?;
            println!("nexus_server: worldgen spawned {n} NPC(s)");
        }
        if !wg.loot_tables.is_empty() {
            let n = wg.loot_tables.len();
            realm = realm.with_loot_tables(
                LootTable::build(
                    wg.loot_tables
                        .iter()
                        .cloned()
                        .map(|e| (e.id, e.entry))
                        .collect(),
                )
                .map_err(|e| format!("--worldgen-file: loot_tables: {e}"))?,
            );
            println!("nexus_server: worldgen installed {n} loot table(s)");
        }
        if !wg.chests.is_empty() {
            let n = wg.chests.len();
            realm = realm.with_chests(
                ChestTable::build(wg.chests.iter().cloned().map(|e| (e.id, e.chest)).collect())
                    .map_err(|e| format!("--worldgen-file: chests: {e}"))?,
            );
            println!("nexus_server: worldgen placed {n} chest(s)");
        }
        if !wg.fast_travel_points.is_empty() {
            let n = wg.fast_travel_points.len();
            realm = realm.with_fast_travel_points(
                FastTravelTable::build(
                    wg.fast_travel_points
                        .iter()
                        .cloned()
                        .map(|e| (e.name, e.point))
                        .collect(),
                )
                .map_err(|e| format!("--worldgen-file: fast_travel_points: {e}"))?,
            );
            println!("nexus_server: worldgen placed {n} fast-travel point(s)");
        }
        if let Some(nodes) = &wg.nodes {
            if !nodes.node_defs.is_empty() {
                let n = nodes.node_defs.len();
                realm = realm.with_resource_nodes(
                    ResourceNodeTable::build(
                        nodes
                            .node_defs
                            .iter()
                            .cloned()
                            .map(|e| (e.id, e.node))
                            .collect(),
                    )
                    .map_err(|e| format!("--worldgen-file: node_defs: {e}"))?,
                );
                println!("nexus_server: worldgen installed {n} resource node definition(s)");
            }
            let n = realm
                .populate_harvest_nodes(wg.seed, &nodes.bounds, &nodes.recipes)
                .map_err(|e| format!("--worldgen-file: node recipes: {e}"))?;
            println!("nexus_server: worldgen placed {n} harvest node(s)");
        }
        if let Some(creatures) = &wg.creatures {
            if !creatures.creature_defs.is_empty() {
                let n = creatures.creature_defs.len();
                realm = realm.with_creatures(
                    CreatureTable::build(
                        creatures
                            .creature_defs
                            .iter()
                            .cloned()
                            .map(|e| (e.id, e.creature))
                            .collect(),
                    )
                    .map_err(|e| format!("--worldgen-file: creature_defs: {e}"))?,
                );
                println!("nexus_server: worldgen installed {n} creature definition(s)");
            }
            let n = realm
                .populate_harvest_creatures(wg.seed, &creatures.bounds, &creatures.recipe)
                .map_err(|e| format!("--worldgen-file: creature recipe: {e}"))?;
            println!("nexus_server: worldgen placed {n} harvest creature(s)");
        }
    }
    let mut realm = realm.with_bots(bots, centre);
    // Generated land (ADR-039): NPCs already placed are moved onto it.
    if !no_land {
        if let Some(seed) = land_seed {
            realm = realm.with_land(seed);
        } else if realm_id == "Cinderreach" {
            let now = std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map_or(0, |d| d.as_secs() as i64);
            realm = realm.with_clock_land(now, 1);
        }
        if let Some(land) = realm.land() {
            println!("nexus_server: generated land, seed {}", land.seed);
        }
    }
    println!(
        "nexus_server: realm {realm_id}, zones {zones:?}, interest radius {radius} chunks, {}",
        if simulates {
            "simulating movement"
        } else {
            "no collision: plausibility checks only"
        }
    );
    println!("nexus_server: listening on {}", server.public_addr());

    let tick = Duration::from_secs(1) / TICK_HZ;
    let mut last = Instant::now();
    let mut players = 0;
    let mut claims = 0;
    let mut saved = Instant::now();
    loop {
        let start = Instant::now();
        server
            .update(start - last, &mut realm)
            .map_err(|e| e.to_string())?;
        last = start;
        if server.players().len() != players || realm.claim_count() != claims {
            players = server.players().len();
            claims = realm.claim_count();
            println!("nexus_server: {players} players, {claims} claims");
        }
        if saved.elapsed() >= SAVE_EVERY {
            saved = Instant::now();
            for e in realm.save() {
                eprintln!("nexus_server: not saved: {e}");
            }
        }
        if let Some(rest) = tick.checked_sub(start.elapsed()) {
            std::thread::sleep(rest);
        }
    }
}
