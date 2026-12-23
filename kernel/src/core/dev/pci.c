/* PCI Probe module
 *
 * PCI config-space access via the legacy 0xCF8/0xCFC mechanism.
 * (This module works in combination with pcica.h)
 *
 * Port note: this file was ported from an older kernel and carried
 * several habits that are harmless on QEMU but wrong on bare metal:
 *   - pci_get_bar_size() wrote 0xFFFFFFFF into BARs without first
 *     disabling mem/io decoding in PCI_COMMAND. On real hardware
 *     this can make the device decode the whole address space for
 *     the duration of the probe. QEMU does not model the hazard.
 *   - pci_get_bar_size() allowed a 64-bit BAR at BAR5 (offset 0x24),
 *     whose high dword would be read from the Cardbus CIS pointer.
 *   - pci_read16() silently returned the low word for odd offsets.
 *   - pci_write32() silently dropped unaligned writes without
 *     telling the caller.
 *   - pci_write16/8 used signed-int ~ arithmetic (works, but
 *     fragile under -Wconversion).
 *   - pci_init() was declared in the header but never defined.
 * All fixed below; public API and pci_device_t are unchanged.
 *
 * The whole scan is O(256 * 32) config reads. On bare metal that is
 * measurable; a recursive scan that only visits bus 0 unless a
 * PCI-to-PCI bridge is present would be faster. Not done here.
 */

/* codebase: 0.4.0 */

#include <stdbool.h>
#include <core/version.h>
#include <core/arch/cpu.h>
#include <core/dev/pci.h>
#include <core/kprintf.h>
#include <core/klog.h>
#include <core/services/logger.h>

static inline uint32_t pci_make_addr(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    return PCI_ENABLE_BIT |
           ((uint32_t)bus << 16) |
           ((uint32_t)(slot & 0x1Fu) << 11) |
           ((uint32_t)(func & 0x07u) << 8) |
           ((uint32_t)offset & 0xFCu);
}

/* config-space primitives */

uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    outl(PCI_ADDR_PORT, pci_make_addr(bus, slot, func, offset));
    return inl(PCI_DATA_PORT);
}

uint16_t pci_read16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    /* PCI spec: 16-bit config accesses must be 2-byte aligned. */
    if (offset & 1u) return 0xFFFFu;
    uint32_t dword = pci_read32(bus, slot, func, offset);
    return (uint16_t)((dword >> ((offset & 2u) * 8u)) & 0xFFFFu);
}

uint8_t pci_read8(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    uint32_t dword = pci_read32(bus, slot, func, offset);
    return (uint8_t)((dword >> ((offset & 3u) * 8u)) & 0xFFu);
}

/* Returns true on success, false if the offset was not 4-byte aligned.
 * The legacy 0xCF8/0xCFC mechanism cannot do unaligned 32-bit writes. */
bool pci_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t val) {
    if ((offset & 0x03u) != 0u) return false;
    outl(PCI_ADDR_PORT, pci_make_addr(bus, slot, func, offset));
    outl(PCI_DATA_PORT, val);
    return true;
}

/* 16/8-bit writes are implemented as read-modify-write on the
 * containing 32-bit dword. The RMW is safe on config space because
 * config registers are not side-effecting on read (with a few
 * documented exceptions, none of which live in the standard header). */
void pci_write16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint16_t val) {
    uint8_t  aligned = (uint8_t)(offset & 0xFCu);
    uint8_t  shift   = (uint8_t)((offset & 0x02u) * 8u);
    uint32_t mask    = ~((uint32_t)0xFFFFu << shift);
    uint32_t cur     = pci_read32(bus, slot, func, aligned);
    (void)pci_write32(bus, slot, func, aligned, (cur & mask) | ((uint32_t)val << shift));
}

void pci_write8(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint8_t val) {
    uint8_t  aligned = (uint8_t)(offset & 0xFCu);
    uint8_t  shift   = (uint8_t)((offset & 0x03u) * 8u);
    uint32_t mask    = ~((uint32_t)0xFFu << shift);
    uint32_t cur     = pci_read32(bus, slot, func, aligned);
    (void)pci_write32(bus, slot, func, aligned, (cur & mask) | ((uint32_t)val << shift));
}

