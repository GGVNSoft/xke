/* Minimal TLS 1.2 client: ECDHE (x25519, P-256) + AES-128-GCM + SHA-256.
 *
 * WARNING: the server certificate chain and the ServerKeyExchange signature
 * are NOT verified. Traffic is encrypted against passive listeners only; an
 * active man in the middle can impersonate any server. */
#include "TLS.H"
#include "TCP.H"
#include "PIT.H"
#include "PRINTF.H"
#include "STRING.H"
#include "SHA256.H"
#include "HMAC.H"
#include "AES.H"
#include "X25519.H"
#include "P256.H"

#define TLS_MAX_SESSIONS 1
#define TLS_MAX_PLAIN    16384u
#define TLS_GCM_OVERHEAD 24u                 /* explicit nonce + tag */
#define TLS_MAX_RECORD   (TLS_MAX_PLAIN + 256u)
#define TLS_TX_CHUNK     1024u

#define CT_CCS       20
#define CT_ALERT     21
#define CT_HANDSHAKE 22
#define CT_APPDATA   23

#define HT_HELLO_REQUEST       0
#define HT_CLIENT_HELLO        1
#define HT_SERVER_HELLO        2
#define HT_CERTIFICATE         11
#define HT_SERVER_KEY_EXCHANGE 12
#define HT_CERTIFICATE_REQUEST 13
#define HT_SERVER_HELLO_DONE   14
#define HT_CLIENT_KEY_EXCHANGE 16
#define HT_FINISHED            20

struct tls_session {
    int used;
    int sock;
    int tx_enc, rx_enc;
    int ready;              /* handshake finished */
    int eof;
    int ems;                /* extended master secret negotiated */
    int last_alert;
    int skip_verify;
    u32 timeout_ticks;
    char sni[128];

    u8 client_random[32];
    u8 server_random[32];
    u8 master[48];
    u16 cipher_suite;

    aes_ctx_t tx_key, rx_key;
    u8 tx_h[16], rx_h[16];      /* GHASH keys */
    u8 tx_salt[4], rx_salt[4];
    u64 tx_seq, rx_seq;

    u32 pt_off, pt_len;         /* unread plaintext inside rec_buf */
    sha256_ctx_t transcript;
};

static tls_session_t g_sessions[TLS_MAX_SESSIONS];
static int g_quiet;
void tls_set_quiet(int quiet) { g_quiet = quiet; }
static u8 rec_buf[TLS_MAX_RECORD];
static u8 tx_buf[5 + TLS_TX_CHUNK + TLS_GCM_OVERHEAD];
static tls_config_t g_default_cfg = {
    .skip_verify = 1,
    .ca_der = 0,
    .ca_der_len = 0,
    .timeout_ticks = 5000,
};

/* ---- randomness ------------------------------------------------------- */

static u64 rdtsc(void) {
    u32 lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}

static int rdrand64(u64 *v) {
    u32 a = 1, b, c, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    if (!(c & (1u << 30))) return 0;
    for (int i = 0; i < 10; i++) {
        u8 ok;
        __asm__ volatile("rdrand %0; setc %1" : "=r"(*v), "=qm"(ok));
        if (ok) return 1;
    }
    return 0;
}

static void tls_rng(u8 *dst, u32 n) {
    static u8 pool[32];
    static u64 counter;
    while (n) {
        u64 in[4] = { ++counter, rdtsc(), pit_ticks(), 0 };
        u8 out[32];
        sha256_ctx_t c;
        (void)rdrand64(&in[3]);
        sha256_init(&c);
        sha256_update(&c, pool, 32);
        sha256_update(&c, in, sizeof(in));
        sha256_final(&c, pool);
        sha256(pool, 32, out);
        u32 k = n < 32 ? n : 32;
        memcpy(dst, out, k);
        dst += k;
        n -= k;
    }
}

/* ---- PRF (RFC 5246 section 5) ----------------------------------------- */

