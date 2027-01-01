#include "HTTP.H"
#include "VERSION.H"
#include "DNS.H"
#include "NET.H"
#include "PIT.H"
#include "PRINTF.H"
#include "STRING.H"
#include "TCP.H"
#include "TLS.H"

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
  if (strncmp(p, "https://", 8) == 0)
    p += 8;
  else if (strncmp(p, "http://", 7) == 0)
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
                 "\r\nUser-Agent: Xeno/" XENO_VERSION "\r\nConnection: close\r\n\r\n");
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
      start = (u32)pit_ticks();   /* the timeout is for silence only */
      if (cb) cb(total, maxlen - 1, ctx);
    } else if (tcp_peer_closed(sock) || tcp_is_closed(sock)) {
      break;
    }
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


static int http_https_get_cb(const char *host, const char *path, u16 port,
                             u8 *out, u32 maxlen, int verbose,
                             http_progress_fn cb, void *ctx) {
  if (!net_present() || !host || !path || !out || maxlen == 0)
    return -1;
  if (!path[0])
    path = "/";
  u32 ip = 0;
  if (!is_ip_literal(host, &ip)) {
    if (verbose)
      kprintf("[https] resolving %s...\n", host);
    if (dns_resolve(host, &ip, 5000) != 0) {
      kprintf("[https] DNS failed\n");
      return -2;
    }
    if (verbose)
      kprintf("[https] %s -> %u.%u.%u.%u\n", host, NET_IP_STR(ip));
  }
  int sock = tcp_socket();
  if (sock < 0)
    return -3;
  if (tcp_connect(sock, ip, port) != 0) {
    tcp_close(sock);
    return -4;
  }
  tls_session_t *tls = tls_open(sock, host, 0);
  if (!tls) {
    tcp_close(sock);
    return -5;
  }
  int tr = tls_handshake(tls);
  if (tr != 0) {
    kprintf("[https] tls_handshake err=%d alert=%d\n", tr, tls_last_alert(tls));
    tls_close(tls, 0);
    tcp_close(sock);
    return -6;
  }
  char req[512];
  int p = 0;
  p = append_str(req, p, sizeof(req), "GET ");
  p = append_str(req, p, sizeof(req), path);
  p = append_str(req, p, sizeof(req), " HTTP/1.0\r\nHost: ");
  p = append_str(req, p, sizeof(req), host);
  p = append_str(req, p, sizeof(req), "\r\nUser-Agent: Xeno/" XENO_VERSION "\r\nConnection: close\r\n\r\n");
  if (tls_send(tls, (const u8 *)req, (u32)p) < 0) {
    tls_close(tls, 1);
    tcp_close(sock);
    return -7;
  }
  u32 total = 0;
  u32 start = (u32)pit_ticks();
  while (total < maxlen - 1 && (u32)pit_ticks() - start < 5000) {
    int n = tls_recv_wait(tls, out + total, maxlen - 1 - total, 50);
    if (n > 0) {
      total += (u32)n;
      start = (u32)pit_ticks();
      if (cb) cb(total, maxlen - 1, ctx);
    } else if (n < 0) {
      if (n != -1)
        kprintf("[https] connection ended abnormally (%d)\n", n);
      break;
    }
  }
  out[total] = 0;
  tls_close(tls, 1);
  tcp_close(sock);
  int hdr_end = -1;
  for (u32 i = 0; i + 3 < total; i++)
    if (out[i] == '\r' && out[i + 1] == '\n' && out[i + 2] == '\r' && out[i + 3] == '\n') {
      hdr_end = (int)i + 4;
      break;
    }
  if (hdr_end > 0 && (u32)hdr_end < total) {
    u32 body = total - (u32)hdr_end;
    for (u32 i = 0; i < body; i++) out[i] = out[hdr_end + i];
    total = body;
    out[total] = 0;
  }
  return (int)total;
}

int http_get_url_cb(const char *url, u8 *out, u32 maxlen, int verbose,
                    http_progress_fn cb, void *ctx) {
  char host[128];
  char path[256];
  u16 port = 80;
  int use_tls = 0;
  const char *p = url;
  if (!p)
    return -1;
  if (strncmp(p, "https://", 8) == 0) {
    p += 8;
    port = 443;
    use_tls = 1;
  } else if (strncmp(p, "http://", 7) == 0) {
    p += 7;
    port = 80;
  }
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
  if (use_tls)
    return http_https_get_cb(host, path, port, out, maxlen, verbose, cb, ctx);
  return http_get_port_cb(host, path, port, out, maxlen, verbose, cb, ctx);
}

int http_parse_url_ex(const char *url, http_url_t *out) {
  if (!url || !out) return -1;
  memset(out, 0, sizeof(*out));
  const char *p = url;
  if (strncmp(p, "https://", 8) == 0) {
    out->scheme_https = 1; out->port = 443; p += 8;
  } else if (strncmp(p, "http://", 7) == 0) {
    out->scheme_https = 0; out->port = 80; p += 7;
  } else {
    out->scheme_https = 0; out->port = 80;
  }
  u32 k = 0;
  while (*p && *p != '/' && *p != ':' && k + 1 < sizeof(out->host))
    out->host[k++] = *p++;
  out->host[k] = 0;
  if (!k) return -1;
  if (*p == ':') {
    p++;
    u32 port = 0; int d = 0;
    while (*p >= '0' && *p <= '9') { port = port * 10u + (u32)(*p - '0'); p++; d++; }
    if (d && port > 0 && port <= 65535u) out->port = (u16)port;
  }
  if (*p == '/') {
    k = 0;
    while (*p && k + 1 < sizeof(out->path)) out->path[k++] = *p++;
    out->path[k] = 0;
  } else { out->path[0] = '/'; out->path[1] = 0; }
  return 0;
}

