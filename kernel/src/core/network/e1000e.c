#include <stdbool.h>
#include <stdint.h>

#include <lib/mem.h>

#include <core/version.h>
#include <core/kprintf.h>
#include <core/klog.h>

#include <core/arch/heap.h>
#include <core/arch/pmm.h>
#include <core/arch/vmm.h>
#include <core/arch/cpu.h>

#include <core/dev/timer.h>
#include <core/dev/pci.h>
#include <core/dev/catalog.h>

#include <core/services/mmio.h>
#include <core/services/logger.h>

#include <core/network/arp.h>
#include <core/network/net.h>
#include <core/network/e1000e.h>


/* Intel 82574L (e1000e family) Driver
 * signature: PCI 8086:10D3
 */

/* codebase: 0.4.0 */

static inline uint32_t e1000_rd(struct e1000e *n, uint32_t off) {
    return *(volatile uint32_t *)(n->bar0 + off);
}
static inline void e1000_wr(struct e1000e *n, uint32_t off, uint32_t v) {
    *(volatile uint32_t *)(n->bar0 + off) = v;
}

bool e1000e_reset(struct e1000e *n) {
    e1000_wr(n, E1000_CTRL, e1000_rd(n, E1000_CTRL) | E1000_CTRL_RST);

    /* ~1 ms per datasheet; poll a bit longer for safety. */
    for (int i = 0; i < 10; i++) {
        timer_sleep_ms(1);
        if ((e1000_rd(n, E1000_CTRL) & E1000_CTRL_RST) == 0) break;
    }
    if (e1000_rd(n, E1000_CTRL) & E1000_CTRL_RST) return false;

    /* Link up, auto-speed. */
    e1000_wr(n, E1000_CTRL, e1000_rd(n, E1000_CTRL) | E1000_CTRL_SLU | E1000_CTRL_ASDE);

    /* Wait for link. 100 ms is generous for QEMU. */
    for (int i = 0; i < 100; i++) {
        if (e1000_rd(n, E1000_STATUS) & E1000_STATUS_LU) return true;
        timer_sleep_ms(1);
    }
    return false;
}

void e1000e_read_mac(struct e1000e *n) {
    uint32_t ral = e1000_rd(n, E1000_RAL0);
    uint32_t rah = e1000_rd(n, E1000_RAH0);
    n->mac[0] = (uint8_t)(ral);
    n->mac[1] = (uint8_t)(ral >> 8);
    n->mac[2] = (uint8_t)(ral >> 16);
    n->mac[3] = (uint8_t)(ral >> 24);
    n->mac[4] = (uint8_t)(rah);
    n->mac[5] = (uint8_t)(rah >> 8);
}

/* TX */

