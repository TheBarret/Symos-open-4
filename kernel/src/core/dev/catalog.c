#include <stdbool.h>
#include <stdint.h>
#include <core/arch/cpu.h>
#include <core/dev/pci.h>
#include <core/dev/catalog.h>
#include <core/kprintf.h>
#include <core/klog.h>
#include <core/services/logger.h>

/* codenase: 0.3.0 */

static pci_entry_t g_cat[PCI_CATALOG_MAX_DEVS];
static uint16_t    g_cat_count;

/* vendor names. Only vendors we actually expect to see. */
static const struct { uint16_t id; const char *name; } pci_vendors[] = {
    { 0x8086, "Intel Corporation" },
    { 0x1234, "QEMU / Bochs" },
    { 0x1AF4, "Red Hat / Virtio" },
    { 0x10DE, "NVIDIA" },
    { 0x1002, "AMD / ATI" },
    { 0x1022, "AMD" },
    { 0x10EC, "Realtek" },
    { 0x14E4, "Broadcom" },
};

/* device names: keyed by (vendor, device). */
static const struct { uint16_t vid, did; const char *name; } pci_devices[] = {
    { 0x8086, 0x29C0, "82P35 Express DRAM Controller" },
    { 0x8086, 0x10D3, "82574L Gigabit Network Connection" },
    { 0x8086, 0x2918, "ICH9 LPC Interface Controller" },
    { 0x8086, 0x2922, "ICH9 AHCI SATA Controller" },
    { 0x8086, 0x2930, "ICH9 SMBus Controller" },
    { 0x1234, 0x1111, "QEMU Virtual Video Controller" },
    { 0x1AF4, 0x1000, "Virtio Network Device" },
    { 0x1AF4, 0x1001, "Virtio Block Device" },
};

/* Class names (top byte of class register). */
static const char *pci_class_names[0x14] = {
    [0x00] = "Unclassified",
    [0x01] = "Mass Storage Controller",
    [0x02] = "Network Controller",
    [0x03] = "Display Controller",
    [0x04] = "Multimedia Controller",
    [0x05] = "Memory Controller",
    [0x06] = "Bridge",
    [0x07] = "Communication Controller",
    [0x08] = "System Peripheral",
    [0x09] = "Input Device Controller",
    [0x0A] = "Docking Station",
    [0x0B] = "Processor",
    [0x0C] = "Serial Bus Controller",
    [0x0D] = "Wireless Controller",
    [0x0E] = "Intelligent Controller",
    [0x0F] = "Satellite Communication Controller",
    [0x10] = "Encryption Controller",
    [0x11] = "Signal Processing Controller",
    [0x12] = "Processing Accelerator",
    [0x13] = "Non-Essential Instrumentation",
};


/* BAR decode */

static void decode_one_bar(pci_entry_t *e, uint8_t slot) {
    const pci_device_t *r = &e->raw;
    uint8_t off = (uint8_t)(PCI_BAR0_REG + slot * 4u);

    uint32_t lo = pci_read32(r->bus, r->device, r->function, off);
    if (lo == 0) return;                     /* unpopulated */

    pci_bar_t *b = &e->bars[slot];
    b->index   = slot;
    b->present = true;
    b->is_io   = (lo & 0x01u) != 0u;

    if (b->is_io) {
        b->base = (uint64_t)(lo & ~0x03u);   /* 16-bit port, bits 1:0 reserved */
        b->size = 0;                         /* not decoded; caller can use pci_get_bar_size */
        return;
    }

    b->is_prefetch = (lo & 0x08u) != 0u;
    b->is_64       = ((lo & 0x06u) == 0x04u);

    if (b->is_64 && slot == 5) {
        /* BAR5 cannot be 64-bit; treat as 32-bit to avoid reading CIS ptr */
        b->is_64 = false;
    }

    uint64_t base = (uint64_t)(lo & 0xFFFFFFF0u);
    if (b->is_64) {
        uint32_t hi = pci_read32(r->bus, r->device, r->function, (uint8_t)(off + 4u));
        base |= ((uint64_t)hi << 32);
    }
    b->base = base;

    /* Size: only probe if the caller will care. pci_get_bar_size
     * disables decode during the probe, which is safe but not free.
     * We do it here so the catalog is self-contained. */
    b->size = pci_get_bar_size(r, off);
}

