#include "NET.H"
#include "PIT.H"
#include "STRING.H"
#include "TCP.H"

typedef struct {
  int used;
  int state;
  u32 local_ip;
  u16 local_port;
  u32 remote_ip;
  u16 remote_port;
  u32 snd_nxt;
  u32 snd_una;
  u32 rcv_nxt;
  u16 window;
  u8 rx_buf[TCP_RX_BUF_SIZE];
  u32 rx_head;
  u32 rx_tail;
  int peer_fin;
} tcb_t;

#define IP_PROTO_TCP 6

static tcb_t sockets[TCP_MAX_SOCKETS];
static u32 tcp_isn_seed;
static u16 tcp_next_ephemeral = 40000;

static int seq_le(u32 a, u32 b) { return (s32)(b - a) >= 0; }
static int seq_lt(u32 a, u32 b) { return (s32)(b - a) > 0; }

static u16 tcp_checksum(u32 src_ip, u32 dst_ip, const u8 *segment, u32 len) {
  u32 sum = 0;
  sum += (src_ip >> 16) & 0xFFFFu;
  sum += src_ip & 0xFFFFu;
  sum += (dst_ip >> 16) & 0xFFFFu;
  sum += dst_ip & 0xFFFFu;
  sum += IP_PROTO_TCP;
  sum += (u16)len;
  const u8 *p = segment;
  u32 n = len;
  while (n > 1) {
    sum += ((u32)p[0] << 8) | p[1];
    p += 2;
    n -= 2;
  }
  if (n)
    sum += (u32)p[0] << 8;
  while (sum >> 16)
    sum = (sum & 0xFFFFu) + (sum >> 16);
  return (u16)(~sum);
}

/* free space in the receive ring: this is the window we may advertise */
static u32 tcp_rx_free(const tcb_t *s) {
  u32 used = (s->rx_head + TCP_RX_BUF_SIZE - s->rx_tail) % TCP_RX_BUF_SIZE;
  return TCP_RX_BUF_SIZE - 1 - used;
}

static int tcp_send_segment(tcb_t *s, u32 seq, u32 ack, u8 flags,
                            const u8 *data, u32 len) {
  static u8 packet[1500];
  if (20 + len > sizeof(packet) || (!data && len))
    return -1;
  memset(packet, 0, 20);
  tcp_hdr_t *t = (tcp_hdr_t *)packet;
  t->src_port = net_htons(s->local_port);
  t->dst_port = net_htons(s->remote_port);
  t->seq = net_htonl(seq);
  t->ack = net_htonl(ack);
  t->data_off = (u8)(5 << 4);
  t->flags = flags;
  s->window = (u16)tcp_rx_free(s);
  t->window = net_htons(s->window);
  t->urgent = 0;
  if (len)
    memcpy(packet + 20, data, len);
  t->checksum =
      net_htons(tcp_checksum(s->local_ip, s->remote_ip, packet, 20 + len));
  return ip_send(s->remote_ip, IP_PROTO_TCP, packet, 20 + len);
}

void tcp_init(void) {
  memset(sockets, 0, sizeof(sockets));
  for (int i = 0; i < TCP_MAX_SOCKETS; i++)
    sockets[i].state = TCP_CLOSED;
  tcp_isn_seed = 0x12345678u ^ (u32)pit_ticks();
}

int tcp_socket(void) {
  for (int i = 0; i < TCP_MAX_SOCKETS; i++) {
    if (!sockets[i].used) {
      tcb_t *s = &sockets[i];
      memset(s, 0, sizeof(*s));
      s->used = 1;
      s->state = TCP_CLOSED;
      s->local_ip = net_my_ip();
      s->local_port = tcp_next_ephemeral;
      tcp_next_ephemeral += 4;
      if (tcp_next_ephemeral < 40000 || tcp_next_ephemeral > 60000)
        tcp_next_ephemeral = 40000;
      return i;
    }
  }
  return -1;
}

