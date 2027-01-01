//! C interface for the game (NexusNetFFI.h in the NexusCore plugin).
//!
//! Poll-style, as the master reference asks: the game creates a client from
//! a ticket, calls [`nexus_net_poll_events`] once per tick to exchange
//! packets and drain what happened, and sends every request through the one
//! [`nexus_net_send_request`], as bytes built by a request encoder such as
//! [`nexus_net_encode_claim_cell`].

use crate::client::{ClientEvent, NetClient};
use crate::protocol::*;
use crate::ticket::{Ticket, DEV_KEY};
use std::collections::VecDeque;
use std::ffi::{c_char, CStr};
use std::net::SocketAddr;
use std::time::Duration;

/// A client and the events not yet handed to the game.
pub struct NexusNetClient {
    client: NetClient,
    pending: VecDeque<NexusNetEvent>,
}

pub const NEXUS_NET_CONNECTING: u32 = 0;
pub const NEXUS_NET_CONNECTED: u32 = 1;
pub const NEXUS_NET_DISCONNECTED: u32 = 2;

pub const NEXUS_NET_EVENT_CONNECTED: u32 = 1;
pub const NEXUS_NET_EVENT_DISCONNECTED: u32 = 2;
/// A response to a ClaimCell request: `code` is a NEXUS_NET_CLAIM_* value.
pub const NEXUS_NET_EVENT_CLAIM_RESULT: u32 = 3;
/// A notice that a cell was claimed (by anyone, including this player).
pub const NEXUS_NET_EVENT_CELL_CLAIMED: u32 = 4;
/// A request the server refused; `text` says why.
pub const NEXUS_NET_EVENT_REFUSED: u32 = 5;
/// The server rejected a move: put the character at `pos` (ADR-010).
pub const NEXUS_NET_EVENT_CORRECTED: u32 = 6;
/// A request done with nothing more to say (SetLook, EditTerrain, SyncZone).
pub const NEXUS_NET_EVENT_OK: u32 = 7;
/// Start a sandbox zone over from its generated terrain: the server's
/// edit log follows as TERRAIN_EDITED events. `text`: the zone.
pub const NEXUS_NET_EVENT_ZONE_RESET: u32 = 8;
/// Apply an edit to a sandbox zone (ADR-012). `text`: the zone; `cell[0]`:
/// the edit's number in the zone's log; `pos`: its centre, relative to the
/// zone's minimum corner (cm); `value`: its radius (cm); `code`: 1 to
/// build, 0 to dig.
pub const NEXUS_NET_EVENT_TERRAIN_EDITED: u32 = 9;
/// A response to GetBalance: `player` carries the Shard amount, not a
/// player id, for this one event kind.
pub const NEXUS_NET_EVENT_BALANCE: u32 = 10;
/// A response to TurnInQuest: `value` carries the XP awarded, `player`
/// the Shards awarded (0 if the quest paid none), `code` the levels
/// gained.
pub const NEXUS_NET_EVENT_QUEST_TURNED_IN: u32 = 11;
/// A response to ResolveHit: `value` the damage dealt, `vel[0]` the
/// target's remaining health, `code` 1 if this hit was lethal (0
/// otherwise). Only meaningful when `code` is 1: `cell[0]` the enemy id,
/// `pos[0]` the XP awarded, `pos[1]` the levels gained, `text` the loot
/// table id.
pub const NEXUS_NET_EVENT_HIT_RESOLVED: u32 = 12;
/// A notice that an NPC instance died (seen by anyone near it): `player`
/// the instance id, `code` the enemy id.
pub const NEXUS_NET_EVENT_NPC_KILLED: u32 = 13;
/// A response to PickupItem: `player` the item instance id (not a
/// player id), `code` the stack count.
pub const NEXUS_NET_EVENT_ITEM_PICKED_UP: u32 = 14;
/// A response to DropItem: `player` the new drop's container id (not a
/// player id).
pub const NEXUS_NET_EVENT_ITEM_DROPPED: u32 = 15;
/// A world-loot drop appeared: `player` the container id, `cell[0]` the
/// item instance id, `code` the stack count, `pos` where it landed.
pub const NEXUS_NET_EVENT_WORLD_ITEM_DROPPED: u32 = 16;
/// A world-loot drop is gone: `player` the container id.
pub const NEXUS_NET_EVENT_WORLD_ITEM_REMOVED: u32 = 17;
/// A response to CreateParty: `player` carries the new party's id, not
/// a player id.
pub const NEXUS_NET_EVENT_PARTY_CREATED: u32 = 18;
/// Someone joined a party (seen by every member, the new member
/// included): `player` the party id, not a player id; `code` the player
/// who joined.
pub const NEXUS_NET_EVENT_PARTY_JOINED: u32 = 19;
/// Someone left a party (seen by any members left behind; nothing is
/// sent if the party disbanded): `player` the party id, not a player
/// id; `code` the player who left.
pub const NEXUS_NET_EVENT_PARTY_LEFT: u32 = 20;
/// A response to PayClaimUpkeep: `value` carries the claim's new
/// paid-through epoch (as a float — epochs fit comfortably).
pub const NEXUS_NET_EVENT_UPKEEP_PAID: u32 = 21;
/// A claim was voluntarily released, sent to everyone near enough to
/// have seen it claimed: `text` the zone, `cell` the cell.
pub const NEXUS_NET_EVENT_CLAIM_RELEASED: u32 = 22;
/// A response to CreateGuild: `player` carries the new guild's id, not
/// a player id.
pub const NEXUS_NET_EVENT_GUILD_CREATED: u32 = 23;
/// Someone joined a guild (seen by every member, the new member
/// included): `player` the guild id, not a player id; `cell[0]` the
/// player who joined.
pub const NEXUS_NET_EVENT_GUILD_MEMBER_JOINED: u32 = 24;
/// Someone left a guild (seen by the player who left, and by the
/// guild's remaining members): `player` the guild id, not a player id;
/// `cell[0]` the player who left.
pub const NEXUS_NET_EVENT_GUILD_MEMBER_LEFT: u32 = 25;
/// A guild member's rank changed (seen by every member): `player` the
/// guild id, not a player id; `cell[0]` the player whose rank changed;
/// `code` their new rank, a NEXUS_NET_GUILD_RANK_* value.
pub const NEXUS_NET_EVENT_GUILD_RANK_CHANGED: u32 = 26;
/// A party's loot-attribution rule changed (seen by every member):
/// `cell[0]` the party id; `code` the new rule, a
/// NEXUS_NET_LOOT_RULE_* value.
pub const NEXUS_NET_EVENT_PARTY_LOOT_RULE_CHANGED: u32 = 27;
/// A chest was opened (seen by everyone near enough to have seen it):
/// `text` the chest id. Whether anything dropped, and what, comes as a
/// separate WORLD_ITEM_DROPPED event, same as a kill's loot roll.
pub const NEXUS_NET_EVENT_CHEST_OPENED: u32 = 28;
/// A harvest target (flora node or creature) was harvested (seen by
/// everyone near enough to have seen it): `text` the target's instance
/// id. Whether anything dropped, and what, comes as a separate
/// WORLD_ITEM_DROPPED event, same as a chest open or a kill's loot roll.
pub const NEXUS_NET_EVENT_TARGET_HARVESTED: u32 = 29;
/// This realm's light-cycle phase changed (seen realm-wide): `code` the
/// new phase, a NEXUS_NET_LIGHT_PHASE_* value.
pub const NEXUS_NET_EVENT_LIGHT_PHASE_CHANGED: u32 = 30;
/// An NPC instance aggroed onto a player (seen by anyone near it):
/// `player` the NPC instance id, `cell[0]` the enemy id, `cell[1]` the
/// target player's id (truncated to i32, same convention
/// PARTY_JOINED/PARTY_LEFT already use for a player id in `cell`).
pub const NEXUS_NET_EVENT_NPC_AGGROED: u32 = 31;
/// The opposite of NPC_AGGROED (seen by anyone near it): `player` the
/// NPC instance id, `code` the enemy id.
pub const NEXUS_NET_EVENT_NPC_LOST_AGGRO: u32 = 32;
/// Answers a `FastTravelTo` request (ADR-035): `pos` the sender's new
/// position.
pub const NEXUS_NET_EVENT_FAST_TRAVELED: u32 = 33;
/// An NPC struck a player (seen by anyone near it, ADR-039): `player` the
/// NPC instance id, `cell[0]` the enemy id, `cell[1]` the target player's
/// id (truncated to i32), `value` the damage.
pub const NEXUS_NET_EVENT_NPC_ATTACKED: u32 = 34;
/// This player's health as the server counts it (ADR-039): `value` the
/// health, `vel[0]` the most it can be.
pub const NEXUS_NET_EVENT_PLAYER_HEALTH: u32 = 35;
/// This player's health ran out (ADR-039): put them back where they came
/// in. Their health is full again.
pub const NEXUS_NET_EVENT_PLAYER_FELL: u32 = 36;

pub const NEXUS_NET_LIGHT_PHASE_DAY: u32 = 0;
pub const NEXUS_NET_LIGHT_PHASE_NIGHT: u32 = 1;

pub const NEXUS_NET_GUILD_RANK_MEMBER: u32 = 0;
pub const NEXUS_NET_GUILD_RANK_OFFICER: u32 = 1;
pub const NEXUS_NET_GUILD_RANK_LEADER: u32 = 2;

pub const NEXUS_NET_LOOT_RULE_FREE_FOR_ALL: u32 = 0;
pub const NEXUS_NET_LOOT_RULE_ROUND_ROBIN: u32 = 1;
pub const NEXUS_NET_LOOT_RULE_LEADER_DECIDES: u32 = 2;

pub const NEXUS_NET_CLAIM_GRANTED: u32 = 0;
pub const NEXUS_NET_CLAIM_ALREADY_YOURS: u32 = 1;
pub const NEXUS_NET_CLAIM_CLAIMED_BY_OTHER: u32 = 2;

/// A [`ClaimOwner`] kind, carried wherever an owner's id needs
/// disambiguating: `cell[0]` on a CLAIM_RESULT event, `code` on a
/// CELL_CLAIMED notice (each otherwise unused by that event kind).
pub const NEXUS_NET_CLAIM_OWNER_PLAYER: u32 = 0;
pub const NEXUS_NET_CLAIM_OWNER_PARTY: u32 = 1;
pub const NEXUS_NET_CLAIM_OWNER_GUILD: u32 = 2;

