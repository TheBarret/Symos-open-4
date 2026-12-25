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


/* Single-NIC network core. One global handle for the e1000e; exposes send/poll,
 * our IP/MAC, and a dispatch hook for received frames.
 * */

/* codebase: 0.4.0 */

static struct e1000e g_nic;
static bool          g_ready;
static uint32_t      g_our_ip = NET_OUR_IP;
static uint64_t      g_frames_total = 0;
static uint64_t      g_frames_dropped = 0;
static uint64_t      g_frames_bytes = 0;
static bool          g_net_task_added = false;

/* dispatcher */
void net_rx_dispatch(const uint8_t *frame, uint16_t len) {
    if (len < 14) return;
    uint16_t et = ((uint16_t)frame[12] << 8) | frame[13];
    g_frames_total++;
    g_frames_bytes += len;
    switch (et) {
        case 0x0806: {
            arp_handle(frame + 14, (uint16_t)(len - 14)); break;
        }
        case 0x0800: {
            log_write("net.h: got IPV4 packet, dropping (not implemented yet)\n");
            //ipv4_handle(frame + 14, (uint16_t)(len - 14), frame + 6); break;
            break;
        }
        default:
            g_frames_dropped++;
            log_write("net.c: net_rx_dispatch() undefined frame format, dropping...\n");
            break;
    }

}

static uint32_t net_flush(void *ctx, uint32_t budget) {
    (void)ctx;
    (void)budget;
    /* Reap completed TX before RX so replies built during dispatch
     * have ring room (#60). */
    e1000e_tx_reap(&g_nic);
    /* Poll the NIC and dispatch received frames. */
    uint8_t frame[NET_FRAME_MAX];
    uint16_t len;
    for (int i = 0; i < NET_FLUSH_BUDGET && net_poll(frame, &len); i++) {
        net_rx_dispatch(frame, len);
    }
    return 1;
}


bool net_send(const void *frame, uint16_t len) {
    if (!g_ready) return false;
    //log_write("net.h: transmitting %u bytes\n", (unsigned)len);
    return e1000e_send(&g_nic, frame, len);
}

bool net_poll(void *buf, uint16_t *len) {
    if (!g_ready) return false;
    return e1000e_rx_poll(&g_nic, buf, len);
}

uint32_t net_our_ip(void)          { return g_our_ip; }
const uint8_t *net_our_mac(void)   { return g_nic.mac; }
void net_set_ip(uint32_t ip_host_order) { g_our_ip = ip_host_order; }

/* tail */
bool net_init(void) {
    if (g_ready) return true;
    if (!e1000e_probe(&g_nic)) return false;
    if (!e1000e_tx_init(&g_nic)) return false;
    if (!e1000e_rx_init(&g_nic)) return false;
    g_ready = true;
    if (!g_net_task_added) {
        static struct task t_net_drain;
        t_net_drain = (struct task){
            .name = "Network",
            .run = net_flush,
            .ctx = NULL,
            .budget = 2048,
            .period = NET_FLUSH_PERIOD,
            .limit_ticks = 0,
        };
        if (loop_add(&t_net_drain)) { g_net_task_added = true; }
    }
    log_write("net.h: network is up, mac=%02x:%02x:%02x:%02x:%02x:%02x, ip=%u.%u.%u.%u\n",
         g_nic.mac[0], g_nic.mac[1], g_nic.mac[2],
         g_nic.mac[3], g_nic.mac[4], g_nic.mac[5],
         (unsigned)(g_our_ip >> 24), (unsigned)(g_our_ip >> 16) & 0xFF,
         (unsigned)(g_our_ip >> 8) & 0xFF, (unsigned)(g_our_ip & 0xFF));
    klog("• NETWORK  [OK] network is up, mac=%02x:%02x:%02x:%02x:%02x:%02x, ip=%u.%u.%u.%u\n",
         g_nic.mac[0], g_nic.mac[1], g_nic.mac[2],
         g_nic.mac[3], g_nic.mac[4], g_nic.mac[5],
         (unsigned)(g_our_ip >> 24), (unsigned)(g_our_ip >> 16) & 0xFF,
         (unsigned)(g_our_ip >> 8) & 0xFF, (unsigned)(g_our_ip & 0xFF));
    return true;
}

/* diagnostics */
uint64_t net_get_frames_total(void)   { return g_frames_total; }
uint64_t net_get_frames_dropped(void) { return g_frames_dropped; }
uint64_t net_get_frames_bytes(void)   { return g_frames_bytes; }

int cmd_net_info_fn(const struct cmd_args *a) {
    (void)a;
    char tmp_bytes[32];
    bytes_format_i64(tmp_bytes, sizeof(tmp_bytes), (unsigned long long)g_frames_bytes, NULL);
    /* arp.h */
    uint64_t tmp_arp_q = arp_get_requests_total();
    uint64_t tmp_arp_r = arp_get_replies_total();

    kprintf("Network status\n");
    kprintf("  Driver    : %s\n", E1000_NAME);
    kprintf("  MTU       : %u\n", (unsigned)NET_MTU);
    kprintf("  ARP       : req=%llu/%llu\n\n",
           (unsigned long long)tmp_arp_q, (unsigned long long)tmp_arp_r);
    kprintf("  ┐ LAYER           ┐ PROCESSED       ┐ DROPPED\n");
    kprintf("  └─────────────────┼─────────────────┼─────────────────┐\n");
    kprintf("    %-17s %-17llu %-17llu\n" , "net.frames"    , (unsigned long long)g_frames_total, (unsigned long long)g_frames_dropped);
    kprintf("    %-17s %-17s %-17s\n"     , "net.bytes"     , tmp_bytes, "-");
    kprintf("    %-17s %-17llu %-17s\n"   , "net.arp"       , (unsigned long long)(tmp_arp_q + tmp_arp_r), "-");
    kprintf("  └─────────────────────────────────────────────────────┐\n");
    return 0;
}