int tcp_listen(int sock, u16 port) {
  if (sock < 0 || sock >= TCP_MAX_SOCKETS || !sockets[sock].used)
    return -1;
  tcb_t *s = &sockets[sock];
  memset(s, 0, sizeof(*s));
  s->used = 1;
  s->state = TCP_LISTEN;
  s->local_ip = net_my_ip();
  s->local_port = port;
  return 0;
}

int tcp_connect(int sock, u32 dst_ip, u16 dst_port) {
  if (sock < 0 || sock >= TCP_MAX_SOCKETS || !sockets[sock].used)
    return -1;
  tcb_t *s = &sockets[sock];
  s->remote_ip = dst_ip;
  s->remote_port = dst_port;
  s->snd_una = s->snd_nxt = tcp_isn_seed++;
  s->rcv_nxt = 0;
  s->peer_fin = 0;

  if (dst_ip != net_my_ip()) {
    u32 next_hop = dst_ip;
    if ((dst_ip & net_netmask()) != (net_my_ip() & net_netmask()))
      next_hop = net_gateway();
    u8 mac[6];
    if (arp_resolve(next_hop, mac) != 0)
      return -5;
  }

  s->state = TCP_SYN_SENT;
  if (tcp_send_segment(s, s->snd_nxt, 0, TCP_SYN, NULL, 0) != 0) {
    s->state = TCP_CLOSED;
    return -2;
  }
  s->snd_nxt++;
  u32 start = (u32)pit_ticks();
  while ((u32)pit_ticks() - start < 3000) {
    net_poll();
    if (s->state == TCP_ESTABLISHED)
      return 0;
    if (s->state == TCP_CLOSED)
      return -3;
  }
  s->state = TCP_CLOSED;
  s->used = 0;
  return -4;
}

/* a connection established on top of a listening socket, without waiting:
 * the caller polls this from its idle loop so the console stays alive */
int tcp_accept_poll(int sock) {
  if (sock < 0 || sock >= TCP_MAX_SOCKETS || !sockets[sock].used ||
      sockets[sock].state != TCP_LISTEN)
    return -1;
  for (int i = 0; i < TCP_MAX_SOCKETS; i++)
    if (i != sock && sockets[i].used && sockets[i].state == TCP_ESTABLISHED &&
        sockets[i].remote_ip)
      return i;
  return -1;
}

int tcp_accept(int sock, u32 timeout_ticks) {
  u32 start = (u32)pit_ticks();
  for (;;) {
    int c = tcp_accept_poll(sock);
    if (c >= 0) return c;
    if ((u32)pit_ticks() - start >= timeout_ticks) return -1;
    net_poll();
  }
}

int tcp_send(int sock, const u8 *data, u32 len) {
  if (sock < 0 || sock >= TCP_MAX_SOCKETS || !sockets[sock].used ||
      sockets[sock].state != TCP_ESTABLISHED || (!data && len))
    return -1;
  tcb_t *s = &sockets[sock];
  u32 sent = 0;
  while (sent < len) {
    u32 chunk = len - sent;
    /* we send no MSS option, but the peer's may be as low as 536 */
    if (chunk > 1200)
      chunk = 1200;
    u32 seq = s->snd_nxt;
    s->snd_nxt += chunk;
    int acked = 0;
    for (int attempt = 0; attempt < 4 && !acked; attempt++) {
      /* a failed transmit (ARP entry expired) is retried as well */
      (void)tcp_send_segment(s, seq, s->rcv_nxt, TCP_ACK | TCP_PSH,
                             data + sent, chunk);
      u32 start = (u32)pit_ticks();
      while ((u32)pit_ticks() - start < 1000) {
        net_poll();
        if (seq_le(s->snd_nxt, s->snd_una)) {
          acked = 1;
          break;
        }
        if (s->state != TCP_ESTABLISHED)
          return (int)sent;
      }
    }
    if (!acked)
      return (int)sent;
    sent += chunk;
  }
  return (int)sent;
}