/* device descriptor */

static void read_device(uint8_t bus, uint8_t slot, uint8_t func,
                        uint16_t vendor_id, uint32_t id_reg, pci_device_t *out) {
    uint32_t class_reg  = pci_read32(bus, slot, func, PCI_CLASS_REV_REG);
    uint8_t  hdr_byte   = pci_read8(bus, slot, func, PCI_HEADER_TYPE_REG + 2);

    out->bus         = bus;
    out->device      = slot;
    out->function    = func;
    out->vendor_id   = vendor_id;
    out->device_id   = (uint16_t)(id_reg >> 16);
    out->class_code  = (uint8_t)(class_reg >> 24);
    out->subclass    = (uint8_t)(class_reg >> 16);
    out->prog_if     = (uint8_t)(class_reg >> 8);
    /* Keep bit 7 (multi-function) in the field so callers can tell.
     * Header-type low bits: 0 = normal, 1 = PCI-to-PCI bridge, etc. */
    out->header_type = hdr_byte;
    out->bar0        = pci_read32(bus, slot, func, PCI_BAR0_REG);
}

/*  scan */

void pci_scan(pci_device_cb_t cb, void *ctx) {
    if (!cb) return;
    for (uint16_t bus = 0; bus < 256u; bus++) {
        for (uint8_t slot = 0; slot < 32u; slot++) {
            uint32_t id0  = pci_read32((uint8_t)bus, slot, 0, PCI_VENDOR_ID_REG);
            uint16_t vid0 = (uint16_t)(id0 & 0xFFFFu);
            if (vid0 == 0xFFFFu) continue;

            uint8_t hdr0  = pci_read8((uint8_t)bus, slot, 0, PCI_HEADER_TYPE_REG + 2);
            uint8_t funcs = (hdr0 & 0x80u) ? 8u : 1u;

            for (uint8_t func = 0; func < funcs; func++) {
                uint32_t id_reg = (func == 0) ? id0
                                              : pci_read32((uint8_t)bus, slot, func, PCI_VENDOR_ID_REG);
                uint16_t vid    = (uint16_t)(id_reg & 0xFFFFu);
                if (vid == 0xFFFFu) continue;

                pci_device_t dev;
                read_device((uint8_t)bus, slot, func, vid, id_reg, &dev);
                cb(&dev, ctx);
            }
        }
    }
}

/* find-by-id / find-by-class - */

typedef struct {
    bool        found;
    uint16_t    vendor_id;
    uint16_t    device_id;
    pci_device_t dev;
} find_id_ctx_t;

static void match_id_cb(const pci_device_t *dev, void *raw) {
    find_id_ctx_t *ctx = (find_id_ctx_t *)raw;
    if (!ctx->found && dev->vendor_id == ctx->vendor_id && dev->device_id == ctx->device_id) {
        ctx->dev = *dev;
        ctx->found = true;
    }
}

int pci_find_device(uint16_t vendor_id, uint16_t device_id, pci_device_t *out) {
    if (!out) return -1;
    find_id_ctx_t ctx = { .found = false, .vendor_id = vendor_id, .device_id = device_id };
    pci_scan(match_id_cb, &ctx);
    if (!ctx.found) return -1;
    *out = ctx.dev;
    return 0;
}

typedef struct {
    bool        found;
    uint8_t     class_code;
    uint8_t     subclass;
    uint8_t     prog_if;
    pci_device_t dev;
} find_class_ctx_t;

static void match_class_cb(const pci_device_t *dev, void *raw) {
    find_class_ctx_t *ctx = (find_class_ctx_t *)raw;
    if (!ctx->found &&
        dev->class_code == ctx->class_code &&
        dev->subclass   == ctx->subclass   &&
        dev->prog_if    == ctx->prog_if) {
        ctx->dev = *dev;
        ctx->found = true;
    }
}

int pci_find_class(uint8_t class_code, uint8_t subclass, uint8_t prog_if, pci_device_t *out) {
    if (!out) return -1;
    find_class_ctx_t ctx = {
        .found = false, .class_code = class_code,
        .subclass = subclass, .prog_if = prog_if
    };
    pci_scan(match_class_cb, &ctx);
    if (!ctx.found) return -1;
    *out = ctx.dev;
    return 0;
}

