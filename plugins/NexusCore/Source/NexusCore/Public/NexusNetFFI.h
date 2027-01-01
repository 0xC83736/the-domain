#pragma once

#include "CoreMinimal.h"
#include <cstdint>

/**
 * C ABI of the Rust networking library (core/nexus_net/src/ffi.rs).
 *
 * Poll-style: create a client from a connect ticket, call
 * nexus_net_poll_events once per tick (it exchanges packets and hands back
 * what happened), and send every request through nexus_net_send_request as
 * bytes from a request encoder (nexus_net_encode_*). Report the player's
 * movement with nexus_net_send_move every frame or so, and read the other
 * players near them with nexus_net_remote_players (ADR-010). Record each
 * frame's input with nexus_net_record_input; moves carry it, and the server
 * replays it to check them (ADR-012).
 *
 * Ownership: nexus_net_client_connect -> owned client, release with
 * nexus_net_client_destroy. Every function is null-safe. A client has no
 * internal locking: use it from one thread.
 *
 * Caught up to the Rust side 28 Dec 2026: this header had drifted badly out
 * of sync (only 5 of the Rust side's 26 request encoders were declared,
 * dating back to roughly PR #42). Every nexus_net_encode_* function and
 * every NEXUS_NET_EVENT_* and NEXUS_NET_*_* constant now has a declaration here,
 * matching core/nexus_net/src/ffi.rs as it stands after PR #75 (the
 * chest-open flow) plus three request encoders — DepositToBank,
 * WithdrawFromBank, SetPartyLootRule — that turned out to be missing on the
 * Rust side itself (added the same pass, not just a header gap). Keep this
 * in step with ffi.rs going forward: a new Request/Notice variant needs a
 * NEXUS_NET_EVENT_* constant and/or nexus_net_encode_* declaration added
 * here in the same change that adds it to ffi.rs, not left for a later
 * catch-up pass.
 *
 * UNexusNetSubsystem wraps all of this; prefer it.
 */
