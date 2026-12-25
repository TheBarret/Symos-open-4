#include <stdbool.h>
#include <stdint.h>
#include <lib/mem.h>

#include <core/version.h>
#include <core/services/logger.h>

#include <core/network/arp.h>
#include <core/network/net.h>
#include <core/network/ipv4.h>

/* codebase: 0.4.0 */

#define IPV4_MAX_HANDLERS 4u

struct ipv4_handler {
    uint8_t       proto;
    ipv4_proto_fn fn;
};

static struct ipv4_handler g_handlers[IPV4_MAX_HANDLERS];
static uint32_t            g_handler_count = 0;
static uint64_t            g_rx_total = 0;
static uint64_t            g_rx_dropped = 0;
static uint64_t            g_tx_total = 0;

static inline uint16_t be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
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

uint16_t ipv4_checksum(const uint8_t *data, size_t len) {
    uint32_t sum = 0;
    for (size_t i = 0; i + 1 < len; i += 2) {
        sum += ((uint32_t)data[i] << 8) | data[i + 1];
    }
    if (len & 1) {
        sum += (uint32_t)data[len - 1] << 8;
    }
    while (sum >> 16) sum = (sum & 0xFFFFu) + (sum >> 16);
    return (uint16_t)(~sum);
}

bool ipv4_proto_register(uint8_t proto, ipv4_proto_fn fn) {
    if (!fn) return false;
    for (uint32_t i = 0; i < g_handler_count; i++) {
        if (g_handlers[i].proto == proto) {
            g_handlers[i].fn = fn;
            return true;
        }
    }
    if (g_handler_count >= IPV4_MAX_HANDLERS) return false;
    g_handlers[g_handler_count].proto = proto;
    g_handlers[g_handler_count].fn    = fn;
    g_handler_count++;
    return true;
}

bool ipv4_handle(const uint8_t *p, uint16_t len, const uint8_t *src_mac) {
    g_rx_total++;

    if (!p || len < IPV4_HDR_LEN) { g_rx_dropped++; return false; }

    uint8_t  ver_ihl = p[0];
    uint8_t  version = (uint8_t)(ver_ihl >> 4);
    uint8_t  ihl     = (uint8_t)(ver_ihl & 0x0Fu);

    if (version != 4u)            { g_rx_dropped++; return false; }
    if (ihl < 5u)                 { g_rx_dropped++; return false; }   /* no options supported */
    if (ihl > 5u)                 { g_rx_dropped++; return false; }   /* drop, don't parse options */

    uint16_t total_len = be16(p + 2);
    if (total_len < IPV4_HDR_LEN || total_len > len) { g_rx_dropped++; return false; }

    /* Header checksum: sum over the 20-byte header must be 0. */
    if (ipv4_checksum(p, IPV4_HDR_LEN) != 0u) { g_rx_dropped++; return false; }

    uint8_t  ttl      = p[8];
    uint8_t  proto    = p[9];
    uint32_t src_ip   = be32(p + 12);
    uint32_t dst_ip   = be32(p + 16);

    if (ttl == 0u)                { g_rx_dropped++; return false; }

    /* Fragmented: MF set or fragment offset != 0. No reassembly. */
    uint16_t flags_frag = be16(p + 6);
    if (flags_frag & 0x3FFFu)     { g_rx_dropped++; return false; }

    uint32_t our_ip = net_our_ip();
    if (our_ip == 0u || dst_ip != our_ip) { g_rx_dropped++; return false; }
    /* No broadcast echo: dst == 255.255.255.255 or subnet broadcast. */

    const uint8_t *payload     = p + IPV4_HDR_LEN;
    uint16_t       payload_len = (uint16_t)(total_len - IPV4_HDR_LEN);

    for (uint32_t i = 0; i < g_handler_count; i++) {
        if (g_handlers[i].proto == proto) {
            return g_handlers[i].fn(payload, payload_len,
                                    src_ip, dst_ip, src_mac);
        }
    }

    g_rx_dropped++;
    return false;
}

bool ipv4_send(uint32_t dst_ip, uint8_t proto,
               const uint8_t *payload, uint16_t len) {
    if (len > NET_MTU - IPV4_HDR_LEN) return false;

    const uint8_t *dst_mac = arp_lookup(dst_ip);
    if (!dst_mac) {
        /* ARP miss: drop. For ICMP replies this is correct — the peer
         * already reached us, so it should already be in our cache from
         * the ARP exchange that preceded its echo request. If not, the
         * peer will retry; we don't queue. */
        log_write("ipv4.h: no ARP entry for %u.%u.%u.%u, dropping\n",
                  (unsigned)(dst_ip >> 24),
                  (unsigned)((dst_ip >> 16) & 0xFF),
                  (unsigned)((dst_ip >> 8) & 0xFF),
                  (unsigned)(dst_ip & 0xFF));
        return false;
    }

    uint8_t  hdr[IPV4_HDR_LEN];
    uint16_t total_len = (uint16_t)(IPV4_HDR_LEN + len);

    hdr[0] = 0x45u;                       /* version 4, IHL 5 */
    hdr[1] = 0x00u;                       /* TOS */
    put_be16(hdr + 2, total_len);
    put_be16(hdr + 4, 0u);                /* identification */
    put_be16(hdr + 6, 0u);                /* flags + fragment offset */
    hdr[8] = IPV4_DEFAULT_TTL;
    hdr[9] = proto;
    put_be16(hdr + 10, 0u);               /* checksum placeholder */
    put_be32(hdr + 12, net_our_ip());
    put_be32(hdr + 16, dst_ip);
    put_be16(hdr + 10, ipv4_checksum(hdr, IPV4_HDR_LEN));

    /* Copy dst MAC before net_send_reply: it doesn't mutate the cache,
     * but the pointer is only valid until the next cache put/lookup. */
    uint8_t dst_mac_copy[6];
    memcpy(dst_mac_copy, dst_mac, 6);

    /* Build the full IP packet into a stack buffer, then send as one
     * Ethernet payload via net_send_reply (which owns the Ethernet
     * header and 60-byte padding). */
    uint8_t packet[NET_MTU];
    memcpy(packet, hdr, IPV4_HDR_LEN);
    memcpy(packet + IPV4_HDR_LEN, payload, len);

    bool ok = net_send_reply(dst_mac_copy, 0x0800u, packet, total_len);
    if (ok) g_tx_total++;
    return ok;
}

uint64_t ipv4_get_rx_total(void)   { return g_rx_total; }
uint64_t ipv4_get_rx_dropped(void) { return g_rx_dropped; }
uint64_t ipv4_get_tx_total(void)   { return g_tx_total; }
