#ifndef CORE_CONFIG_H
#define CORE_CONFIG_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* codebase: 0.4.0 */
/* incorrect settings can result in unpredictable behaviors! */

/* general settings */
#define SYM_USE_PCI         true    /* use PCI probe */
#define SYM_USE_CRON        true    /* use cron deamon (requires rts, CMOS) */
#define SYM_USE_NETWORK     true    /* use ipv4 (icmp chat server, experimental) */

/* debugging */
#define SYM_SHOW_CHAT       true   /* verbosity, echo chat conversations */
#define SYM_SHOW_BOOTLOG    true    /* verbosity, echo bootlog */
#define SYM_VERBOSE         false   /* verbosity, kprintf() all log data */


/* CPU parameters
 * Ref: src/core/arch/cpu.c, cpu.h
 */
#define CPU_REBOOT_WAIT     10000000ULL     /* reset pulse pause */
#define CPU_RDSEED_MAX      100             /* cpu_rdseed64(), throttle */
#define CPU_USE_SSE         false           /* sse if available (see: MAKEFILE) */
#define CPU_TSC_FALLBACK    2500000000ull   /* best effort */

/* Cronjob settings
 * Ref: src/core/services/cronjob.h
  */
#define CRON_MAX        255u   /* max cronjobs */

/* Serial settings
 * Ref: src/core/arch/serial.h
 */
#define COM1            0x3F8
#define SERIAL_TX_HOLD  100000   /* spin-up */

/* PMM settings
 * Ref: src/core/pmm.h
 */
#define PMM_PAGE_SIZE   4096

/* VMM settings
 * Ref: src/core/vmm.h
 */
#define VMM_PAGE_SIZE 4096

/* HEAP settings
 * Ref: src/core/heap.h
 */
#define HEAP_CHUNK_SIZE     (256 * 1024)    /* 262144 */
#define HEAP_ALIGN          16
#define HEAP_MIN_BLOCK_SIZE HEAP_ALIGN

/* PIC settings
 * Ref: src/core/pic.h
 */
#define PIC_VECTOR_BASE 0x20
#define LAPIC_PROBE     true    /* use probe for lapic wire */

/* Timer settings
 * Ref: src/core/timer.h
 *
 * TIMER_HZ is the requested rate; the PIT divisor is an integer,
 * so the actual rate is PIT_FREQ / (PIT_FREQ / TIMER_HZ),
 * which is close to but not exactly TIMER_HZ. Query timer_hz() for the real value.
 */
#define TIMER_HZ        1000u
#define TIMER_MAX_TASKS 16u
#define PIT_FREQ        1193182ull        /* Hz, the PIT's input clock */
#define PIT_CH0         0x40
#define PIT_CMD         0x43

/* Display Muxer settings
 * Ref: src/core/services/display.c, display.h
 */
#define DISPLAY_MAX_CHANNELS 4  /* cap mux channels */
#define DISPLAY_CONSOLE      0  /* hardcode console */

/* Keyboard settings
 * Ref: src/core/dev/keyboard.c, keyboard.h
 */
#define KBD_IRQ        1u       /* kbd irq */
#define KBD_SPIN_LIMIT 5000     /* 5000 - 10k cycles */
#define KBD_PUBLISH_MS 250u     /* 100 - 250 ticks */
#define KBD_RING_SIZE  256u

/* Mouse settings
 * Ref: src/core/dev/mouse.c, mouse.h
 */
#define MOUSE_IRQ        12u    /* mouse irq */
#define MOUSE_SPIN_LIMIT 5000   /* 5000 - 10k cycles */
#define MOUSE_RING_SIZE  64u

/* Console settings
 * Ref: src/core/console.h
 */
#define CONSOLE_MAX_SUBS  8         /* maximum subscribers */
#define CONSOLE_LOG_SIZE  16384u    /* default is 16384 bytes, log kept in RAM for late-attaching consoles */
#define CONSOLE_BG        UINT32_C(0x000a0a0a)  /* default background color */
#define CONSOLE_FG        UINT32_C(0x0033ff66)  /* default foreground color */

