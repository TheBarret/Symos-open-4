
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

/* ICMP Chat
 *
 * Low-level reliable message exchange piggybacked on ICMP echo bodies.
 *
 * Internal message identity:
 *   source IP + sender boot ID + post ID
 *
 * Channel numbering:
 *   Each channel has its own monotonically increasing message number.
 *
 * History:
 *   One global fixed-size ring shared by all channels.
 */

/* codebase: 0.4.0 */

struct icmp_context {
    uint32_t number;                /* per-channel message number; 0 = empty */
    uint32_t time;                  /* uptime seconds */
    uint32_t src_ip;
    uint32_t sender_boot_id;
    uint16_t post_id;
    uint16_t len;
    uint8_t  channel;
    char     name[MSG_NICK_LEN];
    char     payload[MSG_TEXT_MAX];
};

enum post_result {
    POST_REJECTED,
    POST_DUPLICATE,
    POST_STORED
};

static struct icmp_context ring[MSG_RING];
static uint32_t ring_next;

static uint32_t counter[MSG_BUFFER];
static uint32_t latest_time[MSG_BUFFER];

static uint32_t boot_id;

static struct chat_stats stats;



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

static char printable(uint8_t c) {
    return (c >= 0x20 && c <= 0x7E) ? (char)c : '?';
}



/* Message storage */


/* Store a posted line unless it is a retry already in the ring.
 *
 * A post is identified by:
 *   source IP + sender boot ID + post ID
 *
 * The channel sequence number is not allowed to wrap because zero is
 * reserved as the empty-ring-slot marker.
 */
static enum post_result post(const uint8_t *b, uint32_t src_ip) {
    uint32_t len = get16(b + 22);
    uint8_t channel = b[7];

    uint32_t sender_boot_id = get32(b + 8);
    uint16_t post_id = (uint16_t)get16(b + 20);

    if (len == 0u || len > MSG_TEXT_MAX || b[6] != 0u) {
        stats.rejected++;
        return POST_REJECTED;
    }

    /* Detect retries before allocating a new channel number. */
    for (uint32_t i = 0; i < MSG_RING; i++) {
        const struct icmp_context *m = &ring[i];

        if (!m->number) continue;

        if (m->src_ip == src_ip &&
            m->sender_boot_id == sender_boot_id &&
            m->post_id == post_id) {
            stats.duplicates++;

            log_write("chat.h: retry ignored, post_id=%u\n",(unsigned)post_id);

            return POST_DUPLICATE;
        }
    }

    /* Zero is reserved for empty ring slots. Never wrap the counter. */
    if (counter[channel] == UINT32_MAX) {
        stats.rejected++;

        log_write("chat.h: channel sequence exhausted, channel=%u\n",(unsigned)channel);

        return POST_REJECTED;
    }

    uint32_t number = counter[channel] + 1u;
    uint32_t now = (uint32_t)(timer_ticks() / 1000u);

    struct icmp_context *m = &ring[ring_next];

    ring_next = (ring_next + 1u) % MSG_RING;

    *m = (struct icmp_context) {
        .number = number,
        .time = now,
        .src_ip = src_ip,
        .sender_boot_id = sender_boot_id,
        .post_id = post_id,
        .len = (uint16_t)len,
        .channel = channel
    };

    for (uint32_t i = 0; i < MSG_NICK_LEN && b[24u + i]; i++) {
        m->name[i] = printable(b[24u + i]);
    }

    for (uint32_t i = 0; i < len; i++) {
        m->payload[i] = printable(b[32u + i]);
    }

    counter[channel] = number;
    latest_time[channel] = now;

    stats.accepted++;

    /* The stored fields are not NUL-terminated, so copy before printing. */
    char name[MSG_NICK_LEN + 1u] = {0};
    char payload[MSG_TEXT_MAX + 1u] = {0};

    memcpy(name, m->name, MSG_NICK_LEN);
    memcpy(payload, m->payload, len);

    /* Loggers. */
    if (SYM_SHOW_CHAT) {
        kprintf(
            "<#%u:%u:%s> %s\n",
            (unsigned)m->channel,
            (unsigned)m->number,
            name,
            payload
        );
    }

    log_write(
        "chat.h: post(id=%u, len=%u, ip=%u.%u.%u.%u)\n",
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
        if (!oldest || m->number < oldest) {oldest = m->number;
        }
    }
    return oldest;
}

/* Chat packet processing */

bool icmp_recompose(uint8_t *b, uint16_t len, uint32_t src_ip) {
    if (!b || len != MSG_BODY_LEN ||
        b[0] != 'S' ||
        b[1] != 'Y' ||
        b[2] != 'M' ||
        b[3] != '1' ||
        b[4] != MSG_VERSION ||
        b[5] != MSG_ASK) {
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

    /* Detect when the client's cursor predates retained history. */
    if (oldest && ctx_after < oldest - 1u) { stats.history_gaps++; }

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

    /* rebuild the response body. */
    memset(b + 5, 0, MSG_BODY_LEN - 5u);

    b[5] = MSG_ANSWER;
    b[6] = (ctx_count > 1u) ? MSG_FLAG_MORE : 0u;
    b[7] = channel;

    put32(b + 8, boot_id);
    put32(b + 12, ctx ? ctx->number : ctx_after);

    if (!ctx) { return false; }

    put32(b + 16, ctx->time);
    put16(b + 20, ctx->post_id);
    put16(b + 22, ctx->len);

    memcpy(b + 24, ctx->name, MSG_NICK_LEN);
    memcpy(b + 32, ctx->payload, ctx->len);

    stats.responses++;

    return true;
}



/* Read-only metrics API */


void chat_get_stats(struct chat_stats *out) {
    if (!out) return;
    *out = stats;
}


uint32_t chat_get_channels(struct chat_channel_stats *out, uint32_t capacity) {
    if (!out || !capacity) return 0;

    uint32_t written = 0;

    for (uint32_t channel = 0;
         channel < MSG_BUFFER && written < capacity;
         channel++) {

        if (!counter[channel]) continue;

        uint8_t channel_id = (uint8_t)channel;

        out[written] = (struct chat_channel_stats) {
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
