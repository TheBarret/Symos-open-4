#include <stdbool.h>
#include <stdint.h>

#include <lib/mem.h>
#include <lib/measure.h>

#include <core/version.h>
#include <core/dev/timer.h>
#include <core/loop.h>
#include <core/klog.h>
#include <core/kprintf.h>
#include <core/ext.h>
#include <core/cmd.h>

#include <core/services/logger.h>

#include <core/network/arp.h>
#include <core/network/net.h>
#include <core/network/e1000e.h>
#include <core/network/ipv4.h>
#include <core/network/icmp.h>
#include <core/network/icmpc.h>

/* Single-NIC network core. One global handle for the e1000e; exposes send/poll,
 * our IP/MAC, and a dispatch hook for received frames.
 * */

/* codebase: 0.4.0 */


struct net_rx_handler {
    uint16_t            ethertype;
    net_rx_handler_fn   fn;
};

static struct e1000e        g_nic;
static bool                 g_ready;
static uint32_t             g_our_ip            = NET_OUR_IP;
static uint64_t             g_frames_total      = 0;
static uint64_t             g_frames_dropped    = 0;
static uint64_t             g_frames_bytes      = 0;
static bool                 g_net_task_added    = false;
static uint32_t              g_handler_count    = 0;
static uint32_t              g_drop_logged      = 0;
static struct net_rx_handler g_handlers[NET_RX_MAX_HANDLERS];

/* RX dispatch -*/

bool net_rx_register(uint16_t ethertype, net_rx_handler_fn fn) {
    if (!fn) return false;
    if (g_handler_count >= NET_RX_MAX_HANDLERS) {
        log_write("net.h: rx handler table full, cannot register 0x%04x\n", (unsigned)ethertype);
        return false;
    }
    for (uint32_t i = 0; i < g_handler_count; i++) {
        if (g_handlers[i].ethertype == ethertype) {
            g_handlers[i].fn = fn;   /* replace */
            return true;
        }
    }
    g_handlers[g_handler_count].ethertype = ethertype;
    g_handlers[g_handler_count].fn        = fn;
    g_handler_count++;
    return true;
}

/* ARP is registered as the 0x0806 handler by net_init. This thin wrapper
 * adapts the (payload, len, src_mac) handler signature to arp_handle(). */
static bool net_arp_rx(const uint8_t *payload, uint16_t len, const uint8_t *src_mac) {
    (void)src_mac;
    return arp_handle(payload, len);
}

void net_rx_dispatch(const uint8_t *frame, uint16_t len) {
    if (!frame || len < 14) {
        g_frames_dropped++;
        return;
    }

    uint16_t et = ((uint16_t)frame[12] << 8) | frame[13];
    g_frames_total++;
    g_frames_bytes += len;

    const uint8_t *payload = frame + 14;
    uint16_t       plen    = (uint16_t)(len - 14);
    const uint8_t *src_mac = frame + 6;

    for (uint32_t i = 0; i < g_handler_count; i++) {
        if (g_handlers[i].ethertype == et) {
            if (g_handlers[i].fn(payload, plen, src_mac)) {
                return;
            }
            /* handler returned false: fall through to drop accounting */
            break;
        }
    }

    g_frames_dropped++;
    if (g_drop_logged < NET_DROP_LOG_LIMIT) {
        log_write("net.c: no handler for ethertype 0x%04x, dropping\n", (unsigned)et);
        g_drop_logged++;
    }
}

/* TX */

bool net_send(const void *frame, uint16_t len) {
    if (!g_ready) return false;
    return e1000e_send(&g_nic, frame, len);
}

bool net_send_reply(const uint8_t *dst_mac, uint16_t ethertype, const uint8_t *payload, uint16_t len) {
    if (!g_ready || !dst_mac || !payload) return false;
    if (len > (uint16_t)(NET_FRAME_MAX - ARP_ETH_HDR_LEN)) return false;
    uint8_t  frame[NET_FRAME_MAX];
    uint16_t total    = (uint16_t)(ARP_ETH_HDR_LEN + len);
    uint16_t send_len = (total < ARP_FRAME_MIN_LEN) ? ARP_FRAME_MIN_LEN : total;
    memset(frame, 0, send_len);
    memcpy(frame + 0, dst_mac, 6);
    memcpy(frame + 6, net_our_mac(), 6);
    frame[12] = (uint8_t)(ethertype >> 8);
    frame[13] = (uint8_t)ethertype;
    memcpy(frame + ARP_ETH_HDR_LEN, payload, len);
    return e1000e_send(&g_nic, frame, send_len);
}

/* RX poll -*/

bool net_poll(void *buf, uint16_t *len) {
    if (!g_ready) return false;
    return e1000e_rx_poll(&g_nic, buf, len);
}

/* identity */

uint32_t       net_our_ip(void)        { return g_our_ip; }
const uint8_t *net_our_mac(void)       { return g_nic.mac; }
void           net_set_ip(uint32_t ip) { g_our_ip = ip; }

/* network task */

