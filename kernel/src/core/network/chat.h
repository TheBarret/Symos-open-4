#ifndef CORE_NETWORK_CHAT_H
#define CORE_NETWORK_CHAT_H

#include <stdint.h>

/* ICMP Chat
 *  Low-level RDP message piggy-bagged with ICMP echo bodies.
 * Numbers are big-endian, header layout:
 * - 0 magic[4]   | 4 version    | 5 kind     | 6 flags       | 7 channel    |
 * - 8 boot_id(4) | 12 number(4) | 16 time(4) | 20 post_id(2) | 22 length(2) |
 * - 24 nick[8]   | 32 text[224]
 */

/* codebase: 0.4.0 */

#define CHAT_BODY_LEN   256u
#define CHAT_TEXT_MAX   224u
#define CHAT_NICK_LEN   8u
#define CHAT_RING       64u
#define CHAT_VERSION    1u
#define CHAT_ASK        1u
#define CHAT_ANSWER     2u
#define CHAT_FLAG_MORE  0x02u

/* rewrites a chat body in place; leaves anything else untouched. */
bool icmp_recompose(uint8_t *body, uint16_t len, uint32_t src_ip);

#endif