/// Flattens a [`ClaimOwner`] to the (kind, id) pair the FFI event
/// fields carry — a `NEXUS_NET_CLAIM_OWNER_*` value and the player,
/// party or guild id it names.
fn claim_owner_kind_and_id(owner: ClaimOwner) -> (u32, u64) {
    match owner {
        ClaimOwner::Player(id) => (NEXUS_NET_CLAIM_OWNER_PLAYER, id),
        ClaimOwner::Party(id) => (NEXUS_NET_CLAIM_OWNER_PARTY, id),
        ClaimOwner::Guild(id) => (NEXUS_NET_CLAIM_OWNER_GUILD, id),
    }
}

pub const NEXUS_NET_TEXT_BYTES: usize = 96;

/// One event, flattened for C. Which fields mean something depends on kind.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct NexusNetEvent {
    pub kind: u32,
    /// The request this answers (CLAIM_RESULT, REFUSED).
    pub request_id: u32,
    /// CLAIM_RESULT: a NEXUS_NET_CLAIM_* value. QUEST_TURNED_IN: levels
    /// gained (0 if none). HIT_RESOLVED: 1 if the hit was lethal, else 0.
    /// ITEM_PICKED_UP and WORLD_ITEM_DROPPED: the stack count.
    /// GUILD_RANK_CHANGED: the new rank, a NEXUS_NET_GUILD_RANK_* value.
    /// CELL_CLAIMED: the owner's kind, a NEXUS_NET_CLAIM_OWNER_* value
    /// (CLAIM_RESULT carries this in `cell[0]` instead, since `cell`
    /// there is otherwise unused). CONNECTED: the seed the realm's
    /// generated land is built from, 0 if none (ADR-039).
    pub code: u32,
    /// CELL_CLAIMED: the cell. HIT_RESOLVED (lethal only): `[0]` the
    /// enemy id. NPC_KILLED: `[0]` the enemy id. WORLD_ITEM_DROPPED:
    /// `[0]` the item instance id. PARTY_JOINED and PARTY_LEFT: `[0]`
    /// the player who joined/left. GUILD_MEMBER_JOINED, GUILD_MEMBER_LEFT
    /// and GUILD_RANK_CHANGED: `[0]` the player affected. CLAIM_RESULT
    /// (CLAIMED_BY_OTHER only): `[0]` the owner's kind, a
    /// NEXUS_NET_CLAIM_OWNER_* value.
    pub cell: [i32; 3],
    /// CORRECTED: where the character should be (world cm). TERRAIN_EDITED:
    /// the edit's centre. HIT_RESOLVED (lethal only): `[0]` the XP
    /// awarded, `[1]` the levels gained. WORLD_ITEM_DROPPED: where it
    /// landed.
    pub pos: [f32; 3],
    /// TERRAIN_EDITED: the edit's radius. QUEST_TURNED_IN: the XP
    /// awarded. HIT_RESOLVED: the damage dealt. UPKEEP_PAID: the
    /// claim's new paid-through epoch.
    pub value: f32,
    /// CORRECTED: the character's velocity (cm/s); code is 1 if it is in
    /// the air. HIT_RESOLVED: `[0]` the target's remaining health.
    pub vel: [f32; 3],
    /// CONNECTED: this player. CLAIM_RESULT and CELL_CLAIMED: the cell's
    /// owner's id — a player, party or guild id depending on `code`
    /// (CLAIM_RESULT) or `cell[0]` (CELL_CLAIMED), a NEXUS_NET_CLAIM_OWNER_*
    /// value. BALANCE: the Shard amount, not a player id. QUEST_TURNED_IN:
    /// the Shards awarded (0 if none), not a player id. NPC_KILLED: the
    /// NPC instance id, not a player id. ITEM_PICKED_UP: the item
    /// instance id, not a player id. ITEM_DROPPED, WORLD_ITEM_DROPPED
    /// and WORLD_ITEM_REMOVED: the drop's container id, not a player id.
    /// PARTY_CREATED, PARTY_JOINED and PARTY_LEFT: the party id, not a
    /// player id (see `cell[0]` for the player, on the latter two).
    /// GUILD_CREATED, GUILD_MEMBER_JOINED, GUILD_MEMBER_LEFT and
    /// GUILD_RANK_CHANGED: the guild id, not a player id (see `cell[0]`
    /// for the player, on the latter three).
    pub player: u64,
    /// UTF-8, NUL-terminated (cut short if needed). CONNECTED: the realm.
    /// DISCONNECTED and REFUSED: the reason. CELL_CLAIMED and
    /// CLAIM_RELEASED: the zone. HIT_RESOLVED (lethal only): the loot
    /// table id.
    pub text: [u8; NEXUS_NET_TEXT_BYTES],
}

impl NexusNetEvent {
    fn new(kind: u32) -> Self {
        Self {
            kind,
            request_id: 0,
            code: 0,
            cell: [0; 3],
            pos: [0.0; 3],
            value: 0.0,
            vel: [0.0; 3],
            player: 0,
            text: [0; NEXUS_NET_TEXT_BYTES],
        }
    }

    fn with_text(mut self, s: &str) -> Self {
        // Cut at a character boundary, leaving room for the NUL.
        let mut end = s.len().min(NEXUS_NET_TEXT_BYTES - 1);
        while !s.is_char_boundary(end) {
            end -= 1;
        }
        self.text[..end].copy_from_slice(&s.as_bytes()[..end]);
        self
    }

    fn terrain(zone: &str, index: u32, center: [f32; 3], radius: f32, add: bool) -> Self {
        Self {
            cell: [index as i32, 0, 0],
            pos: center,
            value: radius,
            code: u32::from(add),
            ..Self::new(NEXUS_NET_EVENT_TERRAIN_EDITED)
        }
        .with_text(zone)
    }

    /// The events a client event becomes: usually one; a zone's edit log
    /// becomes one per edit; looks become none (the client caches them).
    fn from_event(event: &ClientEvent) -> Vec<Self> {
        match event {
            ClientEvent::Notice(Notice::Look { .. }) => Vec::new(),
            ClientEvent::Notice(Notice::TerrainEdited { index, edit }) => vec![Self::terrain(
                &edit.zone,
                *index,
                edit.center,
                edit.radius,
                edit.add,
            )],
            ClientEvent::Notice(Notice::ZoneEdits { zone, from, edits }) => {
                let reset =
                    (*from == 0).then(|| Self::new(NEXUS_NET_EVENT_ZONE_RESET).with_text(zone));
                reset
                    .into_iter()
                    .chain(edits.iter().enumerate().map(|(i, e)| {
                        Self::terrain(zone, from + i as u32, e.center, e.radius, e.add)
                    }))
                    .collect()
            }
            other => vec![Self::from_single(other)],
        }
    }

