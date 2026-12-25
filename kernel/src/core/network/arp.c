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

/* ARP parser, validator, and dispatcher with a bounded cache */
/* codebase: 0.4.0 */

static struct arp_entry g_cache[ARP_CACHE_SIZE];
static uint64_t g_arp_requests   = 0;
static uint64_t g_arp_replies    = 0;
static uint64_t g_arp_dropped    = 0;
static uint64_t g_arp_probes     = 0;
static uint64_t g_arp_gratuitous = 0;

/* Rate-limit TX-failure logging so a dead NIC doesn't flood the log. */
static uint32_t g_reply_tx_fail_logged = 0;
#define ARP_TX_FAIL_LOG_LIMIT 4u

/* Read/write big-endian 16/32 from potentially unaligned buffers. */
static inline uint16_t be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}

static inline void put_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static inline void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static bool mac_is_zero(const uint8_t *mac) {
    return (mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]) == 0;
}

static bool mac_is_broadcast(const uint8_t *mac) {
    return (mac[0] & mac[1] & mac[2] & mac[3] & mac[4] & mac[5]) == 0xFF;
}

static bool mac_is_multicast(const uint8_t *mac) {
    return (mac[0] & 0x01u) != 0;
}

static bool mac_is_valid_unicast(const uint8_t *mac) {
    if (!mac) return false;
    if (mac_is_zero(mac) || mac_is_broadcast(mac) || mac_is_multicast(mac)) {
        return false;
    }
    return true;
}

/* Reject 0.0.0.0/8 ("this network"), loopback, multicast, reserved, and
 * broadcast. Anything else is a plausible unicast peer. */
static bool ip_is_unicast_ipv4(uint32_t ip) {
    uint8_t first = (uint8_t)(ip >> 24);
    if (ip == 0u || ip == 0xFFFFFFFFu) return false;
    if (first == 0u)   return false;   /* 0.0.0.0/8   */
    if (first == 127u) return false;   /* loopback    */
    if (first >= 224u) return false;   /* multicast / reserved / bcast */
    return true;
}

/* Slot selection: existing entry, else free, else expired, else oldest
 * expiry. The previous version's "oldest" tracking was broken because the
 * invalid-slot branch clobbered oldest_exp. */
static int arp_cache_find_slot(uint32_t ip, uint64_t now) {
    int free_slot    = -1;
    int expired_slot = -1;
    int oldest_slot  = 0;
    uint64_t oldest_exp = UINT64_MAX;

    for (int i = 0; i < ARP_CACHE_SIZE; i++) {
        if (g_cache[i].valid && g_cache[i].ip == ip) {
            return i;
        }
        if (!g_cache[i].valid) {
            if (free_slot < 0) free_slot = i;
            continue;
        }
        if (now >= g_cache[i].expires_ms && expired_slot < 0) {
            expired_slot = i;
        }
        if (g_cache[i].expires_ms < oldest_exp) {
            oldest_exp  = g_cache[i].expires_ms;
            oldest_slot = i;
        }
    }

    if (free_slot    >= 0) return free_slot;
    if (expired_slot >= 0) return expired_slot;
    return oldest_slot;
}

static void arp_cache_prune_expired(uint64_t now) {
    for (int i = 0; i < ARP_CACHE_SIZE; i++) {
        if (g_cache[i].valid && now >= g_cache[i].expires_ms) {
            g_cache[i].valid = false;
        }
    }
}

void arp_cache_put(uint32_t ip, const uint8_t *mac) {
    if (ARP_CACHE_SIZE <= 0) return;
    if (!ip_is_unicast_ipv4(ip) || !mac_is_valid_unicast(mac)) {
        g_arp_dropped++;
        return;
    }

    uint64_t now = uptime_ms();
    int slot = arp_cache_find_slot(ip, now);
    if (slot < 0) return;

    g_cache[slot].ip = ip;
    memcpy(g_cache[slot].mac, mac, 6);
    g_cache[slot].expires_ms = now + ARP_ENTRY_TTL_MS;
    g_cache[slot].valid = true;
}

const uint8_t *arp_lookup(uint32_t ip) {
    if (!ip_is_unicast_ipv4(ip)) return 0;

    uint64_t now = uptime_ms();
    for (int i = 0; i < ARP_CACHE_SIZE; i++) {
        if (g_cache[i].valid && g_cache[i].ip == ip) {
            if (now >= g_cache[i].expires_ms) {
                g_cache[i].valid = false;
                return 0;
            }
            return g_cache[i].mac;
        }
    }
    return 0;
}

/* Build and send an ARP reply. This is the ONLY place that constructs a
 * full Ethernet frame for ARP; net_send_reply() owns the destination MAC
 * (the peer's), EtherType, and minimum-frame padding. */
static bool arp_send_reply(const uint8_t *our_mac, uint32_t our_ip,
                           const uint8_t *peer_mac, uint32_t peer_ip) {
    uint8_t payload[ARP_IPV4_HDR_LEN];
    memset(payload, 0, sizeof payload);

    put_be16(payload + 0, 1u);            /* htype: Ethernet */
    put_be16(payload + 2, 0x0800u);       /* ptype: IPv4     */
    payload[4] = 6u;                      /* hlen            */
    payload[5] = 4u;                      /* plen            */
    put_be16(payload + 6, ARP_OP_REPLY);
    memcpy(payload + 8, our_mac, 6);
    put_be32(payload + 14, our_ip);
    memcpy(payload + 18, peer_mac, 6);
    put_be32(payload + 24, peer_ip);

    bool tx_send = net_send_reply(peer_mac, 0x0806u,
                                  payload, (uint16_t)sizeof payload);

    if (!tx_send) {
        if (g_reply_tx_fail_logged < ARP_TX_FAIL_LOG_LIMIT) {
            log_write("arp.h: net_send_reply() failed\n");
            g_reply_tx_fail_logged++;
        }
    }
    return tx_send;
}