extern "C"
{
    /** Opaque Rust nexus_net::ffi::NexusNetClient. */
    struct NexusNetClient;

    enum : uint32_t
    {
        NEXUS_NET_CONNECTING = 0,
        NEXUS_NET_CONNECTED = 1,
        NEXUS_NET_DISCONNECTED = 2,
    };

    enum : uint32_t
    {
        NEXUS_NET_EVENT_CONNECTED = 1,
        NEXUS_NET_EVENT_DISCONNECTED = 2,
        /** A response to a ClaimCell/ClaimCellFor request: code = a NEXUS_NET_CLAIM_* value. */
        NEXUS_NET_EVENT_CLAIM_RESULT = 3,
        /** A notice that a cell was claimed (by anyone, including this player). */
        NEXUS_NET_EVENT_CELL_CLAIMED = 4,
        /** A request the server refused; text says why. */
        NEXUS_NET_EVENT_REFUSED = 5,
        /** The server rejected a move: put the character at pos, moving at vel; code = 1 if in the air. */
        NEXUS_NET_EVENT_CORRECTED = 6,
        /** A request done with nothing more to say (SetLook, EditTerrain, SyncZone, and most other plain-OK requests). */
        NEXUS_NET_EVENT_OK = 7,
        /** A zone's edit log follows from the start: regenerate it from its seed. text = zone. */
        NEXUS_NET_EVENT_ZONE_RESET = 8,
        /**
         * One terrain edit, in the server's order. text = zone, cell[0] = its
         * index in the zone's log, pos = centre (cm from the zone's minimum
         * corner), value = radius, code = 1 build / 0 dig.
         */
        NEXUS_NET_EVENT_TERRAIN_EDITED = 9,
        /** A response to GetBalance: player carries the Shard amount, not a player id, for this one event kind. */
        NEXUS_NET_EVENT_BALANCE = 10,
        /** A response to TurnInQuest: value = XP awarded, player = Shards awarded (0 if none), code = levels gained. */
        NEXUS_NET_EVENT_QUEST_TURNED_IN = 11,
        /**
         * A response to ResolveHit: value = damage dealt, vel[0] = the target's
         * remaining health, code = 1 if lethal (0 otherwise). Only meaningful
         * when code is 1: cell[0] = the enemy id, pos[0] = XP awarded,
         * pos[1] = levels gained, text = the loot table id.
         */
        NEXUS_NET_EVENT_HIT_RESOLVED = 12,
        /** An NPC instance died (seen by anyone near it): player = the instance id, code = the enemy id. */
        NEXUS_NET_EVENT_NPC_KILLED = 13,
        /** A response to PickupItem: player = the item instance id (not a player id), code = the stack count. */
        NEXUS_NET_EVENT_ITEM_PICKED_UP = 14,
        /** A response to DropItem: player = the new drop's container id (not a player id). */
        NEXUS_NET_EVENT_ITEM_DROPPED = 15,
        /**
         * A world-loot drop appeared (DropItem, a kill's loot roll, or a
         * chest's): player = the container id, cell[0] = the item instance
         * id, code = the stack count, pos = where it landed.
         */
        NEXUS_NET_EVENT_WORLD_ITEM_DROPPED = 16,
        /** A world-loot drop is gone: player = the container id. */
        NEXUS_NET_EVENT_WORLD_ITEM_REMOVED = 17,
        /** A response to CreateParty: player carries the new party's id, not a player id. */
        NEXUS_NET_EVENT_PARTY_CREATED = 18,
        /**
         * Someone joined a party (seen by every member, the new member
         * included): player = the party id, not a player id; code = the
         * player who joined.
         */
        NEXUS_NET_EVENT_PARTY_JOINED = 19,
        /**
         * Someone left a party (seen by any members left behind; nothing is
         * sent if the party disbanded): player = the party id, not a player
         * id; code = the player who left.
         */
        NEXUS_NET_EVENT_PARTY_LEFT = 20,
        /** A response to PayClaimUpkeep: value = the claim's new paid-through epoch (as a float). */
        NEXUS_NET_EVENT_UPKEEP_PAID = 21,
        /**
         * A claim was voluntarily released, sent to everyone near enough to
         * have seen it claimed: text = the zone, cell = the cell.
         */
        NEXUS_NET_EVENT_CLAIM_RELEASED = 22,
        /** A response to CreateGuild: player carries the new guild's id, not a player id. */
        NEXUS_NET_EVENT_GUILD_CREATED = 23,
        /**
         * Someone joined a guild (seen by every member, the new member
         * included): player = the guild id, not a player id; cell[0] = the
         * player who joined.
         */
        NEXUS_NET_EVENT_GUILD_MEMBER_JOINED = 24,
        /**
         * Someone left a guild (seen by the player who left, and by the
         * guild's remaining members): player = the guild id, not a player
         * id; cell[0] = the player who left.
         */
        NEXUS_NET_EVENT_GUILD_MEMBER_LEFT = 25,
        /**
         * A guild member's rank changed (seen by every member): player = the
         * guild id, not a player id; cell[0] = the player whose rank
         * changed; code = their new rank, a NEXUS_NET_GUILD_RANK_* value.
         */
        NEXUS_NET_EVENT_GUILD_RANK_CHANGED = 26,
        /**
         * A party's loot-attribution rule changed (seen by every member):
         * cell[0] = the party id; code = the new rule, a
         * NEXUS_NET_LOOT_RULE_* value.
         */
        NEXUS_NET_EVENT_PARTY_LOOT_RULE_CHANGED = 27,
        /**
         * A chest was opened (seen by everyone near enough to have seen
         * it): text = the chest id. Whether anything dropped, and what,
         * comes as a separate WORLD_ITEM_DROPPED event, same as a kill's
         * loot roll.
         */
        NEXUS_NET_EVENT_CHEST_OPENED = 28,
        /**
         * A harvest target (flora node or creature) was harvested (seen
         * by everyone near enough to have seen it): text = the target's
         * instance id. Whether anything dropped, and what, comes as a
         * separate WORLD_ITEM_DROPPED event, same as a chest open or a
         * kill's loot roll.
         */
        NEXUS_NET_EVENT_TARGET_HARVESTED = 29,
        /**
         * This realm's light-cycle phase changed (seen realm-wide):
         * code = the new phase, a NEXUS_NET_LIGHT_PHASE_* value.
         */
        NEXUS_NET_EVENT_LIGHT_PHASE_CHANGED = 30,
        /**
         * An NPC instance aggroed onto a player (seen by everyone near
         * enough to have seen it): player = the NPC instance id,
         * cell[0] = the enemy id, cell[1] = the target player's id
         * (truncated to int32, same convention PARTY_JOINED/PARTY_LEFT
         * already use for a player id in cell).
         */
        NEXUS_NET_EVENT_NPC_AGGROED = 31,
        /**
         * The opposite of NPC_AGGROED (seen by everyone near enough to
         * have seen it): player = the NPC instance id, code = the
         * enemy id.
         */
        NEXUS_NET_EVENT_NPC_LOST_AGGRO = 32,
        /**
         * Answers a FastTravelTo request (ADR-035): pos = the sender's
         * new position.
         */
        NEXUS_NET_EVENT_FAST_TRAVELED = 33,
        /**
         * An NPC struck a player (seen by everyone near it, ADR-039):
         * player = the NPC instance id, cell[0] = the enemy id, cell[1] =
         * the target player's id (truncated to int32), value = the damage.
         */
        NEXUS_NET_EVENT_NPC_ATTACKED = 34,
        /**
         * This player's health as the server counts it (ADR-039): value =
         * the health, vel[0] = the most it can be.
         */
        NEXUS_NET_EVENT_PLAYER_HEALTH = 35,
        /**
         * This player's health ran out (ADR-039): put them back where they
         * came in. Their health is already full again.
         */
        NEXUS_NET_EVENT_PLAYER_FELL = 36,
    };

    enum : uint32_t
    {
        /** NexusNetMove::flags: in the air (jumping or falling). */
        NEXUS_NET_MOVE_AIRBORNE = 1,
    };

    enum : uint32_t
    {
        NEXUS_NET_CLAIM_GRANTED = 0,
        NEXUS_NET_CLAIM_ALREADY_YOURS = 1,
        NEXUS_NET_CLAIM_CLAIMED_BY_OTHER = 2,
    };

    /**
     * A claim owner's kind, carried wherever an owner's id needs
     * disambiguating: cell[0] on a CLAIM_RESULT event, code on a
     * CELL_CLAIMED notice (each otherwise unused by that event kind). Also
     * the group_kind argument to nexus_net_encode_claim_cell_for (player is
     * invalid there — use nexus_net_encode_claim_cell to stake for
     * yourself).
     */
    enum : uint32_t
    {
        NEXUS_NET_CLAIM_OWNER_PLAYER = 0,
        NEXUS_NET_CLAIM_OWNER_PARTY = 1,
        NEXUS_NET_CLAIM_OWNER_GUILD = 2,
    };

    enum : uint32_t
    {
        NEXUS_NET_GUILD_RANK_MEMBER = 0,
        NEXUS_NET_GUILD_RANK_OFFICER = 1,
        NEXUS_NET_GUILD_RANK_LEADER = 2,
    };

    enum : uint32_t
    {
        NEXUS_NET_LOOT_RULE_FREE_FOR_ALL = 0,
        NEXUS_NET_LOOT_RULE_ROUND_ROBIN = 1,
        NEXUS_NET_LOOT_RULE_LEADER_DECIDES = 2,
    };

    enum : uint32_t
    {
        NEXUS_NET_LIGHT_PHASE_DAY = 0,
        NEXUS_NET_LIGHT_PHASE_NIGHT = 1,
    };

    /** For nexus_net_encode_resolve_hit's damage_type argument. */
    enum : uint32_t
    {
        NEXUS_NET_DAMAGE_SLASH = 0,
        NEXUS_NET_DAMAGE_PIERCE = 1,
        NEXUS_NET_DAMAGE_BLUNT = 2,
        NEXUS_NET_DAMAGE_FIRE = 3,
        NEXUS_NET_DAMAGE_FROST = 4,
        NEXUS_NET_DAMAGE_SHOCK = 5,
        NEXUS_NET_DAMAGE_ARCANE = 6,
        NEXUS_NET_DAMAGE_RADIATION = 7,
        NEXUS_NET_DAMAGE_TRUE = 8,
    };

    /** Always large enough for a ticket. */
    constexpr size_t NEXUS_NET_TICKET_BYTES = 2048;
    constexpr size_t NEXUS_NET_TEXT_BYTES = 96;

    /** One event; which fields mean something depends on kind (see ffi.rs). */
    struct NexusNetEvent
    {
        uint32_t kind;
        /** The request this answers (CLAIM_RESULT, REFUSED). */
        uint32_t request_id;
        /**
         * CLAIM_RESULT: a NEXUS_NET_CLAIM_* value. QUEST_TURNED_IN: levels
         * gained (0 if none). HIT_RESOLVED: 1 if the hit was lethal, else 0.
         * ITEM_PICKED_UP and WORLD_ITEM_DROPPED: the stack count.
         * GUILD_RANK_CHANGED: the new rank, a NEXUS_NET_GUILD_RANK_* value.
         * PARTY_LOOT_RULE_CHANGED: the new rule, a NEXUS_NET_LOOT_RULE_*
         * value. CELL_CLAIMED: the owner's kind, a NEXUS_NET_CLAIM_OWNER_*
         * value (CLAIM_RESULT carries this in cell[0] instead, since cell
         * there is otherwise unused). CONNECTED: the seed the realm's
         * generated land is built from, 0 if none (ADR-039).
         */
        uint32_t code;
        /**
         * CELL_CLAIMED: the cell. HIT_RESOLVED (lethal only): [0] the enemy
         * id. NPC_KILLED: [0] the enemy id (also carried in player, see
         * below). WORLD_ITEM_DROPPED: [0] the item instance id.
         * PARTY_JOINED and PARTY_LEFT: [0] the player who joined/left.
         * GUILD_MEMBER_JOINED, GUILD_MEMBER_LEFT and GUILD_RANK_CHANGED:
         * [0] the player affected. PARTY_LOOT_RULE_CHANGED: [0] the party
         * id. CLAIM_RESULT (CLAIMED_BY_OTHER only): [0] the owner's kind, a
         * NEXUS_NET_CLAIM_OWNER_* value.
         */
        int32_t cell[3];
        /**
         * CORRECTED: where the character should be (world cm).
         * TERRAIN_EDITED: the edit's centre. HIT_RESOLVED (lethal only):
         * [0] the XP awarded, [1] the levels gained. WORLD_ITEM_DROPPED:
         * where it landed.
         */
        float pos[3];
        /**
         * TERRAIN_EDITED: the edit's radius. QUEST_TURNED_IN: the XP
         * awarded. HIT_RESOLVED: the damage dealt. UPKEEP_PAID: the
         * claim's new paid-through epoch.
         */
        float value;
        /** CORRECTED: the character's velocity (cm/s); code is 1 if it is in the air. HIT_RESOLVED: [0] the target's remaining health. */
        float vel[3];
        /**
         * CONNECTED: this player. CLAIM_RESULT and CELL_CLAIMED: the
         * cell's owner's id — a player, party or guild id depending on
         * code (CLAIM_RESULT) or cell[0] (CELL_CLAIMED), a
         * NEXUS_NET_CLAIM_OWNER_* value. BALANCE: the Shard amount, not a
         * player id. QUEST_TURNED_IN: the Shards awarded (0 if none), not
         * a player id. NPC_KILLED: the NPC instance id, not a player id.
         * ITEM_PICKED_UP: the item instance id, not a player id.
         * ITEM_DROPPED, WORLD_ITEM_DROPPED and WORLD_ITEM_REMOVED: the
         * drop's container id, not a player id. PARTY_CREATED,
         * PARTY_JOINED and PARTY_LEFT: the party id, not a player id (see
         * cell[0] for the player, on the latter two). GUILD_CREATED,
         * GUILD_MEMBER_JOINED, GUILD_MEMBER_LEFT and GUILD_RANK_CHANGED:
         * the guild id, not a player id (see cell[0] for the player, on
         * the latter three).
         */
        uint64_t player;
        /**
         * UTF-8, NUL-terminated (cut short if needed). CONNECTED: the
         * realm. DISCONNECTED and REFUSED: the reason. CELL_CLAIMED and
         * CLAIM_RELEASED: the zone. HIT_RESOLVED (lethal only): the loot
         * table id. CHEST_OPENED: the chest id. TARGET_HARVESTED: the
         * harvest target's instance id.
         */
        char text[NEXUS_NET_TEXT_BYTES];
    };

    /** A character's movement. */
    struct NexusNetMove
    {
        /** World position, cm. */
        float pos[3];
        /** Velocity, cm/s. */
        float vel[3];
        /** Facing, degrees. */
        float yaw;
        /** NEXUS_NET_MOVE_* bits. */
        uint32_t flags;
    };

    /** Another player near this one, where to show them now. */
    struct NexusNetRemotePlayer
    {
        uint64_t player;
        NexusNetMove state;
        /** Their look hash (0: none yet); read it with nexus_net_look. */
        uint64_t look;
    };

    /**
     * An NPC near this one, as of the last snapshot. Unlike
     * NexusNetRemotePlayer, its position is not interpolated: NPCs have no
     * per-tick AI movement yet (v1), so a position is either constant or an
     * intentional teleport (e.g. on respawn), and interpolating either would
     * be smoothing that isn't motion. Added for ADR-031's NPC visibility
     * work; the UE5-side actor/mesh to render one of these is a separate,
     * still-unstarted step (needs a live Editor session).
     */
    struct NexusNetNpc
    {
        uint64_t instance;
        uint32_t enemy_id;
        /** World position, cm. */
        float pos[3];
        /** 0..1, current health over max health. */
        float health_fraction;
    };

    /** DEVELOPMENT ONLY: a ticket for a server started with --dev. Returns its length, 0 on failure. */
    size_t nexus_net_dev_ticket(uint64_t player, const char* address, uint8_t* out, size_t cap);

    NexusNetClient* nexus_net_client_connect(const uint8_t* ticket, size_t len);
    void nexus_net_client_destroy(NexusNetClient* client);
    uint32_t nexus_net_client_state(const NexusNetClient* client);

    /** Encodes a ClaimCell request into out; returns its length, 0 on failure. */
    size_t nexus_net_encode_claim_cell(const char* zone, int32_t x, int32_t y, int32_t z, uint8_t* out, size_t cap);

    /**
     * Encodes a ClaimCellFor request: stakes the cell for a party or guild
     * instead of the sender. group_kind is NEXUS_NET_CLAIM_OWNER_PARTY or
     * NEXUS_NET_CLAIM_OWNER_GUILD (PLAYER is invalid here — use
     * nexus_net_encode_claim_cell to stake for yourself). Returns its
     * length, 0 if zone is bad, group_kind is invalid, or out is too small.
     */
    size_t nexus_net_encode_claim_cell_for(const char* zone, int32_t x, int32_t y, int32_t z, uint32_t group_kind,
                                            uint64_t group_id, uint8_t* out, size_t cap);

    /** Encodes a SetLook request carrying an appearance block; returns its length, 0 on failure. */
    size_t nexus_net_encode_set_look(const uint8_t* block, size_t len, uint8_t* out, size_t cap);

    /**
     * Encodes an EditTerrain request: a sphere of radius cm at x, y, z (cm
     * from the zone's minimum corner); add non-zero builds, zero digs.
     * Returns its length, 0 on failure.
     */
    size_t nexus_net_encode_edit_terrain(const char* zone, float x, float y, float z, float radius, uint32_t add,
                                         uint8_t* out, size_t cap);

    /** Encodes a SyncZone request (answered with ZONE_RESET then TERRAIN_EDITED events); 0 on failure. */
    size_t nexus_net_encode_sync_zone(const char* zone, uint8_t* out, size_t cap);

    /** Encodes a GetBalance request (answered with a BALANCE event); 0 on failure. */
    size_t nexus_net_encode_get_balance(uint8_t* out, size_t cap);

    /** Encodes an UnlockNode request: unlocks skill-tree node node_id, spending skill points and Shards. 0 on failure. */
    size_t nexus_net_encode_unlock_node(uint32_t node_id, uint8_t* out, size_t cap);

    /** Encodes an AcceptQuest request; 0 on failure. */
    size_t nexus_net_encode_accept_quest(uint32_t quest_id, uint8_t* out, size_t cap);

    /** Encodes a TurnInQuest request (answered with a QUEST_TURNED_IN event); 0 on failure. */
    size_t nexus_net_encode_turn_in_quest(uint32_t quest_id, uint8_t* out, size_t cap);

    /**
     * Encodes a ResolveHit request: hits NPC instance target for damage
     * within range_cm, of damage_type (a NEXUS_NET_DAMAGE_* value). The
     * server answers with a HIT_RESOLVED event. Returns its length, 0 if
     * damage_type is unrecognized or out is too small.
     */
    size_t nexus_net_encode_resolve_hit(uint64_t target, float damage, float range_cm, uint32_t damage_type,
                                         uint8_t* out, size_t cap);

    /** Encodes a MoveItem request: reorders two slots within the sender's own bag. 0 on failure. */
    size_t nexus_net_encode_move_item(uint16_t from_slot, uint16_t to_slot, uint8_t* out, size_t cap);

    /** Encodes a DepositToBank request: moves bag slot from_slot into bank slot to_slot (bank is lazily created). 0 on failure. */
    size_t nexus_net_encode_deposit_to_bank(uint16_t from_slot, uint16_t to_slot, uint8_t* out, size_t cap);

    /** Encodes a WithdrawFromBank request: the reverse of nexus_net_encode_deposit_to_bank. 0 on failure. */
    size_t nexus_net_encode_withdraw_from_bank(uint16_t from_slot, uint16_t to_slot, uint8_t* out, size_t cap);

    /**
     * Encodes a PickupItem request: claims world-loot drop `drop` into the
     * sender's own bag at destination_slot. The server answers with an
     * ITEM_PICKED_UP event, or REFUSED. 0 on failure.
     */
    size_t nexus_net_encode_pickup_item(uint64_t drop, uint16_t destination_slot, uint8_t* out, size_t cap);

    /** Encodes a DropItem request: drops the sender's own bag slot `slot` as world loot. The server answers with an ITEM_DROPPED event, or REFUSED. 0 on failure. */
    size_t nexus_net_encode_drop_item(uint16_t slot, uint8_t* out, size_t cap);

    /** Encodes a CreateParty request (answered with a PARTY_CREATED event, or REFUSED). 0 on failure. */
    size_t nexus_net_encode_create_party(uint8_t* out, size_t cap);

    /** Encodes an InviteToParty request: invites player `target` into the sender's own current party. 0 on failure. */
    size_t nexus_net_encode_invite_to_party(uint64_t target, uint8_t* out, size_t cap);

    /** Encodes a LeaveParty request: leaves the sender's own current party. 0 on failure. */
    size_t nexus_net_encode_leave_party(uint8_t* out, size_t cap);

    /**
     * Encodes a PayClaimUpkeep request: extends cell (x, y, z) in zone's
     * paid-through epoch, at a server-chosen cost and period. The server
     * answers with an UPKEEP_PAID event, or REFUSED. 0 on failure.
     */
    size_t nexus_net_encode_pay_claim_upkeep(const char* zone, int32_t x, int32_t y, int32_t z, uint8_t* out,
                                              size_t cap);

    /** Encodes a ReleaseClaim request: voluntarily gives up cell (x, y, z) in zone. 0 on failure. */
    size_t nexus_net_encode_release_claim(const char* zone, int32_t x, int32_t y, int32_t z, uint8_t* out,
                                           size_t cap);

    /** Encodes a CreateGuild request: founds a new guild named `name` with the sender as its sole member and Leader. 0 on failure. */
    size_t nexus_net_encode_create_guild(const char* name, uint8_t* out, size_t cap);

    /** Encodes an InviteToGuild request: adds `target` to `guild` as a plain member. 0 on failure. */
    size_t nexus_net_encode_invite_to_guild(uint64_t guild, uint64_t target, uint8_t* out, size_t cap);

    /** Encodes a KickFromGuild request: removes `target` from `guild`. 0 on failure. */
    size_t nexus_net_encode_kick_from_guild(uint64_t guild, uint64_t target, uint8_t* out, size_t cap);

    /**
     * Encodes a ChangeGuildRank request: sets `target`'s rank in `guild`
     * to new_rank, a NEXUS_NET_GUILD_RANK_* value. Returns its length, 0
     * if new_rank is out of range or out is too small.
     */
    size_t nexus_net_encode_change_guild_rank(uint64_t guild, uint64_t target, uint32_t new_rank, uint8_t* out,
                                               size_t cap);

    /**
     * Encodes a SetPartyLootRule request: sets the sender's own current
     * party's loot-attribution rule to `rule`, a NEXUS_NET_LOOT_RULE_*
     * value. Refused unless the sender is that party's leader, or if the
     * sender isn't in a party at all. Returns its length, 0 if rule is out
     * of range or out is too small.
     */
    size_t nexus_net_encode_set_party_loot_rule(uint32_t rule, uint8_t* out, size_t cap);

    /**
     * Encodes an OpenChest request: opens the chest named chest_id. The
     * server answers with a plain OK event (even if nothing dropped), or
     * REFUSED if the chest is unknown, already opened, or out of reach;
     * any item it awards arrives separately as a WORLD_ITEM_DROPPED event,
     * and every nearby client also gets a CHEST_OPENED event. Returns its
     * length, 0 if chest_id is bad or out is too small.
     */
    size_t nexus_net_encode_open_chest(const char* chest_id, uint8_t* out, size_t cap);

    /**
     * Encodes a HarvestTarget request: harvests the placed flora node or
     * creature named target_id. The server answers with a plain OK event
     * (even if nothing dropped), or REFUSED if the target is unknown,
     * hasn't respawned yet, or out of reach; any item it awards arrives
     * separately as a WORLD_ITEM_DROPPED event, and every nearby client
     * also gets a TARGET_HARVESTED event. Returns its length, 0 if
     * target_id is bad or out is too small.
     */
    size_t nexus_net_encode_harvest_target(const char* target_id, uint8_t* out, size_t cap);

    /**
     * Encodes a DiscoverFastTravelPoint request: marks the fast-travel
     * point named name as discovered. The server answers with a plain OK
     * event whether or not it was already discovered, or REFUSED if name
     * is unknown in this realm or out of reach. Returns its length, 0 if
     * name is bad or out is too small.
     */
    size_t nexus_net_encode_discover_fast_travel_point(const char* name, uint8_t* out, size_t cap);

    /**
     * Encodes a FastTravelTo request: travels instantly to the
     * fast-travel point named name. The server answers with a
     * FAST_TRAVELED event carrying the sender's new position, or REFUSED
     * if name is unknown in this realm or hasn't been discovered yet
     * (unless it's the realm's always-available primary entry). Returns
     * its length, 0 if name is bad or out is too small.
     */
    size_t nexus_net_encode_fast_travel_to(const char* name, uint8_t* out, size_t cap);

    /**
     * Encodes a HarmSelf request (ADR-039): this player was hurt amount by
     * something only its client simulates (a lava burn, an eruption's
     * bomb). Returns its length, 0 if out is too small.
     */
    size_t nexus_net_encode_harm_self(float amount, uint8_t* out, size_t cap);

    /**
     * Records one frame of input after the character moved with it: the
     * requested direction in world XY (length up to 1), the frame's seconds,
     * and whether a jump started.
     */
    void nexus_net_record_input(NexusNetClient* client, float dir_x, float dir_y, float dt, uint32_t jump);

    /** Copies the appearance block a look hash names into out; returns its length, 0 if it hasn't arrived. */
    size_t nexus_net_look(const NexusNetClient* client, uint64_t hash, uint8_t* out, size_t cap);

    /** Returns the request id, or 0 if not sent. */
    uint32_t nexus_net_send_request(NexusNetClient* client, const uint8_t* request, size_t len);

    /** Reports the player's movement; returns its sequence number, 0 if not connected. */
    uint32_t nexus_net_send_move(NexusNetClient* client, const NexusNetMove* state);

    /**
     * Copies up to cap of the players near this one, interpolated to the last
     * poll, into out, ordered by id. Returns how many there are in all.
     */
    size_t nexus_net_remote_players(const NexusNetClient* client, NexusNetRemotePlayer* out, size_t cap);

    /**
     * Copies up to cap of the NPCs near this one, as of the last snapshot
     * (not interpolated — see NexusNetNpc), into out, ordered by instance
     * id. Returns how many there are in all.
     */
    size_t nexus_net_remote_npcs(const NexusNetClient* client, NexusNetNpc* out, size_t cap);

    /** Exchanges packets, then copies up to cap events into out; returns how many. */
    size_t nexus_net_poll_events(NexusNetClient* client, float dt_seconds, NexusNetEvent* out, size_t cap);
}