    fn from_single(event: &ClientEvent) -> Self {
        match event {
            ClientEvent::Connected {
                player,
                realm,
                layout_seed,
            } => Self {
                player: *player,
                code: *layout_seed,
                ..Self::new(NEXUS_NET_EVENT_CONNECTED)
            }
            .with_text(realm),
            ClientEvent::Disconnected { reason } => {
                Self::new(NEXUS_NET_EVENT_DISCONNECTED).with_text(reason)
            }
            ClientEvent::Response {
                id,
                response: Response::ClaimCell(outcome),
            } => {
                let (code, owner_kind, owner_id) = match *outcome {
                    ClaimOutcome::Granted => (NEXUS_NET_CLAIM_GRANTED, 0, 0),
                    ClaimOutcome::AlreadyYours => (NEXUS_NET_CLAIM_ALREADY_YOURS, 0, 0),
                    ClaimOutcome::ClaimedByOther { owner } => {
                        let (kind, id) = claim_owner_kind_and_id(owner);
                        (NEXUS_NET_CLAIM_CLAIMED_BY_OTHER, kind, id)
                    }
                };
                Self {
                    request_id: *id,
                    code,
                    cell: [owner_kind as i32, 0, 0],
                    player: owner_id,
                    ..Self::new(NEXUS_NET_EVENT_CLAIM_RESULT)
                }
            }
            ClientEvent::Response {
                id,
                response: Response::Refused { reason },
            } => Self {
                request_id: *id,
                ..Self::new(NEXUS_NET_EVENT_REFUSED)
            }
            .with_text(reason),
            ClientEvent::Response {
                id,
                response: Response::Ok,
            } => Self {
                request_id: *id,
                ..Self::new(NEXUS_NET_EVENT_OK)
            },
            ClientEvent::Response {
                id,
                response: Response::Balance(amount),
            } => Self {
                request_id: *id,
                player: *amount,
                ..Self::new(NEXUS_NET_EVENT_BALANCE)
            },
            ClientEvent::Response {
                id,
                response:
                    Response::QuestTurnedIn {
                        xp,
                        shards,
                        levels_gained,
                    },
            } => Self {
                request_id: *id,
                value: *xp as f32,
                player: shards.unwrap_or(0),
                code: *levels_gained,
                ..Self::new(NEXUS_NET_EVENT_QUEST_TURNED_IN)
            },
            ClientEvent::Notice(
                Notice::Look { .. } | Notice::TerrainEdited { .. } | Notice::ZoneEdits { .. },
            ) => unreachable!("handled by from_event"),
            ClientEvent::Notice(Notice::CellClaimed { cell, owner }) => {
                let (kind, id) = claim_owner_kind_and_id(*owner);
                Self {
                    cell: cell.cell,
                    code: kind,
                    player: id,
                    ..Self::new(NEXUS_NET_EVENT_CELL_CLAIMED)
                }
                .with_text(&cell.zone)
            }
            ClientEvent::Response {
                id,
                response:
                    Response::HitResolved {
                        damage_dealt,
                        target_health_remaining,
                        kill,
                    },
            } => {
                let base = Self {
                    request_id: *id,
                    value: *damage_dealt,
                    vel: [*target_health_remaining, 0.0, 0.0],
                    code: u32::from(kill.is_some()),
                    ..Self::new(NEXUS_NET_EVENT_HIT_RESOLVED)
                };
                match kill {
                    Some(k) => Self {
                        cell: [k.enemy_id as i32, 0, 0],
                        pos: [k.xp_awarded as f32, k.levels_gained as f32, 0.0],
                        ..base
                    }
                    .with_text(&k.loot_table_id),
                    None => base,
                }
            }
            ClientEvent::Notice(Notice::NpcKilled { instance, enemy_id }) => Self {
                player: *instance,
                code: *enemy_id,
                ..Self::new(NEXUS_NET_EVENT_NPC_KILLED)
            },
            ClientEvent::Response {
                id,
                response:
                    Response::ItemPickedUp {
                        item_instance_id,
                        stack_count,
                    },
            } => Self {
                request_id: *id,
                player: *item_instance_id,
                code: *stack_count,
                ..Self::new(NEXUS_NET_EVENT_ITEM_PICKED_UP)
            },
            ClientEvent::Response {
                id,
                response: Response::ItemDropped { drop },
            } => Self {
                request_id: *id,
                player: *drop,
                ..Self::new(NEXUS_NET_EVENT_ITEM_DROPPED)
            },
            ClientEvent::Notice(Notice::WorldItemDropped {
                drop,
                item_instance_id,
                stack_count,
                pos,
            }) => Self {
                player: *drop,
                cell: [*item_instance_id as i32, 0, 0],
                code: *stack_count,
                pos: *pos,
                ..Self::new(NEXUS_NET_EVENT_WORLD_ITEM_DROPPED)
            },
            ClientEvent::Notice(Notice::WorldItemRemoved { drop }) => Self {
                player: *drop,
                ..Self::new(NEXUS_NET_EVENT_WORLD_ITEM_REMOVED)
            },
            ClientEvent::Response {
                id,
                response: Response::PartyCreated { party },
            } => Self {
                request_id: *id,
                player: *party,
                ..Self::new(NEXUS_NET_EVENT_PARTY_CREATED)
            },
            ClientEvent::Notice(Notice::PartyJoined { party, player }) => Self {
                player: *party,
                cell: [*player as i32, 0, 0],
                ..Self::new(NEXUS_NET_EVENT_PARTY_JOINED)
            },
            ClientEvent::Notice(Notice::PartyLeft { party, player }) => Self {
                player: *party,
                cell: [*player as i32, 0, 0],
                ..Self::new(NEXUS_NET_EVENT_PARTY_LEFT)
            },
            ClientEvent::Response {
                id,
                response: Response::UpkeepPaid { paid_through_epoch },
            } => Self {
                request_id: *id,
                value: *paid_through_epoch as f32,
                ..Self::new(NEXUS_NET_EVENT_UPKEEP_PAID)
            },
            ClientEvent::Notice(Notice::ClaimReleased { cell }) => Self {
                cell: cell.cell,
                ..Self::new(NEXUS_NET_EVENT_CLAIM_RELEASED)
            }
            .with_text(&cell.zone),
            ClientEvent::Response {
                id,
                response: Response::GuildCreated { guild },
            } => Self {
                request_id: *id,
                player: *guild,
                ..Self::new(NEXUS_NET_EVENT_GUILD_CREATED)
            },
            ClientEvent::Notice(Notice::GuildMemberJoined { guild, player }) => Self {
                player: *guild,
                cell: [*player as i32, 0, 0],
                ..Self::new(NEXUS_NET_EVENT_GUILD_MEMBER_JOINED)
            },
            ClientEvent::Notice(Notice::GuildMemberLeft { guild, player }) => Self {
                player: *guild,
                cell: [*player as i32, 0, 0],
                ..Self::new(NEXUS_NET_EVENT_GUILD_MEMBER_LEFT)
            },
            ClientEvent::Notice(Notice::GuildRankChanged {
                guild,
                player,
                rank,
            }) => Self {
                player: *guild,
                cell: [*player as i32, 0, 0],
                code: match rank {
                    GuildRank::Member => NEXUS_NET_GUILD_RANK_MEMBER,
                    GuildRank::Officer => NEXUS_NET_GUILD_RANK_OFFICER,
                    GuildRank::Leader => NEXUS_NET_GUILD_RANK_LEADER,
                },
                ..Self::new(NEXUS_NET_EVENT_GUILD_RANK_CHANGED)
            },
            ClientEvent::Notice(Notice::ChestOpened { chest_id }) => {
                Self::new(NEXUS_NET_EVENT_CHEST_OPENED).with_text(chest_id)
            }
            ClientEvent::Notice(Notice::TargetHarvested { target_id }) => {
                Self::new(NEXUS_NET_EVENT_TARGET_HARVESTED).with_text(target_id)
            }
            ClientEvent::Notice(Notice::LightPhaseChanged { phase }) => Self {
                code: match phase {
                    LightPhase::Day => NEXUS_NET_LIGHT_PHASE_DAY,
                    LightPhase::Night => NEXUS_NET_LIGHT_PHASE_NIGHT,
                },
                ..Self::new(NEXUS_NET_EVENT_LIGHT_PHASE_CHANGED)
            },
            ClientEvent::Notice(Notice::PartyLootRuleChanged { party, rule }) => Self {
                cell: [*party as i32, 0, 0],
                code: match rule {
                    LootRule::FreeForAll => NEXUS_NET_LOOT_RULE_FREE_FOR_ALL,
                    LootRule::RoundRobin => NEXUS_NET_LOOT_RULE_ROUND_ROBIN,
                    LootRule::LeaderDecides => NEXUS_NET_LOOT_RULE_LEADER_DECIDES,
                },
                ..Self::new(NEXUS_NET_EVENT_PARTY_LOOT_RULE_CHANGED)
            },
            ClientEvent::Notice(Notice::NpcAggroed {
                instance,
                enemy_id,
                target,
            }) => Self {
                player: *instance,
                cell: [*enemy_id as i32, *target as i32, 0],
                ..Self::new(NEXUS_NET_EVENT_NPC_AGGROED)
            },
            ClientEvent::Notice(Notice::NpcLostAggro { instance, enemy_id }) => Self {
                player: *instance,
                code: *enemy_id,
                ..Self::new(NEXUS_NET_EVENT_NPC_LOST_AGGRO)
            },
            ClientEvent::Notice(Notice::NpcAttacked {
                instance,
                enemy_id,
                target,
                damage,
            }) => Self {
                player: *instance,
                cell: [*enemy_id as i32, *target as i32, 0],
                value: *damage,
                ..Self::new(NEXUS_NET_EVENT_NPC_ATTACKED)
            },
            ClientEvent::Notice(Notice::PlayerHealth { health, max_health }) => Self {
                value: *health,
                vel: [*max_health, 0.0, 0.0],
                ..Self::new(NEXUS_NET_EVENT_PLAYER_HEALTH)
            },
            ClientEvent::Notice(Notice::PlayerFell) => Self::new(NEXUS_NET_EVENT_PLAYER_FELL),
            ClientEvent::Response {
                id,
                response: Response::FastTraveled { pos },
            } => Self {
                request_id: *id,
                pos: *pos,
                ..Self::new(NEXUS_NET_EVENT_FAST_TRAVELED)
            },
            ClientEvent::Corrected { pos, vel, airborne } => Self {
                pos: *pos,
                vel: *vel,
                code: u32::from(*airborne),
                ..Self::new(NEXUS_NET_EVENT_CORRECTED)
            },
        }
    }
}

unsafe fn str_arg<'a>(s: *const c_char) -> Option<&'a str> {
    if s.is_null() {
        return None;
    }
    CStr::from_ptr(s).to_str().ok()
}

unsafe fn write_out(bytes: &[u8], out: *mut u8, cap: usize) -> usize {
    if out.is_null() || bytes.len() > cap {
        return 0;
    }
    std::ptr::copy_nonoverlapping(bytes.as_ptr(), out, bytes.len());
    bytes.len()
}

/// DEVELOPMENT ONLY. Mints a ticket for `player` to the server at
/// `address` ("127.0.0.1:5000") with the public dev key, into `out`.
/// Returns its length, or 0 if `address` is bad or `out` too small (2048
/// bytes is always enough). Only a server started with `--dev` accepts it.
///
/// # Safety
/// `address` must be a NUL-terminated string; `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_dev_ticket(
    player: u64,
    address: *const c_char,
    out: *mut u8,
    cap: usize,
) -> usize {
    let Some(addr) = str_arg(address).and_then(|a| a.parse::<SocketAddr>().ok()) else {
        return 0;
    };
    match Ticket::mint(&DEV_KEY, player, vec![addr], Duration::from_secs(300)) {
        Ok(ticket) => write_out(&ticket.to_bytes(), out, cap),
        Err(_) => 0,
    }
}

/// Starts connecting with a ticket. Returns null if the ticket is unreadable
/// or no socket could be opened. Free with [`nexus_net_client_destroy`].
///
/// # Safety
/// `ticket` must point to `len` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_client_connect(
    ticket: *const u8,
    len: usize,
) -> *mut NexusNetClient {
    if ticket.is_null() {
        return std::ptr::null_mut();
    }
    let bytes = std::slice::from_raw_parts(ticket, len);
    match Ticket::from_bytes(bytes).and_then(NetClient::connect) {
        Ok(client) => Box::into_raw(Box::new(NexusNetClient {
            client,
            pending: VecDeque::new(),
        })),
        Err(_) => std::ptr::null_mut(),
    }
}

/// Disconnects and frees a client.
///
/// # Safety
/// `client` must come from [`nexus_net_client_connect`] (or be null), once.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_client_destroy(client: *mut NexusNetClient) {
    if !client.is_null() {
        drop(Box::from_raw(client));
    }
}

/// NEXUS_NET_CONNECTING, NEXUS_NET_CONNECTED or NEXUS_NET_DISCONNECTED.
///
/// # Safety
/// `client` must be a live client from [`nexus_net_client_connect`].
#[no_mangle]
pub unsafe extern "C" fn nexus_net_client_state(client: *const NexusNetClient) -> u32 {
    let Some(c) = client.as_ref() else {
        return NEXUS_NET_DISCONNECTED;
    };
    if c.client.is_disconnected() {
        NEXUS_NET_DISCONNECTED
    } else if c.client.is_connected() {
        NEXUS_NET_CONNECTED
    } else {
        NEXUS_NET_CONNECTING
    }
}