void tcp_unread(int sock) {
  if (sock < 0 || sock >= TCP_MAX_SOCKETS || !sockets[sock].used)
    return;
  tcb_t *s = &sockets[sock];
  s->rx_tail = (s->rx_tail + TCP_RX_BUF_SIZE - 1) % TCP_RX_BUF_SIZE;
}

int tcp_recv(int sock, u8 *buf, u32 maxlen) {
  if (sock < 0 || sock >= TCP_MAX_SOCKETS || !sockets[sock].used || !buf)
    return -1;
  tcb_t *s = &sockets[sock];
  u32 n = 0;
  while (s->rx_head != s->rx_tail && n < maxlen) {
    buf[n++] = s->rx_buf[s->rx_tail];
    s->rx_tail = (s->rx_tail + 1) % TCP_RX_BUF_SIZE;
  }
  /* reopen a window the peer believes to be (nearly) closed */
  if (n && s->state == TCP_ESTABLISHED && !s->peer_fin &&
      tcp_rx_free(s) >= (u32)s->window + TCP_RX_BUF_SIZE / 2u)
    tcp_send_segment(s, s->snd_nxt, s->rcv_nxt, TCP_ACK, NULL, 0);
  return (int)n;
}

int tcp_recv_wait(int sock, u8 *buf, u32 maxlen, u32 timeout_ticks) {
  if (sock < 0 || sock >= TCP_MAX_SOCKETS || !sockets[sock].used || !buf)
    return -1;
  tcb_t *s = &sockets[sock];
  u32 start = (u32)pit_ticks();
  while ((u32)pit_ticks() - start < timeout_ticks) {
    int n = tcp_recv(sock, buf, maxlen);
    if (n > 0)
      return n;
    if (s->peer_fin && s->rx_head == s->rx_tail)
      return 0;
    if (s->state == TCP_CLOSED)
      return 0;
    net_poll();
  }
  return 0;
}

int tcp_close(int sock) {
  if (sock < 0 || sock >= TCP_MAX_SOCKETS || !sockets[sock].used)
    return -1;
  tcb_t *s = &sockets[sock];
  if (s->state == TCP_ESTABLISHED) {
    tcp_send_segment(s, s->snd_nxt, s->rcv_nxt, TCP_FIN | TCP_ACK, NULL, 0);
    s->snd_nxt++;
  }
  s->used = 0;
  s->state = TCP_CLOSED;
  return 0;
}

int tcp_is_established(int sock) {
  return sock >= 0 && sock < TCP_MAX_SOCKETS && sockets[sock].used &&
         sockets[sock].state == TCP_ESTABLISHED;
}
int tcp_is_closed(int sock) {
  return sock < 0 || sock >= TCP_MAX_SOCKETS || !sockets[sock].used ||
         sockets[sock].state == TCP_CLOSED;
}
int tcp_peer_closed(int sock) {
  return sock < 0 || sock >= TCP_MAX_SOCKETS || !sockets[sock].used
             ? 1
             : sockets[sock].peer_fin;
}

