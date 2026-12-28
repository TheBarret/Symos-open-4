#ifndef CORE_NETWORK_IPV4_H
#define CORE_NETWORK_IPV4_H

#include <stdbool.h>
#include <stdint.h>
#include <core/version.h>

/* Small IPv4 Driver: validate header, dispatch on protocol, build outbound
 * headers. No fragmentation, no options (IHL must be 5), no forwarding.
 */

/* codebase: 0.4.0 */


/* Protocol handler signature. Called with the payload after the IPv4
 * header (i.e. the ICMP message), the payload length, and the sender's
 * IP + MAC (the latter for the reply's ARP lookup). */
typedef bool (*ipv4_proto_fn)(const uint8_t *payload, uint16_t len,
                              uint32_t src_ip, uint32_t dst_ip,
                              const uint8_t *src_mac);

/* RX entry point, registered with net_rx_register(0x0800, ...). */
bool ipv4_handle(const uint8_t *payload, uint16_t len,
                 const uint8_t *src_mac);

/* Register a handler for an IP protocol number (1 = ICMP). One-shot. */
bool ipv4_proto_register(uint8_t proto, ipv4_proto_fn fn);

/* Build an IPv4 header + payload and send via net_send_reply(). Looks up
 * dst_ip in the ARP cache; returns false on ARP miss (no queueing). */
bool ipv4_send(uint32_t dst_ip, uint8_t proto,
               const uint8_t *payload, uint16_t len);

/* Standard 16-bit ones-complement checksum over `len` bytes (len even). */
uint16_t ipv4_checksum(const uint8_t *data, size_t len);

/* diagnostics */
uint64_t ipv4_get_rx_total(void);
uint64_t ipv4_get_rx_dropped(void);
uint64_t ipv4_get_tx_total(void);

#endif