/// Encodes a ClaimCell request for [`nexus_net_send_request`] into `out`.
/// Returns its length, or 0 if `zone` is bad or `out` too small.
///
/// # Safety
/// `zone` must be a NUL-terminated string; `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_claim_cell(
    zone: *const c_char,
    x: i32,
    y: i32,
    z: i32,
    out: *mut u8,
    cap: usize,
) -> usize {
    let Some(zone) = str_arg(zone) else {
        return 0;
    };
    write_out(
        &encode(&Request::ClaimCell(CellRef {
            zone: zone.to_owned(),
            cell: [x, y, z],
        })),
        out,
        cap,
    )
}

/// Encodes a ClaimCellFor request for [`nexus_net_send_request`]: stakes
/// the cell for a party or guild instead of the sender. `group_kind`
/// is a NEXUS_NET_CLAIM_OWNER_PARTY or NEXUS_NET_CLAIM_OWNER_GUILD
/// value (NEXUS_NET_CLAIM_OWNER_PLAYER is invalid here — use
/// [`nexus_net_encode_claim_cell`] to stake for yourself). Returns its
/// length, or 0 if `zone` is bad, `group_kind` is invalid, or `out` is
/// too small.
///
/// # Safety
/// `zone` must be a NUL-terminated string; `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_claim_cell_for(
    zone: *const c_char,
    x: i32,
    y: i32,
    z: i32,
    group_kind: u32,
    group_id: u64,
    out: *mut u8,
    cap: usize,
) -> usize {
    let Some(zone) = str_arg(zone) else {
        return 0;
    };
    let group = match group_kind {
        NEXUS_NET_CLAIM_OWNER_PARTY => ClaimGroup::Party(group_id),
        NEXUS_NET_CLAIM_OWNER_GUILD => ClaimGroup::Guild(group_id),
        _ => return 0,
    };
    write_out(
        &encode(&Request::ClaimCellFor {
            cell: CellRef {
                zone: zone.to_owned(),
                cell: [x, y, z],
            },
            group,
        }),
        out,
        cap,
    )
}

/// Sends an encoded request. Returns its request id, or 0 if the bytes
/// aren't a request or the client isn't connected.
///
/// # Safety
/// `client` must be a live client; `request` must point to `len` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_send_request(
    client: *mut NexusNetClient,
    request: *const u8,
    len: usize,
) -> u32 {
    let Some(c) = client.as_mut() else {
        return 0;
    };
    if request.is_null() {
        return 0;
    }
    let Some(request) = decode::<Request>(std::slice::from_raw_parts(request, len)) else {
        return 0;
    };
    c.client.send(request).unwrap_or(0)
}

/// A character's movement, flattened for C (see [`MoveState`]).
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct NexusNetMove {
    /// World position, cm.
    pub pos: [f32; 3],
    /// Velocity, cm/s.
    pub vel: [f32; 3],
    /// Facing, degrees.
    pub yaw: f32,
    /// NEXUS_NET_MOVE_* bits.
    pub flags: u32,
}

pub const NEXUS_NET_MOVE_AIRBORNE: u32 = MOVE_AIRBORNE as u32;

impl From<&NexusNetMove> for MoveState {
    fn from(m: &NexusNetMove) -> Self {
        Self {
            pos: m.pos,
            vel: m.vel,
            yaw: m.yaw,
            flags: m.flags as u8,
        }
    }
}

impl From<&MoveState> for NexusNetMove {
    fn from(m: &MoveState) -> Self {
        Self {
            pos: m.pos,
            vel: m.vel,
            yaw: m.yaw,
            flags: m.flags as u32,
        }
    }
}

/// Another player near this one, where the game should show them now.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct NexusNetRemotePlayer {
    pub player: u64,
    pub state: NexusNetMove,
    /// Their look hash (0: none yet); read it with nexus_net_look.
    pub look: u64,
}

/// Reports the player's movement; call it every frame or so (ADR-010).
/// Returns the move's sequence number, or 0 unless connected.
///
/// # Safety
/// `client` must be a live client from [`nexus_net_client_connect`] (or
/// null); `state` must point to a move (or be null).
#[no_mangle]
pub unsafe extern "C" fn nexus_net_send_move(
    client: *mut NexusNetClient,
    state: *const NexusNetMove,
) -> u32 {
    let (Some(c), Some(state)) = (client.as_mut(), state.as_ref()) else {
        return 0;
    };
    c.client.send_move(state.into()).unwrap_or(0)
}

/// Copies up to `cap` of the players near this one, interpolated to the
/// last [`nexus_net_poll_events`], into `out`, ordered by id. Returns how
/// many there are in all (which may be more than `cap`).
///
/// # Safety
/// `client` must be a live client (or null); `out` must hold `cap` entries.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_remote_players(
    client: *const NexusNetClient,
    out: *mut NexusNetRemotePlayer,
    cap: usize,
) -> usize {
    let Some(c) = client.as_ref() else {
        return 0;
    };
    let players = c.client.remote_players();
    if !out.is_null() {
        for (i, p) in players.iter().take(cap).enumerate() {
            out.add(i).write(NexusNetRemotePlayer {
                player: p.player,
                state: (&p.state).into(),
                look: p.look,
            });
        }
    }
    players.len()
}

/// An NPC near this player, where the game should show it now —
/// closes `combat-npc-encounter-system.md` §6's push side (see
/// [`crate::protocol::NpcSnapshot`]'s own doc comment for why this
/// isn't interpolated the way [`NexusNetRemotePlayer`] is).
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct NexusNetNpc {
    pub instance: u64,
    pub enemy_id: u32,
    pub pos: [f32; 3],
    /// Current health / max health, already clamped to `0.0..=1.0`.
    pub health_fraction: f32,
}

/// Copies up to `cap` of the NPCs near this one, as of the last
/// [`nexus_net_poll_events`], into `out`, ordered by instance id.
/// Returns how many there are in all (which may be more than `cap`).
///
/// # Safety
/// `client` must be a live client (or null); `out` must hold `cap` entries.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_remote_npcs(
    client: *const NexusNetClient,
    out: *mut NexusNetNpc,
    cap: usize,
) -> usize {
    let Some(c) = client.as_ref() else {
        return 0;
    };
    let npcs = c.client.remote_npcs();
    if !out.is_null() {
        for (i, n) in npcs.iter().take(cap).enumerate() {
            out.add(i).write(NexusNetNpc {
                instance: n.instance,
                enemy_id: n.enemy_id,
                pos: n.pos,
                health_fraction: n.health_fraction,
            });
        }
    }
    npcs.len()
}

/// Encodes a SetLook request carrying `len` bytes of appearance block into
/// `out`; returns its length, 0 on failure (null, or over MAX_LOOK_BYTES).
///
/// # Safety
/// `block` must hold `len` bytes; `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_set_look(
    block: *const u8,
    len: usize,
    out: *mut u8,
    cap: usize,
) -> usize {
    if block.is_null() || len > MAX_LOOK_BYTES {
        return 0;
    }
    let request = Request::SetLook(std::slice::from_raw_parts(block, len).to_vec());
    write_out(&encode(&request), out, cap)
}

/// Encodes an EditTerrain request (ADR-012) for [`nexus_net_send_request`]:
/// a sphere of `radius` cm at `x, y, z`, relative to the zone's minimum
/// corner; `add` non-zero builds, zero digs. Returns its length, or 0 if
/// `zone` is bad or `out` too small.
///
/// # Safety
/// `zone` must be a NUL-terminated string; `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_edit_terrain(
    zone: *const c_char,
    x: f32,
    y: f32,
    z: f32,
    radius: f32,
    add: u32,
    out: *mut u8,
    cap: usize,
) -> usize {
    let Some(zone) = str_arg(zone) else {
        return 0;
    };
    let request = Request::EditTerrain(TerrainEdit {
        zone: zone.to_owned(),
        center: [x, y, z],
        radius,
        add: add != 0,
    });
    write_out(&encode(&request), out, cap)
}

/// Encodes a SyncZone request: the server answers with the zone's whole
/// edit log, as a ZONE_RESET event and then TERRAIN_EDITED events.
///
/// # Safety
/// `zone` must be a NUL-terminated string; `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_sync_zone(
    zone: *const c_char,
    out: *mut u8,
    cap: usize,
) -> usize {
    let Some(zone) = str_arg(zone) else {
        return 0;
    };
    write_out(&encode(&Request::SyncZone(zone.to_owned())), out, cap)
}

/// Encodes a GetBalance request: the server answers with this player's
/// current Shard balance as a BALANCE event.
///
/// # Safety
/// `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_get_balance(out: *mut u8, cap: usize) -> usize {
    write_out(&encode(&Request::GetBalance), out, cap)
}

/// Encodes an UnlockNode request for [`nexus_net_send_request`]: unlocks
/// skill-tree node `node_id`, spending skill points and Shards as it
/// requires. Returns its length, or 0 if `out` is too small.
///
/// # Safety
/// `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_unlock_node(
    node_id: u32,
    out: *mut u8,
    cap: usize,
) -> usize {
    write_out(&encode(&Request::UnlockNode(node_id)), out, cap)
}

/// Encodes an AcceptQuest request for [`nexus_net_send_request`]. Returns
/// its length, or 0 if `out` is too small.
///
/// # Safety
/// `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_accept_quest(
    quest_id: u32,
    out: *mut u8,
    cap: usize,
) -> usize {
    write_out(&encode(&Request::AcceptQuest(quest_id)), out, cap)
}

/// Encodes a TurnInQuest request for [`nexus_net_send_request`]: the
/// server answers with a QUEST_TURNED_IN event. Returns its length, or 0
/// if `out` is too small.
///
/// # Safety
/// `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_turn_in_quest(
    quest_id: u32,
    out: *mut u8,
    cap: usize,
) -> usize {
    write_out(&encode(&Request::TurnInQuest(quest_id)), out, cap)
}

/// `damage_type` as a NEXUS_NET_DAMAGE_* value, for
/// [`nexus_net_encode_resolve_hit`].
pub const NEXUS_NET_DAMAGE_SLASH: u32 = 0;
pub const NEXUS_NET_DAMAGE_PIERCE: u32 = 1;
pub const NEXUS_NET_DAMAGE_BLUNT: u32 = 2;
pub const NEXUS_NET_DAMAGE_FIRE: u32 = 3;
pub const NEXUS_NET_DAMAGE_FROST: u32 = 4;
pub const NEXUS_NET_DAMAGE_SHOCK: u32 = 5;
pub const NEXUS_NET_DAMAGE_ARCANE: u32 = 6;
pub const NEXUS_NET_DAMAGE_RADIATION: u32 = 7;
pub const NEXUS_NET_DAMAGE_TRUE: u32 = 8;