/* VFS settings
 * Ref: src/core/vfs.h
 */
#define VFS_PATH_MAX 128    /* path length */
#define VFS_NAME_MAX 32     /* name length */

/* Klog settings
 * Ref: src/core/klog.h
 */
#define SYM_TSC_ENABLED     false  /* column ticks (TSC enabled) */
#define SYM_TAG_EMPTY       " "    /* column char (TSC disbaled, fallback) */

/* kernel message types */
#define SYM_TAG             "\x1b[0;95m[ KERN ]\x1b[0m"     // Bright Magenta
#define SYM_TAG_EXT         "\x1b[0;94m[ EXT  ]\x1b[0m"     // Bright Blue
#define SYM_TAG_INFO        "\x1b[0;37m[ INFO ]\x1b[0m"     // Standard White
#define SYM_TAG_WARNING     "\x1b[1;33;7m[ WARN ]\x1b[0m"   // Amber/Yellow inverted, bold
#define SYM_TAG_ERROR       "\x1b[1;91;7m[ ERR  ]\x1b[0m"   // Bright Red inverted, bold

/* kprintf formatter settings
 * Ref: src/core/kprintf.h
 */
#define KPRINTF_BUFFER_SIZE 128u    /* flush buffer */

/* Command dispatcher settings
 * Ref: src/core/cmd.h
 */
#define CMD_TOKEN_MAX       24u    /* longest single parameter, e.g. "[iterations:num]" */
#define CMD_MAX_ARGS        15     /* most arguments one command can take, SHELL_ARG_MAX = CMD_MAX_ARGS+1  */

/* Shell settings
 * Ref: src/core/shell.h
 */
#define SHELL_LINE_MAX      128u
#define SHELL_ARG_MAX       (CMD_MAX_ARGS + 1)

/* Extensions settings
 * Ref: src/core/ext.h
 * Extension load priority table
 */
enum ext_prio {
    EXT_PRIO_ALWAYS_FIRST   = 10,  // Always first in-line
    EXT_PRIO_CONSOLE        = 15,  // Output backends
    EXT_PRIO_DRIVER         = 20,  // Hardware drivers
    EXT_PRIO_FS             = 25,  // Filesystem
    EXT_PRIO_SERVICE        = 30,  // Shell applications
    EXT_PRIO_APPLET         = 35,  // Extension applications
};

/* Thread budget settings
 * Ref: src/core/loop.h
 */
#define LOOP_MAX_TASKS      16u

/* MMIO window in kernel VA. 2 MiB is enough for one NIC BAR0 (128 KiB)
 * plus headroom for future devices. Must not collide with the kernel
 * image (0xFFFFFFFF80000000) or HHDM (0xFFFF800000000000).
 * ref: /core/services/mmio.h, mmio.c
 * */
#define MMIO_MAX_REGIONS    32
#define MMIO_WINDOW_BASE    0xFFFFA00000000000ull
#define MMIO_WINDOW_SIZE    (2ull * 1024 * 1024)

/* PCI settings
 * Ref: src/core/dev/pci, catalog
 */
#define PCI_ADDR_PORT         0xCF8u
#define PCI_DATA_PORT         0xCFCu
#define PCI_VENDOR_ID_REG     0x00
#define PCI_DEVICE_ID_REG     0x02
#define PCI_COMMAND_REG       0x04
#define PCI_CLASS_REV_REG     0x08
#define PCI_HEADER_TYPE_REG   0x0C
#define PCI_BAR0_REG          0x10
#define PCI_CMD_IO_EN         (1u << 0)
#define PCI_CMD_MEM_EN        (1u << 1)
#define PCI_CMD_BUS_MASTER    (1u << 2)
#define PCI_ENABLE_BIT        0x80000000u
#define PCI_MAX_DEVICES       64
#define PCI_CATALOG_MAX_DEVS  64
#define PCI_CATALOG_NAME_LEN  48
#define PCI_CATALOG_MAX_BARS  6
#define PCI_CAP_ID_PM         0x01
#define PCI_CAP_ID_MSI        0x05
#define PCI_CAP_ID_PCIE       0x10
#define PCI_CAP_ID_MSIX       0x11