static void pci_catalog_decode_bars(pci_entry_t *e) {
    uint8_t count = 0;
    for (uint8_t slot = 0; slot < PCI_CATALOG_MAX_BARS; ) {
        uint8_t off = (uint8_t)(PCI_BAR0_REG + slot * 4u);
        uint32_t lo = pci_read32(e->raw.bus, e->raw.device, e->raw.function, off);
        if (lo != 0) {
            decode_one_bar(e, slot);
            if (e->bars[slot].is_64) {
                count += 2;
                slot  += 2;
                continue;
            }
        }
        count++;
        slot++;
    }
    e->bar_count = count;
}

/* capability walk, MSI / MSI-X / PCIe / PM */

#define PCI_CAP_ID_PM      0x01
#define PCI_CAP_ID_MSI     0x05
#define PCI_CAP_ID_PCIE    0x10
#define PCI_CAP_ID_MSIX    0x11

static void pci_catalog_walk_caps(pci_entry_t *e) {
    const pci_device_t *r = &e->raw;

    /* status bit 4 = capabilities list present */
    if ((e->status & (1u << 4)) == 0) return;

    uint8_t ptr = pci_read8(r->bus, r->device, r->function, 0x34) & 0xFCu;
    uint8_t guard = 0;
    while (ptr != 0 && guard++ < 48) {
        uint8_t id   = pci_read8(r->bus, r->device, r->function, ptr);
        uint8_t next = pci_read8(r->bus, r->device, r->function, (uint8_t)(ptr + 1)) & 0xFCu;
        switch (id) {
            case PCI_CAP_ID_PM:   e->has_pm   = true; break;
            case PCI_CAP_ID_MSI:  e->has_msi  = true; break;
            case PCI_CAP_ID_MSIX: e->has_msix = true; break;
            case PCI_CAP_ID_PCIE: e->has_pcie = true; break;
        }
        if (next <= ptr) break;   /* malformed or loop */
        ptr = next;
    }
}

/* lookup */

static const char *pci_lookup_subclass(uint8_t cls, uint8_t sub) {
    switch ((uint16_t)(cls << 8) | sub) {
        /* 0x01 Mass Storage */
        case 0x0100: return "SCSI Controller";
        case 0x0101: return "IDE Controller";
        case 0x0106: return "SATA Controller (AHCI)";
        case 0x0108: return "NVMe Controller";
        /* 0x02 Network */
        case 0x0200: return "Ethernet Controller";
        case 0x0280: return "Other Network Controller";
        /* 0x03 Display */
        case 0x0300: return "VGA Compatible Controller";
        case 0x0302: return "3D Controller";
        /* 0x06 Bridge */
        case 0x0600: return "Host Bridge";
        case 0x0601: return "ISA Bridge";
        case 0x0604: return "PCI-to-PCI Bridge";
        case 0x0608: return "Other Bridge";
        /* 0x0C Serial Bus */
        case 0x0C03: return "USB Controller";
        case 0x0C05: return "SMBus Controller";
        default:     return "Unknown subclass";
    }
}

/* find */

/* Top-level class name. Index into a sparse table; out-of-range or* unpopulated slots return "Unknown class". */
static const char *pci_lookup_class(uint8_t cls) {
    if (cls < sizeof pci_class_names / sizeof pci_class_names[0] &&
        pci_class_names[cls] != 0) {
        return pci_class_names[cls];
    }
    return "Unknown class";
}

/* vendor name */
static const char *pci_lookup_vendor(uint16_t vid, char *fallback, size_t cap) {
    for (size_t i = 0; i < sizeof pci_vendors / sizeof pci_vendors[0]; i++) {
        if (pci_vendors[i].id == vid) return pci_vendors[i].name;
    }
    ksnprintf(fallback, cap, "Vendor 0x%04x", vid);
    return fallback;
}