fn damage_type_from_u32(code: u32) -> Option<DamageType> {
    Some(match code {
        NEXUS_NET_DAMAGE_SLASH => DamageType::Slash,
        NEXUS_NET_DAMAGE_PIERCE => DamageType::Pierce,
        NEXUS_NET_DAMAGE_BLUNT => DamageType::Blunt,
        NEXUS_NET_DAMAGE_FIRE => DamageType::Fire,
        NEXUS_NET_DAMAGE_FROST => DamageType::Frost,
        NEXUS_NET_DAMAGE_SHOCK => DamageType::Shock,
        NEXUS_NET_DAMAGE_ARCANE => DamageType::Arcane,
        NEXUS_NET_DAMAGE_RADIATION => DamageType::Radiation,
        NEXUS_NET_DAMAGE_TRUE => DamageType::True,
        _ => return None,
    })
}

/// Encodes a ResolveHit request for [`nexus_net_send_request`]: hits NPC
/// instance `target` for `damage` within `range_cm`, of `damage_type` (a
/// NEXUS_NET_DAMAGE_* value). The server answers with a HIT_RESOLVED
/// event. Returns its length, or 0 if `damage_type` is unrecognized or
/// `out` is too small.
///
/// # Safety
/// `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_resolve_hit(
    target: u64,
    damage: f32,
    range_cm: f32,
    damage_type: u32,
    out: *mut u8,
    cap: usize,
) -> usize {
    let Some(damage_type) = damage_type_from_u32(damage_type) else {
        return 0;
    };
    write_out(
        &encode(&Request::ResolveHit {
            target,
            damage,
            range_cm,
            damage_type,
        }),
        out,
        cap,
    )
}

/// Encodes a MoveItem request for [`nexus_net_send_request`]: reorders
/// two slots within the sender's own bag. The server answers with a
/// plain OK event, or REFUSED. Returns its length, or 0 if `out` is too
/// small.
///
/// # Safety
/// `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_move_item(
    from_slot: u16,
    to_slot: u16,
    out: *mut u8,
    cap: usize,
) -> usize {
    write_out(&encode(&Request::MoveItem { from_slot, to_slot }), out, cap)
}

/// Encodes a DepositToBank request for [`nexus_net_send_request`]: moves
/// the sender's bag slot `from_slot` into bank slot `to_slot`, lazily
/// creating the sender's bank on first use. The server answers with a
/// plain OK event, or REFUSED. Returns its length, or 0 if `out` is too
/// small.
///
/// # Safety
/// `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_deposit_to_bank(
    from_slot: u16,
    to_slot: u16,
    out: *mut u8,
    cap: usize,
) -> usize {
    write_out(
        &encode(&Request::DepositToBank { from_slot, to_slot }),
        out,
        cap,
    )
}

/// Encodes a WithdrawFromBank request for [`nexus_net_send_request`]:
/// the reverse of [`nexus_net_encode_deposit_to_bank`] — moves bank slot
/// `from_slot` into the sender's bag slot `to_slot`. The server answers
/// with a plain OK event, or REFUSED. Returns its length, or 0 if `out`
/// is too small.
///
/// # Safety
/// `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_withdraw_from_bank(
    from_slot: u16,
    to_slot: u16,
    out: *mut u8,
    cap: usize,
) -> usize {
    write_out(
        &encode(&Request::WithdrawFromBank { from_slot, to_slot }),
        out,
        cap,
    )
}

/// Encodes a PickupItem request for [`nexus_net_send_request`]: claims
/// world-loot drop `drop` into the sender's own bag at
/// `destination_slot`. The server answers with an ITEM_PICKED_UP event,
/// or REFUSED. Returns its length, or 0 if `out` is too small.
///
/// # Safety
/// `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_pickup_item(
    drop: u64,
    destination_slot: u16,
    out: *mut u8,
    cap: usize,
) -> usize {
    write_out(
        &encode(&Request::PickupItem {
            drop,
            destination_slot,
        }),
        out,
        cap,
    )
}

/// Encodes a DropItem request for [`nexus_net_send_request`]: drops the
/// item in bag slot `slot` onto the ground. The server answers with an
/// ITEM_DROPPED event, or REFUSED. Returns its length, or 0 if `out` is
/// too small.
///
/// # Safety
/// `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_drop_item(slot: u16, out: *mut u8, cap: usize) -> usize {
    write_out(&encode(&Request::DropItem { slot }), out, cap)
}

/// Encodes a CreateParty request for [`nexus_net_send_request`]: creates
/// a new party with the sender as its sole member and leader. The
/// server answers with a PARTY_CREATED event, or REFUSED. Returns its
/// length, or 0 if `out` is too small.
///
/// # Safety
/// `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_create_party(out: *mut u8, cap: usize) -> usize {
    write_out(&encode(&Request::CreateParty), out, cap)
}

/// Encodes an InviteToParty request for [`nexus_net_send_request`]:
/// invites player `target` into the sender's own current party. The
/// server answers with a plain OK event, or REFUSED. Returns its
/// length, or 0 if `out` is too small.
///
/// # Safety
/// `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_invite_to_party(
    target: u64,
    out: *mut u8,
    cap: usize,
) -> usize {
    write_out(&encode(&Request::InviteToParty { target }), out, cap)
}

/// Encodes a LeaveParty request for [`nexus_net_send_request`]: leaves
/// the sender's own current party. The server answers with a plain OK
/// event, or REFUSED. Returns its length, or 0 if `out` is too small.
///
/// # Safety
/// `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_leave_party(out: *mut u8, cap: usize) -> usize {
    write_out(&encode(&Request::LeaveParty), out, cap)
}

/// Encodes a PayClaimUpkeep request for [`nexus_net_send_request`]:
/// extends cell `(x, y, z)` in `zone`'s paid-through epoch, at a
/// server-chosen cost and period. The server answers with an
/// UPKEEP_PAID event, or REFUSED. Returns its length, or 0 if `zone` is
/// bad or `out` is too small.
///
/// # Safety
/// `zone` must be a NUL-terminated string; `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_pay_claim_upkeep(
    zone: *const c_char,
    x: i32,
    y: i32,
    z: i32,
    out: *mut u8,
    cap: usize,
) -> usize {
    let Some(zone) = str_arg(zone) else {
        return 0;
    };
    write_out(
        &encode(&Request::PayClaimUpkeep(CellRef {
            zone: zone.to_owned(),
            cell: [x, y, z],
        })),
        out,
        cap,
    )
}

/// Encodes a ReleaseClaim request for [`nexus_net_send_request`]:
/// voluntarily gives up cell `(x, y, z)` in `zone`. The server answers
/// with a plain OK event, or REFUSED. Returns its length, or 0 if
/// `zone` is bad or `out` is too small.
///
/// # Safety
/// `zone` must be a NUL-terminated string; `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_release_claim(
    zone: *const c_char,
    x: i32,
    y: i32,
    z: i32,
    out: *mut u8,
    cap: usize,
) -> usize {
    let Some(zone) = str_arg(zone) else {
        return 0;
    };
    write_out(
        &encode(&Request::ReleaseClaim(CellRef {
            zone: zone.to_owned(),
            cell: [x, y, z],
        })),
        out,
        cap,
    )
}

/// Encodes a CreateGuild request for [`nexus_net_send_request`]: founds
/// a new guild named `name` with the sender as its sole member and
/// Leader. The server answers with a GUILD_CREATED event, or REFUSED.
/// Returns its length, or 0 if `name` is bad or `out` is too small.
///
/// # Safety
/// `name` must be a NUL-terminated string; `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_create_guild(
    name: *const c_char,
    out: *mut u8,
    cap: usize,
) -> usize {
    let Some(name) = str_arg(name) else {
        return 0;
    };
    write_out(
        &encode(&Request::CreateGuild {
            name: name.to_owned(),
        }),
        out,
        cap,
    )
}

/// Encodes an InviteToGuild request for [`nexus_net_send_request`]: adds
/// `target` to `guild` as a plain member. The server answers with a
/// plain OK event, or REFUSED. Returns its length, or 0 if `out` is too
/// small.
///
/// # Safety
/// `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_invite_to_guild(
    guild: u64,
    target: u64,
    out: *mut u8,
    cap: usize,
) -> usize {
    write_out(&encode(&Request::InviteToGuild { guild, target }), out, cap)
}

/// Encodes a KickFromGuild request for [`nexus_net_send_request`]:
/// removes `target` from `guild`. The server answers with a plain OK
/// event, or REFUSED. Returns its length, or 0 if `out` is too small.
///
/// # Safety
/// `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_kick_from_guild(
    guild: u64,
    target: u64,
    out: *mut u8,
    cap: usize,
) -> usize {
    write_out(&encode(&Request::KickFromGuild { guild, target }), out, cap)
}

/// Encodes a ChangeGuildRank request for [`nexus_net_send_request`]:
/// sets `target`'s rank in `guild` to `new_rank`, a
/// NEXUS_NET_GUILD_RANK_* value. The server answers with a plain OK
/// event, or REFUSED. Returns its length, or 0 if `new_rank` is out of
/// range or `out` is too small.
///
/// # Safety
/// `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_change_guild_rank(
    guild: u64,
    target: u64,
    new_rank: u32,
    out: *mut u8,
    cap: usize,
) -> usize {
    let new_rank = match new_rank {
        NEXUS_NET_GUILD_RANK_MEMBER => GuildRank::Member,
        NEXUS_NET_GUILD_RANK_OFFICER => GuildRank::Officer,
        NEXUS_NET_GUILD_RANK_LEADER => GuildRank::Leader,
        _ => return 0,
    };
    write_out(
        &encode(&Request::ChangeGuildRank {
            guild,
            target,
            new_rank,
        }),
        out,
        cap,
    )
}

