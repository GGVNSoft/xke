#include "NET.H"
#include "DNS.H"
#include "STRING.H"
#include "TCP.H"
#include "PRINTF.H"
#include "PIT.H"

#define ETH_TYPE_IP 0x0800
#define ETH_TYPE_ARP 0x0806
#define IP_PROTO_ICMP 1
#define IP_PROTO_UDP 17
#define IP_PROTO_TCP 6

#define ARP_CACHE_SIZE 8
#define UDP_MAX_HANDLERS 8

typedef struct __attribute__((packed)) {
    u8 ver_ihl;
    u8 tos;
    u16 total_len;
    u16 id;
    u16 flags_frag;
    u8 ttl;
    u8 proto;
    u16 checksum;
    u32 src_ip;
    u32 dst_ip;
} ip_hdr_t;

typedef struct __attribute__((packed)) {
    u16 hw_type;
    u16 proto;
    u8 hw_len;
    u8 proto_len;
    u16 opcode;
    u8 sender_mac[6];
    u32 sender_ip;
    u8 target_mac[6];
    u32 target_ip;
} arp_pkt_t;

typedef struct __attribute__((packed)) {
    u8 type;
    u8 code;
    u16 checksum;
    u16 id;
    u16 seq;
} icmp_hdr_t;

typedef struct __attribute__((packed)) {
    u16 src_port;
    u16 dst_port;
    u16 length;
    u16 checksum;
} udp_hdr_t;

typedef struct {
    u32 ip;
    u8 mac[6];
    int valid;
} arp_entry_t;

typedef struct {
    u16 port;
    void (*handler)(u32 src_ip, u16 src_port, const u8 *data, u32 len);
} udp_binding_t;

static net_device_t *current;
static u32 my_ip;
static u32 gateway;
static u32 net_mask = 0xFFFFFF00u;   /* /24 until DHCP hands out the real one */
static arp_entry_t arp_cache[ARP_CACHE_SIZE];
static int arp_cache_count;
static udp_binding_t udp_handlers[UDP_MAX_HANDLERS];
static u16 ping_id = 0x1234;

u16 net_htons(u16 x) { return (u16)((x << 8) | (x >> 8)); }
u32 net_htonl(u32 x) { return NET_HTONL(x); }
u32 net_my_ip(void) { return my_ip; }
void net_set_ip(u32 ip) { my_ip = ip; }
u32 net_gateway(void) { return gateway; }
void net_set_gateway(u32 gw) { gateway = gw; }
u32 net_netmask(void) { return net_mask; }
void net_set_netmask(u32 mask) { if (mask) net_mask = mask; }

int net_register(net_device_t *dev) {
    if (!dev || !dev->present) return -1;
    if (current) return -2;
    current = dev;
    return 0;
}

net_device_t *net_get(void) { return current; }
int net_present(void) { return current != NULL; }
const char *net_name(void) { return current ? current->name : "none"; }
const u8 *net_mac(void) { return current ? current->mac : NULL; }

int net_send(const u8 *data, u32 len) {
    if (!current || !current->send) return -1;
    return current->send(data, len);
}

int net_recv(u8 *buf, u32 maxlen) {
    if (!current || !current->recv) return -1;
    return current->recv(buf, maxlen);
}

void eth_send(const u8 dst_mac[6], u16 type, const u8 *payload, u32 len) {
    static u8 buffer[1600];
    if (14 + len > sizeof(buffer)) return;
    if (!payload || !dst_mac || !net_mac()) return;

    memcpy(buffer, dst_mac, 6);
    memcpy(buffer + 6, net_mac(), 6);
    buffer[12] = (u8)(type >> 8);
    buffer[13] = (u8)(type & 0xFF);
    if (len) memcpy(buffer + 14, payload, len);

    u32 total = 14 + len;
    while (total < 60) buffer[total++] = 0;
    net_send(buffer, total);
}

