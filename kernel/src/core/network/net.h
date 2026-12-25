#ifndef CORE_NETWORK_NET_H
#define CORE_NETWORK_NET_H

#include <stdbool.h>
#include <stdint.h>
#include <core/version.h>
#include <core/ext.h>
#include <core/cmd.h>

/* Single-NIC network core. One global handle for the e1000e; exposes send/poll,
 * our IP/MAC, and a dispatch hook for received frames.
 *
 * TX conventions:
 *   - net_send(frame, len)        : caller supplies a COMPLETE Ethernet frame
 *                                   (dst MAC + src MAC + EtherType + payload,
 *                                   already padded to >= 60 bytes if needed).
 *   - net_send_reply(dst, type, payload, len)
 *                                 : builds the Ethernet frame for you and
 *                                   zero-pads to ARP_FRAME_MIN_LEN (60).
 *                                   Preferred for ARP and (later) IPv4.
 *
 * RX convention:
 *   - net_poll(buf, &len)         : copies a COMPLETE Ethernet frame into buf.
 *   - net_rx_dispatch(frame, len) : strips the 14-byte Ethernet header and
 *                                   hands the payload to the registered
 *                                   handler for that EtherType.
 * */

/* codebase: 0.4.0 */

bool net_init(void);

/* Raw-frame TX. Caller owns the full Ethernet frame (header + padding).
 * Returns false on driver failure or if the NIC isn't ready. */
bool net_send(const void *frame, uint16_t len);

/* Structured TX. Builds dst_mac + our_mac + ethertype + payload, zero-pads
 * to ARP_FRAME_MIN_LEN (60) bytes, and hands the frame to the driver.
 * Returns false on driver failure, invalid args, or oversized payload. */
bool net_send_reply(const uint8_t *dst_mac, uint16_t ethertype,
                    const uint8_t *payload, uint16_t len);

/* Poll for one received frame. Returns true if a frame was copied into
 * buf (which must be at least NET_FRAME_MAX bytes); len is set to the
 * frame length (including the 14-byte Ethernet header). */
bool net_poll(void *buf, uint16_t *len);

/* Identity, fixed at net_init.
 * net_our_mac() returns a pointer into the NIC handle; it is valid for the
 * kernel's lifetime (do not free). */
uint32_t       net_our_ip(void);
const uint8_t *net_our_mac(void);

/* Set our IPv4 address (host byte order). Call once at boot, before the
 * first ARP frame is processed. Not safe to change mid-flight. */
void net_set_ip(uint32_t ip_host_order);

/* Register a handler for an EtherType (e.g. 0x0800 for IPv4).
 * The handler receives the payload (Ethernet header already stripped) and
 * the sender MAC (frame+6). Returns true if consumed.
 * Registration is one-shot at boot; not thread-safe. */
typedef bool (*net_rx_handler_fn)(const uint8_t *payload, uint16_t len,
                                  const uint8_t *src_mac);
bool net_rx_register(uint16_t ethertype, net_rx_handler_fn fn);

/* Dispatch a received Ethernet frame. Strips the header and calls the
 * registered handler for its EtherType. ARP (0x0806) is registered
 * internally at net_init; callers normally don't call this directly. */
void net_rx_dispatch(const uint8_t *frame, uint16_t len);

/* diagnostics */
int cmd_net_info_fn(const struct cmd_args *a);
uint64_t net_get_frames_total(void);
uint64_t net_get_frames_dropped(void);
uint64_t net_get_frames_bytes(void);

#endif
