#pragma once
#include "TYPES.H"

#define TCP_FIN 0x01
#define TCP_SYN 0x02
#define TCP_RST 0x04
#define TCP_PSH 0x08
#define TCP_ACK 0x10
#define TCP_URG 0x20

#define TCP_MAX_SOCKETS 4
#define TCP_RX_BUF_SIZE 4096

typedef struct __attribute__((packed)) {
    u16 src_port;
    u16 dst_port;
    u32 seq;
    u32 ack;
    u8 data_off;
    u8 flags;
    u16 window;
    u16 checksum;
    u16 urgent;
} tcp_hdr_t;

typedef enum {
    TCP_CLOSED = 0,
    TCP_SYN_SENT,
    TCP_SYN_RECEIVED,
    TCP_ESTABLISHED,
    TCP_FIN_WAIT_1,
    TCP_FIN_WAIT_2,
    TCP_CLOSING,
    TCP_TIME_WAIT,
    TCP_LISTEN
} tcp_state_t;

void tcp_init(void);
void tcp_handle(u32 src_ip, const u8 *packet, u32 len);
int tcp_socket(void);
int tcp_connect(int sock, u32 dst_ip, u16 dst_port);
int tcp_send(int sock, const u8 *data, u32 len);
int tcp_recv(int sock, u8 *buf, u32 maxlen);
int tcp_recv_wait(int sock, u8 *buf, u32 maxlen, u32 timeout_ticks);
int tcp_close(int sock);
void tcp_unread(int sock); /* put back the last byte read */
int tcp_listen(int sock, u16 port);
int tcp_accept(int sock, u32 timeout_ticks);
int tcp_accept_poll(int sock);   /* non-blocking: connection or -1 */
int tcp_is_established(int sock);
int tcp_is_closed(int sock);
int tcp_peer_closed(int sock);