static uint32_t net_flush(void *ctx, uint32_t budget) {
    (void)ctx;
    if (!g_ready) return 0;

    /* Reap completed TX before RX so replies built during dispatch have ring room.
     * Driver (e1000e_tx_reap) returns units reaped; count it toward the budget so the scheduler sees real work.
     */
    uint32_t processed = e1000e_tx_reap(&g_nic);
    if (processed > budget) processed = budget;

    /* Poll the NIC and dispatch received frames, bounded by both the
     * scheduler budget and the per-tick flush cap. */
    uint8_t  frame[NET_FRAME_MAX];
    uint16_t len;
    uint32_t cap = (budget < NET_FLUSH_BUDGET) ? budget : NET_FLUSH_BUDGET;
    for (uint32_t i = 0; i < cap && net_poll(frame, &len); i++) {
        net_rx_dispatch(frame, len);
        processed++;
    }
    return processed;
}

/* init */

bool net_init(void) {
    if (g_ready) return true;
    if (!e1000e_probe(&g_nic))    return false;
    if (!e1000e_tx_init(&g_nic))  return false;
    if (!e1000e_rx_init(&g_nic))  return false;

    g_ready = true;

    /* Register the internal ARP handler before the task can run. */
    net_rx_register(0x0806u, net_arp_rx);

    /* IPv4 + ICMP. ICMP registers on the IP protocol table (proto 1). */
    ipv4_proto_register(IPV4_PROTO_ICMP, icmp_handle);
    net_rx_register(0x0800u, ipv4_handle);

    if (!g_net_task_added) {
        static struct task t_net_drain;
        t_net_drain = (struct task){
            .name        = "Network",
            .run         = net_flush,
            .ctx         = NULL,
            .budget      = 32,
            .period      = NET_FLUSH_PERIOD,
            .limit_ticks = 0,
        };
        if (loop_add(&t_net_drain)) {
            g_net_task_added = true;
        } else {
            log_write("net.h: loop_add(%s) failed\n", t_net_drain.name);
        }
    }

    klog("• NETWORK  [OK] network is up, mac=%02x:%02x:%02x:%02x:%02x:%02x, ip=%u.%u.%u.%u\n",
         g_nic.mac[0], g_nic.mac[1], g_nic.mac[2],
         g_nic.mac[3], g_nic.mac[4], g_nic.mac[5],
         (unsigned)(g_our_ip >> 24), (unsigned)((g_our_ip >> 16) & 0xFF),
         (unsigned)((g_our_ip >> 8) & 0xFF), (unsigned)(g_our_ip & 0xFF));

    /* Patch note:
     * Return g_ready, not g_net_task_added, the NIC is usable even if the cooperative task failed to register
     * (polling callers can still drain it manually). */
    return g_ready;
}

/* diagnostics -*/

uint64_t net_get_frames_total(void)   { return g_frames_total; }
uint64_t net_get_frames_dropped(void) { return g_frames_dropped; }
uint64_t net_get_frames_bytes(void)   { return g_frames_bytes; }

int cmd_net_info_fn(const struct cmd_args *a) {
    (void)a;
    if (!SYM_USE_NETWORK) {
        kprintf("Network is disabled\n");
        return CMD_DISABLED;
    }

    char tmp_bytes[32];
    bytes_format_i64(tmp_bytes, sizeof(tmp_bytes), (unsigned long long)g_frames_bytes, NULL);

    uint64_t tmp_arp_q = arp_get_requests_total();
    uint64_t tmp_arp_r = arp_get_replies_total();

    static struct chat_stats ic_stats;
    chat_get_stats(&ic_stats);

    kprintf("Network status\n");
    kprintf("  Driver    : %s\n", E1000_NAME);
    kprintf("  MTU, FMAX : %u, %u\n\n", (unsigned)NET_MTU, (unsigned)NET_FRAME_MAX);
    kprintf("  ┐ LAYER           ┐ PROCESSED       ┐ DROPPED\n");
    kprintf("  └─────────────────┼─────────────────┼─────────────────┐\n");
    kprintf("    %-17s %-17llu %-17llu\n", "net.frames", (unsigned long long)g_frames_total, (unsigned long long)g_frames_dropped);
    kprintf("    %-17s %-17s %-17s\n", "net.bytes", tmp_bytes, "-");
    kprintf("    %-17s %-17llu %-17s\n", "net.arp", (unsigned long long)(tmp_arp_q + tmp_arp_r), "-");
    kprintf("    %-17s %-17llu %-17llu\n", "net.icmpc", (unsigned long long)ic_stats.accepted, (unsigned long long)ic_stats.rejected);
    kprintf("    %-17s %-17llu %-17s\n", "icmpc.requests", (unsigned long long)ic_stats.requests, "-");
    kprintf("    %-17s %-17llu %-17s\n", "icmpc.responses", (unsigned long long)ic_stats.responses, "-");
    kprintf("    %-17s %-17llu %-17s\n", "icmpc.duplicates", (unsigned long long)ic_stats.duplicates, "-");
    kprintf("    %-17s %-17llu %-17s\n", "icmpc.frags", (unsigned long long)ic_stats.history_gaps, "-");
    kprintf("  └─────────────────────────────────────────────────────┐\n");
    return 0;
}