static void tls_prf(const u8 *secret, u32 secret_len, const char *label,
                    const u8 *seed, u32 seed_len, u8 *out, u32 out_len) {
    u8 buf[32 + 96];            /* A(i) || label || seed */
    u8 a[32], block[32];
    u32 label_len = (u32)strlen(label);
    u32 ls = label_len + seed_len;
    memcpy(buf + 32, label, label_len);
    memcpy(buf + 32 + label_len, seed, seed_len);
    hmac_sha256(secret, secret_len, buf + 32, ls, a);
    while (out_len) {
        memcpy(buf, a, 32);
        hmac_sha256(secret, secret_len, buf, 32 + ls, block);
        u32 k = out_len < 32 ? out_len : 32;
        memcpy(out, block, k);
        out += k;
        out_len -= k;
        hmac_sha256(secret, secret_len, buf, 32, a);
    }
}

/* ---- AES-128-GCM ------------------------------------------------------ */

static u64 load_be64(const u8 *p) {
    u64 v = 0;
    for (int i = 0; i < 8; i++) v = (v << 8) | p[i];
    return v;
}

static void store_be64(u8 *p, u64 v) {
    for (int i = 7; i >= 0; i--) { p[i] = (u8)v; v >>= 8; }
}

static void ghash_mul(u8 x[16], const u8 h[16]) {
    u64 zh = 0, zl = 0, vh = load_be64(h), vl = load_be64(h + 8);
    for (int i = 0; i < 128; i++) {
        u64 bit = 0 - (u64)((x[i >> 3] >> (7 - (i & 7))) & 1);
        zh ^= vh & bit;
        zl ^= vl & bit;
        u64 carry = 0 - (vl & 1);
        vl = (vl >> 1) | (vh << 63);
        vh = (vh >> 1) ^ (carry & 0xE100000000000000ULL);
    }
    store_be64(x, zh);
    store_be64(x + 8, zl);
}

static void ghash(u8 y[16], const u8 h[16], const u8 *d, u32 len) {
    while (len) {
        u32 k = len < 16 ? len : 16;
        for (u32 i = 0; i < k; i++) y[i] ^= d[i];
        ghash_mul(y, h);
        d += k;
        len -= k;
    }
}

/* in may overlap out as long as out <= in */
static void gcm_crypt(const aes_ctx_t *key, const u8 h[16], const u8 nonce[12],
                      const u8 aad[13], const u8 *in, u8 *out, u32 len,
                      int decrypt, u8 tag[16]) {
    u8 ctr[16], ks[16], y[16], lens[16];
    u32 n = 1;
    memcpy(ctr, nonce, 12);
    memset(y, 0, 16);
    ghash(y, h, aad, 13);
    for (u32 off = 0; off < len; off += 16) {
        u32 k = len - off < 16 ? len - off : 16;
        n++;
        ctr[12] = (u8)(n >> 24); ctr[13] = (u8)(n >> 16);
        ctr[14] = (u8)(n >> 8);  ctr[15] = (u8)n;
        aes_encrypt_block(key, ctr, ks);
        if (decrypt) ghash(y, h, in + off, k);
        for (u32 i = 0; i < k; i++) out[off + i] = (u8)(in[off + i] ^ ks[i]);
        if (!decrypt) ghash(y, h, out + off, k);
    }
    store_be64(lens, 13 * 8);
    store_be64(lens + 8, (u64)len * 8);
    ghash(y, h, lens, 16);
    ctr[12] = ctr[13] = ctr[14] = 0;
    ctr[15] = 1;
    aes_encrypt_block(key, ctr, ks);
    for (int i = 0; i < 16; i++) tag[i] = (u8)(y[i] ^ ks[i]);
}

/* ---- record layer ----------------------------------------------------- */

static int tcp_read_exact(int sock, u8 *dst, u32 len, u32 timeout_ticks) {
    u32 got = 0;
    u32 start = (u32)pit_ticks();
    while (got < len) {
        if ((u32)pit_ticks() - start >= timeout_ticks) return -1;
        int n = tcp_recv_wait(sock, dst + got, len - got, 50);
        if (n > 0) {
            got += (u32)n;
            start = (u32)pit_ticks();
        } else if (tcp_is_closed(sock) || tcp_peer_closed(sock)) {
            return -1;
        }
    }
    return 0;
}

static void make_aad(u8 aad[13], u64 seq, u8 ct, u32 len) {
    store_be64(aad, seq);
    aad[8] = ct; aad[9] = 3; aad[10] = 3;
    aad[11] = (u8)(len >> 8); aad[12] = (u8)len;
}

