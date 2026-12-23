#ifndef CORE_DEV_PCI_H
#define CORE_DEV_PCI_H

#include <stdint.h>
#include <core/version.h>

/* codebase: 0.4.0 */

typedef struct {
    uint8_t  bus;
    uint8_t  device;
    uint8_t  function;
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t  class_code;
    uint8_t  subclass;
    uint8_t  prog_if;
    uint8_t  header_type;
    uint32_t bar0;
} pci_device_t;

typedef void (*pci_device_cb_t)(const pci_device_t *dev, void *ctx);

uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset);
uint16_t pci_read16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset);
uint8_t  pci_read8(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset);

//void pci_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t val);
bool pci_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t val);
void pci_write16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint16_t val);
void pci_write8(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint8_t val);

void pci_scan(pci_device_cb_t cb, void *ctx);
void pci_init(void);

int  pci_find_device(uint16_t vendor_id, uint16_t device_id, pci_device_t *out);
int  pci_find_class(uint8_t class_code, uint8_t subclass, uint8_t prog_if, pci_device_t *out);
uint64_t pci_get_bar_size(const pci_device_t *dev, uint8_t bar_offset);

bool pci_discover(void);
uint16_t pci_device_count(void);
//void pci_report(void);
const pci_device_t *pci_get_device(uint16_t index);

#endif /* CORE_DEV_PCI_H */
