#include <ucs/virtio_net.h>
#include <ucs/pci.h>
#include <ucs/io.h>
#include <ucs/kprintf.h>
#include <ucs/heap.h>
#include <ucs/string.h>
#include <ucs/pmm.h>

/* Legacy virtio PCI I/O registers (offsets from BAR0). */
#define VIRTIO_PCI_HOST_FEATURES  0
#define VIRTIO_PCI_GUEST_FEATURES 4
#define VIRTIO_PCI_QUEUE_PFN      8
#define VIRTIO_PCI_QUEUE_NUM      12
#define VIRTIO_PCI_QUEUE_SEL      14
#define VIRTIO_PCI_QUEUE_NOTIFY   16
#define VIRTIO_PCI_STATUS         18
#define VIRTIO_PCI_ISR            19

#define VIRTIO_CONFIG_S_ACKNOWLEDGE  1
#define VIRTIO_CONFIG_S_DRIVER       2
#define VIRTIO_CONFIG_S_DRIVER_OK    4
#define VIRTIO_CONFIG_S_FAILED       128

#define VIRTIO_NET_F_MAC  (1ULL << 5)

/* Virtqueue descriptor flags. */
#define VRING_DESC_F_NEXT     1
#define VRING_DESC_F_WRITE    2

/* Queue sizes. */
#define QUEUE_SIZE 16

/* Descriptor. */
struct vring_desc {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} __attribute__((packed));

struct vring_avail {
    uint16_t flags;
    uint16_t idx;
    uint16_t ring[QUEUE_SIZE];
} __attribute__((packed));

struct vring_used_elem {
    uint32_t id;
    uint32_t len;
} __attribute__((packed));

struct vring_used {
    uint16_t flags;
    uint16_t idx;
    struct vring_used_elem ring[QUEUE_SIZE];
} __attribute__((packed));

/* Virtqueue. */
struct virtqueue {
    uint16_t size;
    struct vring_desc  *desc;
    struct vring_avail *avail;
    struct vring_used  *used;
    uint16_t last_used_idx;
    /* For TX we need a buffer; for RX a set of buffers. */
};

static struct pci_device net_dev;
static uint16_t io_base;
static int present = 0;
static uint8_t mac[6];

static struct virtqueue rxq, txq;

/* RX buffers: one per descriptor, 2048 bytes each (enough for an Ethernet
 * frame). virtio_net owns these; net.c reads them via virtio_net_rx_poll(). */
static uint8_t rx_bufs[QUEUE_SIZE][2048];
static uint16_t tx_next = 0;   /* next tx descriptor slot to use */

/* Virtqueue regions: desc + avail + used for each queue, carved out of a
 * static area so they never come out of the general heap (which stays clean
 * for kmalloc/kfree users such as heaptest). Each region is one 4 KiB page. */
static uint8_t vq_regions[2][4096];
static int vq_region_next;

/* Post a single RX buffer to the RX virtqueue so the device can DMA frames
 * into it. */
static void virtio_net_post_rx_buf(uint16_t idx)
{
    rxq.desc[idx].addr  = (uint64_t)(uintptr_t)rx_bufs[idx];
    rxq.desc[idx].len   = 2048;
    rxq.desc[idx].flags = VRING_DESC_F_WRITE;
    rxq.desc[idx].next  = 0;
    /* Ensure descriptor writes are visible before we publish avail->idx. */
    __asm__ volatile("" ::: "memory");
    rxq.avail->ring[rxq.avail->idx % rxq.size] = idx;
    __asm__ volatile("" ::: "memory");
    rxq.avail->idx++;
}

/* Virtqueue setup: allocate desc/avail/used in one contiguous region and tell
 * the device its physical page number. */
static int setup_queue(struct virtqueue *q, uint16_t idx)
{
    /* Select queue. */
    outw(io_base + VIRTIO_PCI_QUEUE_SEL, idx);
    uint16_t num = inw(io_base + VIRTIO_PCI_QUEUE_NUM);
    if (num == 0) return -1;
    if (num > QUEUE_SIZE) num = QUEUE_SIZE;
    q->size = num;

    /* Legacy virtio expects a single contiguous region holding desc, avail
     * and used. desc: 16*16=256 bytes, avail: 2+2+2*16=36 bytes, used:
     * 2+2+8*16=132 bytes. All well under one 4 KiB page. Carve regions out
     * of a static area so they never come out of the general heap. */
    if (vq_region_next >= 2)
        return -1;
    void *region = vq_regions[vq_region_next++];
    memset(region, 0, 4096);

    q->desc  = (struct vring_desc *)region;
    q->avail = (struct vring_avail *)((uint8_t *)region + q->size * 16);
    q->used  = (struct vring_used *)((uint8_t *)region + 4096 - sizeof(struct vring_used));
    memset(q->desc, 0, 4096);
    memset(q->avail, 0, 4096);
    memset(q->used, 0, 4096);
    q->last_used_idx = 0;

    /* Tell the device the PFN of the (identity-mapped) contiguous region. */
    outl(io_base + VIRTIO_PCI_QUEUE_PFN, (uint32_t)((uintptr_t)region >> 12));
    return 0;
}

