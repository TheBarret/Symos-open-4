#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <lib/mem.h>
#include <lib/random.h>

#include <core/version.h>
#include <core/klog.h>
#include <core/kprintf.h>
#include <core/dev/timer.h>
#include <core/network/icmpc.h>
#include <core/services/logger.h>

/* ICMPC
 * Low-level reliable message exchange piggybacked on ICMP echo bodies.
 *
 * Internal message identity:
 *   source IP + channel + nickname + post ID
 *
 * The sender's boot ID is carried on the wire and stored for diagnostics,
 * but it is deliberately NOT part of message identity:
 * on the wire it is the receiver's boot ID as last seen by the sender,
 * and it can be 0 before the first reply arrives.
 *
 * Channel numbering:
 *   Each channel has its own monotonically increasing message number.
 *
 * History:
 *   One global fixed-size ring shared by all channels, with a per-channel
 *   occupancy cap so one busy channel cannot evict every quiet channel.
 */

/* codebase: 0.4.0 */

struct icmp_context {
    uint32_t number;                /* per-channel message number; 0 = empty */
    uint32_t time;                  /* uptime seconds */
    uint32_t src_ip;
    uint32_t sender_boot_id;        /* diagnostic only; not identity */
    uint16_t post_id;
    uint16_t len;
    uint8_t  channel;
    uint8_t  name[MSG_NICK_LEN];    /* raw bytes; NOT NUL-terminated */
    uint8_t  payload[MSG_TEXT_MAX]; /* raw bytes; len valid, NOT NUL-terminated */
};

/* Track the last stale cursor reported per (src_ip, channel) so a client
 * that keeps polling from the same behind-the-ring cursor counts as one
 * gap, not one per request. Approximate (fixed-size, LRU-ish); adequate
 * for a metric. */
struct gap_mark {
    uint32_t src_ip;
    uint8_t  channel;
    uint32_t last_reported_cursor;
    bool     valid;
};


static struct icmp_context ring[MSG_RING];
static uint32_t ring_next;
static uint32_t counter[MSG_BUFFER];
static uint32_t latest_time[MSG_BUFFER];
static struct gap_mark gap_marks[GAP_MARKS];
static uint32_t gap_mark_next;
static uint32_t boot_id;
static struct icmpc_stats stats;



/* Encoding helpers */


static uint32_t get16(const uint8_t *p) {
    return ((uint32_t)p[0] << 8) | p[1];
}

static uint32_t get32(const uint8_t *p) {
    return (get16(p) << 16) | get16(p + 2);
}

static void put16(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put32(uint8_t *p, uint32_t v) {
    put16(p, v >> 16);
    put16(p + 2, v);
}

/* Sanitize a byte for printing. Storage keeps raw bytes; only the
 * human-facing paths go through this. */
static char printable(uint8_t c) {
    return (c >= 0x20 && c <= 0x7E) ? (char)c : '?';
}



/* Ring occupancy */


static uint32_t count_channel(uint8_t channel) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < MSG_RING; i++) {
        if (ring[i].number && ring[i].channel == channel) n++;
    }
    return n;
}

/* Advance ring_next to a slot whose channel is under the per-channel cap
 * (or an empty slot). If every channel is at cap, fall back to the slot
 * we walked to so a post still lands somewhere; the caller's channel is
 * about to be written, and the evicted victim is the oldest-walked one. */
static uint32_t reserve_slot(void) {
    for (uint32_t tries = 0; tries < MSG_RING; tries++) {
        struct icmp_context *m = &ring[ring_next];
        if (!m->number || count_channel(m->channel) < MSG_RING_PER_CHANNEL_MAX) {
            return ring_next;
        }
        ring_next = (ring_next + 1u) % MSG_RING;
    }
    return ring_next;
}



/* Message storage */


/* Two messages are the same logical post when they share source IP,
 * channel, nickname bytes and post ID. */
static bool same_identity(const struct icmp_context *m,
                          uint32_t src_ip,
                          uint8_t channel,
                          const uint8_t *nick,
                          uint16_t post_id) {
    return m->src_ip == src_ip &&
           m->channel == channel &&
           m->post_id == post_id &&
           memcmp(m->name, nick, MSG_NICK_LEN) == 0;
}