/* Network settings
 * Ref: src/core/network
 *
 * Setup host network:
 *   sudo ip tuntap add tap0 mode tap user $USER
 *   sudo ip addr add 10.0.2.1/24 dev tap0
 *   sudo ip link set tap0 up
 *
 */
#define NET_IP4(a,b,c,d) ((((uint32_t)(a) & 0xFFu) << 24) | (((uint32_t)(b) & 0xFFu) << 16) | (((uint32_t)(c) & 0xFFu) <<  8) |  ((uint32_t)(d) & 0xFFu))
#define NET_OUR_IP              NET_IP4(10, 0, 2, 15)   /* 10.0.2.15 */
#define NET_GATEWAY_IP          NET_IP4(10, 0, 2, 1)    /* Tap0: 10.0.2.1  */
#define NET_MTU                 1500u                   /* default */
#define NET_FRAME_MAX           2048u                   /* hard cap */
#define NET_FLUSH_PERIOD        10u                     /* flush period in ms */
#define NET_FLUSH_BUDGET        8
#define NET_RX_MAX_HANDLERS     8u
#define NET_DROP_LOG_LIMIT      8u
#define NET_SELFTEST_RETRIES    200
#define NET_SELFTEST_SLEEP_MS   10

/* Intel 82574L (e1000e family). PCI 8086:10D3.
 * driver tunables, ring sizes are descriptors, buffers are bytes.
 * TX needs only enough ring to cover a burst;
 * RX wants more so a slow drain doesn't drop frames. */
#define E1000_VENDOR        0x8086
#define E1000_DEVICE        0x10D3
#define E1000_TX_RING_DESC  32u         /* bump up to 64~ if you see ring underruns, TX/RX must be equal. */
#define E1000_RX_RING_DESC  32u
#define E1000_TX_BUF_SIZE   2048u
#define E1000_RX_BUF_SIZE   2048u

/* ARP */
#define ARP_CACHE_SIZE          16          /* fixed discrete cache */
#define ARP_ENTRY_TTL_MS        60000u      /* TTL in milliseconds */
#define ARP_OP_REQUEST          1           /* ARP header on the wire (big-endian), 28 bytes. */
#define ARP_OP_REPLY            2           /* ARP header on the wire (big-endian), 28 bytes. */
#define ARP_ETH_HDR_LEN         14u
#define ARP_IPV4_HDR_LEN        28u
#define ARP_FRAME_MIN_LEN       60u
#define ARP_TX_FAIL_LOG_LIMIT   4u

/* IPV4 */
#define IPV4_HDR_LEN            20u
#define IPV4_PROTO_ICMP         1u
#define IPV4_PROTO_TCP          6u
#define IPV4_PROTO_UDP          17u
#define IPV4_MAX_HANDLERS       4u
#define IPV4_DEFAULT_TTL        255u    /* TTL Signatures:
                                         * Linux / macOS / FreeBSD	            64
                                         * Windows (XP/Vista/7/10 and later)	128
                                         * Solaris / AIX / some BSDs	        255
                                         * Old Windows 95/98	                32
                                         */

/* ICMP */
#define ICMP_TYPE_ECHO_REPLY    0u
#define ICMP_TYPE_ECHO_REQUEST  8u
#define ICMP_HDR_LEN            8u

