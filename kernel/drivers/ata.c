#include <ucs/io.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* ATA primary IDE registers (ports 0x1F0-0x1F7) */
#define ATA_PORT_DATA      0x1F0
#define ATA_PORT_ERROR     0x1F1
#define ATA_PORT_SECTORS   0x1F2
#define ATA_PORT_LBA0      0x1F3
#define ATA_PORT_LBA1      0x1F4
#define ATA_PORT_LBA2      0x1F5
#define ATA_PORT_DRIVE      0x1F6
#define ATA_PORT_STATUS    0x1F7
#define ATA_STATUS_DRQ     0x08
#define ATA_STATUS_BUSY    0x80
#define ATA_STATUS_ERR     0x01
#define ATA_CMD_READ_SECTORS 0x20

/* Wait for the ATA controller to become ready (not busy) */
static bool ata_wait_ready(void)
{
    for (;;) {
        uint8_t status = inb(ATA_PORT_STATUS);
        if (!(status & ATA_STATUS_BUSY))
            return true;
    }
}

/* Wait for DRQ (data ready for read) */
static bool ata_wait_drq(void)
{
    for (;;) {
        uint8_t status = inb(ATA_PORT_STATUS);
        if (status & ATA_STATUS_DRQ)
            return true;
    }
}

/* Read SECTORS sectors starting at LBA (28-bit) into buf (physical
 * address, identity-mapped). buf must be at least SECTORS*512 bytes. */
bool ata_read(uint32_t lba, uint32_t sectors, void *buf)
{
    uint16_t *p = (uint16_t *)buf;

    /* Select drive (0) and set LBA bits 24..27 for drive select */
    outb(ATA_PORT_DRIVE, 0xE0 | ((lba >> 24) & 0x0F));

    if (!ata_wait_ready())
        return false;

    /* 400ns delay: read alternate status 4 times */
    for (int i = 0; i < 4; i++)
        (void)inb(0x3F6);

    /* Write sector count */
    outb(ATA_PORT_SECTORS, (uint8_t)sectors);

    /* Write LBA low byte, mid byte, high byte */
    outb(ATA_PORT_LBA0, (uint8_t)(lba & 0xFF));
    outb(ATA_PORT_LBA1, (uint8_t)((lba >> 8) & 0xFF));
    outb(ATA_PORT_LBA2, (uint8_t)((lba >> 16) & 0xFF));

    /* Issue READ SECTORS */
    outb(ATA_PORT_STATUS, ATA_CMD_READ_SECTORS);

    /* Read sectors */
    for (uint32_t i = 0; i < sectors; i++) {
        if (!ata_wait_drq())
            return false;
        /* Read 256 bytes (512 bits / 2) via INSW */
        uint16_t count = 256;
        for (uint16_t j = 0; j < count; j++)
            p[i * count + j] = inw(ATA_PORT_DATA);
    }
    return true;
}
