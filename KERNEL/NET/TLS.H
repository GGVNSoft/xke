#pragma once
#include "TYPES.H"

typedef struct tls_session tls_session_t;

typedef struct {
    int skip_verify;
    const u8 *ca_der;
    u32 ca_der_len;
    u32 timeout_ticks;
} tls_config_t;

void tls_init(void);
void tls_set_quiet(int quiet);   /* no warnings over a full-screen program */
void tls_set_default_config(const tls_config_t *cfg);

tls_session_t *tls_open(int tcp_sock, const char *sni_host, const tls_config_t *cfg);
int tls_handshake(tls_session_t *s);
int tls_send(tls_session_t *s, const u8 *data, u32 len);
int tls_recv(tls_session_t *s, u8 *buf, u32 maxlen);
int tls_recv_wait(tls_session_t *s, u8 *buf, u32 maxlen, u32 timeout_ticks);
void tls_close(tls_session_t *s, int send_notify);
int tls_last_alert(const tls_session_t *s);