/* len <= TLS_TX_CHUNK */
static int send_record(tls_session_t *s, u8 ct, const u8 *data, u32 len) {
    u32 out = len;
    if (len > TLS_TX_CHUNK) return -1;
    if (s->tx_enc) {
        u8 nonce[12], aad[13];
        memcpy(nonce, s->tx_salt, 4);
        store_be64(nonce + 4, s->tx_seq);
        memcpy(tx_buf + 5, nonce + 4, 8);
        make_aad(aad, s->tx_seq, ct, len);
        gcm_crypt(&s->tx_key, s->tx_h, nonce, aad, data, tx_buf + 13, len, 0,
                  tx_buf + 13 + len);
        out = len + TLS_GCM_OVERHEAD;
        s->tx_seq++;
    } else {
        memcpy(tx_buf + 5, data, len);
    }
    tx_buf[0] = ct; tx_buf[1] = 3; tx_buf[2] = 3;
    tx_buf[3] = (u8)(out >> 8); tx_buf[4] = (u8)out;
    return tcp_send(s->sock, tx_buf, 5 + out) == (int)(5 + out) ? 0 : -1;
}

/* reads one record into rec_buf and decrypts it in place */
static int recv_record(tls_session_t *s, u8 *ct, u32 *len) {
    u8 hdr[5];
    if (tcp_read_exact(s->sock, hdr, 5, s->timeout_ticks) != 0) return -1;
    u32 rlen = ((u32)hdr[3] << 8) | hdr[4];
    if (hdr[1] != 3 || rlen > TLS_MAX_RECORD) return -2;
    if (tcp_read_exact(s->sock, rec_buf, rlen, s->timeout_ticks) != 0) return -3;
    *ct = hdr[0];
    if (s->rx_enc) {
        u8 nonce[12], aad[13], want[16], tag[16], diff = 0;
        if (rlen < TLS_GCM_OVERHEAD) return -4;
        u32 plen = rlen - TLS_GCM_OVERHEAD;
        if (plen > TLS_MAX_PLAIN) return -2;
        memcpy(nonce, s->rx_salt, 4);
        memcpy(nonce + 4, rec_buf, 8);
        make_aad(aad, s->rx_seq, hdr[0], plen);
        memcpy(want, rec_buf + 8 + plen, 16);
        gcm_crypt(&s->rx_key, s->rx_h, nonce, aad, rec_buf + 8, rec_buf, plen,
                  1, tag);
        for (int i = 0; i < 16; i++) diff |= (u8)(tag[i] ^ want[i]);
        if (diff) return -5;
        s->rx_seq++;
        rlen = plen;
    }
    *len = rlen;
    return 0;
}

static void note_alert(tls_session_t *s, u32 len) {
    s->last_alert = len >= 2 ? rec_buf[1] : -1;
}

/* ---- handshake -------------------------------------------------------- */

/* Handshake messages may be split over several records (certificate chains
 * nearly always are) or packed into one, so read them as a byte stream. */
static int hs_read(tls_session_t *s, u8 *dst, u32 n) {
    while (n) {
        if (s->pt_off == s->pt_len) {
            u8 ct;
            u32 len;
            if (recv_record(s, &ct, &len) != 0) return -1;
            if (ct == CT_ALERT) { note_alert(s, len); return -1; }
            if (ct != CT_HANDSHAKE) return -1;
            s->pt_off = 0;
            s->pt_len = len;
            continue;
        }
        u32 k = s->pt_len - s->pt_off;
        if (k > n) k = n;
        sha256_update(&s->transcript, rec_buf + s->pt_off, k);
        if (dst) { memcpy(dst, rec_buf + s->pt_off, k); dst += k; }
        s->pt_off += k;
        n -= k;
    }
    return 0;
}

/* next message: up to cap bytes of the body are kept, the rest is hashed
 * and dropped */
static int hs_next(tls_session_t *s, u8 *type, u8 *body, u32 cap, u32 *len) {
    u8 h[4];
    if (hs_read(s, h, 4) != 0) return -1;
    *type = h[0];
    *len = ((u32)h[1] << 16) | ((u32)h[2] << 8) | h[3];
    if (*len > 65536u) return -1;
    u32 keep = *len < cap ? *len : cap;
    if (hs_read(s, body, keep) != 0) return -1;
    return hs_read(s, 0, *len - keep);
}

static int hs_send(tls_session_t *s, const u8 *msg, u32 len) {
    sha256_update(&s->transcript, msg, len);
    return send_record(s, CT_HANDSHAKE, msg, len);
}

