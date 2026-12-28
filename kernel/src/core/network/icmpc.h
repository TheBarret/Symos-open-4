
#ifndef CORE_NETWORK_CHAT_H
#define CORE_NETWORK_CHAT_H

#include <stdint.h>
#include <stdbool.h>

/* ICMP Chat
 * Low-level reliable message exchange piggybacked on ICMP echo bodies.
 *
 * Numbers are big-endian, header layout:
 * - 0 magic[4]   | 4 version     | 5 kind      | 6 flags       | 7 channel
 * - 8 boot_id(4) | 12 number(4)  | 16 time(4)  | 20 post_id(2) | 22 length(2)
 * - 24 nick[8]   | 32 text[224]
 */

/* codebase: 0.4.0 */

#define MSG_BUFFER     256u
#define MSG_RING       64u
#define MSG_VERSION    1u
#define MSG_ASK        1u
#define MSG_ANSWER     2u
#define MSG_FLAG_MORE  0x02u

#define MSG_BODY_LEN   256u
#define MSG_TEXT_MAX   224u
#define MSG_NICK_LEN   8u

/* Global chat metrics.
 *
 * All counters are cumulative since initialization.
 * history_gaps counts requests whose requested cursor predates
 * the oldest message still retained for that channel.
 */
struct chat_stats {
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
struct chat_channel_stats {
    uint32_t messages;
    uint32_t oldest_number;
    uint32_t latest_number;
    uint32_t latest_time;
    uint8_t  channel;
};

/* Rewrites a valid SYM1 chat body in place.
 * Returns true when a response message was populated.
 * Returns false when the packet is not a valid chat request or
 * when no response message is available.
 */
bool icmp_recompose(uint8_t *body, uint16_t len, uint32_t src_ip);

/* Read-only metrics.
 *
 * chat_get_stats:
 *   Copies the global counters into out.
 *
 * chat_get_channels:
 *   Writes up to capacity active channels into out.
 *   Channels are returned in ascending channel-ID order.
 *   Returns the number of entries written.
 *
 * These functions do not allocate memory.
 * Call them from a context that is safe against concurrent chat updates.
 */
void chat_get_stats(struct chat_stats *out);

uint32_t chat_get_channels(
    struct chat_channel_stats *out,
    uint32_t capacity
);

#endif