/// Encodes a SetPartyLootRule request for [`nexus_net_send_request`]:
/// sets the sender's own current party's loot-attribution rule to
/// `rule`, a NEXUS_NET_LOOT_RULE_* value. The server answers with a
/// plain OK event, or REFUSED (not the party's leader, or not in a
/// party at all). Returns its length, or 0 if `rule` is out of range or
/// `out` is too small.
///
/// # Safety
/// `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_set_party_loot_rule(
    rule: u32,
    out: *mut u8,
    cap: usize,
) -> usize {
    let rule = match rule {
        NEXUS_NET_LOOT_RULE_FREE_FOR_ALL => LootRule::FreeForAll,
        NEXUS_NET_LOOT_RULE_ROUND_ROBIN => LootRule::RoundRobin,
        NEXUS_NET_LOOT_RULE_LEADER_DECIDES => LootRule::LeaderDecides,
        _ => return 0,
    };
    write_out(&encode(&Request::SetPartyLootRule { rule }), out, cap)
}

/// Encodes an OpenChest request for [`nexus_net_send_request`]: opens the
/// chest named `chest_id`. The server answers with a plain OK event (even
/// if nothing dropped), or REFUSED if the chest is unknown, already
/// opened, or out of reach; any item it awards arrives separately as a
/// WORLD_ITEM_DROPPED event, and every nearby client also gets a
/// CHEST_OPENED event. Returns its length, or 0 if `chest_id` is bad or
/// `out` is too small.
///
/// # Safety
/// `chest_id` must be a NUL-terminated string; `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_open_chest(
    chest_id: *const c_char,
    out: *mut u8,
    cap: usize,
) -> usize {
    let Some(chest_id) = str_arg(chest_id) else {
        return 0;
    };
    write_out(&encode(&Request::OpenChest(chest_id.to_owned())), out, cap)
}

/// Encodes a HarvestTarget request for [`nexus_net_send_request`]: harvests
/// the placed flora node or creature named `target_id`. The server
/// answers with a plain OK event (even if nothing dropped), or REFUSED if
/// the target is unknown, hasn't respawned yet, or out of reach; any item
/// it awards arrives separately as a WORLD_ITEM_DROPPED event, and every
/// nearby client also gets a TARGET_HARVESTED event. Returns its length,
/// or 0 if `target_id` is bad or `out` is too small.
///
/// # Safety
/// `target_id` must be a NUL-terminated string; `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_harvest_target(
    target_id: *const c_char,
    out: *mut u8,
    cap: usize,
) -> usize {
    let Some(target_id) = str_arg(target_id) else {
        return 0;
    };
    write_out(
        &encode(&Request::HarvestTarget(target_id.to_owned())),
        out,
        cap,
    )
}

/// Encodes a DiscoverFastTravelPoint request for
/// [`nexus_net_send_request`]: marks the fast-travel point named `name`
/// as discovered. The server answers with a plain OK event whether or
/// not it was already discovered, or REFUSED if `name` is unknown in
/// this realm or out of reach. Returns its length, or 0 if `name` is bad
/// or `out` is too small.
///
/// # Safety
/// `name` must be a NUL-terminated string; `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_discover_fast_travel_point(
    name: *const c_char,
    out: *mut u8,
    cap: usize,
) -> usize {
    let Some(name) = str_arg(name) else {
        return 0;
    };
    write_out(
        &encode(&Request::DiscoverFastTravelPoint(name.to_owned())),
        out,
        cap,
    )
}

/// Encodes a FastTravelTo request for [`nexus_net_send_request`]: travels
/// instantly to the fast-travel point named `name`. The server answers
/// with a FAST_TRAVELED event carrying the sender's new position, or
/// REFUSED if `name` is unknown in this realm or hasn't been discovered
/// yet (unless it's the realm's always-available primary entry). Returns
/// its length, or 0 if `name` is bad or `out` is too small.
///
/// # Safety
/// `name` must be a NUL-terminated string; `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_fast_travel_to(
    name: *const c_char,
    out: *mut u8,
    cap: usize,
) -> usize {
    let Some(name) = str_arg(name) else {
        return 0;
    };
    write_out(&encode(&Request::FastTravelTo(name.to_owned())), out, cap)
}

/// Encodes a HarmSelf request for [`nexus_net_send_request`] (ADR-039):
/// the sender was hurt `amount` by something only their client simulates.
/// Returns its length, or 0 if `out` is too small.
///
/// # Safety
/// `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_encode_harm_self(amount: f32, out: *mut u8, cap: usize) -> usize {
    write_out(&encode(&Request::HarmSelf { amount }), out, cap)
}

/// Records one frame of the player's input after the game moved their
/// character with it: the requested direction in world XY (length up to
/// 1), the frame's length in seconds, and whether jump was pressed
/// (ADR-012). Call it every frame while connected; moves carry it.
///
/// # Safety
/// `client` must be a live client (or null).
#[no_mangle]
pub unsafe extern "C" fn nexus_net_record_input(
    client: *mut NexusNetClient,
    dir_x: f32,
    dir_y: f32,
    dt: f32,
    jump: u32,
) {
    if let Some(c) = client.as_mut() {
        c.client
            .record_input(InputFrame::new([dir_x, dir_y], dt, jump != 0));
    }
}

/// Copies the appearance block `hash` names into `out` (up to `cap`
/// bytes) and returns its length, or 0 if it hasn't arrived.
///
/// # Safety
/// `client` must be a live client (or null); `out` must hold `cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_look(
    client: *const NexusNetClient,
    hash: u64,
    out: *mut u8,
    cap: usize,
) -> usize {
    let Some(block) = client.as_ref().and_then(|c| c.client.look(hash)) else {
        return 0;
    };
    write_out(block, out, cap)
}

/// Exchanges packets (`dt_seconds` since the last call), then copies up to
/// `cap` events into `out`, oldest first, and returns how many. Events that
/// don't fit wait for the next call.
///
/// # Safety
/// `client` must be a live client; `out` must hold `cap` events.
#[no_mangle]
pub unsafe extern "C" fn nexus_net_poll_events(
    client: *mut NexusNetClient,
    dt_seconds: f32,
    out: *mut NexusNetEvent,
    cap: usize,
) -> usize {
    let Some(c) = client.as_mut() else {
        return 0;
    };
    let dt = Duration::from_secs_f32(dt_seconds.clamp(0.0, 1.0));
    let events = c.client.update(dt);
    c.pending
        .extend(events.iter().flat_map(NexusNetEvent::from_event));
    if out.is_null() {
        return 0;
    }
    let mut n = 0;
    while n < cap {
        let Some(event) = c.pending.pop_front() else {
            break;
        };
        out.add(n).write(event);
        n += 1;
    }
    n
}

#[cfg(test)]
mod tests {
    use super::*;

    fn text(e: &NexusNetEvent) -> &str {
        let end = e.text.iter().position(|b| *b == 0).unwrap_or(e.text.len());
        std::str::from_utf8(&e.text[..end]).unwrap()
    }

    #[test]
    fn a_zone_log_becomes_a_reset_then_one_event_per_edit() {
        let edit = |x: f32, add| ZoneEdit {
            center: [x, 2.0, 3.0],
            radius: 150.0,
            add,
        };
        let log = ClientEvent::Notice(Notice::ZoneEdits {
            zone: "Regolith.DigSite".into(),
            from: 0,
            edits: vec![edit(1.0, false), edit(5.0, true)],
        });
        let events = NexusNetEvent::from_event(&log);
        let kinds: Vec<_> = events.iter().map(|e| e.kind).collect();
        assert_eq!(
            kinds,
            [
                NEXUS_NET_EVENT_ZONE_RESET,
                NEXUS_NET_EVENT_TERRAIN_EDITED,
                NEXUS_NET_EVENT_TERRAIN_EDITED
            ]
        );
        assert!(events.iter().all(|e| text(e) == "Regolith.DigSite"));
        let last = &events[2];
        assert_eq!(
            (last.cell[0], last.pos, last.value, last.code),
            (1, [5.0, 2.0, 3.0], 150.0, 1)
        );

        // A later part carries on numbering, without a reset.
        let more = ClientEvent::Notice(Notice::ZoneEdits {
            zone: "Regolith.DigSite".into(),
            from: 1024,
            edits: vec![edit(9.0, false)],
        });
        let events = NexusNetEvent::from_event(&more);
        assert_eq!(events.len(), 1);
        assert_eq!(
            (events[0].kind, events[0].cell[0], events[0].code),
            (NEXUS_NET_EVENT_TERRAIN_EDITED, 1024, 0)
        );

        // Looks are kept by the client, not passed on.
        let look = ClientEvent::Notice(Notice::Look {
            hash: 1,
            block: vec![1],
        });
        assert!(NexusNetEvent::from_event(&look).is_empty());
    }

    #[test]
    fn terrain_requests_encode_and_bad_arguments_are_refused() {
        let mut out = [0u8; 256];
        let zone = c"Regolith.DigSite";
        let n = unsafe {
            nexus_net_encode_edit_terrain(
                zone.as_ptr(),
                1.0,
                2.0,
                3.0,
                150.0,
                1,
                out.as_mut_ptr(),
                out.len(),
            )
        };
        assert!(n > 0);
        let n = unsafe { nexus_net_encode_sync_zone(zone.as_ptr(), out.as_mut_ptr(), out.len()) };
        assert!(n > 0);
        let n =
            unsafe { nexus_net_encode_sync_zone(std::ptr::null(), out.as_mut_ptr(), out.len()) };
        assert_eq!(n, 0);
        let n = unsafe { nexus_net_encode_sync_zone(zone.as_ptr(), out.as_mut_ptr(), 2) };
        assert_eq!(n, 0);
    }

    #[test]
    fn get_balance_encodes_and_its_response_carries_the_amount_in_player() {
        let mut out = [0u8; 32];
        let n = unsafe { nexus_net_encode_get_balance(out.as_mut_ptr(), out.len()) };
        assert!(n > 0);
        assert_eq!(decode::<Request>(&out[..n]), Some(Request::GetBalance));

        let event = NexusNetEvent::from_single(&ClientEvent::Response {
            id: 4,
            response: Response::Balance(150),
        });
        assert_eq!(event.kind, NEXUS_NET_EVENT_BALANCE);
        assert_eq!(event.player, 150);
    }

