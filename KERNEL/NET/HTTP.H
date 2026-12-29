#pragma once
#include "TYPES.H"

/* called after every received chunk: bytes so far, buffer capacity, user
 * data.  NULL everywhere except for the Invoker's progress bar.          */
typedef void (*http_progress_fn)(u32 got, u32 cap, void *ctx);

int http_parse_url(const char *url, char *host, u32 host_size, char *path, u32 path_size);
int http_get(const char *host, const char *path, u8 *out, u32 maxlen, int verbose);
int http_get_port(const char *host, const char *path, u16 port, u8 *out, u32 maxlen, int verbose);
int http_get_url(const char *url, u8 *out, u32 maxlen, int verbose);

/* the same with a progress callback */
int http_get_port_cb(const char *host, const char *path, u16 port, u8 *out,
                     u32 maxlen, int verbose, http_progress_fn cb, void *ctx);
int http_get_url_cb(const char *url, u8 *out, u32 maxlen, int verbose,
                    http_progress_fn cb, void *ctx);

int is_ip_literal(const char *s, u32 *out_ip);