/* clean console log */
static void print_chat(const struct icmp_context *m, const char *name, const char *payload) {
    char nick[MSG_NICK_LEN + 1u] = {0};
    for (uint32_t i = 0; i < MSG_NICK_LEN; i++) {
        if (m->name[i] == 0) {
            break;
        }
        nick[i] = name[i];
    }
    kprintf(
        "<#%u:%u:%s> %s\n",
        (unsigned)m->channel,
        (unsigned)m->number,
        nick,
        payload
    );
}

/* Store a posted line unless it is a retry already in the ring.
 *
 * A post is identified by:
 *   source IP + channel + nickname + post ID
 *
 * The channel sequence number is not allowed to wrap because zero is
 * reserved as the empty-ring-slot marker.
 */
static enum post_result post(const uint8_t *b, uint32_t src_ip) {
    uint32_t len = get16(b + 22);
    uint8_t channel = b[7];

    uint32_t sender_boot_id = get32(b + 8);
    uint16_t post_id = (uint16_t)get16(b + 20);

    const uint8_t *nick = b + 24;

    bool l_isnul    = (len == 0u);
    bool l_islarge  = (len > MSG_TEXT_MAX);
    bool l_hasflag  = (b[6] != 0u);
    if (l_isnul || l_islarge || l_hasflag) {
        stats.rejected++;
        return POST_REJECTED;
    }

    /* Detect retries before allocating a new channel number. */
    for (uint32_t i = 0; i < MSG_RING; i++) {
        const struct icmp_context *m = &ring[i];
        if (!m->number) continue;
        if (same_identity(m, src_ip, channel, nick, post_id)) {
            stats.duplicates++;
            log_write("icmpc.c: retry ignored, post_id=%u (duplicate)\n",
                      (unsigned)post_id);
            return POST_DUPLICATE;
        }
    }

    /* Zero is reserved for empty ring slots. Never wrap the counter. */
    if (counter[channel] == UINT32_MAX) {
        stats.rejected++;
        log_write("icmpc.c: channel sequence exhausted, channel=%u (rejected)\n",
                  (unsigned)channel);
        return POST_REJECTED;
    }

    uint32_t number = counter[channel] + 1u;
    uint32_t now = (uint32_t)(timer_ticks() / 1000u);

    uint32_t slot = reserve_slot();
    struct icmp_context *m = &ring[slot];
    ring_next = (slot + 1u) % MSG_RING;

    *m = (struct icmp_context) {
        .number = number,
        .time = now,
        .src_ip = src_ip,
        .sender_boot_id = sender_boot_id,
        .post_id = post_id,
        .len = (uint16_t)len,
        .channel = channel
    };

    /* Store raw bytes. Name and payload are fixed-size, not NUL-terminated;
     * printing paths sanitize via printable(). */
    for (uint32_t i = 0; i < MSG_NICK_LEN; i++) {
        m->name[i] = b[24u + i];
    }
    for (uint32_t i = 0; i < len; i++) {
        m->payload[i] = b[32u + i];
    }

    counter[channel] = number;
    latest_time[channel] = now;

    stats.accepted++;

    /* Sanitized copies for printing. */
    char name[MSG_NICK_LEN + 1u] = {0};
    char payload[MSG_TEXT_MAX + 1u] = {0};

    for (uint32_t i = 0; i < MSG_NICK_LEN; i++) {
        name[i] = printable(m->name[i]);
    }
    for (uint32_t i = 0; i < len; i++) {
        payload[i] = printable(m->payload[i]);
    }

    if (SYM_SHOW_CHAT) { print_chat(m, name, payload); }

    log_write(
        "icmpc.c: post(id=%u, len=%u, ip=%u.%u.%u.%u)\n",
        (unsigned)post_id,
        (unsigned)len,
        (unsigned)(src_ip >> 24),
        (unsigned)((src_ip >> 16) & 0xFFu),
        (unsigned)((src_ip >> 8) & 0xFFu),
        (unsigned)(src_ip & 0xFFu)
    );

    return POST_STORED;
}



/* History lookup */


/* Find the oldest retained message for a channel. */
static uint32_t oldest_channel_number(uint8_t channel) {
    uint32_t oldest = 0;
    for (uint32_t i = 0; i < MSG_RING; i++) {
        const struct icmp_context *m = &ring[i];
        if (!m->number || m->channel != channel) continue;
        if (!oldest || m->number < oldest) {
            oldest = m->number;
        }
    }
    return oldest;
}

