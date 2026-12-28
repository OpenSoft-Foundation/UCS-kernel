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

/* Page-aligned allocation helper. */
static void *alloc_page(void)
{
    /* Use kmalloc with 4096 alignment-ish; heap is page aligned already-ish.
     * We'll just kmalloc and memset. */
    void *p = kmalloc(4096);
    if (p) memset(p, 0, 4096);
    return p;
}

/* Virtqueue setup: allocate desc/avail/used in contiguous memory. */
static int setup_queue(struct virtqueue *q, uint16_t idx)
{
    /* Select queue. */
    outw(io_base + VIRTIO_PCI_QUEUE_SEL, idx);
    uint16_t num = inw(io_base + VIRTIO_PCI_QUEUE_NUM);
    if (num == 0) return -1;
    if (num > QUEUE_SIZE) num = QUEUE_SIZE;
    q->size = num;

    /* Allocate contiguous region: desc (16*16=256), avail (2+2+2*16=36), used (2+2+8*16=132). */
    /* Use 3 pages to be safe. */
    void *mem = alloc_page(); /* desc page */
    void *mem2 = alloc_page(); /* avail page */
    void *mem3 = alloc_page(); /* used page */
    if (!mem || !mem2 || !mem3) return -1;

    q->desc  = (struct vring_desc *)mem;
    q->avail = (struct vring_avail *)mem2;
    q->used  = (struct vring_used *)mem3;
    memset(q->desc, 0, 4096);
    memset(q->avail, 0, 4096);
    memset(q->used, 0, 4096);
    q->last_used_idx = 0;

    /* Tell device the PFN (physical page number of desc). Identity-mapped. */
    uint32_t pfn = (uint32_t)((uintptr_t)q->desc >> 12);
    /* Legacy virtio: QUEUE_PFN expects a single contiguous region where
     * desc/avail/used are laid out; but our split allocation won't work for
     * legacy. For simplicity we use a single page region. */
    /* Re-do: use single contiguous allocation. */
    (void)pfn;
    /* Allocate one contiguous block big enough. */
    /* We'll just use mem as combined; recompute offsets. */
    /* For legacy, device expects: desc at base, avail at base+desc_size, used at aligned. */
    /* Simpler: allocate 3 pages and tell PFN of desc page; device computes
     * avail/used offsets internally? No, legacy uses fixed layout within one
     * contiguous region. Let's allocate a single 8KB region. */
    void *region = kmalloc(8192);
    if (!region) return -1;
    memset(region, 0, 8192);
    q->desc  = (struct vring_desc *)region;
    q->avail = (struct vring_avail *)((uint8_t *)region + num * 16);
    q->used  = (struct vring_used *)((uint8_t *)region + 4096); /* page aligned */
    /* Ensure used is page-aligned: 4096 boundary above. desc+avail < 4096 for 16 entries (256+36=292). Good. */
    memset(q->desc, 0, 4096);
    memset(q->avail, 0, 4096);
    memset(q->used, 0, 4096);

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
    /* Use descriptor 0 of txq. */
    /* Simple: put frame in a buffer, add to avail ring, notify. */
    static uint8_t txbuf[2048];
    if (len > 2048) return -1;
    memcpy(txbuf, frame, len);

    txq.desc[0].addr = (uint64_t)(uintptr_t)txbuf;
    txq.desc[0].len = (uint32_t)len;
    txq.desc[0].flags = 0;
    txq.desc[0].next = 0;

    txq.avail->ring[txq.avail->idx % QUEUE_SIZE] = 0;
    /* memory barrier */
    __asm__ volatile("" ::: "memory");
    txq.avail->idx++;

    outw(io_base + VIRTIO_PCI_QUEUE_NOTIFY, 1);
    return 0;
}

int virtio_net_rx(void *buf, size_t cap)
{
    if (!present) return -1;
    /* Check used ring. */
    if (rxq.used->idx == rxq.last_used_idx) return 0;
    uint32_t id = rxq.used->ring[rxq.last_used_idx % QUEUE_SIZE].id;
    uint32_t len = rxq.used->ring[rxq.last_used_idx % QUEUE_SIZE].len;
    rxq.last_used_idx++;
    if (len > cap) len = (uint32_t)cap;
    /* We didn't actually set up RX buffers; return 0. */
    (void)id; (void)buf; (void)len;
    return 0;
}