/* ---- generic request for userspace (SYS_XENO_HTTP) -------------------- */

static int ascii_prefix_i(const u8 *s, const char *p) {
  for (; *p; p++, s++) {
    u8 c = *s;
    if (c >= 'A' && c <= 'Z') c = (u8)(c + 32);
    if (c != (u8)*p) return 0;
  }
  return 1;
}

int http_request(xeno_http_req_t *r) {
  static char head[1024];
  http_url_t u;
  u32 ip = 0;
  if (!r || !r->method || !r->url || !r->out || r->out_cap < 1024) return -3;
  r->status = 0;
  r->out[0] = 0;
  if (!net_present() || http_parse_url_ex(r->url, &u) != 0) return -3;
  if (!is_ip_literal(u.host, &ip) && dns_resolve(u.host, &ip, 5000) != 0) return -2;

  u32 blen = r->body ? (u32)strlen(r->body) : 0;
  const char *tok = r->token && r->token[0] ? r->token : 0;
  u32 need = (u32)strlen(u.path) + (u32)strlen(u.host) +
             (tok ? (u32)strlen(tok) : 0) + 220;
  if (need >= sizeof(head)) return -3;
  char num[12];
  int d = sizeof(num);
  u32 v = blen;
  num[--d] = 0;
  do { num[--d] = (char)('0' + v % 10); v /= 10; } while (v);

  int p = 0, max = sizeof(head);
  p = append_str(head, p, max, r->method);
  p = append_str(head, p, max, " ");
  p = append_str(head, p, max, u.path);
  p = append_str(head, p, max, " HTTP/1.0\r\nHost: ");
  p = append_str(head, p, max, u.host);
  p = append_str(head, p, max, "\r\nUser-Agent: Xeno/" XENO_VERSION "\r\nConnection: close\r\n");
  if (tok) {
    p = append_str(head, p, max, "Authorization: Bearer ");
    p = append_str(head, p, max, tok);
    p = append_str(head, p, max, "\r\n");
  }
  if (r->body) {
    p = append_str(head, p, max, "Content-Type: application/json\r\nContent-Length: ");
    p = append_str(head, p, max, num + d);
    p = append_str(head, p, max, "\r\n");
  }
  p = append_str(head, p, max, "\r\n");

  int sock = tcp_socket();
  if (sock < 0) return -3;
  if (tcp_connect(sock, ip, u.port) != 0) {
    tcp_close(sock);
    return -4;
  }
  tls_session_t *tls = 0;
  int rc = 0;
  if (u.scheme_https) {
    tls = tls_open(sock, u.host, 0);
    if (!tls || tls_handshake(tls) != 0) rc = -6;
  }
  if (!rc && tls) {
    if (tls_send(tls, (const u8 *)head, (u32)p) != p ||
        (blen && tls_send(tls, (const u8 *)r->body, blen) != (int)blen))
      rc = -7;
  } else if (!rc) {
    if (tcp_send(sock, (const u8 *)head, (u32)p) != p ||
        (blen && tcp_send(sock, (const u8 *)r->body, blen) != (int)blen))
      rc = -7;
  }

  u8 *out = (u8 *)r->out;
  u32 total = 0, cap = r->out_cap - 1, hdr = 0;
  int length = -1;                      /* Content-Length, if sent */
  u32 start = (u32)pit_ticks();
  while (!rc && (u32)pit_ticks() - start < 8000) {
    if (hdr && length >= 0 && total - hdr >= (u32)length) break;
    if (total >= cap) { rc = -8; break; }
    int n;
    if (tls) {
      n = tls_recv_wait(tls, out + total, cap - total, 50);
      if (n < 0) {                      /* -1: clean close_notify */
        if (n != -1 && length < 0) rc = -8;
        break;
      }
    } else {
      n = tcp_recv_wait(sock, out + total, cap - total, 50);
      if (n <= 0 && (tcp_peer_closed(sock) || tcp_is_closed(sock))) break;
    }
    if (n <= 0) continue;
    total += (u32)n;
    start = (u32)pit_ticks();
    if (!hdr)
      for (u32 i = 0; i + 3 < total; i++)
        if (!memcmp(out + i, "\r\n\r\n", 4)) {
          hdr = i + 4;
          for (u32 j = 0; j + 18 < hdr; j++)
            if (out[j] == '\n' && ascii_prefix_i(out + j + 1, "content-length:")) {
              u32 k = j + 16, len = 0;
              while (out[k] == ' ') k++;
              while (out[k] >= '0' && out[k] <= '9' && len < 100000000u)
                len = len * 10 + (u32)(out[k++] - '0');
              length = (int)len;
              break;
            }
          /* 204 and 304 never have a body, whatever the headers say */
          if (hdr >= 12 && (!memcmp(out + 9, "204", 3) || !memcmp(out + 9, "304", 3)))
            length = 0;
          break;
        }
  }
  if (tls) tls_close(tls, 1);
  tcp_close(sock);
  if (rc) return rc;
  if (!hdr || total < 12 || (length >= 0 && total - hdr < (u32)length)) return -8;
  r->status = (out[9] - '0') * 100 + (out[10] - '0') * 10 + (out[11] - '0');
  total -= hdr;
  memmove(out, out + hdr, total);
  out[total] = 0;
  return (int)total;
}
