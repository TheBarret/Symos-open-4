#include <stdbool.h>
#include <stdint.h>
#include <lib/mem.h>
#include <core/version.h>
#include <core/kprintf.h>
#include <core/dev/timer.h>

#include <core/services/logger.h>

#include <core/network/arp.h>
#include <core/network/e1000e.h>
#include <core/network/net.h>

/* tiny arp parser and dispatcher with a discrete cache */
/* codebase: 0.4.0 */

static struct arp_entry g_cache[ARP_CACHE_SIZE];
static uint64_t g_arp_requests = 0;
static uint64_t g_arp_replies = 0;

void arp_cache_put(uint32_t ip, const uint8_t *mac) {
    /* Refresh existing entry if present. */
    for (int i = 0; i < ARP_CACHE_SIZE; i++) {
        if (g_cache[i].valid && g_cache[i].ip == ip) {
            memcpy(g_cache[i].mac, mac, 6);
            g_cache[i].expires_ms = uptime_ms() + ARP_ENTRY_TTL_MS;
            return;
        }
    }
    /* New entry: find a free slot, or evict the oldest. */
    int slot = -1;
    uint64_t oldest = UINT64_MAX;
    for (int i = 0; i < ARP_CACHE_SIZE; i++) {
        if (!g_cache[i].valid) { slot = i; break; }
        if (g_cache[i].expires_ms < oldest) {
            oldest = g_cache[i].expires_ms;
            slot = i;
        }
    }
    g_cache[slot].ip         = ip;
    memcpy(g_cache[slot].mac, mac, 6);
    g_cache[slot].expires_ms = uptime_ms() + ARP_ENTRY_TTL_MS;
    g_cache[slot].valid      = true;
}

const uint8_t *arp_lookup(uint32_t ip) {
    uint64_t now = uptime_ms();
    for (int i = 0; i < ARP_CACHE_SIZE; i++) {
        if (g_cache[i].valid && g_cache[i].ip == ip) {
            if (now > g_cache[i].expires_ms) {
                g_cache[i].valid = false;
                return 0;
            }
            return g_cache[i].mac;
        }
    }
    return 0;
}

/* Read big-endian 16/32 from unaligned bytes. */
static inline uint16_t be16(const uint8_t *p) {
    return (uint16_t)((p[0] << 8) | p[1]);
}
static inline uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}
static inline void put_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v;
}
static inline void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}

bool arp_handle(const uint8_t *p, uint16_t len) {

    if (len < 28) {
        log_write("arp.h: dropped malformed request\n");
        return false;
    }

    uint16_t htype = be16(p + 0);
    uint16_t ptype = be16(p + 2);
    uint8_t  hlen  = p[4];
    uint8_t  plen  = p[5];
    uint16_t op    = be16(p + 6);
    if (htype != 1 || ptype != 0x0800 || hlen != 6 || plen != 4) {
        log_write("arp.h: dropped malformed request\n");
        return false;
    }

    const uint8_t *sender_mac = p + 8;
    uint32_t       sender_ip  = be32(p + 14);
    uint32_t       target_ip  = be32(p + 24);

    extern uint32_t net_our_ip(void);
    uint32_t our_ip = net_our_ip();
    extern const uint8_t *net_our_mac(void);
    const uint8_t *our_mac = net_our_mac();
    //log_write("arp.h: receiving from %lu\n", (unsigned long)sender_ip);

    if (op == ARP_OP_REQUEST && target_ip == our_ip) {
        /* Reply: Ethernet + ARP reply. */
        uint8_t frame[60];
        memset(frame, 0xFF, 6);
        memcpy(frame, sender_mac, 6);       /* dst = requester */
        memcpy(frame + 6, our_mac, 6);       /* src = us */
        frame[12] = 0x08; frame[13] = 0x06;

        uint8_t *a = frame + 14;
        put_be16(a + 0, 1);                  /* htype */
        put_be16(a + 2, 0x0800);             /* ptype */
        a[4] = 6; a[5] = 4;                  /* hlen, plen */
        put_be16(a + 6, ARP_OP_REPLY);
        memcpy(a + 8, our_mac, 6);           /* sha = us */
        put_be32(a + 14, our_ip);            /* spa = us */
        memcpy(a + 18, sender_mac, 6);       /* tha = requester */
        put_be32(a + 24, sender_ip);         /* tpa = requester */

        net_send(frame, sizeof frame);      /* need a global NIC handle */
        g_arp_requests++;
        log_write("arp.h: ARP_OP_REQUEST of %u bytes\n", (unsigned)len);
        return true;
    }

    if (op == ARP_OP_REPLY) {
        arp_cache_put(sender_ip, sender_mac);
        g_arp_replies++;
        log_write("arp.h: ARP_OP_REPLY of %u bytes\n", (unsigned)len);
        return true;
    }
    log_write("arp.h: %u bytes dropped\n", (unsigned)len);
    return false;
}

/* diagnostics */

uint64_t arp_get_requests_total(void) { return g_arp_requests; }
uint64_t arp_get_replies_total(void) { return g_arp_replies; }

void arp_cache_dump(void) {
    for (int i = 0; i < ARP_CACHE_SIZE; i++) {
        if (g_cache[i].valid) {
            kprintf("arp.h: %u.%u.%u.%u -> %02x:%02x:%02x:%02x:%02x:%02x ttl=%llu\n",
                 (unsigned)(g_cache[i].ip >> 24),
                 (unsigned)(g_cache[i].ip >> 16) & 0xFF,
                 (unsigned)(g_cache[i].ip >> 8) & 0xFF,
                 (unsigned)(g_cache[i].ip & 0xFF),
                 g_cache[i].mac[0], g_cache[i].mac[1], g_cache[i].mac[2],
                 g_cache[i].mac[3], g_cache[i].mac[4], g_cache[i].mac[5],
                 (unsigned long long)g_cache[i].expires_ms);
        }
    }
}
