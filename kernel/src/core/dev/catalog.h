#ifndef CORE_DEV_PCICA_H
#define CORE_DEV_PCICA_H

/* PCI Catalog module
 * Analyzes the PCI devices on the host, fills in the full info about the device.
 * Should only be fired when pci.h has found anything.
 */

/* codebase: 0.3.0 */


#include <stdbool.h>
#include <stdint.h>
#include <core/version.h>
#include <core/dev/pci.h>

/* one BAR, fully decoded. */
typedef struct {
    uint8_t  index;         /* 0..5 */
    bool     present;       /* BAR read back non-zero, or size probe succeeded */
    bool     is_io;         /* I/O space (bit 0) vs memory (bit 0 clear) */
    bool     is_64;         /* memory BAR, bits 2:1 == 0b10 */
    bool     is_prefetch;   /* memory BAR, bit 3 */
    uint64_t base;          /* decoded base address (I/O: 16-bit port; mem: phys) */
    uint64_t size;          /* decoded size, 0 if unpopulated/unknown */
} pci_bar_t;

/* one catalogued device. */
typedef struct {
    /* identity */
    pci_device_t raw;                       /* the pci_device_t we started from */
    uint16_t     subsystem_vendor_id;
    uint16_t     subsystem_id;
    uint8_t      revision_id;

    /* names (strings live in a static table; pointers are stable) */
    const char  *vendor_name;               /* "Intel Corporation" or "Unknown vendor 0x8086" */
    const char  *device_name;               /* "82574L Gigabit Network Connection" or NULL */
    const char  *class_name;                /* "Ethernet controller" */
    const char  *subclass_name;             /* "Ethernet" */
    char         fallback_vendor[PCI_CATALOG_NAME_LEN];  /* if table lookup fails */

    /* BARs */
    pci_bar_t   bars[PCI_CATALOG_MAX_BARS];
    uint8_t     bar_count;                  /* number of slots consumed (64-bit uses 2) */

    /* interrupt routing */
    uint8_t      interrupt_line;            /* legacy INTx line (0..255, 0xFF = none) */
    uint8_t      interrupt_pin;             /* 1=INTA#, 2=INTB#, 3=INTC#, 4=INTD#, 0=none */
    bool         has_msi;
    bool         has_msix;
    bool         has_pcie;
    bool         has_pm;                    /* power management capability */
    bool         has_expansion_rom;

    /* current decode state */
    uint16_t     command;
    uint16_t     status;
} pci_entry_t;

/* Build the catalog from pci_discover()'s results. Call once, after
 * pci_discover(). Idempotent: a second call rebuilds. */
void pci_catalog_build(void);

uint16_t              pci_catalog_count(void);
const pci_entry_t    *pci_catalog_get(uint16_t index);
const pci_entry_t    *pci_catalog_find_id(uint16_t vendor, uint16_t device);
const pci_entry_t    *pci_catalog_find_class(uint8_t cls, uint8_t sub, uint8_t prog_if);

/* debug  */
void pci_catalog_report(void);
void pci_catalog_report_entry(const pci_entry_t *e);

#endif /* CORE_DEV_PCI_CATALOG_H */
