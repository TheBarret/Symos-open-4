#ifndef CORE_NETWORK_NET_H
#define CORE_NETWORK_NET_H

#include <stdbool.h>
#include <stdint.h>
#include <core/version.h>
#include <core/ext.h>
#include <core/cmd.h>

/* codebase: 0.4.0 */

/* Single-NIC network core. One global handle for the e1000e; exposes send/poll,
 * our IP/MAC, and a dispatch hook for received frames.
 * */

bool net_init(void);

/* Send a raw Ethernet frame. Returns false on driver failure. */
bool net_send(const void *frame, uint16_t len);

/* Poll for one received frame. Returns true if a frame was copied into
 * buf (which must be at least NET_FRAME_MAX bytes); len is set. */
bool net_poll(void *buf, uint16_t *len);

/* Identity, fixed at net_init. */
uint32_t       net_our_ip(void);
const uint8_t *net_our_mac(void);

/* Set once at boot. Kept here so ARP/ICMP/TCP all agree. */
void net_set_ip(uint32_t ip_host_order);

void net_rx_dispatch(const uint8_t *frame, uint16_t len);

/* diagnostics */
int cmd_net_info_fn(const struct cmd_args *a);
uint64_t net_get_frames_total(void);
uint64_t net_get_frames_dropped(void);
uint64_t net_get_frames_bytes(void);

#endif