void tcp_handle(u32 src_ip, const u8 *packet, u32 len) {
  if (!packet || len < 20)
    return;
  const tcp_hdr_t *t = (const tcp_hdr_t *)packet;
  u16 src_port = net_htons(t->src_port);
  u16 dst_port = net_htons(t->dst_port);
  u32 seg_seq = net_htonl(t->seq);
  tcb_t *s = NULL;

  for (int i = 0; i < TCP_MAX_SOCKETS; i++)
    if (sockets[i].used && sockets[i].state != TCP_LISTEN &&
        sockets[i].local_port == dst_port &&
        sockets[i].remote_port == src_port && sockets[i].remote_ip == src_ip) {
      s = &sockets[i];
      break;
    }
  if (!s)
    for (int i = 0; i < TCP_MAX_SOCKETS; i++)
      if (sockets[i].used && sockets[i].state == TCP_LISTEN &&
          sockets[i].local_port == dst_port) {
        s = &sockets[i];
        break;
      }
  if (!s)
    return;

  if (s->state == TCP_LISTEN) {
    if ((t->flags & TCP_SYN) && !(t->flags & TCP_ACK)) {
      int nidx = -1;
      for (int i = 0; i < TCP_MAX_SOCKETS; i++)
        if (!sockets[i].used) {
          nidx = i;
          break;
        }
      if (nidx < 0)
        return;
      tcb_t *n = &sockets[nidx];
      memset(n, 0, sizeof(*n));
      n->used = 1;
      n->state = TCP_SYN_RECEIVED;
      n->local_ip = net_my_ip();
      n->local_port = dst_port;
      n->remote_ip = src_ip;
      n->remote_port = src_port;
      n->rcv_nxt = seg_seq + 1;
      n->snd_una = n->snd_nxt = tcp_isn_seed++;
      tcp_send_segment(n, n->snd_nxt, n->rcv_nxt, TCP_SYN | TCP_ACK, NULL, 0);
      n->snd_nxt++;
    }
    return;
  }
  if (s->state == TCP_SYN_RECEIVED) {
    u32 ack = net_htonl(t->ack);
    if ((t->flags & TCP_ACK) && seq_le(s->snd_nxt, ack))
      s->state = TCP_ESTABLISHED;
    return;
  }

  u32 seg_ack = net_htonl(t->ack);
  u8 flags = t->flags;
  u32 data_off = (u32)(t->data_off >> 4) * 4;
  if (data_off < 20 || data_off > len)
    return;
  const u8 *data = packet + data_off;
  u32 data_len = len - data_off;

  if (s->state == TCP_SYN_SENT) {
    if ((flags & (TCP_SYN | TCP_ACK)) == (TCP_SYN | TCP_ACK)) {
      s->rcv_nxt = seg_seq + 1;
      s->snd_una = seg_ack;
      s->state = TCP_ESTABLISHED;
      tcp_send_segment(s, s->snd_nxt, s->rcv_nxt, TCP_ACK, NULL, 0);
    } else if (flags & TCP_RST)
      s->state = TCP_CLOSED;
    return;
  }

  if (s->state == TCP_ESTABLISHED || s->state == TCP_FIN_WAIT_1 ||
      s->state == TCP_FIN_WAIT_2) {
    if ((flags & TCP_ACK) && seq_lt(s->snd_una, seg_ack))
      s->snd_una = seg_ack;
    u32 seg_end = seg_seq + data_len;
    if (data_len > 0) {
      /* skip what we already have; never acknowledge what did not fit */
      if (seq_le(seg_seq, s->rcv_nxt) && seq_lt(s->rcv_nxt, seg_end)) {
        for (u32 i = s->rcv_nxt - seg_seq; i < data_len; i++) {
          u32 next = (s->rx_head + 1) % TCP_RX_BUF_SIZE;
          if (next == s->rx_tail)
            break;
          s->rx_buf[s->rx_head] = data[i];
          s->rx_head = next;
          s->rcv_nxt++;
        }
      }
      tcp_send_segment(s, s->snd_nxt, s->rcv_nxt, TCP_ACK, NULL, 0);
    }
    /* FIN counts only once all data in front of it has arrived */
    if ((flags & TCP_FIN) && !s->peer_fin && seg_end == s->rcv_nxt) {
      s->peer_fin = 1;
      s->rcv_nxt += 1;
      tcp_send_segment(s, s->snd_nxt, s->rcv_nxt, TCP_ACK, NULL, 0);
      if (s->state == TCP_FIN_WAIT_1)
        s->state = TCP_CLOSING;
      else if (s->state == TCP_FIN_WAIT_2)
        s->state = TCP_TIME_WAIT;
      return;
    }
    if (s->state == TCP_FIN_WAIT_1 && (flags & TCP_ACK) &&
        seq_le(s->snd_nxt, seg_ack))
      s->state = TCP_FIN_WAIT_2;
  }
}