static void transcript_hash(const tls_session_t *s, u8 out[32]) {
    sha256_ctx_t c = s->transcript;
    sha256_final(&c, out);
}

static u32 put16(u8 *p, u32 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; return 2; }

static int build_client_hello(tls_session_t *s, u8 *out) {
    static const u8 fixed_ext[] = {
        0x00, 0x0A, 0x00, 6, 0x00, 4, 0x00, 0x1D, 0x00, 0x17, /* groups  */
        0x00, 0x0B, 0x00, 2, 1, 0,                            /* points  */
        0x00, 0x0D, 0x00, 16, 0x00, 14,                       /* sigalgs */
        0x04, 0x03, 0x08, 0x04, 0x05, 0x03, 0x08, 0x05,
        0x04, 0x01, 0x05, 0x01, 0x06, 0x01,
        0x00, 0x17, 0x00, 0,                                  /* EMS     */
        0xFF, 0x01, 0x00, 1, 0,                               /* reneg   */
        0x00, 0x10, 0x00, 11, 0x00, 9, 8,
        'h', 't', 't', 'p', '/', '1', '.', '1',
    };
    u32 sni_len = (u32)strlen(s->sni);
    u32 p = 4;
    p += put16(out + p, 0x0303);
    memcpy(out + p, s->client_random, 32);
    p += 32;
    out[p++] = 0;                                   /* no session id */
    p += put16(out + p, 4);
    p += put16(out + p, 0xC02B);                    /* ECDHE-ECDSA-AES128-GCM */
    p += put16(out + p, 0xC02F);                    /* ECDHE-RSA-AES128-GCM   */
    out[p++] = 1;
    out[p++] = 0;                                   /* no compression */
    u32 ext_len_at = p;
    p += 2;
    if (sni_len) {
        p += put16(out + p, 0);
        p += put16(out + p, sni_len + 5);
        p += put16(out + p, sni_len + 3);
        out[p++] = 0;
        p += put16(out + p, sni_len);
        memcpy(out + p, s->sni, sni_len);
        p += sni_len;
    }
    memcpy(out + p, fixed_ext, sizeof(fixed_ext));
    p += sizeof(fixed_ext);
    put16(out + ext_len_at, p - ext_len_at - 2);
    out[0] = HT_CLIENT_HELLO;
    out[1] = 0;
    put16(out + 2, p - 4);
    return (int)p;
}

static int parse_server_hello(tls_session_t *s, const u8 *b, u32 len) {
    if (len < 38 || b[0] != 3 || b[1] != 3) return -1;
    memcpy(s->server_random, b + 2, 32);
    u32 p = 35 + b[34];
    if (p + 3 > len) return -1;
    s->cipher_suite = (u16)(((u16)b[p] << 8) | b[p + 1]);
    p += 3;                                         /* suite + compression */
    if (s->cipher_suite != 0xC02B && s->cipher_suite != 0xC02F) return -1;
    if (p + 2 > len) return 0;                      /* no extensions */
    p += 2;
    while (p + 4 <= len) {
        u32 type = ((u32)b[p] << 8) | b[p + 1];
        u32 n = ((u32)b[p + 2] << 8) | b[p + 3];
        if (type == 0x0017) s->ems = 1;
        p += 4 + n;
    }
    return 0;
}

static void derive_keys(tls_session_t *s, const u8 pms[32]) {
    u8 seed[64], kb[40];
    u8 zero[16];
    if (s->ems) {
        u8 h[32];
        transcript_hash(s, h);
        tls_prf(pms, 32, "extended master secret", h, 32, s->master, 48);
    } else {
        memcpy(seed, s->client_random, 32);
        memcpy(seed + 32, s->server_random, 32);
        tls_prf(pms, 32, "master secret", seed, 64, s->master, 48);
    }
    memcpy(seed, s->server_random, 32);
    memcpy(seed + 32, s->client_random, 32);
    tls_prf(s->master, 48, "key expansion", seed, 64, kb, sizeof(kb));
    aes_setkey(&s->tx_key, kb, 128);
    aes_setkey(&s->rx_key, kb + 16, 128);
    memcpy(s->tx_salt, kb + 32, 4);
    memcpy(s->rx_salt, kb + 36, 4);
    memset(zero, 0, 16);
    aes_encrypt_block(&s->tx_key, zero, s->tx_h);
    aes_encrypt_block(&s->rx_key, zero, s->rx_h);
    memset(kb, 0, sizeof(kb));
}