    #[test]
    fn progression_and_quest_requests_encode() {
        let mut out = [0u8; 32];
        let n = unsafe { nexus_net_encode_unlock_node(42, out.as_mut_ptr(), out.len()) };
        assert!(n > 0);
        assert_eq!(decode::<Request>(&out[..n]), Some(Request::UnlockNode(42)));

        let n = unsafe { nexus_net_encode_accept_quest(7, out.as_mut_ptr(), out.len()) };
        assert!(n > 0);
        assert_eq!(decode::<Request>(&out[..n]), Some(Request::AcceptQuest(7)));

        let n = unsafe { nexus_net_encode_turn_in_quest(7, out.as_mut_ptr(), out.len()) };
        assert!(n > 0);
        assert_eq!(decode::<Request>(&out[..n]), Some(Request::TurnInQuest(7)));
    }

    #[test]
    fn resolve_hit_encodes_and_bad_damage_types_are_refused() {
        let mut out = [0u8; 32];
        let n = unsafe {
            nexus_net_encode_resolve_hit(
                42,
                20.0,
                500.0,
                NEXUS_NET_DAMAGE_SLASH,
                out.as_mut_ptr(),
                out.len(),
            )
        };
        assert!(n > 0);
        assert_eq!(
            decode::<Request>(&out[..n]),
            Some(Request::ResolveHit {
                target: 42,
                damage: 20.0,
                range_cm: 500.0,
                damage_type: DamageType::Slash,
            })
        );

        let n = unsafe {
            nexus_net_encode_resolve_hit(42, 20.0, 500.0, 999, out.as_mut_ptr(), out.len())
        };
        assert_eq!(n, 0);
    }

    #[test]
    fn inventory_requests_encode() {
        let mut out = [0u8; 32];

        let n = unsafe { nexus_net_encode_move_item(0, 5, out.as_mut_ptr(), out.len()) };
        assert!(n > 0);
        assert_eq!(
            decode::<Request>(&out[..n]),
            Some(Request::MoveItem {
                from_slot: 0,
                to_slot: 5
            })
        );

        let n = unsafe { nexus_net_encode_pickup_item(42, 0, out.as_mut_ptr(), out.len()) };
        assert!(n > 0);
        assert_eq!(
            decode::<Request>(&out[..n]),
            Some(Request::PickupItem {
                drop: 42,
                destination_slot: 0
            })
        );

        let n = unsafe { nexus_net_encode_drop_item(3, out.as_mut_ptr(), out.len()) };
        assert!(n > 0);
        assert_eq!(
            decode::<Request>(&out[..n]),
            Some(Request::DropItem { slot: 3 })
        );
    }

    #[test]
    fn inventory_responses_and_notices_carry_their_fields() {
        let picked_up = NexusNetEvent::from_single(&ClientEvent::Response {
            id: 10,
            response: Response::ItemPickedUp {
                item_instance_id: 77,
                stack_count: 5,
            },
        });
        assert_eq!(picked_up.kind, NEXUS_NET_EVENT_ITEM_PICKED_UP);
        assert_eq!(picked_up.player, 77);
        assert_eq!(picked_up.code, 5);

        let dropped = NexusNetEvent::from_single(&ClientEvent::Response {
            id: 11,
            response: Response::ItemDropped { drop: 42 },
        });
        assert_eq!(dropped.kind, NEXUS_NET_EVENT_ITEM_DROPPED);
        assert_eq!(dropped.player, 42);

        let world_dropped =
            NexusNetEvent::from_single(&ClientEvent::Notice(Notice::WorldItemDropped {
                drop: 42,
                item_instance_id: 77,
                stack_count: 5,
                pos: [1.0, 2.0, 3.0],
            }));
        assert_eq!(world_dropped.kind, NEXUS_NET_EVENT_WORLD_ITEM_DROPPED);
        assert_eq!(world_dropped.player, 42);
        assert_eq!(world_dropped.cell[0], 77);
        assert_eq!(world_dropped.code, 5);
        assert_eq!(world_dropped.pos, [1.0, 2.0, 3.0]);

        let world_removed =
            NexusNetEvent::from_single(&ClientEvent::Notice(Notice::WorldItemRemoved { drop: 42 }));
        assert_eq!(world_removed.kind, NEXUS_NET_EVENT_WORLD_ITEM_REMOVED);
        assert_eq!(world_removed.player, 42);
    }

    #[test]
    fn party_requests_encode() {
        let mut out = [0u8; 32];

        let n = unsafe { nexus_net_encode_create_party(out.as_mut_ptr(), out.len()) };
        assert!(n > 0);
        assert_eq!(decode::<Request>(&out[..n]), Some(Request::CreateParty));

        let n = unsafe { nexus_net_encode_invite_to_party(2, out.as_mut_ptr(), out.len()) };
        assert!(n > 0);
        assert_eq!(
            decode::<Request>(&out[..n]),
            Some(Request::InviteToParty { target: 2 })
        );

        let n = unsafe { nexus_net_encode_leave_party(out.as_mut_ptr(), out.len()) };
        assert!(n > 0);
        assert_eq!(decode::<Request>(&out[..n]), Some(Request::LeaveParty));
    }

    #[test]
    fn party_response_and_notices_carry_their_fields() {
        let created = NexusNetEvent::from_single(&ClientEvent::Response {
            id: 12,
            response: Response::PartyCreated { party: 7 },
        });
        assert_eq!(created.kind, NEXUS_NET_EVENT_PARTY_CREATED);
        assert_eq!(created.player, 7);

        let joined = NexusNetEvent::from_single(&ClientEvent::Notice(Notice::PartyJoined {
            party: 7,
            player: 2,
        }));
        assert_eq!(joined.kind, NEXUS_NET_EVENT_PARTY_JOINED);
        assert_eq!(joined.player, 7);
        assert_eq!(joined.cell[0], 2);

        let left = NexusNetEvent::from_single(&ClientEvent::Notice(Notice::PartyLeft {
            party: 7,
            player: 2,
        }));
        assert_eq!(left.kind, NEXUS_NET_EVENT_PARTY_LEFT);
        assert_eq!(left.player, 7);
        assert_eq!(left.cell[0], 2);
    }

    #[test]
    fn claim_cell_for_encodes_and_a_bad_group_kind_is_refused() {
        let mut out = [0u8; 256];
        let zone = c"Regolith.DigSite";

        let n = unsafe {
            nexus_net_encode_claim_cell_for(
                zone.as_ptr(),
                1,
                2,
                3,
                NEXUS_NET_CLAIM_OWNER_PARTY,
                7,
                out.as_mut_ptr(),
                out.len(),
            )
        };
        assert!(n > 0);
        assert_eq!(
            decode::<Request>(&out[..n]),
            Some(Request::ClaimCellFor {
                cell: CellRef {
                    zone: "Regolith.DigSite".into(),
                    cell: [1, 2, 3],
                },
                group: ClaimGroup::Party(7),
            })
        );

        let n = unsafe {
            nexus_net_encode_claim_cell_for(
                zone.as_ptr(),
                1,
                2,
                3,
                NEXUS_NET_CLAIM_OWNER_GUILD,
                8,
                out.as_mut_ptr(),
                out.len(),
            )
        };
        assert!(n > 0);
        assert_eq!(
            decode::<Request>(&out[..n]),
            Some(Request::ClaimCellFor {
                cell: CellRef {
                    zone: "Regolith.DigSite".into(),
                    cell: [1, 2, 3],
                },
                group: ClaimGroup::Guild(8),
            })
        );

        // NEXUS_NET_CLAIM_OWNER_PLAYER (0) and anything else are invalid
        // here — staking for yourself is plain ClaimCell.
        let n = unsafe {
            nexus_net_encode_claim_cell_for(
                zone.as_ptr(),
                1,
                2,
                3,
                NEXUS_NET_CLAIM_OWNER_PLAYER,
                1,
                out.as_mut_ptr(),
                out.len(),
            )
        };
        assert_eq!(n, 0);
    }

    #[test]
    fn claim_result_and_cell_claimed_carry_the_owner_kind_and_id() {
        for (owner, kind) in [
            (ClaimOwner::Player(1), NEXUS_NET_CLAIM_OWNER_PLAYER),
            (ClaimOwner::Party(7), NEXUS_NET_CLAIM_OWNER_PARTY),
            (ClaimOwner::Guild(8), NEXUS_NET_CLAIM_OWNER_GUILD),
        ] {
            let result = NexusNetEvent::from_single(&ClientEvent::Response {
                id: 30,
                response: Response::ClaimCell(ClaimOutcome::ClaimedByOther { owner }),
            });
            assert_eq!(result.kind, NEXUS_NET_EVENT_CLAIM_RESULT);
            assert_eq!(result.code, NEXUS_NET_CLAIM_CLAIMED_BY_OTHER);
            assert_eq!(result.cell[0], kind as i32);
            assert_eq!(result.player, owner_id(owner));

            let claimed = NexusNetEvent::from_single(&ClientEvent::Notice(Notice::CellClaimed {
                cell: CellRef {
                    zone: "Regolith.DigSite".into(),
                    cell: [1, 2, 3],
                },
                owner,
            }));
            assert_eq!(claimed.kind, NEXUS_NET_EVENT_CELL_CLAIMED);
            assert_eq!(claimed.cell, [1, 2, 3]);
            assert_eq!(claimed.code, kind);
            assert_eq!(claimed.player, owner_id(owner));
        }

        fn owner_id(owner: ClaimOwner) -> u64 {
            match owner {
                ClaimOwner::Player(id) | ClaimOwner::Party(id) | ClaimOwner::Guild(id) => id,
            }
        }
    }

    #[test]
    fn claim_upkeep_and_release_requests_encode_and_bad_zones_are_refused() {
        let mut out = [0u8; 256];
        let zone = c"Regolith.DigSite";

        let n = unsafe {
            nexus_net_encode_pay_claim_upkeep(zone.as_ptr(), 1, 2, 3, out.as_mut_ptr(), out.len())
        };
        assert!(n > 0);
        assert_eq!(
            decode::<Request>(&out[..n]),
            Some(Request::PayClaimUpkeep(CellRef {
                zone: "Regolith.DigSite".into(),
                cell: [1, 2, 3],
            }))
        );
        let n = unsafe {
            nexus_net_encode_pay_claim_upkeep(
                std::ptr::null(),
                1,
                2,
                3,
                out.as_mut_ptr(),
                out.len(),
            )
        };
        assert_eq!(n, 0);

        let n = unsafe {
            nexus_net_encode_release_claim(zone.as_ptr(), 1, 2, 3, out.as_mut_ptr(), out.len())
        };
        assert!(n > 0);
        assert_eq!(
            decode::<Request>(&out[..n]),
            Some(Request::ReleaseClaim(CellRef {
                zone: "Regolith.DigSite".into(),
                cell: [1, 2, 3],
            }))
        );
        let n = unsafe {
            nexus_net_encode_release_claim(std::ptr::null(), 1, 2, 3, out.as_mut_ptr(), out.len())
        };
        assert_eq!(n, 0);
    }

