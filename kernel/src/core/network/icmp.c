#include <stdbool.h>
#include <stdint.h>
#include <lib/mem.h>

#include <core/version.h>
#include <core/services/logger.h>

#include <core/network/icmp.h>
#include <core/network/icmpc.h>
#include <core/network/ipv4.h>

/* codebase: 0.4.0 */

static uint64_t g_icmp_requests     = 0;
static uint64_t g_icmp_replies_sent = 0;
static uint64_t g_icmp_dropped      = 0;
static uint64_t g_icmp_special      = 0;

static inline uint16_t be16(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]); }
static inline void put_be16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }

bool icmp_handle(const uint8_t *p, uint16_t len, uint32_t src_ip, uint32_t dst_ip, const uint8_t *src_mac) {
    (void)dst_ip; (void)src_mac;

    if (len < ICMP_HDR_LEN) { g_icmp_dropped++; return false; }
    /* ICMP checksum covers the whole message (header + data). */
    if (ipv4_checksum(p, len) != 0u) { g_icmp_dropped++; return false; }

    uint8_t type = p[0];
    uint8_t code = p[1];
    if (code != 0u) { g_icmp_dropped++; return false; }

    if (type == ICMP_TYPE_ECHO_REQUEST) {
        g_icmp_requests++;

        /* Build the reply: copy header + data, flip type to 0,
         * recompute checksum. */
        uint8_t reply[NET_MTU];
        if (len > NET_MTU) { g_icmp_dropped++; return false; }
        memcpy(reply, p, len);
        reply[0] = ICMP_TYPE_ECHO_REPLY;
        reply[1] = 0u;

        /* ICMP chat: recompose & forward , patch note: p object stays const */
        bool detected = icmpc_recompose(reply + ICMP_HDR_LEN, (uint16_t)(len - ICMP_HDR_LEN), src_ip);

        /* checksum placeholder */
        put_be16(reply + 2, 0u);
        uint16_t csum = ipv4_checksum(reply, len);
        put_be16(reply + 2, csum);

        bool ok = ipv4_send(src_ip, IPV4_PROTO_ICMP, reply, len);
        if (ok) g_icmp_replies_sent++;

        if (detected) {
            g_icmp_special++;
            log_write("icmp.h: %lu/%lu frames processed\n",
                (unsigned long)g_icmp_replies_sent,
                (unsigned long)g_icmp_special);
        }
        return ok;
    }

    if (type == ICMP_TYPE_ECHO_REPLY) {
        /* current kernel never sends requests, any replies are unsolicited */
        g_icmp_dropped++;
        return false;
    }

    /* Any other ICMP type (dest unreachable, time exceeded, redirect,
     * etc.): drop. We don't generate these and don't parse them. */
    g_icmp_dropped++;
    return false;
}

uint64_t icmp_get_requests(void)     { return g_icmp_requests; }
uint64_t icmp_get_replies_sent(void) { return g_icmp_replies_sent; }
uint64_t icmp_get_dropped(void)      { return g_icmp_dropped; }