void tls_init(void) {
    memset(g_sessions, 0, sizeof(g_sessions));
}

void tls_set_default_config(const tls_config_t *cfg) {
    if (cfg) g_default_cfg = *cfg;
}

tls_session_t *tls_open(int tcp_sock, const char *sni_host, const tls_config_t *cfg) {
    if (tcp_sock < 0) return 0;
    for (int i = 0; i < TLS_MAX_SESSIONS; i++) {
        if (!g_sessions[i].used) {
            tls_session_t *s = &g_sessions[i];
            memset(s, 0, sizeof(*s));
            s->used = 1;
            s->sock = tcp_sock;
            s->timeout_ticks = (cfg && cfg->timeout_ticks) ? cfg->timeout_ticks : g_default_cfg.timeout_ticks;
            s->skip_verify = cfg ? cfg->skip_verify : g_default_cfg.skip_verify;
            if (sni_host) {
                u32 n = (u32)strlen(sni_host);
                if (n >= sizeof(s->sni)) n = sizeof(s->sni) - 1;
                memcpy(s->sni, sni_host, n);
                s->sni[n] = 0;
            }
            tls_rng(s->client_random, sizeof(s->client_random));
            return s;
        }
    }
    return 0;
}

int tls_handshake(tls_session_t *s) {
    static u8 msg[512];
    u8 priv[32], pub[65], peer[65], pms[32], body[80];
    u32 group = 0, pub_len;
    u8 type, ct, any = 0;
    u32 len;
    int want_cert = 0;

    if (!s || !s->used) return -1;
    if (!s->skip_verify) return -11;    /* verification is not implemented */
    if (!g_quiet)
        kprintf("[tls] warning: server certificate is NOT verified\n");

    sha256_init(&s->transcript);
    if (hs_send(s, msg, (u32)build_client_hello(s, msg)) != 0) return -2;

    if (hs_next(s, &type, msg, sizeof(msg), &len) != 0 || type != HT_SERVER_HELLO)
        return -3;
    if (len > sizeof(msg) || parse_server_hello(s, msg, len) != 0) return -4;

    for (;;) {
        if (hs_next(s, &type, body, sizeof(body), &len) != 0) return -5;
        if (type == HT_SERVER_KEY_EXCHANGE) {
            /* named_curve, group, point; the signature is ignored */
            if (len < 36 || body[0] != 3 || body[1] != 0) return -6;
            if (body[2] == 0x1D && body[3] == 32) {
                memcpy(peer, body + 4, 32);
            } else if (body[2] == 0x17 && body[3] == 65 && len >= 69) {
                memcpy(peer, body + 4, 65);
            } else {
                return -6;
            }
            group = body[2];
        } else if (type == HT_CERTIFICATE_REQUEST) {
            want_cert = 1;
        } else if (type == HT_SERVER_HELLO_DONE) {
            break;
        }
    }
    if (!group) return -6;

    if (want_cert) {                    /* we have none: send an empty list */
        static const u8 empty[7] = { HT_CERTIFICATE, 0, 0, 3, 0, 0, 0 };
        if (hs_send(s, empty, sizeof(empty)) != 0) return -7;
    }

    tls_rng(priv, 32);
    if (group == 0x1D) {
        static const u8 base[32] = { 9 };
        x25519(pub, priv, base);
        x25519(pms, priv, peer);
        pub_len = 32;
        for (int i = 0; i < 32; i++) any |= pms[i];
        if (!any) return -8;            /* low order point (RFC 7748 6.1) */
    } else {
        u8 shared[65];
        if (p256_mul(shared, priv, peer) != 0 || p256_mul(pub, priv, 0) != 0)
            return -8;
        memcpy(pms, shared + 1, 32);    /* the X coordinate */
        pub_len = 65;
    }
    memset(priv, 0, 32);

    msg[0] = HT_CLIENT_KEY_EXCHANGE;
    msg[1] = 0; msg[2] = 0;
    msg[3] = (u8)(pub_len + 1);
    msg[4] = (u8)pub_len;
    memcpy(msg + 5, pub, pub_len);
    if (hs_send(s, msg, 5 + pub_len) != 0) return -7;

    derive_keys(s, pms);
    memset(pms, 0, 32);

    msg[0] = 1;
    if (send_record(s, CT_CCS, msg, 1) != 0) return -7;
    s->tx_enc = 1;

    msg[0] = HT_FINISHED;
    msg[1] = 0; msg[2] = 0; msg[3] = 12;
    transcript_hash(s, body);
    tls_prf(s->master, 48, "client finished", body, 32, msg + 4, 12);
    if (hs_send(s, msg, 16) != 0) return -7;

    /* server ChangeCipherSpec, then its Finished under the new keys */
    if (s->pt_off != s->pt_len) return -9;
    if (recv_record(s, &ct, &len) != 0) return -9;
    if (ct == CT_ALERT) { note_alert(s, len); return -9; }
    if (ct != CT_CCS) return -9;
    s->rx_enc = 1;
    s->pt_off = s->pt_len = 0;

    {
        u8 h[32], expect[12], diff = 0;
        transcript_hash(s, h);
        tls_prf(s->master, 48, "server finished", h, 32, expect, 12);
        if (hs_next(s, &type, body, sizeof(body), &len) != 0 ||
            type != HT_FINISHED || len != 12)
            return -10;
        for (int i = 0; i < 12; i++) diff |= (u8)(body[i] ^ expect[i]);
        if (diff) return -10;
    }
    s->pt_off = s->pt_len = 0;
    s->ready = 1;
    return 0;
}