/* Device name. Returns NULL if unknown; the caller's print path already handles NULL by omitting the name. */
static const char *pci_lookup_device(uint16_t vid, uint16_t did) {
    for (size_t i = 0; i < sizeof pci_devices / sizeof pci_devices[0]; i++) {
        if (pci_devices[i].vid == vid && pci_devices[i].did == did)
            return pci_devices[i].name;
    }
    return 0;
}

const pci_entry_t *pci_catalog_find_id(uint16_t vendor, uint16_t device) {
    for (uint16_t i = 0; i < g_cat_count; i++) {
        if (g_cat[i].raw.vendor_id == vendor && g_cat[i].raw.device_id == device)
            return &g_cat[i];
    }
    return 0;
}

const pci_entry_t *pci_catalog_find_class(uint8_t cls, uint8_t sub, uint8_t prog_if) {
    for (uint16_t i = 0; i < g_cat_count; i++) {
        if (g_cat[i].raw.class_code == cls &&
            g_cat[i].raw.subclass   == sub &&
            g_cat[i].raw.prog_if    == prog_if)
            return &g_cat[i];
    }
    return 0;
}

/* make catalog of pci report (copy + enrich) */

void pci_catalog_build(void) {
    g_cat_count = 0;
    uint16_t n = pci_device_count();
    log_write("catalog.h: pci_catalog_build()\n");
    if (n > PCI_CATALOG_MAX_DEVS) n = PCI_CATALOG_MAX_DEVS;

    for (uint16_t i = 0; i < n; i++) {
        const pci_device_t *raw = pci_get_device(i);
        if (!raw) continue;

        pci_entry_t *e = &g_cat[g_cat_count];
        e->raw = *raw;

        /* header fields */
        e->revision_id = pci_read8(raw->bus, raw->device, raw->function, 0x08);
        e->subsystem_vendor_id = pci_read16(raw->bus, raw->device, raw->function, 0x2C);
        e->subsystem_id        = pci_read16(raw->bus, raw->device, raw->function, 0x2E);
        e->command             = pci_read16(raw->bus, raw->device, raw->function, PCI_COMMAND_REG);
        e->status              = pci_read16(raw->bus, raw->device, raw->function, 0x06);

        /* interrupt routing (legacy) */
        e->interrupt_line = pci_read8(raw->bus, raw->device, raw->function, 0x3C);
        e->interrupt_pin  = pci_read8(raw->bus, raw->device, raw->function, 0x3D);

        /* names */
        e->vendor_name   = pci_lookup_vendor(raw->vendor_id, e->fallback_vendor,
                                             sizeof(e->fallback_vendor));
        e->device_name   = pci_lookup_device(raw->vendor_id, raw->device_id);
        e->class_name    = pci_lookup_class(raw->class_code);
        e->subclass_name = pci_lookup_subclass(raw->class_code, raw->subclass);

        /* BARs */
        pci_catalog_decode_bars(e);

        /* capabilities */
        pci_catalog_walk_caps(e);

        g_cat_count++;
    }
    klog("• CATALOG  [OK] %u pci device(s) analyzed\n", (unsigned)g_cat_count);
    log_write("catalog.h: finished, %u device(s) analyzed\n", (unsigned)g_cat_count);
}

/* debug */

void pci_catalog_report_entry(const pci_entry_t *e) {
    if (!e) return;
    const pci_device_t *r = &e->raw;

    log_write("     - %02x:%02x.%u %s %s\n",
            r->bus, r->device, r->function,
            e->vendor_name ? e->vendor_name : "undefined",
            e->device_name ? e->device_name : "");
    klog("  •─[%02x:%02x.%u] %s %s\n",
            r->bus, r->device, r->function,
            e->vendor_name ? e->vendor_name : "undefined",
            e->device_name ? e->device_name : "");
}
void pci_catalog_report(void) {
    for (uint16_t i = 0; i < g_cat_count; i++) {
        pci_catalog_report_entry(&g_cat[i]);
    }
}
