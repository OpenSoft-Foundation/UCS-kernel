#include <ucs/pci.h>
#include <ucs/io.h>
#include <ucs/kprintf.h>

static uint32_t pci_addr(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset)
{
    return (1u << 31) |
           ((uint32_t)bus   << 16) |
           ((uint32_t)dev   << 11) |
           ((uint32_t)func  <<  8) |
           (offset & 0xFC);
}

uint32_t pci_config_read32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset)
{
    outl(PCI_CONFIG_ADDRESS, pci_addr(bus, dev, func, offset));
    return inl(PCI_CONFIG_DATA);
}

void pci_config_write32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint32_t value)
{
    outl(PCI_CONFIG_ADDRESS, pci_addr(bus, dev, func, offset));
    outl(PCI_CONFIG_DATA, value);
}

uint16_t pci_config_read16(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset)
{
    uint32_t v = pci_config_read32(bus, dev, func, offset & 0xFC);
    return (uint16_t)((v >> ((offset & 2) * 8)) & 0xFFFF);
}

uint8_t pci_config_read8(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset)
{
    uint32_t v = pci_config_read32(bus, dev, func, offset & 0xFC);
    return (uint8_t)((v >> ((offset & 3) * 8)) & 0xFF);
}

static void fill_device(struct pci_device *d, uint8_t bus, uint8_t dev, uint8_t func)
{
    d->bus = bus; d->dev = dev; d->func = func;
    d->vendor_id = pci_config_read16(bus, dev, func, 0x00);
    d->device_id = pci_config_read16(bus, dev, func, 0x02);
    d->class_code = pci_config_read8 (bus, dev, func, 0x0B);
    d->subclass   = pci_config_read8 (bus, dev, func, 0x0A);
    d->prog_if    = pci_config_read8 (bus, dev, func, 0x09);
    d->header_type= pci_config_read8 (bus, dev, func, 0x0E);
    for (int i = 0; i < 6; i++)
        d->bar[i] = pci_config_read32(bus, dev, func, 0x10 + i*4);
    d->irq_line = pci_config_read8(bus, dev, func, 0x3C);
    d->irq_pin  = pci_config_read8(bus, dev, func, 0x3D);
}

void pci_enumerate(pci_enum_fn cb, void *arg)
{
    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t dev = 0; dev < 32; dev++) {
            for (uint8_t func = 0; func < 8; func++) {
                uint16_t vid = pci_config_read16((uint8_t)bus, dev, func, 0x00);
                if (vid == 0xFFFF)
                    continue;
                /* Only func 0 unless multi-function. */
                if (func > 0) {
                    uint8_t ht = pci_config_read8((uint8_t)bus, dev, 0, 0x0E);
                    if (!(ht & 0x80))
                        break;
                }
                struct pci_device d;
                fill_device(&d, (uint8_t)bus, dev, func);
                cb(&d, arg);
            }
        }
    }
}

int pci_find_device(uint16_t vendor_id, uint16_t device_id, struct pci_device *out)
{
    int found = 0;
    /* Use a small closure via static. */
    struct { uint16_t v, d; struct pci_device *o; int *f; } ctx = { vendor_id, device_id, out, &found };
    /* We can't easily pass ctx; do manual scan. */
    for (uint16_t bus = 0; bus < 256 && !found; bus++) {
        for (uint8_t dev = 0; dev < 32 && !found; dev++) {
            for (uint8_t func = 0; func < 8 && !found; func++) {
                uint16_t vid = pci_config_read16((uint8_t)bus, dev, func, 0x00);
                if (vid == 0xFFFF) {
                    if (func == 0) break;
                    continue;
                }
                if (func > 0) {
                    uint8_t ht = pci_config_read8((uint8_t)bus, dev, 0, 0x0E);
                    if (!(ht & 0x80)) break;
                }
                uint16_t did = pci_config_read16((uint8_t)bus, dev, func, 0x02);
                if (vid == vendor_id && did == device_id) {
                    fill_device(out, (uint8_t)bus, dev, func);
                    found = 1;
                }
            }
        }
    }
    (void)ctx;
    return found ? 0 : -1;
}

static void print_one(const struct pci_device *d, void *arg)
{
    (void)arg;
    kprintf("PCI: %02x:%02x.%x %04x:%04x class=%02x/%02x\n",
            d->bus, d->dev, d->func, d->vendor_id, d->device_id,
            d->class_code, d->subclass);
}

void pci_print_devices(void)
{
    kprintf("PCI: enumerating...\n");
    pci_enumerate(print_one, NULL);
}

void pci_enable_device(const struct pci_device *dev)
{
    /* Command register at 0x04. */
    uint16_t cmd = pci_config_read16(dev->bus, dev->dev, dev->func, 0x04);
    cmd |= (1 << 0); /* IO space */
    cmd |= (1 << 1); /* Memory space */
    cmd |= (1 << 2); /* Bus master */
    pci_config_write32(dev->bus, dev->dev, dev->func, 0x04, cmd);
}