/* ICMPC */
#define MSG_BUFFER              256u
#define MSG_RING                64u
#define MSG_VERSION             1u
#define MSG_ASK                 1u
#define MSG_ANSWER              2u
#define MSG_FLAG_MORE           0x02u
#define MSG_BODY_LEN            256u
#define MSG_TEXT_MAX            224u
#define MSG_NICK_LEN            8u
#define GAP_MARKS               16u /* record keep by n-gaps */
/* Per-channel occupancy cap.
 * No single channel may hold more than this many slots in the shared ring,
 * so a burst on one channel cannot evict every other channel's history. */
#define MSG_RING_PER_CHANNEL_MAX (MSG_RING / 4u)


/* Seeds & Random
 * Ref: src/lib/seed.h, src/lib/random.h
 * Uses hardware (RDRAND, TSC) or pseudo random sources.*/

/* Fallback seed when neither RDRAND nor TSC jitter is available.
 * This is a BOOTSTRAP CONSTANT, not entropy, it exists so the pool is always initialized. */
#define SEED_FALLBACK        0x8F4A2C91E0B75D36ull

/* Pool size, must be > 0. A small ring (8–16 words) is plenty:
 * seed_pop() refills from seed_next() on demand, stirring doesn't consume words. */
#define SEED_RING_SIZE       8u
#define SEED_MIX64_HIGH      0xbf58476d1ce4e5b9ull   /* x ^= x >> 30; x *= HIGH */
#define SEED_MIX64_LOW       0x94d049bb133111ebull   /* x ^= x >> 27; x *= LOW */
#define SEED_DERIVATIVE      0x9E3779B97F4A7C15ull   /* folding, seed ^ (tag * deriv) */

/* Bus settings
 * Ref: src/core/bus.h, bus.c
 */
#define BUS_MAX_DEVICES 16u /* cap */
#define BUS_ABI_VERSION 1u /* ABI version of the bus_device contract */
enum bus_class {            /* device class table */
    BUS_CLASS_NULL          = 0,    /* null */
    BUS_CLASS_OUTPUT        = 1,    /* console.h */
    BUS_CLASS_INPUT         = 2,    /* keyboard.h */
    BUS_CLASS_TIMER         = 3,    /* timer.h */
    BUS_CLASS_CLOCK         = 4,    /* rtc.h */
    BUS_CLASS_STORAGE       = 5,    /* vfs.h */
    BUS_CLASS_COMP          = 6,    /* composite */
    BUS_CLASS_AUXILIARY     = 7,    /* utilities */
};

/* Fail at build */

_Static_assert(NET_FRAME_MAX >= E1000_RX_BUF_SIZE,           "config.h: NET_FRAME_MAX must hold a full RX descriptor buffer");
_Static_assert(E1000_TX_BUF_SIZE >= NET_FRAME_MAX,           "config.h: TX buffer must hold the largest transmit frame");
_Static_assert(NET_FRAME_MAX>=NET_MTU+ARP_ETH_HDR_LEN+4,     "config.h: NET_FRAME_MAX must hold a full MTU frame");
_Static_assert((PMM_PAGE_SIZE  & (PMM_PAGE_SIZE  - 1)) == 0, "config.h: PMM_PAGE_SIZE must be a power of two");
_Static_assert((VMM_PAGE_SIZE  & (VMM_PAGE_SIZE  - 1)) == 0, "config.h: VMM_PAGE_SIZE must be a power of two");
_Static_assert((HEAP_ALIGN     & (HEAP_ALIGN     - 1)) == 0, "config.h: HEAP_ALIGN must be a power of two");
_Static_assert(HEAP_ALIGN >= 8,                              "config.h: HEAP_ALIGN below 8 wastes header space");
_Static_assert(HEAP_MIN_BLOCK_SIZE == HEAP_ALIGN,            "config.h: HEAP_MIN_BLOCK_SIZE must equal HEAP_ALIGN");
_Static_assert(PMM_PAGE_SIZE == VMM_PAGE_SIZE,               "config.h: PMM and VMM must agree on page size");
_Static_assert(TIMER_MAX_TASKS > 0,                          "config.h: TIMER_MAX_TASKS must be positive");

#endif