    #[test]
    fn upkeep_paid_response_and_claim_released_notice_carry_their_fields() {
        let paid = NexusNetEvent::from_single(&ClientEvent::Response {
            id: 15,
            response: Response::UpkeepPaid {
                paid_through_epoch: 14,
            },
        });
        assert_eq!(paid.kind, NEXUS_NET_EVENT_UPKEEP_PAID);
        assert_eq!(paid.value, 14.0);

        let released = NexusNetEvent::from_single(&ClientEvent::Notice(Notice::ClaimReleased {
            cell: CellRef {
                zone: "Regolith.DigSite".into(),
                cell: [1, 2, 3],
            },
        }));
        assert_eq!(released.kind, NEXUS_NET_EVENT_CLAIM_RELEASED);
        assert_eq!(released.cell, [1, 2, 3]);
    }

    #[test]
    fn guild_requests_encode_and_bad_arguments_are_refused() {
        let mut out = [0u8; 256];
        let name = c"Orion Miners";

        let n =
            unsafe { nexus_net_encode_create_guild(name.as_ptr(), out.as_mut_ptr(), out.len()) };
        assert!(n > 0);
        assert_eq!(
            decode::<Request>(&out[..n]),
            Some(Request::CreateGuild {
                name: "Orion Miners".into()
            })
        );
        let n =
            unsafe { nexus_net_encode_create_guild(std::ptr::null(), out.as_mut_ptr(), out.len()) };
        assert_eq!(n, 0);

        let n = unsafe { nexus_net_encode_invite_to_guild(7, 2, out.as_mut_ptr(), out.len()) };
        assert!(n > 0);
        assert_eq!(
            decode::<Request>(&out[..n]),
            Some(Request::InviteToGuild {
                guild: 7,
                target: 2
            })
        );

        let n = unsafe { nexus_net_encode_kick_from_guild(7, 2, out.as_mut_ptr(), out.len()) };
        assert!(n > 0);
        assert_eq!(
            decode::<Request>(&out[..n]),
            Some(Request::KickFromGuild {
                guild: 7,
                target: 2
            })
        );

        let n = unsafe {
            nexus_net_encode_change_guild_rank(
                7,
                2,
                NEXUS_NET_GUILD_RANK_OFFICER,
                out.as_mut_ptr(),
                out.len(),
            )
        };
        assert!(n > 0);
        assert_eq!(
            decode::<Request>(&out[..n]),
            Some(Request::ChangeGuildRank {
                guild: 7,
                target: 2,
                new_rank: GuildRank::Officer,
            })
        );
        let n =
            unsafe { nexus_net_encode_change_guild_rank(7, 2, 99, out.as_mut_ptr(), out.len()) };
        assert_eq!(n, 0);
    }

    #[test]
    fn guild_response_and_notices_carry_their_fields() {
        let created = NexusNetEvent::from_single(&ClientEvent::Response {
            id: 17,
            response: Response::GuildCreated { guild: 7 },
        });
        assert_eq!(created.kind, NEXUS_NET_EVENT_GUILD_CREATED);
        assert_eq!(created.player, 7);

        let joined = NexusNetEvent::from_single(&ClientEvent::Notice(Notice::GuildMemberJoined {
            guild: 7,
            player: 2,
        }));
        assert_eq!(joined.kind, NEXUS_NET_EVENT_GUILD_MEMBER_JOINED);
        assert_eq!(joined.player, 7);
        assert_eq!(joined.cell[0], 2);

        let left = NexusNetEvent::from_single(&ClientEvent::Notice(Notice::GuildMemberLeft {
            guild: 7,
            player: 2,
        }));
        assert_eq!(left.kind, NEXUS_NET_EVENT_GUILD_MEMBER_LEFT);
        assert_eq!(left.player, 7);
        assert_eq!(left.cell[0], 2);

        let ranked = NexusNetEvent::from_single(&ClientEvent::Notice(Notice::GuildRankChanged {
            guild: 7,
            player: 2,
            rank: GuildRank::Officer,
        }));
        assert_eq!(ranked.kind, NEXUS_NET_EVENT_GUILD_RANK_CHANGED);
        assert_eq!(ranked.player, 7);
        assert_eq!(ranked.cell[0], 2);
        assert_eq!(ranked.code, NEXUS_NET_GUILD_RANK_OFFICER);
    }

    #[test]
    fn bank_transfer_and_loot_rule_requests_encode_and_bad_arguments_are_refused() {
        // These three Request variants (DepositToBank/WithdrawFromBank
        // from PR #69, SetPartyLootRule from PR #67) had protocol.rs
        // variants and a wire round-trip test, but no nexus_net_encode_*
        // function of their own — a real gap in the FFI surface itself,
        // found while catching up NexusNetFFI.h to the Rust side.
        let mut out = [0u8; 64];

        let n = unsafe { nexus_net_encode_deposit_to_bank(2, 5, out.as_mut_ptr(), out.len()) };
        assert!(n > 0);
        assert_eq!(
            decode::<Request>(&out[..n]),
            Some(Request::DepositToBank {
                from_slot: 2,
                to_slot: 5
            })
        );

        let n = unsafe { nexus_net_encode_withdraw_from_bank(5, 2, out.as_mut_ptr(), out.len()) };
        assert!(n > 0);
        assert_eq!(
            decode::<Request>(&out[..n]),
            Some(Request::WithdrawFromBank {
                from_slot: 5,
                to_slot: 2
            })
        );

        let n = unsafe {
            nexus_net_encode_set_party_loot_rule(
                NEXUS_NET_LOOT_RULE_ROUND_ROBIN,
                out.as_mut_ptr(),
                out.len(),
            )
        };
        assert!(n > 0);
        assert_eq!(
            decode::<Request>(&out[..n]),
            Some(Request::SetPartyLootRule {
                rule: LootRule::RoundRobin
            })
        );
        let n = unsafe { nexus_net_encode_set_party_loot_rule(99, out.as_mut_ptr(), out.len()) };
        assert_eq!(n, 0);
    }

    #[test]
    fn harvest_target_request_encodes_and_notice_converts() {
        let mut out = [0u8; 64];
        let target_id = std::ffi::CString::new("node_0").unwrap();
        let n = unsafe {
            nexus_net_encode_harvest_target(target_id.as_ptr(), out.as_mut_ptr(), out.len())
        };
        assert!(n > 0);
        assert_eq!(
            decode::<Request>(&out[..n]),
            Some(Request::HarvestTarget("node_0".to_string()))
        );

        let n = unsafe {
            nexus_net_encode_harvest_target(std::ptr::null(), out.as_mut_ptr(), out.len())
        };
        assert_eq!(n, 0);

        let event = NexusNetEvent::from_single(&ClientEvent::Notice(Notice::TargetHarvested {
            target_id: "node_0".to_string(),
        }));
        assert_eq!(event.kind, NEXUS_NET_EVENT_TARGET_HARVESTED);
    }

    #[test]
    fn light_phase_changed_notice_converts_with_its_code() {
        for (phase, code) in [
            (LightPhase::Day, NEXUS_NET_LIGHT_PHASE_DAY),
            (LightPhase::Night, NEXUS_NET_LIGHT_PHASE_NIGHT),
        ] {
            let event =
                NexusNetEvent::from_single(&ClientEvent::Notice(Notice::LightPhaseChanged {
                    phase,
                }));
            assert_eq!(event.kind, NEXUS_NET_EVENT_LIGHT_PHASE_CHANGED);
            assert_eq!(event.code, code);
        }
    }

    #[test]
    fn hit_resolved_response_carries_kill_details_only_when_lethal() {
        let non_lethal = NexusNetEvent::from_single(&ClientEvent::Response {
            id: 10,
            response: Response::HitResolved {
                damage_dealt: 10.0,
                target_health_remaining: 40.0,
                kill: None,
            },
        });
        assert_eq!(non_lethal.kind, NEXUS_NET_EVENT_HIT_RESOLVED);
        assert_eq!(non_lethal.value, 10.0);
        assert_eq!(non_lethal.vel[0], 40.0);
        assert_eq!(non_lethal.code, 0);

        let lethal = NexusNetEvent::from_single(&ClientEvent::Response {
            id: 11,
            response: Response::HitResolved {
                damage_dealt: 50.0,
                target_health_remaining: 0.0,
                kill: Some(KillOutcome {
                    enemy_id: 1,
                    xp_awarded: 25,
                    levels_gained: 0,
                    loot_table_id: "wolf_common".to_string(),
                    loot_owner: ClaimOwner::Player(1),
                }),
            },
        });
        assert_eq!(lethal.code, 1);
        assert_eq!(lethal.cell[0], 1);
        assert_eq!(lethal.pos[0], 25.0);
        assert_eq!(text(&lethal), "wolf_common");

        let notice = NexusNetEvent::from_single(&ClientEvent::Notice(Notice::NpcKilled {
            instance: 42,
            enemy_id: 1,
        }));
        assert_eq!(notice.kind, NEXUS_NET_EVENT_NPC_KILLED);
        assert_eq!(notice.player, 42);
        assert_eq!(notice.code, 1);
    }

    #[test]
    fn quest_turned_in_response_carries_xp_shards_and_levels() {
        let event = NexusNetEvent::from_single(&ClientEvent::Response {
            id: 9,
            response: Response::QuestTurnedIn {
                xp: 500,
                shards: Some(15),
                levels_gained: 1,
            },
        });
        assert_eq!(event.kind, NEXUS_NET_EVENT_QUEST_TURNED_IN);
        assert_eq!(event.value, 500.0);
        assert_eq!(event.player, 15);
        assert_eq!(event.code, 1);
    }
}