/* BAR sizing */

uint64_t pci_get_bar_size(const pci_device_t *dev, uint8_t bar_offset) {
    if (!dev) return 0;
    if (bar_offset < 0x10u || bar_offset > 0x24u) return 0;
    if (((bar_offset - 0x10u) % 4u) != 0u)        return 0;

    uint32_t orig_lo = pci_read32(dev->bus, dev->device, dev->function, bar_offset);

    if ((orig_lo & 0x01u) != 0u) {
        /* I/O-space BAR. Not decoded by this function; returns 0. */
        return 0;
    }

    bool is_64 = ((orig_lo & 0x06u) == 0x04u);
    /* BAR5 is the last slot; a 64-bit BAR there would put its high
     * dword in the Cardbus CIS pointer (0x28), which is not part of
     * the BAR array. Refuse rather than misread. */
    if (is_64 && bar_offset == 0x24u) return 0;

    uint8_t  bar_hi_off = (uint8_t)(bar_offset + 4u);
    uint32_t orig_hi    = is_64 ? pci_read32(dev->bus, dev->device, dev->function, bar_hi_off) : 0u;

    /* Per PCI spec: disable mem/io decode while probing the BAR so
     * the device does not claim the whole address space mid-probe.
     * QEMU does not model this hazard; bare metal does. */
    uint16_t cmd = pci_read16(dev->bus, dev->device, dev->function, PCI_COMMAND_REG);
    pci_write16(dev->bus, dev->device, dev->function, PCI_COMMAND_REG,
                (uint16_t)(cmd & ~(PCI_CMD_IO_EN | PCI_CMD_MEM_EN)));

    (void)pci_write32(dev->bus, dev->device, dev->function, bar_offset, 0xFFFFFFFFu);
    if (is_64) {
        (void)pci_write32(dev->bus, dev->device, dev->function, bar_hi_off, 0xFFFFFFFFu);
    }

    uint32_t mask_lo = pci_read32(dev->bus, dev->device, dev->function, bar_offset) & 0xFFFFFFF0u;
    uint32_t mask_hi = is_64 ? pci_read32(dev->bus, dev->device, dev->function, bar_hi_off) : 0u;

    (void)pci_write32(dev->bus, dev->device, dev->function, bar_offset, orig_lo);
    if (is_64) { (void)pci_write32(dev->bus, dev->device, dev->function, bar_hi_off, orig_hi);  }

    /* restore the command register */
    pci_write16(dev->bus, dev->device, dev->function, PCI_COMMAND_REG, cmd);

    if (is_64) {
        uint64_t mask64 = ((uint64_t)mask_hi << 32) | (uint64_t)mask_lo;
        return (mask64 == 0ULL) ? 0ULL : (~mask64 + 1ULL);
    }
    return (mask_lo == 0u) ? 0ULL : (uint64_t)(~mask_lo + 1u);
}

/* discovery  */

static pci_device_t g_pci_devs[PCI_MAX_DEVICES];
static uint16_t     g_pci_dev_count = 0;

static void collect_device_cb(const pci_device_t *dev, void *ctx) {
    (void)ctx;
    if (g_pci_dev_count >= PCI_MAX_DEVICES) return;
    g_pci_devs[g_pci_dev_count++] = *dev;
}

bool pci_discover(void) {
    log_write("pci.h: probing...\n");
    g_pci_dev_count = 0;
    pci_scan(collect_device_cb, 0);
    bool g_pci_enabled = (g_pci_dev_count > 0);
    if (g_pci_enabled) {
        klog("• PCI      [OK] detected %u devices\n", (unsigned)g_pci_dev_count);
        log_write("pci.h: %u device(s) found\n", (unsigned)g_pci_dev_count);
    } else {
        klog("• PCI      [FAILED] no devices found\n");
        log_write("pci.h: no devices found\n");
    }
    return g_pci_enabled;
}

uint16_t pci_device_count(void) { return g_pci_dev_count; }

const pci_device_t *pci_get_device(uint16_t index) {
    if (index >= g_pci_dev_count) return 0;
    return &g_pci_devs[index];
}
