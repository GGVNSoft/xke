#pragma once
#include "TYPES.H"

#define NET_NAME_LEN 16
#define NET_FRAME_MAX 1536
#define NET_ETH_ALEN 6

typedef struct net_device {
    char name[NET_NAME_LEN];
    u8 mac[NET_ETH_ALEN];
    int present;
    int irq;
    int (*send)(const u8 *data, u32 len);
    int (*recv)(u8 *buf, u32 maxlen);
    void *priv;
} net_device_t;

void net_init(void);
net_device_t *net_get(void);
int net_present(void);
const char *net_name(void);
const u8 *net_mac(void);
int net_send(const u8 *data, u32 len);
int net_recv(u8 *buf, u32 maxlen);
void net_poll(void);
int net_register(net_device_t *dev);

#define NET_IP(a,b,c,d) (((u32)(a)<<24) | ((u32)(b)<<16) | ((u32)(c)<<8) | (u32)(d))
#define NET_IP_STR(ip) ((ip)>>24)&0xFF, ((ip)>>16)&0xFF, ((ip)>>8)&0xFF, (ip)&0xFF
#define NET_HTONS(x) ((u16)(((u16)(x)<<8) | ((u16)(x)>>8)))
#define NET_HTONL(x) ((((x)&0xFFu)<<24) | (((x)&0xFF00u)<<8) | (((x)>>8)&0xFF00u) | (((x)>>24)&0xFFu))

u16 net_htons(u16 x);
u32 net_htonl(u32 x);
u32 net_my_ip(void);
void net_set_ip(u32 ip);
u32 net_gateway(void);
void net_set_gateway(u32 gateway);
u32 net_netmask(void);
void net_set_netmask(u32 mask);

void eth_send(const u8 dst_mac[6], u16 type, const u8 *payload, u32 len);
void eth_handle(const u8 *packet, u32 len);
void arp_init(void);
void arp_handle(const u8 *packet, u32 len);
void arp_request(u32 ip);
int arp_lookup(u32 ip, u8 out_mac[6]);
/* Block up to ~2 s re-asking until the next-hop MAC is known (0 = ok). */
int arp_resolve(u32 ip, u8 out_mac[6]);
int ip_send(u32 dst_ip, u8 proto, const u8 *data, u32 len);
void ip_handle(const u8 *packet, u32 len);
u16 ip_checksum(const void *data, u32 len);
void icmp_handle(u32 src_ip, const u8 *packet, u32 len);
void icmp_ping(u32 dst_ip, u16 seq);
void udp_init(void);
int udp_send(u32 dst_ip, u16 src_port, u16 dst_port, const u8 *data, u32 len);
void udp_handle(u32 src_ip, const u8 *packet, u32 len);
int udp_bind(u16 port, void (*handler)(u32 src_ip, u16 src_port, const u8 *data, u32 len));
void udp_unbind(u16 port);
/* One DHCP exchange at boot or on demand: 0 = configured, -1 = no server. */
int dhcp_configure(int timeout_ms);
