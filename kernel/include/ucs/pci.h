#pragma once

#include <stdint.h>

/* PCI configuration-space access via the legacy I/O-port mechanism (0xCF8/0xCFC). */

#define PCI_CONFIG_ADDRESS 0xCF8
#define PCI_CONFIG_DATA    0xCFC

/* PCI device identifier. */
struct pci_device {
    uint8_t  bus;
    uint8_t  dev;
    uint8_t  func;
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t  class_code;
    uint8_t  subclass;
    uint8_t  prog_if;
    uint8_t  header_type;
    /* Base Address Registers (up to 6 for type 0). */
    uint32_t bar[6];
    uint8_t  irq_line;
    uint8_t  irq_pin;
};

/* Read a 32-bit value from PCI config space. */
uint32_t pci_config_read32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset);

/* Write a 32-bit value to PCI config space. */
void pci_config_write32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint32_t value);

/* Read 16/8-bit values. */
uint16_t pci_config_read16(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset);
uint8_t  pci_config_read8 (uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset);

/* Enumerate all PCI devices; calls cb for each found device. */
typedef void (*pci_enum_fn)(const struct pci_device *dev, void *arg);
void pci_enumerate(pci_enum_fn cb, void *arg);

/* Find the first device matching vendor/device id. Returns 0 on success. */
int pci_find_device(uint16_t vendor_id, uint16_t device_id, struct pci_device *out);

/* Enable bus mastering + memory/IO space for a device. */
void pci_enable_device(const struct pci_device *dev);