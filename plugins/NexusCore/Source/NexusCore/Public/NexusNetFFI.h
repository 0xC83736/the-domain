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
        NEXUS_NET_EVENT_CLAIM_RESULT = 3,
        NEXUS_NET_EVENT_CELL_CLAIMED = 4,
        NEXUS_NET_EVENT_REFUSED = 5,
        /** The server rejected a move: put the character at pos, moving at vel; code = 1 if in the air. */
        NEXUS_NET_EVENT_CORRECTED = 6,
        /** A request done with nothing more to say (SetLook, EditTerrain, SyncZone). */
        NEXUS_NET_EVENT_OK = 7,
        /** A zone's edit log follows from the start: regenerate it from its seed. text = zone. */
        NEXUS_NET_EVENT_ZONE_RESET = 8,
        /**
         * One terrain edit, in the server's order. text = zone, cell[0] = its
         * index in the zone's log, pos = centre (cm from the zone's minimum
         * corner), value = radius, code = 1 build / 0 dig.
         */
        NEXUS_NET_EVENT_TERRAIN_EDITED = 9,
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

    /** Always large enough for a ticket. */
    constexpr size_t NEXUS_NET_TICKET_BYTES = 2048;
    constexpr size_t NEXUS_NET_TEXT_BYTES = 96;

    /** One event; which fields mean something depends on kind (see ffi.rs). */
    struct NexusNetEvent
    {
        uint32_t kind;
        /** The request this answers (CLAIM_RESULT, REFUSED). */
        uint32_t request_id;
        /** CLAIM_RESULT: a NEXUS_NET_CLAIM_* value. */
        uint32_t code;
        int32_t cell[3];
        /** CORRECTED: where the character should be (world cm). TERRAIN_EDITED: the edit's centre. */
        float pos[3];
        /** TERRAIN_EDITED: the edit's radius. */
        float value;
        /** CORRECTED: the character's velocity, cm/s. */
        float vel[3];
        /** CONNECTED: this player. CLAIM_RESULT and CELL_CLAIMED: the cell's owner. */
        uint64_t player;
        /** UTF-8, NUL-terminated. CONNECTED: realm. DISCONNECTED, REFUSED: reason. CELL_CLAIMED: zone. */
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

    /** DEVELOPMENT ONLY: a ticket for a server started with --dev. Returns its length, 0 on failure. */
    size_t nexus_net_dev_ticket(uint64_t player, const char* address, uint8_t* out, size_t cap);

    NexusNetClient* nexus_net_client_connect(const uint8_t* ticket, size_t len);
    void nexus_net_client_destroy(NexusNetClient* client);
    uint32_t nexus_net_client_state(const NexusNetClient* client);

    /** Encodes a ClaimCell request into out; returns its length, 0 on failure. */
    size_t nexus_net_encode_claim_cell(const char* zone, int32_t x, int32_t y, int32_t z, uint8_t* out, size_t cap);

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

    /** Exchanges packets, then copies up to cap events into out; returns how many. */
    size_t nexus_net_poll_events(NexusNetClient* client, float dt_seconds, NexusNetEvent* out, size_t cap);
}
