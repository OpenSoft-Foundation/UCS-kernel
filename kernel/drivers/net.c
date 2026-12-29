#include <ucs/net.h>
#include <ucs/virtio_net.h>
#include <ucs/kprintf.h>
#include <ucs/string.h>
#include <ucs/timer.h>
#include <ucs/cpu.h>
#include <stdbool.h>

/* ------------------------------------------------------------------ */
/* Byte-order helpers (x86 is little-endian; network is big-endian).  */
/* ------------------------------------------------------------------ */

static uint16_t htons(uint16_t x)
{
    return (uint16_t)(((x & 0xFFu) << 8) | (x >> 8));
}

static uint16_t ntohs(uint16_t x)
{
    return htons(x);
}

/* ------------------------------------------------------------------ */
/* Static IP configuration (QEMU user-networking defaults).           */
/* ------------------------------------------------------------------ */

uint8_t net_ip_addr[4]    = { 10, 0, 2, 15 };
uint8_t net_ip_netmask[4] = { 255, 255, 255, 0 };
uint8_t net_ip_gateway[4] = { 10, 0, 2, 2  };
uint8_t net_ip_broadcast[4] = { 10, 0, 2, 255 };
uint8_t net_hw_addr[6];

/* ------------------------------------------------------------------ */
/* ARP table: IP -> MAC mapping, fixed-size.                          */
/* ------------------------------------------------------------------ */

#define ARP_TABLE_SIZE 8

struct arp_entry {
    uint8_t ip[4];
    uint8_t mac[6];
    int valid;
};

static struct arp_entry arp_table[ARP_TABLE_SIZE];

static void arp_table_init(void)
{
    memset(arp_table, 0, sizeof(arp_table));
}

/* Find an entry by IP. Returns index or -1. */
static int arp_table_find(const uint8_t ip[4])
{
    int first_free = -1;
    for (int i = 0; i < ARP_TABLE_SIZE; i++) {
        if (!arp_table[i].valid) {
            if (first_free < 0)
                first_free = i;
            continue;
        }
        if (ipv4_eq(arp_table[i].ip, ip))
            return i;
    }
    return first_free;   /* -1 if full, else index of a free slot */
}

static void arp_table_add(const uint8_t ip[4], const uint8_t mac[6])
{
    int idx = arp_table_find(ip);
    if (idx < 0)
        return;          /* table full */
    int was_valid = arp_table[idx].valid;
    memcpy(arp_table[idx].ip, ip, 4);
    memcpy(arp_table[idx].mac, mac, 6);
    arp_table[idx].valid = 1;
    if (!was_valid) {
        kprintf("net: ARP table: %u.%u.%u.%u at %02x:%02x:%02x:%02x:%02x:%02x\n",
                ip[0], ip[1], ip[2], ip[3],
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }
}

static int arp_table_lookup(const uint8_t ip[4], uint8_t mac[6])
{
    int idx = arp_table_find(ip);
    if (idx < 0 || !arp_table[idx].valid)
        return -1;
    memcpy(mac, arp_table[idx].mac, 6);
    return 0;
}

/* ------------------------------------------------------------------ */
/* IP helpers.                                                        */
/* ------------------------------------------------------------------ */

int ipv4_aton(const char *str, uint8_t out[4])
{
    if (!str || !out)
        return 0;
    unsigned int vals[4] = { 0, 0, 0, 0 };
    int part = 0;
    const char *p = str;
    while (*p) {
        if (part >= 4)
            return 0;
        if (*p >= '0' && *p <= '9') {
            vals[part] = vals[part] * 10u + (unsigned int)(*p - '0');
            if (vals[part] > 255u)
                return 0;
        } else if (*p == '.') {
            if (part == 0 && p == str)
                return 0;
            part++;
        } else {
            return 0;
        }
        p++;
    }
    if (part != 3)
        return 0;
    for (int i = 0; i < 4; i++)
        out[i] = (uint8_t)vals[i];
    return 1;
}

int ipv4_ntoa(const uint8_t ip[4], char *out, size_t outsz)
{
    if (!ip || !out || outsz < 16)
        return -1;
    int n = ksnprintf(out, outsz, "%u.%u.%u.%u",
                      ip[0], ip[1], ip[2], ip[3]);
    return (n < 0 || (size_t)n >= outsz) ? -1 : 0;
}

int ipv4_eq(const uint8_t a[4], const uint8_t b[4])
{
    return memcmp(a, b, 4) == 0;
}

/* ------------------------------------------------------------------ */
/* Checksum (one's complement over 16-bit words).                     */
/* ------------------------------------------------------------------ */

static uint16_t checksum_sum(const void *data, size_t len, uint32_t sum)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t i = 0;
    while (i + 1 < len) {
        sum += (uint32_t)((uint16_t)p[i] | ((uint16_t)p[i + 1] << 8));
        i += 2;
    }
    if (i < len)
        sum += (uint32_t)p[i];
    while (sum >> 16)
        sum = (sum & 0xFFFFu) + (sum >> 16);
    return (uint16_t)sum;
}