int virtio_net_init(void)
{
    if (pci_find_device(0x1af4, 0x1000, &net_dev) != 0) {
        /* Try modern id. */
        if (pci_find_device(0x1af4, 0x1041, &net_dev) != 0) {
            return -1;
        }
    }
    pci_enable_device(&net_dev);

    /* Determine I/O base from BAR0. */
    uint32_t bar0 = net_dev.bar[0];
    if (bar0 & 1) {
        io_base = (uint16_t)(bar0 & ~3);
    } else {
        /* Memory-mapped; not supported in this minimal impl. */
        kprintf("virtio-net: MMIO BAR not supported\n");
        return -1;
    }

    /* Reset device. */
    outb(io_base + VIRTIO_PCI_STATUS, 0);
    /* Acknowledge + driver. */
    outb(io_base + VIRTIO_PCI_STATUS, VIRTIO_CONFIG_S_ACKNOWLEDGE);
    outb(io_base + VIRTIO_PCI_STATUS, VIRTIO_CONFIG_S_ACKNOWLEDGE | VIRTIO_CONFIG_S_DRIVER);

    /* Read features. */
    uint32_t features = inl(io_base + VIRTIO_PCI_HOST_FEATURES);
    (void)features;
    /* Negotiate: accept MAC feature. */
    uint32_t guest_features = 0;
    if (features & VIRTIO_NET_F_MAC) guest_features |= VIRTIO_NET_F_MAC;
    outl(io_base + VIRTIO_PCI_GUEST_FEATURES, guest_features);

    /* Read MAC from config space (offset 0 in device config, after PCI regs at 0x14?).
     * Legacy virtio-net config: MAC at offset 0 of device-specific config (PCI offset 0x14 for I/O). */
    /* Device config starts at offset 20 (0x14) for legacy. */
    for (int i = 0; i < 6; i++)
        mac[i] = inb(io_base + 0x14 + i);

    /* Setup RX queue (0) and TX queue (1). */
    if (setup_queue(&rxq, 0) != 0) { kprintf("virtio-net: rx queue setup failed\n"); return -1; }
    if (setup_queue(&txq, 1) != 0) { kprintf("virtio-net: tx queue setup failed\n"); return -1; }

    /* Post RX buffers so the device can DMA frames into them. */
    for (uint16_t i = 0; i < rxq.size; i++)
        virtio_net_post_rx_buf(i);
    outw(io_base + VIRTIO_PCI_QUEUE_NOTIFY, 0);

    /* Mark driver OK. */
    outb(io_base + VIRTIO_PCI_STATUS,
         VIRTIO_CONFIG_S_ACKNOWLEDGE | VIRTIO_CONFIG_S_DRIVER | VIRTIO_CONFIG_S_DRIVER_OK);

    present = 1;
    kprintf("virtio-net: initialized, MAC %02x:%02x:%02x:%02x:%02x:%02x\n",
            mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return 0;
}

int virtio_net_present(void) { return present; }

const uint8_t *virtio_net_mac(void) { return mac; }

int virtio_net_tx(const void *frame, size_t len)
{
    if (!present) return -1;
    if (len > 2048) return -1;

    /* Use the next tx descriptor slot, cycling through the ring. Frames are
     * passed by pointer; the caller must keep the buffer alive until the
     * device consumes it (low-traffic use, so overwriting is acceptable). */
    uint16_t slot = tx_next % txq.size;

    txq.desc[slot].addr  = (uint64_t)(uintptr_t)frame;
    txq.desc[slot].len   = (uint32_t)len;
    txq.desc[slot].flags = 0;
    txq.desc[slot].next  = 0;
    __asm__ volatile("" ::: "memory");
    txq.avail->ring[txq.avail->idx % txq.size] = slot;
    __asm__ volatile("" ::: "memory");
    txq.avail->idx++;

    tx_next++;
    outw(io_base + VIRTIO_PCI_QUEUE_NOTIFY, 1);
    return 0;
}

/* Poll for a received frame. Returns the number of bytes received and sets
 * *out to point at the frame (in virtio_net-owned storage, valid until the
 * next poll). Returns 0 if no frame is available, -1 if not initialized. */
int virtio_net_rx_poll(const uint8_t **out)
{
    if (!present) return -1;
    if (out) *out = NULL;
    if (rxq.used->idx == rxq.last_used_idx)
        return 0;

    uint16_t id = rxq.used->ring[rxq.last_used_idx % rxq.size].id;
    uint32_t len = rxq.used->ring[rxq.last_used_idx % rxq.size].len;
    rxq.last_used_idx++;

    if (out) *out = rx_bufs[id];

    /* Re-post the buffer so the device can reuse it, then notify. */
    virtio_net_post_rx_buf(id);
    outw(io_base + VIRTIO_PCI_QUEUE_NOTIFY, 0);

    return (int)len;
}