int tls_send(tls_session_t *s, const u8 *data, u32 len) {
    if (!s || !s->used || !data) return -1;
    if (!s->ready) return -2;
    u32 sent = 0;
    while (sent < len) {
        u32 chunk = len - sent > TLS_TX_CHUNK ? TLS_TX_CHUNK : len - sent;
        if (send_record(s, CT_APPDATA, data + sent, chunk) != 0) return -3;
        sent += chunk;
    }
    return (int)sent;
}

/* copies out already decrypted data only */
int tls_recv(tls_session_t *s, u8 *buf, u32 maxlen) {
    if (!s || !s->used || !buf || !maxlen) return -1;
    u32 n = s->pt_len - s->pt_off;
    if (n > maxlen) n = maxlen;
    memcpy(buf, rec_buf + s->pt_off, n);
    s->pt_off += n;
    return (int)n;
}

/* >0 bytes, 0 nothing yet, -1 close_notify received, < -1 error
 * (including a connection cut without close_notify) */
int tls_recv_wait(tls_session_t *s, u8 *buf, u32 maxlen, u32 timeout_ticks) {
    if (!s || !s->used || !buf || !maxlen) return -2;
    int ready = tls_recv(s, buf, maxlen);
    if (ready > 0) return ready;
    if (!s->ready) return -2;
    if (s->eof) return -1;

    u32 start = (u32)pit_ticks();
    do {
        u8 ct;
        u32 len;
        /* do not start a record until its first byte is there, so that a
         * timeout never leaves the stream in the middle of one */
        if (tcp_is_closed(s->sock)) return -3;
        u8 first;
        int got = tcp_recv_wait(s->sock, &first, 1, 50);
        if (got <= 0) {
            if (tcp_peer_closed(s->sock)) return -3;
            continue;
        }
        tcp_unread(s->sock);
        if (recv_record(s, &ct, &len) != 0) return -4;
        if (ct == CT_APPDATA) {
            if (!len) continue;
            s->pt_off = 0;
            s->pt_len = len;
            return tls_recv(s, buf, maxlen);
        }
        if (ct == CT_ALERT) {
            note_alert(s, len);
            s->eof = 1;
            return s->last_alert == 0 ? -1 : -5;
        }
        /* post-handshake messages (HelloRequest, tickets) are ignored */
        start = (u32)pit_ticks();
    } while ((u32)pit_ticks() - start < timeout_ticks);
    return 0;
}

void tls_close(tls_session_t *s, int send_notify) {
    if (!s || !s->used) return;
    if (send_notify && s->ready) {
        u8 alert[2] = { 1, 0 };
        send_record(s, CT_ALERT, alert, 2);
    }
    memset(s, 0, sizeof(*s));
}

int tls_last_alert(const tls_session_t *s) {
    return s ? s->last_alert : -1;
}
