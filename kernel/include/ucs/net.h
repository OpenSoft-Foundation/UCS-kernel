#pragma once

#include <stdint.h>
#include <stddef.h>

/* Minimal TCP/IP stack: Ethernet -> ARP -> IPv4, with ICMP/echo on top.
 *
 * Addresses are stored in host byte order as 4-byte arrays; helpers
 * ipv4_aton()/ipv4_ntoa() convert to/from dotted-decimal strings.
 * Multi-byte header fields use network byte order via htons/ntohs.
 */

/* Ethernet header. */
struct eth_hdr {
    uint8_t  dst[6];
    uint8_t  src[6];
    uint16_t type;          /* network byte order */
} __attribute__((packed));

#define ETH_TYPE_ARP  0x0806
#define ETH_TYPE_IP   0x0800

/* ARP header. */
struct arp_hdr {
    uint16_t htype;         /* 1 = Ethernet (nbo) */
    uint16_t ptype;         /* 0x0800 = IPv4 (nbo) */
    uint8_t  hlen;          /* 6 */
    uint8_t  plen;          /* 4 */
    uint16_t oper;          /* 1=request, 2=reply (nbo) */
    uint8_t  sha[6];        /* sender hardware addr */
    uint8_t  spa[4];        /* sender protocol addr */
    uint8_t  tha[6];        /* target hardware addr */
    uint8_t  tpa[4];        /* target protocol addr */
} __attribute__((packed));

#define ARP_OP_REQUEST 1
#define ARP_OP_REPLY   2

/* IPv4 header (20 bytes, no options). */
struct ip_hdr {
    uint8_t  ver_ihl;       /* 0x45 */
    uint8_t  tos;
    uint16_t tot_len;       /* nbo */
    uint16_t id;            /* nbo */
    uint16_t frag_off;      /* nbo */
    uint8_t  ttl;
    uint8_t  proto;         /* 1=ICMP, 6=TCP, 17=UDP */
    uint16_t check;         /* nbo */
    uint8_t  src[4];        /* nbo */
    uint8_t  dst[4];        /* nbo */
} __attribute__((packed));

#define IP_PROTO_ICMP 1
#define IP_PROTO_TCP  6
#define IP_PROTO_UDP  17

/* ICMP. */
#define ICMP_ECHO_REQUEST 8
#define ICMP_ECHO_REPLY   0

/* ICMP header. */
struct icmp_hdr {
    uint8_t  type;
    uint8_t  code;
    uint16_t checksum;   /* nbo */
    uint16_t id;         /* nbo */
    uint16_t seq;        /* nbo */
} __attribute__((packed));

/* UDP header. */
struct udp_hdr {
    uint16_t src_port;   /* nbo */
    uint16_t dst_port;   /* nbo */
    uint16_t length;     /* nbo: header + data */
    uint16_t checksum;   /* nbo: 0 = not computed */
} __attribute__((packed));

/* ------------------------------------------------------------------ */
/* UDP sockets: a tiny fixed-size socket table with per-socket receive */
/* queues. Ports are in host byte order in the API.                    */
/* ------------------------------------------------------------------ */

#define NET_UDP_MAX_SOCKETS   8
#define NET_UDP_RECVQ_LEN     4     /* packets queued per socket */
#define NET_UDP_MAX_DGRAM     1472  /* payload limit (1500 - IP - UDP hdr) */

struct udp_dgram {
    uint8_t  src_ip[4];
    uint16_t src_port;
    uint16_t len;                     /* payload length */
    uint8_t  data[NET_UDP_MAX_DGRAM];
};

/* Bind a UDP socket to a local port. Returns a socket id >= 0, or -1. */
int net_udp_bind(uint16_t port);

/* Look up the socket bound to `port`. Returns socket id or -1. */
int net_udp_socket(uint16_t port);

/* Send a datagram to dst_ip:dst_port (host byte order port) from the
 * socket's local port. Returns 0 on success. */
int net_udp_send(int sock, const uint8_t dst_ip[4], uint16_t dst_port,
                 const void *data, size_t len);

/* Receive the next queued datagram for `sock` (non-blocking). Returns
 * payload length, copies up to cap bytes into buf, and fills src_ip and
 * src_port. Returns -1 if the queue is empty or sock is invalid. */
int net_udp_recv(int sock, void *buf, size_t cap,
                 uint8_t src_ip[4], uint16_t *src_port);

/* Release a UDP socket (unbinding its port). */
void net_udp_close(int sock);

/* Print bound UDP sockets (for the netstat/udp list shell command). */
void net_udp_list(void);

/* Send a UDP datagram without a pre-bound socket (one-shot, from an
 * ephemeral port). Returns 0 on success. */
int net_udp_sendto(const uint8_t dst_ip[4], uint16_t dst_port,
                   const void *data, size_t len);

/* Convert dotted-decimal string to a 4-byte IP (network byte order).
 * Returns 0 on failure. */
int ipv4_aton(const char *str, uint8_t out[4]);

/* Convert a 4-byte IP to dotted-decimal string. */
int ipv4_ntoa(const uint8_t ip[4], char *out, size_t outsz);

/* Compare two 4-byte IPs. */
int ipv4_eq(const uint8_t a[4], const uint8_t b[4]);

/* Initialize the network stack with the static IP configuration and post RX
 * buffers. Must be called after virtio_net_init(). */
void net_init(void);

/* Poll the NIC for received frames and dispatch them (ARP/IP). Call
 * regularly from the main/idle loop. */
void net_poll(void);

/* Send an ARP request for `target_ip`. */
void net_arp_request(const uint8_t target_ip[4]);

/* Send an IPv4 packet to `dst_ip` with protocol `proto`. Returns 0 on success. */
int net_ip_send(const uint8_t dst_ip[4], uint8_t proto,
                const void *payload, size_t len);

/* Send an ICMP echo request (ping) to `dst_ip`; returns 0 on success. */
int net_ping(const uint8_t dst_ip[4]);

/* Current static configuration (set by net_init). */
extern uint8_t net_ip_addr[4];
extern uint8_t net_ip_netmask[4];
extern uint8_t net_ip_gateway[4];
extern uint8_t net_ip_broadcast[4];
extern uint8_t net_hw_addr[6];