/* Refresh an existing cache entry from a gratuitous ARP; never create. */
static void arp_refresh_if_present(uint32_t ip, const uint8_t *mac) {
    if (arp_lookup(ip)) {
        arp_cache_put(ip, mac);
    }
}

bool arp_handle(const uint8_t *p, uint16_t len) {
    if (!p || len < ARP_IPV4_HDR_LEN) {
        g_arp_dropped++;
        log_write("arp.h: dropped short frame (%u)\n", (unsigned)len);
        return false;
    }

    uint16_t htype = be16(p + 0);
    uint16_t ptype = be16(p + 2);
    uint8_t  hlen  = p[4];
    uint8_t  plen  = p[5];
    uint16_t op    = be16(p + 6);

    if (htype != 1u || ptype != 0x0800u || hlen != 6u || plen != 4u) {
        g_arp_dropped++;
        log_write("arp.h: dropped unsupported ARP format\n");
        return false;
    }

    const uint8_t *sender_mac = p + 8;
    uint32_t       sender_ip  = be32(p + 14);
    uint32_t       target_ip  = be32(p + 24);

    uint32_t       our_ip  = net_our_ip();
    const uint8_t *our_mac = net_our_mac();

    arp_cache_prune_expired(uptime_ms());

    /* RFC 5227 ARP Probe: sender_ip == 0.0.0.0. Do not cache.
     * If the probe is for our IP, reply so the prober knows it's taken. */
    if (sender_ip == 0u) {
        g_arp_probes++;
        if (target_ip == our_ip && our_ip != 0u &&
            mac_is_valid_unicast(our_mac)) {
            (void)arp_send_reply(our_mac, our_ip, sender_mac, sender_ip);
            return true;
        }
        return false;
    }

    /* Gratuitous ARP: sender_ip == target_ip.
     *  - for our IP  : report conflict (we should not be using it)
     *  - for a peer  : refresh an existing entry only, never create one.
     * A gratuitous ARP is a broadcast announcement, not a reply to us, so
     * it must not populate the cache from thin air. */
    if (sender_ip == target_ip) {
        g_arp_gratuitous++;
        if (sender_ip == our_ip) {
            log_write("arp.h: IP conflict (gratuitous ARP for our IP)\n");
        } else {
            arp_refresh_if_present(sender_ip, sender_mac);
        }
        return true;
    }

    if (op == ARP_OP_REQUEST) {
        g_arp_requests++;
        if (our_ip != 0u && target_ip == our_ip &&
            mac_is_valid_unicast(our_mac)) {
            /* RFC 826: passively learn the requester before replying. */
            arp_cache_put(sender_ip, sender_mac);
            (void)arp_send_reply(our_mac, our_ip, sender_mac, sender_ip);
            return true;
        }
        return false;
    }

    if (op == ARP_OP_REPLY) {
        g_arp_replies++;
        /* Only a reply that targets our IP is for us. */
        if (our_ip != 0u && target_ip == our_ip) {
            arp_cache_put(sender_ip, sender_mac);
            return true;
        }
        g_arp_dropped++;
        return false;
    }

    g_arp_dropped++;
    log_write("arp.h: unknown opcode %u dropped\n", (unsigned)op);
    return false;
}

/* diagnostics */

uint64_t arp_get_requests_total(void) { return g_arp_requests; }
uint64_t arp_get_replies_total(void)  { return g_arp_replies; }

void arp_cache_dump(void) {
    uint64_t now = uptime_ms();
    for (int i = 0; i < ARP_CACHE_SIZE; i++) {
        if (g_cache[i].valid) {
            uint64_t rem_ms = (now < g_cache[i].expires_ms)
                                  ? (g_cache[i].expires_ms - now)
                                  : 0u;
            kprintf("arp.h: %u.%u.%u.%u -> %02x:%02x:%02x:%02x:%02x:%02x ttl_ms=%llu\n",
                    (unsigned)(g_cache[i].ip >> 24),
                    (unsigned)((g_cache[i].ip >> 16) & 0xFFu),
                    (unsigned)((g_cache[i].ip >> 8) & 0xFFu),
                    (unsigned)(g_cache[i].ip & 0xFFu),
                    g_cache[i].mac[0], g_cache[i].mac[1], g_cache[i].mac[2],
                    g_cache[i].mac[3], g_cache[i].mac[4], g_cache[i].mac[5],
                    (unsigned long long)rem_ms);
        }
    }
    kprintf("arp.h: stats req=%llu rep=%llu probes=%llu garp=%llu drop=%llu\n",
            (unsigned long long)g_arp_requests,
            (unsigned long long)g_arp_replies,
            (unsigned long long)g_arp_probes,
            (unsigned long long)g_arp_gratuitous,
            (unsigned long long)g_arp_dropped);
}