/* Gap-marker lookup / insert. */
static struct gap_mark *find_gap_mark(uint32_t src_ip, uint8_t channel) {
    for (uint32_t i = 0; i < GAP_MARKS; i++) {
        struct gap_mark *gm = &gap_marks[i];
        if (gm->valid && gm->src_ip == src_ip && gm->channel == channel) {
            return gm;
        }
    }
    return NULL;
}

static void record_gap(uint32_t src_ip, uint8_t channel, uint32_t cursor) {
    struct gap_mark *gm = find_gap_mark(src_ip, channel);
    if (!gm) {
        gm = &gap_marks[gap_mark_next];
        gap_mark_next = (gap_mark_next + 1u) % GAP_MARKS;
        gm->valid = true;
        gm->src_ip = src_ip;
        gm->channel = channel;
        gm->last_reported_cursor = cursor;
        stats.history_gaps++;
        return;
    }
    if (gm->last_reported_cursor != cursor) {
        gm->last_reported_cursor = cursor;
        stats.history_gaps++;
    }
}



/* Packet classification */


/* Pure classifier: is this a well-formed SYM1 ICMPC ask? */
static bool is_icmpc_ask(const uint8_t *b, uint16_t len) {
    return b &&
           len == MSG_BODY_LEN &&
           b[0] == 'S' && b[1] == 'Y' && b[2] == 'M' && b[3] == '1' &&
           b[4] == MSG_VERSION && b[5] == MSG_ASK;
}



/* ICMPC packet processing */


bool icmpc_recompose(uint8_t *b, uint16_t len, uint32_t src_ip) {
    if (!is_icmpc_ask(b, len)) {
        return false;
    }

    stats.requests++;
    while (!boot_id) { boot_id = (uint32_t)rnd32_next(); }

    uint8_t channel = b[7];

    uint32_t sender_boot_id = get32(b + 8);
    uint32_t ctx_after = (sender_boot_id == boot_id)
                       ? get32(b + 12)
                       : 0u;

    /* Store the incoming post, if it is new and valid. */
    (void)post(b, src_ip);

    /* A client cursor beyond the current channel counter is invalid. */
    if (ctx_after > counter[channel]) { ctx_after = 0; }

    uint32_t oldest = oldest_channel_number(channel);

    /* A brand-new client asking from cursor 0 is not a gap. A client
     * whose cursor is still behind retained history is, but count it
     * once per distinct stale cursor. */
    if (oldest && ctx_after && ctx_after < oldest - 1u) {
        record_gap(src_ip, channel, ctx_after);
    }

    /* Find the oldest line newer than the client's cursor. */
    const struct icmp_context *ctx = NULL;
    uint32_t ctx_count = 0;

    for (uint32_t i = 0; i < MSG_RING; i++) {
        const struct icmp_context *m = &ring[i];
        if (!m->number ||
            m->channel != channel ||
            m->number <= ctx_after) {
            continue;
        }
        ctx_count++;
        if (!ctx || m->number < ctx->number) { ctx = m; }
    }

    /* Rebuild the response body. */
    memset(b + 5, 0, MSG_BODY_LEN - 5u);

    b[5] = MSG_ANSWER;
    b[6] = (ctx_count > 1u) ? MSG_FLAG_MORE : 0u;
    b[7] = channel;

    put32(b + 8, boot_id);
    put32(b + 12, ctx ? ctx->number : ctx_after);

    /* No new data: emit an explicit empty answer. This is a normal
     * poll response, not a failure. */
    if (!ctx) {
        return true;
    }

    put32(b + 16, ctx->time);
    put16(b + 20, ctx->post_id);
    put16(b + 22, ctx->len);

    memcpy(b + 24, ctx->name, MSG_NICK_LEN);
    memcpy(b + 32, ctx->payload, ctx->len);

    stats.responses++;

    return true;
}



/* Read-only metrics API */


void icmpc_get_stats(struct icmpc_stats *out) {
    if (!out) return;
    *out = stats;
}


uint32_t icmpc_get_channels(struct icmpc_channel_stats *out, uint32_t capacity) {
    if (!out || !capacity) return 0;

    uint32_t written = 0;

    for (uint32_t channel = 0;
         channel < MSG_BUFFER && written < capacity;
         channel++) {

        if (!counter[channel]) continue;

        uint8_t channel_id = (uint8_t)channel;

        out[written] = (struct icmpc_channel_stats) {
            .messages = counter[channel],
            .oldest_number = oldest_channel_number(channel_id),
            .latest_number = counter[channel],
            .latest_time = latest_time[channel],
            .channel = channel_id
        };

        written++;
    }

    return written;
}