bool e1000e_tx_init(struct e1000e *n) {
    const size_t ring_bytes = E1000_TX_RING_DESC * sizeof(struct e1000_tx_desc);
    const size_t ring_pages = (ring_bytes + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;
    const size_t buf_bytes  = E1000_TX_RING_DESC * E1000_TX_BUF_SIZE;
    const size_t buf_pages  = (buf_bytes + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;

    uint64_t ring_phys = pmm_alloc_contig(ring_pages);
    if (!ring_phys) return false;
    uint64_t buf_phys = pmm_alloc_contig(buf_pages);
    if (!buf_phys) { pmm_free(ring_phys, ring_pages); return false; }

    /* 82574 requires TDBAL bits 3:0 == 0 (16-byte ring base).
     * pmm_alloc_contig returns page-aligned today;
     * this is a canary in case that ever changes.
     * Buffer addresses in descriptors are 2048-byte slices from a page-aligned base,
     * so they're automatically >= 16-byte aligned.
     */
    if ((ring_phys & 0xFu) || (buf_phys & 0xFu)) {
        log_write("e1000e.h: tx ring/buf phys not 16-byte aligned "
                  "(ring=0x%llx buf=0x%llx)\n",
                  (unsigned long long)ring_phys, (unsigned long long)buf_phys);
        pmm_free(ring_phys, ring_pages);
        pmm_free(buf_phys,  buf_pages);
        return false;
    }

    n->tx_ring      = (struct e1000_tx_desc *)pmm_phys_to_virt(ring_phys);
    n->tx_ring_phys = ring_phys;
    n->tx_buf       = (uint8_t *)pmm_phys_to_virt(buf_phys);
    n->tx_buf_phys  = buf_phys;

    memset(n->tx_ring, 0, ring_bytes);
    memset(n->tx_buf,  0, buf_bytes);

    /* program the ring. */
    e1000_wr(n, E1000_TDBAL, (uint32_t)(ring_phys & 0xFFFFFFFFu));
    e1000_wr(n, E1000_TDBAH, (uint32_t)(ring_phys >> 32));
    e1000_wr(n, E1000_TDLEN, (uint32_t)ring_bytes);
    e1000_wr(n, E1000_TDH,   0);
    e1000_wr(n, E1000_TDT,   0);

    uint32_t tctl = E1000_TCTL_EN | E1000_TCTL_PSP |
                    (0x10u << E1000_TCTL_CT_SHIFT) |
                    (0x40u << E1000_TCTL_COLD_SHIFT);
    e1000_wr(n, E1000_TCTL, tctl);
    e1000_wr(n, E1000_TIPG, 0x0060200A);

    /* readback */
    //klog("e1000e.h:     TDBAL=%x, TDBAH=%x, TDLEN=%x, TCTL=%x, SEND=%x, TIPG=%x\n",
    //        e1000_rd(n, E1000_TDBAL), e1000_rd(n, E1000_TDBAH),
    //       e1000_rd(n, E1000_TDLEN), e1000_rd(n, E1000_TCTL), tctl,
    //        e1000_rd(n, E1000_TIPG));

    n->tx_tail  = 0;
    n->tx_clean = 0;
    n->tx_ready = true;
    return true;
}

/* RX */

bool e1000e_rx_init(struct e1000e *n) {
    const size_t ring_bytes = E1000_RX_RING_DESC * sizeof(struct e1000_rx_desc);
    const size_t ring_pages = (ring_bytes + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;
    const size_t buf_bytes  = E1000_RX_RING_DESC * E1000_RX_BUF_SIZE;
    const size_t buf_pages  = (buf_bytes + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;

    uint64_t ring_phys = pmm_alloc_contig(ring_pages);
    if (!ring_phys) return false;
    uint64_t buf_phys = pmm_alloc_contig(buf_pages);
    if (!buf_phys) { pmm_free(ring_phys, ring_pages); return false; }

    if ((ring_phys & 0xFu) || (buf_phys & 0xFu)) {
        log_write("e1000e.h: rx ring/buf phys not 16-byte aligned (ring=0x%llx, buffer=0x%llx)\n",
                  (unsigned long long)ring_phys, (unsigned long long)buf_phys);
        pmm_free(ring_phys, ring_pages);
        pmm_free(buf_phys,  buf_pages);
        return false;
    }

    n->rx_ring      = (struct e1000_rx_desc *)pmm_phys_to_virt(ring_phys);
    n->rx_ring_phys = ring_phys;
    n->rx_buf       = (uint8_t *)pmm_phys_to_virt(buf_phys);
    n->rx_buf_phys  = buf_phys;
    memset(n->rx_ring, 0, ring_bytes);
    memset(n->rx_buf,  0, buf_bytes);
    for (uint32_t i = 0; i < E1000_RX_RING_DESC; i++) {
        n->rx_ring[i].addr   = buf_phys + (uint64_t)i * E1000_RX_BUF_SIZE;
        n->rx_ring[i].status = 0;
    }
    e1000_wr(n, E1000_RDBAL, (uint32_t)(ring_phys & 0xFFFFFFFFu));
    e1000_wr(n, E1000_RDBAH, (uint32_t)(ring_phys >> 32));
    e1000_wr(n, E1000_RDLEN, (uint32_t)ring_bytes);
    e1000_wr(n, E1000_RDH,   0);
    /* Tail at last descriptor: NIC owns descriptors 0..count-1. */
    e1000_wr(n, E1000_RDT,   E1000_RX_RING_DESC - 1);
    e1000_wr(n, E1000_RCTL, E1000_RCTL_EN | E1000_RCTL_BAM | E1000_RCTL_SZ_2048 | E1000_RCTL_SECRC);
    n->rx_tail  = 0;
    n->rx_ready = true;
    log_write("e1000e.h: e1000e_rx_init(phys=%llx, len=%u, RCTL=%x) success\n",
         (unsigned long long)ring_phys,
         e1000_rd(n, E1000_RDLEN), e1000_rd(n, E1000_RCTL));
    return true;
}

/* RX ring ownership: hardware owns descriptors RDH .. RDT-1.
 * RDH == RDT means "no free buffers" and the NIC stops receiving.
 * So after software re-arms descriptor `idx`, RDT must be `idx` (the last one handed back),
 * not the next descriptor to read.
 * The old code wrote the next index, which made RDT catch up with RDH after every frame and starved the NIC.
 */
bool e1000e_rx_poll(struct e1000e *n, void *out, uint16_t *out_len) {
    if (!n || !n->rx_ready || !out || !out_len) return false;

    uint32_t idx = n->rx_tail;
    volatile struct e1000_rx_desc *d = &n->rx_ring[idx];

    /* Fresh load each call: NIC sets DD by DMA. */
    if (!(d->status & E1000_RXD_STAT_DD)) return false;

    uint16_t len = d->length;
    bool ok = len != 0 && len <= E1000_RX_BUF_SIZE;
    if (ok) {
        memcpy(out, n->rx_buf + (uint64_t)idx * E1000_RX_BUF_SIZE, len);
        *out_len = len;
    }

    /* Hand the descriptor back and always advance. The NIC already moved RDH
     * past it, so a bad frame must be skipped, not retried. */
    d->status = 0;
    d->addr   = n->rx_buf_phys + (uint64_t)idx * E1000_RX_BUF_SIZE;
    n->rx_tail = (idx + 1) % E1000_RX_RING_DESC;
    e1000_wr(n, E1000_RDT, idx);
    return ok;
}

/* utilities */

bool e1000e_probe(struct e1000e *n) {
    if (!n) return false;
    const pci_entry_t *e = pci_catalog_find_id(E1000_VENDOR, E1000_DEVICE);
    if (!e) return false;
    /* Enable Memory Space + Bus Master in PCI_COMMAND.
     * Devices reset with all decode disabled, and without BusMaster the NIC's
     * DMA write-back of the TX descriptor DD bit is silently dropped by the
     * root complex. Symptoms: TDH advances, DD never sets, send times out. */
    uint16_t cmd = pci_read16(e->raw.bus, e->raw.device, e->raw.function, PCI_COMMAND_REG);
    cmd |= (1u << 1) | (1u << 2);   /* MEM_EN | BUS_MASTER */
    pci_write16(e->raw.bus, e->raw.device, e->raw.function, PCI_COMMAND_REG, cmd);

    if (e->bars[0].is_io || e->bars[0].base == 0) return false;
    n->bar0_phys = e->bars[0].base;
    size_t map_size = e->bars[0].size ? (size_t)e->bars[0].size : 0x20000;
    uintptr_t v = mmio_map(n->bar0_phys, map_size, E1000_NAME);
    if (!v) return false;
    n->bar0 = v;

    if (!e1000e_reset(n)) return false;

    e1000e_read_mac(n);
    return true;
}

/* Non-blocking TX Ownership:
 * software owns descriptors in [tx_clean, tx_tail); hardware owns the submitted ones until DD.
 * One ring slot is always left empty so full != empty. Single-threaded:
 * no locks, only the network poll path touches the ring.
 */
uint32_t e1000e_tx_reap(struct e1000e *n) {
    uint32_t processed = 0;
    if (!n || !n->tx_ready) return processed;
    while (n->tx_clean != n->tx_tail) {
        volatile uint8_t *st = &n->tx_ring[n->tx_clean].status;
        if (!(*st & E1000_TXD_STAT_DD)) break;
        n->tx_clean = (n->tx_clean + 1) % E1000_TX_RING_DESC;
        processed++;
    }
    return processed;
}

bool e1000e_send(struct e1000e *n, const void *frame, uint16_t len) {
    if (!n || !n->tx_ready || len == 0 || len > E1000_TX_BUF_SIZE) return false;

    /* Full when advancing tail would meet clean (one slot kept empty). */
    if ((n->tx_tail + 1) % E1000_TX_RING_DESC == n->tx_clean) {
        e1000e_tx_reap(n); /* we don't need the cycle-n return */
        if ((n->tx_tail + 1) % E1000_TX_RING_DESC == n->tx_clean)
            return false;
    }

    uint32_t idx = n->tx_tail;
    uint8_t *buf = n->tx_buf + (uint64_t)idx * E1000_TX_BUF_SIZE;
    memcpy(buf, frame, len);

    struct e1000_tx_desc *d = &n->tx_ring[idx];
    d->addr   = n->tx_buf_phys + (uint64_t)idx * E1000_TX_BUF_SIZE;
    d->length = len;
    d->cmd    = E1000_TXD_CMD_EOP | E1000_TXD_CMD_IFCS | E1000_TXD_CMD_RS;
    d->status = 0;

    __asm__ volatile("" ::: "memory");

    uint32_t next = (idx + 1) % E1000_TX_RING_DESC;
    e1000_wr(n, E1000_TDT, next);
    n->tx_tail = next;
    return true;
}

/* Build a 42-byte Ethernet + ARP request:
 *   dst = broadcast, src = our mac, ethertype = 0x0806
 *   ARP: htype=1, ptype=0x0800, hlen=6, plen=4, oper=1 (request),
 *        sha=our mac, spa=our ip, tha=00.., tpa=target ip
 */
void e1000e_build_arp(uint8_t *f, const uint8_t *our_mac, uint32_t our_ip, uint32_t target_ip) {
    memset(f, 0xFF, 6);                     /* dst MAC: broadcast */
    memcpy(f + 6, our_mac, 6);              /* src MAC */
    f[12] = 0x08; f[13] = 0x06;             /* ethertype ARP */

    uint8_t *a = f + 14;
    a[0] = 0x00; a[1] = 0x01;               /* htype = Ethernet */
    a[2] = 0x08; a[3] = 0x00;               /* ptype = IPv4 */
    a[4] = 6;    a[5] = 4;                  /* hlen, plen */
    a[6] = 0x00; a[7] = 0x01;               /* oper = request */
    memcpy(a + 8,  our_mac, 6);             /* sha */
    a[14] = (uint8_t)(our_ip >> 24);
    a[15] = (uint8_t)(our_ip >> 16);
    a[16] = (uint8_t)(our_ip >> 8);
    a[17] = (uint8_t)(our_ip);
    memset(a + 18, 0, 6);                   /* tha = 0 */
    a[24] = (uint8_t)(target_ip >> 24);
    a[25] = (uint8_t)(target_ip >> 16);
    a[26] = (uint8_t)(target_ip >> 8);
    a[27] = (uint8_t)(target_ip);
}

bool e1000e_init(struct e1000e *n) {
    if (!e1000e_probe(n)) return false;
    if (!e1000e_tx_init(n)) return false;
    if (!e1000e_rx_init(n)) return false;
    return true;
}

/* self testers */

bool net_selftest(void) {
    log_write("e1000e.h: selftest started...\n");
    if (!net_init()) {
        log_write("e1000e.h: selftest failed, network not ready\n");
        return false;
    }

    uint8_t arp[42];
    e1000e_build_arp(arp, net_our_mac(), net_our_ip(), NET_GATEWAY_IP);
    if (!net_send(arp, sizeof arp)) {
        log_write("e1000e.h: selftest failed, arp status not ready\n");
        return false;
    }

    uint8_t  frame[NET_FRAME_MAX];
    uint16_t len = 0;
    for (int i = 0; i < NET_SELFTEST_RETRIES; i++) {
        if (net_poll(frame, &len)) {
            net_rx_dispatch(frame, len); /* parses + caches */
            if (arp_lookup(NET_GATEWAY_IP)) {
                log_write("e1000e.h: selftest success\n");
                return true;
            }
        }
        timer_sleep_ms(NET_SELFTEST_SLEEP_MS);
    }
    log_write("e1000e.h: selftest failed, timed out\n");
    return false;
}
