#ifndef CORE_NETWORK_E1000E_H
#define CORE_NETWORK_E1000E_H

#include <stdbool.h>
#include <stdint.h>
#include <core/version.h>

/* Intel 82574L (e1000e family) Driver
 * signature: PCI 8086:10D3
 */

/* codebase: 0.4.0 */

#define E1000_NAME      "Intel(R) PRO/1000E Gigabit Ethernet"

/* register offsets (BAR0) */
#define E1000_CTRL      0x0000
#define E1000_STATUS    0x0008
#define E1000_ICR       0x00C0
#define E1000_IMS       0x00D0
#define E1000_IMC       0x00D8
#define E1000_RCTL      0x0100
#define E1000_TCTL      0x0400
#define E1000_TIPG      0x0410
#define E1000_RDBAL     0x2800
#define E1000_RDBAH     0x2804
#define E1000_RDLEN     0x2808
#define E1000_RDH       0x2810
#define E1000_RDT       0x2818
#define E1000_TDBAL     0x3800
#define E1000_TDBAH     0x3804
#define E1000_TDLEN     0x3808
#define E1000_TDH       0x3810
#define E1000_TDT       0x3818
#define E1000_MTA       0x5200
#define E1000_RAL0      0x5400
#define E1000_RAH0      0x5404

/* CTRL bits */
#define E1000_CTRL_RST  (1u << 26)
#define E1000_CTRL_SLU  (1u << 6)
#define E1000_CTRL_ASDE (1u << 5)
#define E1000_CTRL_FRCSPD (1u << 11)
#define E1000_CTRL_FRCDPX (1u << 12)

/* STATUS bits */
#define E1000_STATUS_LU (1u << 1)

/* TCTL bits */
#define E1000_TCTL_EN   (1u << 1)
#define E1000_TCTL_PSP  (1u << 3)
#define E1000_TCTL_CT_SHIFT   4
#define E1000_TCTL_COLD_SHIFT 12

/* RCTL bits */
#define E1000_RCTL_EN   (1u << 1)
#define E1000_RCTL_BAM  (1u << 15)
#define E1000_RCTL_SZ_2048 (0u << 16)
#define E1000_RCTL_SECRC (1u << 26)

/* Legacy TX descriptor: 16 bytes, naturally aligned.
 * The 82574 requires TDBAL/RDBAL bits 3:0 == 0 (16-byte ring base) and a
 * 16-byte descriptor stride. Natural layout gives both; `packed` was
 * unnecessary and pessimized codegen (byte-wise loads/stores for
 * addr/length, no vectorized zeroing of the ring). */
struct e1000_tx_desc {
    uint64_t addr;      /* buffer physical address */
    uint16_t length;
    uint8_t  cso;
    uint8_t  cmd;
    uint8_t  status;
    uint8_t  css;
    uint16_t special;
};
_Static_assert(sizeof(struct e1000_tx_desc) == 16, "e1000e.h: e1000_tx_desc must be 16 bytes (82574 descriptor stride)");

/* Legacy RX descriptor: 16 bytes, naturally aligned. Same stride rules. */
struct e1000_rx_desc {
    uint64_t addr;      /* buffer physical address (driver fills) */
    uint16_t length;    /* frame length (NIC fills on DD) */
    uint16_t csum;
    uint8_t  status;    /* DD = bit 0 (NIC fills) */
    uint8_t  errors;
    uint16_t special;
};
_Static_assert(sizeof(struct e1000_rx_desc) == 16, "e1000e.h: e1000_rx_desc must be 16 bytes (82574 descriptor stride)");

#define E1000_RXD_STAT_DD  (1u << 0)
#define E1000_RXD_STAT_EOP (1u << 1)
#define E1000_TXD_CMD_EOP  (1u << 0)
#define E1000_TXD_CMD_IFCS (1u << 1)
#define E1000_TXD_CMD_RS   (1u << 3)
#define E1000_TXD_STAT_DD  (1u << 0)

/* ring sizing */
//#define E1000_TX_RING_DESC 8
//#define E1000_TX_BUF_SIZE  2048

/* driver state */
struct e1000e {
    uintptr_t bar0;                       /* virtual base of BAR0 */
    uint64_t  bar0_phys;
    uint8_t   mac[6];

    /* TX: tx_buf is one contiguous region, one E1000_TX_BUF_SIZE slice per desc.
     * Software owns [tx_clean, tx_tail); one slot always left empty. */
    struct e1000_tx_desc *tx_ring;
    uint64_t              tx_ring_phys;
    uint8_t              *tx_buf;
    uint64_t              tx_buf_phys;
    uint32_t              tx_tail;        /* next descriptor to fill */
    uint32_t              tx_clean;       /* oldest outstanding descriptor */
    bool                  tx_ready;

    /* RX */
    struct e1000_rx_desc *rx_ring;
    uint64_t              rx_ring_phys;
    uint8_t              *rx_buf;          /* contiguous, one slice per desc */
    uint64_t              rx_buf_phys;
    uint32_t              rx_tail;
    bool                  rx_ready;
};



bool e1000e_init    (struct e1000e *nic);
bool e1000e_reset   (struct e1000e *n);
void e1000e_read_mac(struct e1000e *n);
bool e1000e_tx_init (struct e1000e *n);
bool e1000e_rx_init (struct e1000e *n);
bool e1000e_rx_poll (struct e1000e *n, void *out, uint16_t *out_len);
bool e1000e_probe   (struct e1000e *n);
bool e1000e_send    (struct e1000e *n, const void *frame, uint16_t len);
uint32_t e1000e_tx_reap (struct e1000e *n);
void e1000e_build_arp(uint8_t *f, const uint8_t *our_mac, uint32_t our_ip, uint32_t target_ip);

bool net_selftest   (void);

#endif
