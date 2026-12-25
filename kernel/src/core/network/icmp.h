#ifndef CORE_NETWORK_ICMP_H
#define CORE_NETWORK_ICMP_H

#include <stdbool.h>
#include <stdint.h>

/* Small ICMP driver, echo request -> echo reply only.
 * No outbound echo, no error generation, no other types.
 *
 * codebase: 0.4.0 */

#define ICMP_TYPE_ECHO_REPLY    0u
#define ICMP_TYPE_ECHO_REQUEST  8u
#define ICMP_HDR_LEN            8u

bool icmp_handle(const uint8_t *payload, uint16_t len,
                 uint32_t src_ip, uint32_t dst_ip,
                 const uint8_t *src_mac);

/* diagnostics */
uint64_t icmp_get_requests(void);
uint64_t icmp_get_replies_sent(void);
uint64_t icmp_get_dropped(void);

#endif