static uint16_t checksum16(const void *data, size_t len)
{
    return (uint16_t)~checksum_sum(data, len, 0);
}

/* ------------------------------------------------------------------ */
/* Ethernet output.                                                   */
/* ------------------------------------------------------------------ */

/* Build an Ethernet header + payload and hand it to virtio-net TX.
 * dst: 6-byte destination MAC. ethertype in host byte order. */
static int eth_output(const uint8_t dst[6], uint16_t ethertype,
                      const void *payload, size_t len)
{
    if (len > 1500) {
        kprintf("net: frame too large (%zu bytes)\n", len);
        return -1;
    }
    uint8_t frame[1514];
    struct eth_hdr *eh = (struct eth_hdr *)frame;
    memcpy(eh->dst, dst, 6);
    memcpy(eh->src, net_hw_addr, 6);
    eh->type = htons(ethertype);
    memcpy(frame + sizeof(struct eth_hdr), payload, len);

    if (virtio_net_tx(frame, sizeof(struct eth_hdr) + len) != 0) {
        kprintf("net: virtio_net_tx failed\n");
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* ARP.                                                               */
/* ------------------------------------------------------------------ */

static void arp_output(const uint8_t target_ip[4], const uint8_t target_mac[6],
                       uint16_t op)
{
    struct arp_hdr ah;
    memset(&ah, 0, sizeof(ah));
    ah.htype = htons(1);          /* Ethernet */
    ah.ptype = htons(ETH_TYPE_IP);/* IPv4 */
    ah.hlen  = 6;
    ah.plen  = 4;
    ah.oper  = htons(op);
    memcpy(ah.sha, net_hw_addr, 6);
    memcpy(ah.spa, net_ip_addr, 4);
    memcpy(ah.tha, target_mac, 6);
    memcpy(ah.tpa, target_ip, 4);

    const uint8_t *dst = target_mac;
    uint8_t bcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    if (op == ARP_OP_REQUEST)
        dst = bcast;   /* ARP requests are broadcast */

    eth_output(dst, ETH_TYPE_ARP, &ah, sizeof(ah));
}

void net_arp_request(const uint8_t target_ip[4])
{
    uint8_t bcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    arp_output(target_ip, bcast, ARP_OP_REQUEST);
}

static void arp_input(const uint8_t *pkt, size_t len)
{
    if (len < sizeof(struct arp_hdr))
        return;
    const struct arp_hdr *ah = (const struct arp_hdr *)pkt;

    if (ntohs(ah->htype) != 1 || ntohs(ah->ptype) != ETH_TYPE_IP ||
        ah->hlen != 6 || ah->plen != 4)
        return;

    /* Learn the sender's IP->MAC mapping. */
    arp_table_add(ah->spa, ah->sha);

    /* Only handle requests targeted at us. */
    if (ntohs(ah->oper) == ARP_OP_REPLY) {
        return;
    }
    if (ntohs(ah->oper) != ARP_OP_REQUEST)
        return;
    if (!ipv4_eq(ah->tpa, net_ip_addr))
        return;

    kprintf("net: ARP request for %u.%u.%u.%u from %u.%u.%u.%u\n",
            ah->tpa[0], ah->tpa[1], ah->tpa[2], ah->tpa[3],
            ah->spa[0], ah->spa[1], ah->spa[2], ah->spa[3]);

    /* Send an ARP reply directly back to the sender. */
    arp_output(ah->spa, ah->sha, ARP_OP_REPLY);
}

/* ------------------------------------------------------------------ */
/* ICMP echo reply (ping).                                            */
/* ------------------------------------------------------------------ */

static void icmp_echo_reply(const uint8_t *pkt, size_t len,
                            const uint8_t src_ip[4])
{
    if (len < sizeof(struct icmp_hdr))
        return;
    const struct icmp_hdr *ic = (const struct icmp_hdr *)pkt;
    if (ic->type != ICMP_ECHO_REQUEST)
        return;

    /* Build echo reply by copying the request and flipping the type,
     * then recomputing the ICMP checksum. We reuse the same buffer. */
    uint8_t buf[1500];
    if (len > sizeof(buf))
        len = sizeof(buf);
    memcpy(buf, pkt, len);
    struct icmp_hdr *icr = (struct icmp_hdr *)buf;
    icr->type = ICMP_ECHO_REPLY;
    icr->code = 0;
    icr->checksum = 0;
    icr->checksum = checksum16(buf, len);
    kprintf("net: ICMP echo reply to %u.%u.%u.%u\n",
            src_ip[0], src_ip[1], src_ip[2], src_ip[3]);
    net_ip_send(src_ip, IP_PROTO_ICMP, buf, len);
}

/* ------------------------------------------------------------------ */
/* IPv4.                                                              */
/* ------------------------------------------------------------------ */

/* Determine next-hop IP: dst if on the local subnet, else the gateway. */
static void ip_next_hop(const uint8_t dst[4], uint8_t nh[4])
{
    int local = 1;
    for (int i = 0; i < 4; i++) {
        if ((dst[i] & net_ip_netmask[i]) !=
            (net_ip_addr[i] & net_ip_netmask[i])) {
            local = 0;
            break;
        }
    }
    memcpy(nh, local ? dst : net_ip_gateway, 4);
}

int net_ip_send(const uint8_t dst_ip[4], uint8_t proto,
                const void *payload, size_t len)
{
    uint8_t nh[4];
    ip_next_hop(dst_ip, nh);

    uint8_t nh_mac[6];
    if (arp_table_lookup(nh, nh_mac) != 0) {
        /* We don't know the next-hop MAC yet; send an ARP probe so the
         * reply populates the table. The caller can retry. */
        kprintf("net: ARP probe for next-hop %u.%u.%u.%u before sending\n",
                nh[0], nh[1], nh[2], nh[3]);
        net_arp_request(nh);
        return -1;
    }

    uint8_t frame[1500];
    struct ip_hdr *ih = (struct ip_hdr *)frame;
    if (sizeof(*ih) + len > sizeof(frame)) {
        kprintf("net: ip packet too large\n");
        return -1;
    }
    memset(ih, 0, sizeof(*ih));
    ih->ver_ihl  = 0x45;               /* IPv4, 20-byte header */
    ih->tos      = 0;
    ih->tot_len  = htons((uint16_t)(sizeof(*ih) + len));
    ih->id       = htons(0x1234);
    ih->frag_off = 0;
    ih->ttl      = 64;
    ih->proto    = proto;
    ih->check    = 0;
    memcpy(ih->src, net_ip_addr, 4);
    memcpy(ih->dst, dst_ip, 4);
    ih->check    = ~checksum16(ih, sizeof(*ih));
    memcpy(frame + sizeof(*ih), payload, len);

    return eth_output(nh_mac, ETH_TYPE_IP, frame, sizeof(*ih) + len);
}

/* ------------------------------------------------------------------ */
/* ICMP echo request (ping).                                          */
/* ------------------------------------------------------------------ */

static uint16_t ping_seq = 0;
static uint16_t ping_id = 0xABCD;

/* Send one ICMP echo request and wait (blocking, polling the NIC) for the
 * echo reply. Returns 0 on success, -1 on failure/timeout. */
int net_ping(const uint8_t dst_ip[4])
{
    if (!virtio_net_present())
        return -1;

    uint8_t nh[4];
    ip_next_hop(dst_ip, nh);

    uint8_t nh_mac[6];
    if (arp_table_lookup(nh, nh_mac) != 0) {
        net_arp_request(nh);
        kprintf("net: ping %u.%u.%u.%u: resolving %u.%u.%u.%u\n",
                dst_ip[0], dst_ip[1], dst_ip[2], dst_ip[3],
                nh[0], nh[1], nh[2], nh[3]);
        return -1;
    }

    uint16_t seq = ++ping_seq;
    uint8_t buf[64];
    memset(buf, 0xAA, sizeof(buf));
    struct icmp_hdr *ic = (struct icmp_hdr *)buf;
    ic->type = ICMP_ECHO_REQUEST;
    ic->code = 0;
    ic->checksum = 0;
    ic->id = htons(ping_id);
    ic->seq = htons(seq);
    size_t plen = sizeof(buf);
    ic->checksum = checksum16(buf, plen);

    if (net_ip_send(dst_ip, IP_PROTO_ICMP, buf, plen) != 0)
        return -1;

    /* Poll for the echo reply for up to 2 seconds. */
    uint64_t start = timer_ticks();
    uint64_t deadline = start + 2ULL * timer_hz();
    for (;;) {
        const uint8_t *frame;
        int len = virtio_net_rx_poll(&frame);
        if (len > 0 &&
            len >= (int)(sizeof(struct eth_hdr) + sizeof(struct ip_hdr) +
                         sizeof(struct icmp_hdr))) {
            const struct eth_hdr *eh = (const struct eth_hdr *)frame;
            if (ntohs(eh->type) == ETH_TYPE_IP) {
                const struct ip_hdr *ih =
                    (const struct ip_hdr *)(frame + sizeof(*eh));
                if (ih->proto == IP_PROTO_ICMP &&
                    ipv4_eq(ih->src, dst_ip) &&
                    ipv4_eq(ih->dst, net_ip_addr)) {
                    const struct icmp_hdr *icr =
                        (const struct icmp_hdr *)((const uint8_t *)ih +
                                                  sizeof(*ih));
                    if (icr->type == ICMP_ECHO_REPLY &&
                        ntohs(icr->id) == ping_id &&
                        ntohs(icr->seq) == seq) {
                        uint64_t rtt_ms =
                            ((timer_ticks() - start) * 1000ULL) / timer_hz();
                        kprintf("net: %u.%u.%u.%u: icmp_seq=%u ttl=%u time=%llu ms\n",
                                dst_ip[0], dst_ip[1], dst_ip[2], dst_ip[3],
                                seq, ih->ttl,
                                (unsigned long long)rtt_ms);
                        return 0;
                    }
                }
            }
        }
        if (timer_ticks() >= deadline) {
            kprintf("net: %u.%u.%u.%u: ping seq=%u timeout\n",
                    dst_ip[0], dst_ip[1], dst_ip[2], dst_ip[3], seq);
            return -1;
        }
        cpu_idle();
    }
}

static void ip_input(const uint8_t *pkt, size_t len)
{
    if (len < sizeof(struct ip_hdr))
        return;
    const struct ip_hdr *ih = (const struct ip_hdr *)pkt;

    if ((ih->ver_ihl >> 4) != 4)
        return;
    if (ih->check != 0 && checksum16(ih, sizeof(*ih)) != 0)
        return;   /* bad checksum */

    /* Only accept packets addressed to us or the broadcast. */
    if (!ipv4_eq(ih->dst, net_ip_addr) &&
        !ipv4_eq(ih->dst, net_ip_broadcast))
        return;

    kprintf("net: IPv4 %u.%u.%u.%u -> %u.%u.%u.%u proto=%u len=%u\n",
            ih->src[0], ih->src[1], ih->src[2], ih->src[3],
            ih->dst[0], ih->dst[1], ih->dst[2], ih->dst[3],
            ih->proto, ntohs(ih->tot_len));

    const uint8_t *payload = pkt + sizeof(*ih);
    size_t payload_len = len - sizeof(*ih);

    switch (ih->proto) {
    case IP_PROTO_ICMP:
        icmp_echo_reply(payload, payload_len, ih->src);
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Initialization and poll.                                           */
/* ------------------------------------------------------------------ */

void net_init(void)
{
    const uint8_t *mac = virtio_net_mac();
    memcpy(net_hw_addr, mac, 6);
    arp_table_init();

    kprintf("net: static IP %u.%u.%u.%u/24, gateway %u.%u.%u.%u, MAC %02x:%02x:%02x:%02x:%02x:%02x\n",
            net_ip_addr[0], net_ip_addr[1], net_ip_addr[2], net_ip_addr[3],
            net_ip_gateway[0], net_ip_gateway[1], net_ip_gateway[2], net_ip_gateway[3],
            net_hw_addr[0], net_hw_addr[1], net_hw_addr[2],
            net_hw_addr[3], net_hw_addr[4], net_hw_addr[5]);

    /* Probe the gateway so its MAC is known for outbound traffic. */
    net_arp_request(net_ip_gateway);
}

void net_poll(void)
{
    if (!virtio_net_present())
        return;
    const uint8_t *frame;
    int len = virtio_net_rx_poll(&frame);
    if (len <= 0)
        return;
    if (len < (int)sizeof(struct eth_hdr))
        return;
    const struct eth_hdr *eh = (const struct eth_hdr *)frame;
    uint16_t type = ntohs(eh->type);
    const uint8_t *payload = frame + sizeof(*eh);
    size_t plen = (size_t)(len - sizeof(*eh));

    switch (type) {
    case ETH_TYPE_ARP:
        arp_input(payload, plen);
        break;
    case ETH_TYPE_IP:
        ip_input(payload, plen);
        break;
    default:
        break;
    }
}
