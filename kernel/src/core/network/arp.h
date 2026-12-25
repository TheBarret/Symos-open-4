#ifndef CORE_NETWORK_ARP_H
#define CORE_NETWORK_ARP_H

#include <stdbool.h>
#include <stdint.h>
#include <core/version.h>

/* ARP parser, validator, and dispatcher with a bounded cache */
/* codebase: 0.4.0 */

struct arp_entry {
    uint32_t ip;       /* host byte order */
    uint8_t  mac[6];
    uint64_t expires_ms;
    bool     valid;
};

/* Parse an ARP message.
 *
 * CONVENTION: `arp_payload` points at the ARP header (Ethernet payload
 * start, i.e. frame+14). `len` is the ARP payload length (>= 28), NOT the
 * full Ethernet frame length. The caller (net.c) strips the 14-byte
 * Ethernet header before calling.
 *
 * Returns true if the message was consumed by ARP (a request or reply
 * addressed to us, a probe for our IP, or a gratuitous ARP we acted on),
 * false otherwise so the caller can hand the frame to IPv4.
 *
 * A request for our IP triggers a reply through net_send_reply() (which
 * builds the full Ethernet frame, including destination MAC and padding).
 */
bool arp_handle(const uint8_t *arp_payload, uint16_t len);

/* Look up ip in the cache. Returns pointer to mac[6] or NULL.
 *
 * LIFETIME: the returned pointer is valid until the next arp_cache_put()
 * or arp_lookup() call. Copy the 6 bytes if you need to hold it across
 * any cache mutation (e.g. while building a frame). */
const uint8_t *arp_lookup(uint32_t ip);

/* Insert/refresh an entry. Rejects non-unicast IPv4 and non-unicast MAC. */
void arp_cache_put(uint32_t ip, const uint8_t *mac);

/* diagnostics */
uint64_t arp_get_requests_total(void);
uint64_t arp_get_replies_total(void);
void arp_cache_dump(void);

#endif