static void arp_cache_add(u32 ip, const u8 mac[6]) {
    for (int i = 0; i < arp_cache_count; i++) {
        if (arp_cache[i].ip == ip) {
            memcpy(arp_cache[i].mac, mac, 6);
            arp_cache[i].valid = 1;
            return;
        }
    }
    if (arp_cache_count < ARP_CACHE_SIZE) {
        arp_cache[arp_cache_count].ip = ip;
        memcpy(arp_cache[arp_cache_count].mac, mac, 6);
        arp_cache[arp_cache_count].valid = 1;
        arp_cache_count++;
    }
}

void arp_init(void) { memset(arp_cache, 0, sizeof(arp_cache)); arp_cache_count = 0; }

int arp_lookup(u32 ip, u8 out_mac[6]) {
    for (int i = 0; i < arp_cache_count; i++) {
        if (arp_cache[i].valid && arp_cache[i].ip == ip) {
            memcpy(out_mac, arp_cache[i].mac, 6);
            return 0;
        }
    }
    return -1;
}

/* Resolve a next-hop MAC before handing a packet to ip_send(), which drops
   frames it cannot address yet.  Inbound frames may sit queued for a while
   (QEMU's e1000 holds them for a second after RX enable, and a switch can
   be slow to answer as well), so re-ask instead of failing on the first
   silence. */
int arp_resolve(u32 ip, u8 out_mac[6]) {
    if (arp_lookup(ip, out_mac) == 0) return 0;
    u32 start = (u32)pit_ticks();
    u32 last = start;
    arp_request(ip);
    while ((u32)pit_ticks() - start < 2000) {
        net_poll();
        if (arp_lookup(ip, out_mac) == 0) return 0;
        if ((u32)pit_ticks() - last >= 250) {
            arp_request(ip);
            last = (u32)pit_ticks();
        }
    }
    return -1;
}

