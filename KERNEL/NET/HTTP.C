#include "HTTP.H"
#include "DNS.H"
#include "NET.H"
#include "PIT.H"
#include "PRINTF.H"
#include "STRING.H"
#include "TCP.H"

int is_ip_literal(const char *s, u32 *out_ip) {
  u32 parts[4];
  int n = 0;
  u32 value = 0;
  int digits = 0;
  if (!s || !*s || !out_ip)
    return 0;
  while (*s) {
    char c = *s++;
    if (c >= '0' && c <= '9') {
      value = value * 10 + (u32)(c - '0');
      if (value > 255)
        return 0;
      digits++;
    } else if (c == '.') {
      if (!digits || n >= 3)
        return 0;
      parts[n++] = value;
      value = 0;
      digits = 0;
    } else
      return 0;
  }
  if (!digits || n != 3)
    return 0;
  parts[3] = value;
  *out_ip = NET_IP(parts[0], parts[1], parts[2], parts[3]);
  return 1;
}

int http_parse_url(const char *url, char *host, u32 host_size, char *path,
                   u32 path_size) {
  if (!url || !host || !path || host_size == 0 || path_size == 0)
    return -1;
  const char *p = url;
  if (strncmp(p, "http://", 7) == 0)
    p += 7;
  u32 k = 0;
  while (*p && *p != '/' && *p != ':' && k + 1 < host_size)
    host[k++] = *p++;
  host[k] = 0;
  if (!k)
    return -1;
  if (*p == ':') {
    p++;
    while (*p >= '0' && *p <= '9')
      p++;
  }
  if (!*p) {
    if (k + 1 >= path_size)
      return -1;
    path[0] = '/';
    path[1] = 0;
  } else {
    k = 0;
    while (*p && k + 1 < path_size)
      path[k++] = *p++;
    path[k] = 0;
  }
  return 0;
}

static int append_str(char *dst, int p, int max, const char *src) {
  while (src && *src && p < max - 1)
    dst[p++] = *src++;
  return p;
}

int http_get_port(const char *host, const char *path, u16 port, u8 *out,
                  u32 maxlen, int verbose) {
  return http_get_port_cb(host, path, port, out, maxlen, verbose, 0, 0);
}

/* Same request, but `cb` is called after every received chunk with the
 * number of bytes so far and the buffer capacity.  The Invoker uses it to
 * drive its download progress bar; pass cb = 0 for a plain fetch.        */
int http_get_port_cb(const char *host, const char *path, u16 port, u8 *out,
                     u32 maxlen, int verbose, http_progress_fn cb, void *ctx) {
  if (!net_present() || !host || !path || !out || maxlen == 0)
    return -1;
  if (!path[0])
    path = "/";
  u32 ip = 0;
  if (is_ip_literal(host, &ip)) {
    if (verbose)
      kprintf("[http] literal IP %s\n", host);
  } else {
    if (verbose)
      kprintf("[http] resolving %s...\n", host);
    if (dns_resolve(host, &ip, 5000) != 0) {
      kprintf("[http] DNS failed\n");
      return -2;
    }
    if (verbose)
      kprintf("[http] %s -> %u.%u.%u.%u\n", host, NET_IP_STR(ip));
  }

  int sock = tcp_socket();
  if (sock < 0)
    return -3;
  if (verbose)
    kprintf("[http] connecting %s:%u...\n", host, (unsigned)port);
  int cr = tcp_connect(sock, ip, port);
  if (cr != 0) {
    kprintf("[http] connect failed %d\n", cr);
    tcp_close(sock);
    return -4;
  }

  char req[512];
  int p = 0;
  p = append_str(req, p, sizeof(req), "GET ");
  p = append_str(req, p, sizeof(req), path);
  p = append_str(req, p, sizeof(req), " HTTP/1.0\r\nHost: ");
  p = append_str(req, p, sizeof(req), host);
  p = append_str(req, p, sizeof(req),
                 "\r\nUser-Agent: Xeno/1.0\r\nConnection: close\r\n\r\n");
  if (tcp_send(sock, (const u8 *)req, (u32)p) < 0) {
    tcp_close(sock);
    return -5;
  }

  u32 total = 0;
  u32 start = (u32)pit_ticks();
  while (total < maxlen - 1 && (u32)pit_ticks() - start < 5000) {
    int n = tcp_recv_wait(sock, out + total, maxlen - 1 - total, 50);
    if (n > 0) {
      total += (u32)n;
      if (cb) cb(total, maxlen - 1, ctx);
    }
    if (tcp_peer_closed(sock))
      break;
    if (tcp_is_closed(sock))
      break;
  }
  out[total] = 0;
  tcp_close(sock);

  int hdr_end = -1;
  for (u32 i = 0; i + 3 < total; i++)
    if (out[i] == '\r' && out[i + 1] == '\n' && out[i + 2] == '\r' &&
        out[i + 3] == '\n') {
      hdr_end = (int)i + 4;
      break;
    }
  if (hdr_end > 0 && (u32)hdr_end < total) {
    u32 body = total - (u32)hdr_end;
    for (u32 i = 0; i < body; i++)
      out[i] = out[hdr_end + i];
    total = body;
    out[total] = 0;
  }
  if (verbose)
    kprintf("[http] total=%u body=%u\n", (unsigned)total, (unsigned)total);
  return (int)total;
}

int http_get(const char *host, const char *path, u8 *out, u32 maxlen,
             int verbose) {
  return http_get_port(host, path, 80, out, maxlen, verbose);
}

int http_get_url(const char *url, u8 *out, u32 maxlen, int verbose) {
  return http_get_url_cb(url, out, maxlen, verbose, 0, 0);
}

int http_get_url_cb(const char *url, u8 *out, u32 maxlen, int verbose,
                    http_progress_fn cb, void *ctx) {
  char host[128];
  char path[256];
  u16 port = 80;
  const char *p = url;
  if (!p)
    return -1;
  if (strncmp(p, "http://", 7) == 0)
    p += 7;
  int k = 0;
  while (*p && *p != '/' && *p != ':' && k < (int)sizeof(host) - 1)
    host[k++] = *p++;
  host[k] = 0;
  if (*p == ':') {
    p++;
    port = 0;
    int d = 0;
    while (*p >= '0' && *p <= '9') {
      port = (u16)(port * 10 + (u16)(*p - '0'));
      p++;
      d++;
    }
    if (!d)
      port = 80;
  }
  if (*p == '/') {
    k = 0;
    while (*p && k < (int)sizeof(path) - 1)
      path[k++] = *p++;
    path[k] = 0;
  } else {
    path[0] = '/';
    path[1] = 0;
  }
  path[(int)sizeof(path) - 1] = 0;
  if (!host[0])
    return -1;
  return http_get_port_cb(host, path, port, out, maxlen, verbose, cb, ctx);
}
