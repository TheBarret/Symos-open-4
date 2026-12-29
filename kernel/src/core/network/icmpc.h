#ifndef CORE_NETWORK_ICMPC_H
#define CORE_NETWORK_ICMPC_H

#include <stdint.h>
#include <stdbool.h>
#include <core/version.h>

/* ICMPC
 * Low-level reliable message exchange piggybacked on ICMP echo bodies.
 *
 * Numbers are big-endian, header layout:
 * - 0 magic[4]   | 4 version     | 5 kind      | 6 flags       | 7 channel
 * - 8 boot_id(4) | 12 number(4)  | 16 time(4)  | 20 post_id(2) | 22 length(2)
 * - 24 nick[8]   | 32 text[224]
 */
/* codebase: 0.4.0 */

/* Global ICMPC metrics.
 *
 * All counters are cumulative since initialization.
 * history_gaps counts transitions where a client's cursor was observed
 * to predate the oldest message still retained for its channel. A
 * brand-new client asking from cursor 0 is not a gap. A client that
 * keeps asking from the same stale cursor is counted once, not per
 * request.
 */
struct icmpc_stats {
    uint64_t requests;
    uint64_t accepted;
    uint64_t duplicates;
    uint64_t rejected;
    uint64_t responses;
    uint64_t history_gaps;
};

/* Read-only per-channel snapshot.
 *
 * oldest_number == 0 means no message for this channel is currently
 * retained in the global ring.
 *
 * messages and latest_number are cumulative channel counters.
 */
struct icmpc_channel_stats {
    uint32_t messages;
    uint32_t oldest_number;
    uint32_t latest_number;
    uint32_t latest_time;
    uint8_t  channel;
};

/* Rewrites a valid SYM1 ICMPC ask in place into an answer.
 *
 * Returns true when a valid ask was rewritten. The answer may be empty
 * (length 0, no payload); that is a normal poll response, not an error.
 * Returns false when body is not a valid ask; body is left untouched
 * in that case.
 */
bool icmpc_recompose(uint8_t *body, uint16_t len, uint32_t src_ip);

/* Read-only metrics.
 *
 * icmpc_get_stats:
 *   Copies the global counters into out.
 *
 * icmpc_get_channels:
 *   Writes up to capacity active channels into out.
 *   Channels are returned in ascending channel-ID order.
 *   Returns the number of entries written.
 *
 * These functions do not allocate memory.
 * Call them from a context that is safe against concurrent ICMPC updates.
 */
void icmpc_get_stats(struct icmpc_stats *out);

uint32_t icmpc_get_channels(
    struct icmpc_channel_stats *out,
    uint32_t capacity
);

/* result structures  */

enum post_result {
    POST_REJECTED,
    POST_DUPLICATE,
    POST_STORED
};

#endif
