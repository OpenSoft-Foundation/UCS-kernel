#ifndef ATA_H
#define ATA_H

#include <stdint.h>
#include <stdbool.h>

/* Read SECTORS sectors starting at LBA (28-bit) into buf.
 * buf must be at least SECTORS*512 bytes. */
bool ata_read(uint32_t lba, uint32_t sectors, void *buf);

#endif