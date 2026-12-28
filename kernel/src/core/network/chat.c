#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <lib/mem.h>
#include <lib/random.h>
#include <core/version.h>
#include <core/klog.h>
#include <core/kprintf.h>
#include <core/dev/timer.h>
#include <core/network/chat.h>
#include <core/services/logger.h>

/* ICMP Chat
 *  Low-level RDP message piggy-bagged with ICMP echo bodies.
 * Numbers are big-endian, header layout:
 * - 0 magic[4]   | 4 version    | 5 kind     | 6 flags       | 7 channel    |
 * - 8 boot_id(4) | 12 number(4) | 16 time(4) | 20 post_id(2) | 22 length(2) |
 * - 24 nick[8]   | 32 text[224]
 */

/* codebase: 0.4.0 */

struct chat_msg {
    uint32_t number;                /* per channel, 0 = empty slot */
    uint32_t time;                  /* uptime seconds */
    uint32_t src_ip;
    uint16_t post_id, len;
    uint8_t  channel;
    char     nick[CHAT_NICK_LEN];
    char     text[CHAT_TEXT_MAX];
};

static struct chat_msg ring[CHAT_RING];
static uint32_t ring_next;
static uint32_t counter[256];
static uint32_t boot_id;

static uint32_t get16(const uint8_t *p) { return ((uint32_t)p[0] << 8) | p[1]; }
static uint32_t get32(const uint8_t *p) { return (get16(p) << 16) | get16(p + 2); }
static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { put16(p, v >> 16); put16(p + 2, v); }
static char printable(uint8_t c) { return (c >= 0x20 && c <= 0x7E) ? (char)c : '?'; }

/* store a posted line, unless it is a retry we already have */
static void post(const uint8_t *b, uint32_t src_ip) {
    uint32_t len = get16(b + 22);
    if (len == 0 || len > CHAT_TEXT_MAX || b[6] != 0) return;
    uint16_t post_id = (uint16_t)get16(b + 20);

    for (uint32_t i = 0; i < CHAT_RING; i++)
        if (ring[i].number && ring[i].src_ip == src_ip && ring[i].post_id == post_id) {
            log_write("chat.h: retry ignored, post_id=%u\n", (unsigned)post_id);
            return;
        }

    struct chat_msg *m = &ring[ring_next];
    ring_next = (ring_next + 1) % CHAT_RING;
    *m = (struct chat_msg){
        .number = ++counter[b[7]], .time = (uint32_t)(timer_ticks() / 1000),
        .src_ip = src_ip, .post_id = post_id, .len = (uint16_t)len, .channel = b[7],
    };
    for (uint32_t i = 0; i < CHAT_NICK_LEN && b[24 + i]; i++) m->nick[i] = printable(b[24 + i]);
    for (uint32_t i = 0; i < len; i++) m->text[i] = printable(b[32 + i]);

    /* the stored fields are not NUL-terminated, so copy before printing */
    char nick[CHAT_NICK_LEN + 1] = {0};
    char text[CHAT_TEXT_MAX + 1] = {0};
    memcpy(nick, m->nick, CHAT_NICK_LEN);
    memcpy(text, m->text, len);
    if (SYM_SHOW_CHAT) { kprintf("<#%u:%u:%s> %s\n", (unsigned)m->channel, (unsigned)m->number, nick, text); }
    log_write("chat.h: post(id=%u, len=%u, ip=%u.%u.%u.%u)\n",
              (unsigned)post_id, (unsigned)len,
              (unsigned)(src_ip >> 24), (unsigned)((src_ip >> 16) & 0xFF),
              (unsigned)((src_ip >> 8) & 0xFF), (unsigned)(src_ip & 0xFF));
}

bool icmp_recompose(uint8_t *b, uint16_t len, uint32_t src_ip) {
    if (len != CHAT_BODY_LEN || b[0] != 'S' || b[1] != 'Y' || b[2] != 'M' || b[3] != '1' ||
        b[4] != CHAT_VERSION || b[5] != CHAT_ASK) return false;

    while (!boot_id) boot_id = (uint32_t)rnd32_next();
    if (get32(b + 8) != boot_id) { log_write("chat.h: join(channel=%u)\n", (unsigned)b[7]); }
    post(b, src_ip);

    uint8_t channel = b[7];
    uint32_t after = (get32(b + 8) == boot_id) ? get32(b + 12) : 0;
    if (after > counter[channel]) after = 0;

    /* oldest line newer than what the client has */
    const struct chat_msg *best = NULL;
    uint32_t newer = 0;
    for (uint32_t i = 0; i < CHAT_RING; i++) {
        const struct chat_msg *m = &ring[i];
        if (!m->number || m->channel != channel || m->number <= after) continue;
        newer++;
        if (!best || m->number < best->number) best = m;
    }

    memset(b + 5, 0, CHAT_BODY_LEN - 5);
    b[5] = CHAT_ANSWER;
    b[6] = newer > 1 ? CHAT_FLAG_MORE : 0;
    b[7] = channel;
    put32(b + 8, boot_id);
    put32(b + 12, best ? best->number : after);
    if (!best) return false;
    put32(b + 16, best->time);
    put16(b + 20, best->post_id);
    put16(b + 22, best->len);
    memcpy(b + 24, best->nick, CHAT_NICK_LEN);
    memcpy(b + 32, best->text, best->len);
    return true;
}