void arp_request(u32 ip) {
    arp_pkt_t pkt;
    memset(&pkt, 0, sizeof(pkt));
    pkt.hw_type = net_htons(1);
    pkt.proto = net_htons(0x0800);
    pkt.hw_len = 6;
    pkt.proto_len = 4;
    pkt.opcode = net_htons(1);
    if (net_mac()) memcpy(pkt.sender_mac, net_mac(), 6);
    pkt.sender_ip = net_htonl(my_ip);
    pkt.target_ip = net_htonl(ip);

    static const u8 broadcast[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    eth_send(broadcast, ETH_TYPE_ARP, (const u8 *)&pkt, sizeof(pkt));
}

void arp_handle(const u8 *packet, u32 len) {
    if (len < sizeof(arp_pkt_t)) return;
    const arp_pkt_t *arp = (const arp_pkt_t *)packet;
    u32 sender_ip = net_htonl(arp->sender_ip);
    u32 target_ip = net_htonl(arp->target_ip);
    u16 op = net_htons(arp->opcode);

    arp_cache_add(sender_ip, arp->sender_mac);
    if (op == 1 && target_ip == my_ip) {
        arp_pkt_t reply;
        memset(&reply, 0, sizeof(reply));
        reply.hw_type = net_htons(1);
        reply.proto = net_htons(0x0800);
        reply.hw_len = 6;
        reply.proto_len = 4;
        reply.opcode = net_htons(2);
        if (net_mac()) memcpy(reply.sender_mac, net_mac(), 6);
        reply.sender_ip = net_htonl(my_ip);
        memcpy(reply.target_mac, arp->sender_mac, 6);
        reply.target_ip = arp->sender_ip;
        eth_send(arp->sender_mac, ETH_TYPE_ARP, (const u8 *)&reply, sizeof(reply));
    }
}

u16 ip_checksum(const void *data, u32 len) {
    const u8 *p = (const u8 *)data;
    u32 sum = 0;
    while (len > 1) {
        sum += ((u32)p[0] << 8) | p[1];
        p += 2;
        len -= 2;
    }
    if (len) sum += ((u32)p[0] << 8);
    while (sum >> 16) sum = (sum & 0xFFFFu) + (sum >> 16);
    return (u16)(~sum);
}

/* Build and queue an IPv4 packet from an explicit source address.  A zero
 * source is what DHCP uses before it owns an address, and a 255.255.255.255
 * destination skips ARP and goes to the broadcast MAC. */
int ip_send_from(u32 src_ip, u32 dst_ip, u8 proto, const u8 *data, u32 len) {
    static u8 packet[1500];
    if (20 + len > sizeof(packet) || (!data && len)) return -1;

    ip_hdr_t *ip = (ip_hdr_t *)packet;
    memset(ip, 0, sizeof(*ip));
    ip->ver_ihl = 0x45;
    ip->total_len = net_htons((u16)(20 + len));
    ip->id = net_htons(1);
    ip->ttl = 64;
    ip->proto = proto;
    ip->src_ip = net_htonl(src_ip);
    ip->dst_ip = net_htonl(dst_ip);
    ip->checksum = net_htons(ip_checksum(ip, 20));
    if (len) memcpy(packet + 20, data, len);

    if (dst_ip == my_ip) { ip_handle(packet, 20 + len); return 0; }

    if (dst_ip == 0xFFFFFFFFu) {
        static const u8 bcast[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
        eth_send(bcast, ETH_TYPE_IP, packet, 20 + len);
        return 0;
    }

    u32 next_hop = dst_ip;
    if ((dst_ip & net_mask) != (my_ip & net_mask)) next_hop = gateway;

    u8 mac[6];
    if (arp_lookup(next_hop, mac) != 0) {
        arp_request(next_hop);
        return -1;
    }
    eth_send(mac, ETH_TYPE_IP, packet, 20 + len);
    return 0;
}

int ip_send(u32 dst_ip, u8 proto, const u8 *data, u32 len) {
    return ip_send_from(my_ip, dst_ip, proto, data, len);
}

void ip_handle(const u8 *packet, u32 len) {
    if (!packet || len < 20) return;
    const ip_hdr_t *ip = (const ip_hdr_t *)packet;
    if ((ip->ver_ihl >> 4) != 4) return;
    if (ip_checksum(packet, 20) != 0) return;

    u32 src = net_htonl(ip->src_ip);
    u32 ihl = (u32)(ip->ver_ihl & 0x0F) * 4;
    if (ihl < 20 || len < ihl) return;
    u32 total_len = net_htons(ip->total_len);
    if (total_len < ihl || total_len > len) return;
    const u8 *payload = packet + ihl;
    u32 payload_len = total_len - ihl;

    switch (ip->proto) {
        case IP_PROTO_ICMP: icmp_handle(src, payload, payload_len); break;
        case IP_PROTO_UDP: udp_handle(src, payload, payload_len); break;
        case IP_PROTO_TCP: tcp_handle(src, payload, payload_len); break;
        default: break;
    }
}

void icmp_handle(u32 src_ip, const u8 *packet, u32 len) {
    if (!packet || len < sizeof(icmp_hdr_t)) return;
    const icmp_hdr_t *icmp = (const icmp_hdr_t *)packet;

    if (icmp->type == 8) {
        static u8 reply[1500];
        if (len > sizeof(reply)) return;
        memcpy(reply, packet, len);
        icmp_hdr_t *r = (icmp_hdr_t *)reply;
        r->type = 0;
        r->checksum = 0;
        r->checksum = net_htons(ip_checksum(reply, len));
        ip_send(src_ip, IP_PROTO_ICMP, reply, len);
    } else if (icmp->type == 0) {
        u16 seq = net_htons(icmp->seq);
        kprintf("Reply from %u.%u.%u.%u: seq=%u bytes=%u\n",
                NET_IP_STR(src_ip), (unsigned)seq, (unsigned)len);
    }
}

void icmp_ping(u32 dst_ip, u16 seq) {
    if (dst_ip != my_ip) {
        u32 next_hop = dst_ip;
        if ((dst_ip & net_mask) != (my_ip & net_mask))
            next_hop = gateway;
        u8 mac[6];
        if (arp_resolve(next_hop, mac) != 0) return;   /* nobody answers */
    }
    static u8 packet[64];
    icmp_hdr_t *icmp = (icmp_hdr_t *)packet;
    memset(packet, 0, sizeof(packet));
    icmp->type = 8;
    icmp->code = 0;
    icmp->id = net_htons(ping_id);
    icmp->seq = net_htons(seq);
    u32 *payload = (u32 *)(packet + sizeof(icmp_hdr_t));
    payload[0] = net_htonl(seq);
    payload[1] = 0;
    u32 total = sizeof(icmp_hdr_t) + 8;
    icmp->checksum = net_htons(ip_checksum(packet, total));
    ip_send(dst_ip, IP_PROTO_ICMP, packet, total);
}

void udp_init(void) { memset(udp_handlers, 0, sizeof(udp_handlers)); }

int udp_bind(u16 port, void (*handler)(u32 src_ip, u16 src_port, const u8 *data, u32 len)) {
    for (int i = 0; i < UDP_MAX_HANDLERS; i++) {
        if (udp_handlers[i].port == 0) {
            udp_handlers[i].port = port;
            udp_handlers[i].handler = handler;
            return 0;
        }
    }
    return -1;
}

void udp_unbind(u16 port) {
    for (int i = 0; i < UDP_MAX_HANDLERS; i++) {
        if (udp_handlers[i].port == port) { udp_handlers[i].port = 0; udp_handlers[i].handler = NULL; }
    }
}

int udp_send_from(u32 src_ip, u32 dst_ip, u16 src_port, u16 dst_port,
                  const u8 *data, u32 len) {
    static u8 packet[1500];
    if (8 + len > sizeof(packet) || (!data && len)) return -1;
    udp_hdr_t *udp = (udp_hdr_t *)packet;
    udp->src_port = net_htons(src_port);
    udp->dst_port = net_htons(dst_port);
    udp->length = net_htons((u16)(8 + len));
    udp->checksum = 0;
    if (len) memcpy(packet + 8, data, len);
    return ip_send_from(src_ip, dst_ip, IP_PROTO_UDP, packet, 8 + len);
}

int udp_send(u32 dst_ip, u16 src_port, u16 dst_port, const u8 *data, u32 len) {
    return udp_send_from(my_ip, dst_ip, src_port, dst_port, data, len);
}

void udp_handle(u32 src_ip, const u8 *packet, u32 len) {
    if (!packet || len < 8) return;
    const udp_hdr_t *udp = (const udp_hdr_t *)packet;
    u16 dst_port = net_htons(udp->dst_port);
    u16 src_port = net_htons(udp->src_port);
    u16 udp_len = net_htons(udp->length);
    if (udp_len < 8) return;
    if (udp_len > len) udp_len = (u16)len;
    const u8 *data = packet + 8;
    u32 data_len = udp_len - 8;

    for (int i = 0; i < UDP_MAX_HANDLERS; i++) {
        if (udp_handlers[i].port == dst_port && udp_handlers[i].handler) {
            udp_handlers[i].handler(src_ip, src_port, data, data_len);
            return;
        }
    }
}

/* ---- DHCP client (RFC 2131) -----------------------------------------
 * One exchange at net_init(): broadcast DISCOVER, take the first OFFER,
 * REQUEST it, then adopt the address, mask, router and DNS server from the
 * ACK.  The lease is never renewed -- every boot repeats the exchange,
 * which is all a boot-time configuration needs. */
#define DHCP_PORT_SERVER 67
#define DHCP_PORT_CLIENT 68
#define DHCP_MAGIC       0x63825363u   /* cookie 99,130,83,99 */
#define DHCP_DISCOVER    1
#define DHCP_OFFER       2
#define DHCP_REQUEST     3
#define DHCP_ACK         5

#define DHCP_RX_NONE     0
#define DHCP_RX_OFFER    1
#define DHCP_RX_ACK      2

static u8  dhcp_rx;               /* last usable reply, DHCP_RX_* */
static u32 dhcp_tx;               /* messages put on the wire */
static u32 dhcp_rx_bad;           /* BOOTP replies we could not use */
static u32 dhcp_xid = 0x58454E4Fu;   /* 'XENO' */
static u32 dhcp_yiaddr;           /* address the server offers */
static u32 dhcp_server;           /* server id to quote back */
static u32 dhcp_mask, dhcp_router, dhcp_dns;

static u32 dhcp_rd32(const u8 *p) {
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
}
static void dhcp_wr32(u8 *p, u32 v) {
    p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16);
    p[2] = (u8)(v >> 8);  p[3] = (u8)v;
}

/* One BOOTP/DHCP message: fixed header, then cookie and options. */
static void dhcp_send(u8 msg_type, u32 req_ip, u32 server_id) {
    static u8 msg[300];
    const u8 *mac = net_mac();
    if (!mac) return;

    memset(msg, 0, sizeof(msg));
    msg[0] = 1;                          /* op = BOOTREQUEST */
    msg[1] = 1;                          /* htype = Ethernet */
    msg[2] = 6;                          /* hlen */
    dhcp_wr32(msg + 4, dhcp_xid);
    /* RFC 2131 BOOTP layout: flags live in octets 10-11, ciaddr in 12-15.
     * Writing the broadcast flag at 12 claimed ciaddr = 128.0.0.0, which
     * made the server treat the exchange as a renewal and ARP-probe that
     * address instead of answering with an ACK. */
    msg[10] = 0x80;                      /* flags: the reply may be broadcast */
    memcpy(msg + 28, mac, 6);            /* chaddr */
    dhcp_wr32(msg + 236, DHCP_MAGIC);

    u8 *o = msg + 240;
    *o++ = 53; *o++ = 1; *o++ = msg_type;             /* message type */
    /* Client identifier: type 1 (Ethernet) + MAC.  Servers that key their
     * offer table on option 61 drop a REQUEST that does not carry it. */
    *o++ = 61; *o++ = 7; *o++ = 1;
    memcpy(o, mac, 6);
    o += 6;
    if (msg_type == DHCP_REQUEST) {
        *o++ = 50; *o++ = 4; dhcp_wr32(o, req_ip);  o += 4;   /* requested IP */
        *o++ = 54; *o++ = 4; dhcp_wr32(o, server_id); o += 4;  /* server id */
    }
    *o++ = 55; *o++ = 3;                            /* parameter request: */
    *o++ = 1; *o++ = 3; *o++ = 6;                   /* mask, router, dns */
    *o++ = 255;                                     /* end of options */

    /* BOOTP fixed the minimum message at 300 octets and real servers do
     * drop shorter ones, so pad the tail with zeros past the end marker. */
    u32 total = (u32)(o - msg);
    if (total < 300) total = 300;

    dhcp_tx++;
    udp_send_from(0, 0xFFFFFFFFu, DHCP_PORT_CLIENT, DHCP_PORT_SERVER,
                  msg, total);
}

static void dhcp_handler(u32 src_ip, u16 src_port, const u8 *data, u32 len) {
    (void)src_port;
    if (len < 244 || data[0] != 2) {             /* BOOTREPLY only */
        dhcp_rx_bad++;
        kprintf("[dhcp] rx %u bytes: not a BOOTP reply\n", (unsigned)len);
        return;
    }
    if (dhcp_rd32(data + 4) != dhcp_xid) {       /* not our exchange */
        dhcp_rx_bad++;
        kprintf("[dhcp] rx xid %08x != %08x\n",
                (unsigned)dhcp_rd32(data + 4), (unsigned)dhcp_xid);
        return;
    }
    if (dhcp_rd32(data + 236) != DHCP_MAGIC) {
        dhcp_rx_bad++;
        kprintf("[dhcp] rx %u bytes: bad cookie\n", (unsigned)len);
        return;
    }

    u8 type = 0;
    u32 yi = dhcp_rd32(data + 16);
    u32 mask = 0, router = 0, dns = 0, server = 0;

    for (u32 p = 240; p < len; ) {
        u8 code = data[p];
        if (code == 0xFF) break;                     /* end of options */
        if (code == 0) { p++; continue; }            /* pad */
        if (p + 1 >= len) break;
        u8 l = data[p + 1];
        if ((u32)p + 2 + l > len) break;
        const u8 *v = data + p + 2;
        switch (code) {
            case 53: if (l)     type   = v[0]; break;
            case 1:  if (l >= 4) mask   = dhcp_rd32(v); break;
            case 3:  if (l >= 4) router = dhcp_rd32(v); break;
            case 6:  if (l >= 4) dns    = dhcp_rd32(v); break;
            case 54: if (l >= 4) server = dhcp_rd32(v); break;
            default: break;
        }
        p += (u32)2 + l;
    }

    if (type == 0) {
        dhcp_rx_bad++;
        kprintf("[dhcp] rx %u bytes: no message type\n", (unsigned)len);
        return;
    }
    kprintf("[dhcp] t=%u rx len=%u type=%u yi=%u.%u.%u.%u srv=%u.%u.%u.%u\n",
            (unsigned)pit_uptime_ms(), (unsigned)len, (unsigned)type,
            NET_IP_STR(yi), NET_IP_STR(server));

    if (type == 6) {                               /* NAK: start over */
        dhcp_rx_bad++;
        kprintf("[dhcp] server said NAK\n");
        return;
    }
    if (!yi && type != DHCP_ACK) return;
    if (type == DHCP_OFFER && dhcp_rx < DHCP_RX_OFFER) {
        dhcp_yiaddr = yi;
        dhcp_server = server ? server : src_ip;
        dhcp_rx = DHCP_RX_OFFER;
    } else if (type == DHCP_ACK && dhcp_rx < DHCP_RX_ACK) {
        if (yi) dhcp_yiaddr = yi;          /* some servers leave it zero */
        if (mask)   dhcp_mask = mask;
        if (router) dhcp_router = router;
        if (dns)    dhcp_dns = dns;
        dhcp_rx = DHCP_RX_ACK;
    }
}

/* Pump the driver until the wanted reply lands or the deadline passes. */
static int dhcp_wait(u8 want, u64 deadline_ms) {
    while (dhcp_rx != want && pit_uptime_ms() < deadline_ms) {
        net_poll();
        pit_msleep(5);
    }
    return dhcp_rx == want ? 0 : -1;
}

/* Ask for an address.  0 = configured, -1 = no server (caller falls back). */
int dhcp_configure(int timeout_ms) {
    if (!net_present() || !net_mac()) return -1;
    udp_unbind(DHCP_PORT_CLIENT);
    if (udp_bind(DHCP_PORT_CLIENT, dhcp_handler) != 0) return -1;

    dhcp_rx = DHCP_RX_NONE;
    dhcp_yiaddr = dhcp_server = 0;
    dhcp_mask = dhcp_router = dhcp_dns = 0;
    dhcp_tx = dhcp_rx_bad = 0;

    u64 deadline = pit_uptime_ms() + (u64)(timeout_ms > 0 ? timeout_ms : 3000);
    while (dhcp_rx != DHCP_RX_OFFER && pit_uptime_ms() < deadline) {
        u64 stop = pit_uptime_ms() + 1000;
        if (stop > deadline) stop = deadline;
        if (dhcp_tx == 0) kprintf("[dhcp] t=%u discover -> broadcast\n",
                                  (unsigned)pit_uptime_ms());
        dhcp_send(DHCP_DISCOVER, 0, 0);
        dhcp_wait(DHCP_RX_OFFER, stop);
    }
    if (dhcp_rx != DHCP_RX_OFFER) {
        kprintf("[dhcp] t=%u no offer: tx=%u rx=%u\n",
                (unsigned)pit_uptime_ms(),
                (unsigned)dhcp_tx, (unsigned)dhcp_rx_bad);
        udp_unbind(DHCP_PORT_CLIENT);
        return -1;
    }

    u32 offer_ip = dhcp_yiaddr, offer_srv = dhcp_server;
    dhcp_rx = DHCP_RX_NONE;
    kprintf("[dhcp] t=%u request yi=%u.%u.%u.%u srv=%u.%u.%u.%u\n",
            (unsigned)pit_uptime_ms(),
            NET_IP_STR(offer_ip), NET_IP_STR(offer_srv));

    u64 ack_deadline = pit_uptime_ms() + 4000;
    while (dhcp_rx != DHCP_RX_ACK && pit_uptime_ms() < ack_deadline) {
        u64 stop = pit_uptime_ms() + 1000;
        if (stop > ack_deadline) stop = ack_deadline;
        dhcp_send(DHCP_REQUEST, offer_ip, offer_srv);
        dhcp_wait(DHCP_RX_ACK, stop);
    }
    if (dhcp_rx != DHCP_RX_ACK) {
        kprintf("[dhcp] t=%u no ack: tx=%u rx=%u\n",
                (unsigned)pit_uptime_ms(),
                (unsigned)dhcp_tx, (unsigned)dhcp_rx_bad);
        udp_unbind(DHCP_PORT_CLIENT);
        return -1;
    }

    net_set_ip(dhcp_yiaddr);
    if (dhcp_mask)   net_set_netmask(dhcp_mask);
    if (dhcp_router) net_set_gateway(dhcp_router);
    if (dhcp_dns)    dns_set_server(dhcp_dns);
    udp_unbind(DHCP_PORT_CLIENT);

    kprintf("[dhcp] ip=%u.%u.%u.%u mask=%u.%u.%u.%u gw=%u.%u.%u.%u dns=%u.%u.%u.%u\n",
            NET_IP_STR(dhcp_yiaddr), NET_IP_STR(net_netmask()),
            NET_IP_STR(net_gateway()), NET_IP_STR(dns_get_server()));
    return 0;
}

void eth_handle(const u8 *packet, u32 len) {
    if (!packet || len < 14) return;
    u16 type = ((u16)packet[12] << 8) | packet[13];
    if (type == ETH_TYPE_ARP) arp_handle(packet + 14, len - 14);
    else if (type == ETH_TYPE_IP) {
        /* Learn the sender's MAC from the frame itself: an inbound
         * segment proves where it came from, so our reply (a SYN-ACK
         * for a passive open) finds the neighbour and is not dropped
         * on an ARP miss - the first connection to an otherwise
         * unknown peer used to die exactly that way. */
        if ((packet[6] & 1) == 0 && len >= 34) {
            u32 sip = (u32)packet[26] << 24 | (u32)packet[27] << 16 |
                      (u32)packet[28] << 8 | (u32)packet[29];
            if ((sip & net_mask) == (my_ip & net_mask))
                arp_cache_add(sip, packet + 6);
        }
        ip_handle(packet + 14, len - 14);
    }
}

/* called while the kernel waits on the network */
void (*net_idle_hook)(void);

void net_poll(void) {
    if (net_idle_hook) net_idle_hook();
    if (!current || !current->recv) return;
    static u8 packet[NET_FRAME_MAX];
    int n = current->recv(packet, sizeof(packet));
    if (n > 0) eth_handle(packet, (u32)n);
}

void net_init(void) {
    kprintf("[net] initializing...\n");

    extern int e1000_init(void);
    extern int rtl8139_init(void);
    extern int rtl8125_init(void);

    if (e1000_init() == 0) kprintf("[net] E1000 OK\n");
    else if (rtl8139_init() == 0) kprintf("[net] RTL8139 OK\n");
    else if (rtl8125_init() == 0) kprintf("[net] RTL8125 OK\n");
    else { kprintf("[net] no supported NIC\n"); return; }

    arp_init();
    udp_init();
    tcp_init();
    dns_init();
    /* Take a real address first: the static pair below belongs to nobody
     * behind a bridge or on hardware.  It stays as the fallback for links
     * with no DHCP server (QEMU user networking always answers). */
    if (dhcp_configure(5000) != 0) {
        net_set_ip(NET_IP(10,0,2,15));
        net_set_gateway(NET_IP(10,0,2,2));
        net_set_netmask(0xFFFFFF00u);
        kprintf("[dhcp] no server, using static 10.0.2.15\n");
    }
    kprintf("[net] gw: %u.%u.%u.%u\n", NET_IP_STR(net_gateway()));
}
