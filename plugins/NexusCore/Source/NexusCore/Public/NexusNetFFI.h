#pragma once

#include "CoreMinimal.h"
#include <cstdint>

/**
 * C ABI of the Rust networking library (core/nexus_net/src/ffi.rs).
 *
 * Poll-style: create a client from a connect ticket, call
 * nexus_net_poll_events once per tick (it exchanges packets and hands back
 * what happened), and send every request through nexus_net_send_request as
 * bytes from a request encoder (nexus_net_encode_*).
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
        /** CONNECTED: this player. CLAIM_RESULT and CELL_CLAIMED: the cell's owner. */
        uint64_t player;
        /** UTF-8, NUL-terminated. CONNECTED: realm. DISCONNECTED, REFUSED: reason. CELL_CLAIMED: zone. */
        char text[NEXUS_NET_TEXT_BYTES];
    };

    /** DEVELOPMENT ONLY: a ticket for a server started with --dev. Returns its length, 0 on failure. */
    size_t nexus_net_dev_ticket(uint64_t player, const char* address, uint8_t* out, size_t cap);

    NexusNetClient* nexus_net_client_connect(const uint8_t* ticket, size_t len);
    void nexus_net_client_destroy(NexusNetClient* client);
    uint32_t nexus_net_client_state(const NexusNetClient* client);

    /** Encodes a ClaimCell request into out; returns its length, 0 on failure. */
    size_t nexus_net_encode_claim_cell(const char* zone, int32_t x, int32_t y, int32_t z, uint8_t* out, size_t cap);

    /** Returns the request id, or 0 if not sent. */
    uint32_t nexus_net_send_request(NexusNetClient* client, const uint8_t* request, size_t len);

    /**
     * Tells the server where this player is (world cm), for area of interest
     * (ADR-009). Unreliable: send it a few times a second. False if not connected.
     */
    bool nexus_net_send_position(NexusNetClient* client, float x, float y, float z);

    /** Exchanges packets, then copies up to cap events into out; returns how many. */
    size_t nexus_net_poll_events(NexusNetClient* client, float dt_seconds, NexusNetEvent* out, size_t cap);
}
