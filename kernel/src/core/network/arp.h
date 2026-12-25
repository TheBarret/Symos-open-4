#ifndef CORE_NETWORK_ARP_H
#define CORE_NETWORK_ARP_H

#include <stdbool.h>
#include <stdint.h>
#include <core/version.h>

/* tiny arp parser and dispatcher with a discrete cache */
/* codebase: 0.4.0 */

struct arp_entry {
    uint32_t ip;       /* host byte order, big-endian as on the wire */
    uint8_t  mac[6];
    uint64_t expires_ms;
    bool     valid;
};

/* Parse an ARP frame (Ethernet payload, starting at the ARP header, i.e.
 * frame+14). If it's a request for our_ip, build and send a reply through
 * the NIC. If it's a reply, cache the sender.
 *
 * Returns true if the frame was an ARP for us (request or reply), false
 * otherwise (so the caller knows to pass it to IPv4 next). */
bool arp_handle(const uint8_t *arp_payload, uint16_t len);

/* Look up ip in the cache. Returns pointer to mac[6] or NULL. */
const uint8_t *arp_lookup(uint32_t ip);

/* Insert/refresh an entry. */
void arp_cache_put(uint32_t ip, const uint8_t *mac);

/* diagnostics */
uint64_t arp_get_requests_total(void);
uint64_t arp_get_replies_total(void);
void arp_cache_dump(void);

#endif
