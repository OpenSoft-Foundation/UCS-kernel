#pragma once

#include <stdint.h>
#include <stddef.h>

/* Legacy virtio-net (PCI vendor 0x1af4, device 0x1000) minimal driver.
 * Provides Ethernet frame TX/RX over virtio queues. */

/* Initialize virtio-net; returns 0 on success, -1 if no device. */
int virtio_net_init(void);

/* Returns 1 if a virtio-net device is present and initialized. */
int virtio_net_present(void);

/* Send an Ethernet frame. Returns 0 on success. */
int virtio_net_tx(const void *frame, size_t len);

/* Poll for a received frame. Returns bytes received, 0 if none, negative on error.
 * Caller provides a buffer of at least 1514+ bytes. */
int virtio_net_rx(void *buf, size_t cap);

/* MAC address (6 bytes) of the NIC. */
const uint8_t *virtio_net_mac(void);