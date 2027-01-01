#include "SSHSRV.H"
#include "VERSION.H"
#include "SSHPKT.H"
#include "USRAUTH.H"
#include "ED25519.H"
#include "SHA256.H"
#include "SHA512.H"
#include "RSA.H"
#include "DH.H"
#include "BIGNUM.H"
#include "AUTH.H"
#include "CONSOLE.H"
#include "SHELL.H"
#include "TCP.H"
#include "NET.H"
#include "PIT.H"
#include "RTC.H"
#include "STRING.H"
#include "STDLIB.H"

/* The Xeno SSH server. It speaks one complete RFC 4253 transport session
 * (banner, KEXINIT negotiation, diffie-hellman-group14-sha256, NEWKEYS),
 * then RFC 4252 userauth over the sealed packets with the OS account
 * database and the machine's ed25519 identity, and finally a minimal
 * RFC 4254 session channel that runs a few built-in commands. */

/* SSH message numbers, RFC 4253 / 4254 */
#define MSG_DISCONNECT          1
#define MSG_IGNORE              2
#define MSG_UNIMPLEMENTED       3
#define MSG_DEBUG               4
#define MSG_KEXINIT            20
#define MSG_NEWKEYS            21
#define MSG_KEXDH_INIT         30
#define MSG_KEXDH_REPLY        31
#define MSG_EXT_INFO            7     /* RFC 8308, first packet after NEWKEYS */
#define MSG_GLOBAL_REQUEST     80
#define MSG_REQUEST_FAILURE    82
#define MSG_CHANNEL_OPEN       90
#define MSG_CHANNEL_OPEN_CONFIRMATION 91
#define MSG_CHANNEL_OPEN_FAILURE      92
#define MSG_CHANNEL_WINDOW_ADJUST     93
#define MSG_CHANNEL_DATA       94
#define MSG_CHANNEL_EOF        96
#define MSG_CHANNEL_CLOSE      97
#define MSG_CHANNEL_REQUEST    98
#define MSG_CHANNEL_SUCCESS    99
#define MSG_CHANNEL_FAILURE   100

#define SSRV_LOCAL_ID   "SSH-2.0-Xeno_" XENO_VERSION  /* V_S, no CR/LF */
#define SSRV_TIMEOUT    30000u      /* ms for one read or accept phase */
#define SSRV_ACCEPT_TO  120000u     /* ms for the client to connect */
#define SSRV_RD_CAP     2048        /* stream reassembly buffer */
#define SSRV_VERSION_CAP 128
#define SSRV_ICAP       2048        /* largest client KEXINIT kept for H: a
                                     * modern client (OpenSSH) lists ~1.5 KB
                                     * of algorithms in its name-lists */

typedef struct {
    u8 buf[SSRV_RD_CAP];
    u32 have;
} ss_rd_t;

/* one session at a time: the whole server is driven from the shell */
static int g_sock;
static ss_rd_t g_rd;
static u32 g_out_seq, g_in_seq;      /* RFC 4253 sequence numbers */
static ssh_keys_t g_keys;
static u8 g_i_c[SSRV_ICAP];          /* client KEXINIT payload, for H */
static u32 g_i_c_len;
static u8 g_i_s[512];                /* our KEXINIT payload, for H */
static u32 g_i_s_len;
static u8 g_sid[32];                 /* session id = first exchange hash */
static const char *g_host_alg;       /* host key algorithm picked in kex */
static u8 g_kblob[RSA_BLOB_MAX];     /* K_S during kex, the RSA user key
                                      * the account may log in with after */

/* the one session channel: packet scratch shared by the exec path and the
 * interactive shell (each builds a packet, sends it, then reuses the
 * buffer) plus the state of the terminal we mirror to the client */
static u8 g_in[4 + SSH_PACKET_MAX], g_out[4 + SSH_PACKET_MAX];

/* Packet scratch for the send and receive paths: the pairs never run at
 * the same time (the network poll below this file never re-enters it),
 * so one buffer per phase serves both directions. */
static u8 g_pkt_plain[4 + SSRV_RD_CAP];          /* kex phase, unsealed */
static u8 g_pkt[4 + SSH_PACKET_MAX + 64];        /* after NEWKEYS        */
static u32 g_peer;                   /* the client's channel number */
static u32 g_peer_mss = 512;         /* largest payload it will accept */
static int  g_tty;                   /* console output is being forwarded */
static char g_line[128];             /* half-typed command line */
static u32  g_line_n;
static u8   g_obuf[512];             /* text waiting for a CHANNEL_DATA */
static u32  g_obuf_n;
static int  g_esc;                   /* swallowing an escape sequence */
static int  g_last_cr;               /* the CR of a CRLF pair was seen */

/* ---- wire helpers ---- */

static void put_u32(u8 *o, u32 *p, u32 v) {
    o[(*p)++] = (u8)(v >> 24);
    o[(*p)++] = (u8)(v >> 16);
    o[(*p)++] = (u8)(v >> 8);
    o[(*p)++] = (u8)v;
}

static void put_bytes(u8 *o, u32 *p, const void *b, u32 n) {
    put_u32(o, p, n);
    memcpy(o + *p, b, n);
    *p += n;
}

static void put_str(u8 *o, u32 *p, const char *s) {
    put_bytes(o, p, s, (u32)strlen(s));
}

static int get_u32(const u8 *i, u32 len, u32 *p, u32 *v) {
    if (*p > len || len - *p < 4) return 0;
    *v = ((u32)i[*p] << 24) | ((u32)i[*p + 1] << 16) |
         ((u32)i[*p + 2] << 8) | (u32)i[*p + 3];
    *p += 4;
    return 1;
}

static int get_bytes(const u8 *i, u32 len, u32 *p, const u8 **b, u32 *n) {
    if (!get_u32(i, len, p, n)) return 0;
    if (*p > len || len - *p < *n) return 0;
    *b = i + *p;
    *p += *n;
    return 1;
}

/* mpint on the wire (RFC 4253 section 5): strip leading zero bytes and
 * prepend a sign byte when the top bit is set; includes the length prefix */
static u32 mpint_bytes(const u8 *bin, u32 n, u8 *out, u32 cap) {
    u32 p = 0;
    while (n && bin[0] == 0) { bin++; n--; }
    if (n && (bin[0] & 0x80)) {
        if (cap < 5 + n) return 0;
        put_u32(out, &p, n + 1);
        out[p++] = 0;
        memcpy(out + p, bin, n);
        p += n;
    } else {
        if (cap < 4 + n) return 0;
        put_u32(out, &p, n);
        if (n) { memcpy(out + p, bin, n); p += n; }
    }
    return p;
}

/* the exchange hash feeds every field as a length prefixed string */
static void h_bytes(sha256_ctx_t *c, const u8 *p, u32 n) {
    u8 l[4];
    l[0] = (u8)(n >> 24);
    l[1] = (u8)(n >> 16);
    l[2] = (u8)(n >> 8);
    l[3] = (u8)n;
    sha256_update(c, l, 4);
    if (n) sha256_update(c, p, n);
}

static void h_mpint(sha256_ctx_t *c, const u8 *bin, u32 n) {
    u8 tmp[4 + 260];
    u32 w = mpint_bytes(bin, n, tmp, sizeof(tmp));
    if (w) sha256_update(c, tmp, w);
}

static int ss_unhex(const char *s, u8 *out, int n) {
    for (int i = 0; i < n; i++) {
        int hi = s[2 * i], lo = s[2 * i + 1];
        if (!hi || !lo) return 0;
        hi = hi >= '0' && hi <= '9' ? hi - '0' : (hi | 32) - 'a' + 10;
        lo = lo >= '0' && lo <= '9' ? lo - '0' : (lo | 32) - 'a' + 10;
        if (hi < 0 || hi > 15 || lo < 0 || lo > 15) return 0;
        out[i] = (u8)((hi << 4) | lo);
    }
    return 1;
}

/* ---- stream I/O over the TCP connection ---- */

static int ss_send_raw(const u8 *data, u32 n) {
    return tcp_send(g_sock, data, n) == (int)n;
}

/* pull exactly n bytes out of the stream, buffering the leftovers */
static int ss_read(u8 *dst, u32 n) {
    u32 got = 0;
    while (got < n) {
        if (g_rd.have) {
            u32 take = g_rd.have < n - got ? g_rd.have : n - got;
            memcpy(dst + got, g_rd.buf, take);
            got += take;
            g_rd.have -= take;
            memmove(g_rd.buf, g_rd.buf + take, g_rd.have);
        } else {
            int k = tcp_recv_wait(g_sock, g_rd.buf, sizeof(g_rd.buf),
                                  SSRV_TIMEOUT);
            if (k <= 0) return 0;
            g_rd.have = (u32)k;
        }
    }
    return 1;
}

/* read one LF terminated line, strip CR/LF, tolerate pre-banner junk */
static int ss_read_line(char *dst, u32 cap) {
    for (;;) {
        for (u32 i = 0; i < g_rd.have; i++) {
            if (g_rd.buf[i] == '\n') {
                u32 c = i < cap - 1 ? i : cap - 1;
                memcpy(dst, g_rd.buf, c);
                if (c && dst[c - 1] == '\r') c--;
                dst[c] = 0;
                g_rd.have -= i + 1;
                memmove(g_rd.buf, g_rd.buf + i + 1, g_rd.have);
                return 1;
            }
        }
        if (g_rd.have == sizeof(g_rd.buf)) return 0;
        int k = tcp_recv_wait(g_sock, g_rd.buf + g_rd.have,
                              sizeof(g_rd.buf) - g_rd.have, SSRV_TIMEOUT);
        if (k <= 0) return 0;
        g_rd.have += (u32)k;
    }
}

/* ---- unencrypted packets of the kex phase ---- */

static int ss_plain_send(const u8 *payload, u32 plen) {
    u32 n = ssh_packet_seal_plain(g_out_seq++, payload, plen, g_pkt_plain,
                                  sizeof(g_pkt_plain));
    if (!n) return 0;
    return ss_send_raw(g_pkt_plain, n);
}

static int ss_plain_recv(u8 *out, u32 cap, u32 *plen) {
    u8 hdr[4];
    u32 body;

    if (!ss_read(hdr, 4)) return 0;
    body = ((u32)hdr[0] << 24) | ((u32)hdr[1] << 16) |
           ((u32)hdr[2] << 8) | (u32)hdr[3];
    if (body < 1 + 4 || body > 1 + SSRV_RD_CAP + 11 || (4 + body) % 8)
        return 0;
    memcpy(g_pkt_plain, hdr, 4);
    if (!ss_read(g_pkt_plain + 4, body)) return 0;
    if (!ssh_packet_open_plain(g_pkt_plain, 4 + body, out, cap, plen)) return 0;
    g_in_seq++;
    return 1;
}

static void ss_disconnect(u32 code, const char *why) {
    static u8 out[160];
    u32 p = 0;
    out[p++] = MSG_DISCONNECT;
    put_u32(out, &p, code);
    put_str(out, &p, why);
    put_str(out, &p, "");
    ss_plain_send(out, p);
}

/* ---- sealed packets after NEWKEYS ---- */

static int ss_send(const u8 *payload, u32 plen) {
    u32 n = ssh_packet_seal(&g_keys, 0, g_out_seq++, payload, plen, g_pkt,
                            sizeof(g_pkt));
    if (!n) return 0;
    return ss_send_raw(g_pkt, n);
}

static int ss_recv(u8 *out, u32 cap, u32 *plen) {
    u8 hdr[4];
    u32 total;

    if (!ss_read(hdr, 4)) return 0;
    total = ssh_packet_wire_len(&g_keys, 1, hdr);   /* client to server */
    if (!total) return 0;
    if (total > sizeof(g_pkt)) return 0;            /* never overrun g_pkt */
    memcpy(g_pkt, hdr, 4);
    if (!ss_read(g_pkt + 4, total - 4)) return 0;
    if (!ssh_packet_open(&g_keys, 1, g_in_seq, g_pkt, total, out, cap, plen))
        return 0;
    g_in_seq++;
    return 1;
}

/* ---- KEXINIT ---- */

/* one algorithm per list: the whole dialect this server speaks; the host
 * key list carries the RSA and ed25519 identities of this machine */
static u32 kexinit_build(u8 *out, u32 cap, const u8 cookie[16]) {
    u32 p = 0;
    if (cap < 220) return 0;
    out[p++] = MSG_KEXINIT;
    memcpy(out + p, cookie, 16);
    p += 16;
    put_str(out, &p, "diffie-hellman-group14-sha256");
    put_str(out, &p, "rsa-sha2-512,rsa-sha2-256,ssh-ed25519");
    put_str(out, &p, "aes256-ctr");
    put_str(out, &p, "aes256-ctr");
    put_str(out, &p, "hmac-sha2-256");
    put_str(out, &p, "hmac-sha2-256");
    put_str(out, &p, "none");
    put_str(out, &p, "none");
    put_str(out, &p, "");
    put_str(out, &p, "");
    out[p++] = 0;                   /* first_kex_packet_follows */
    put_u32(out, &p, 0);            /* reserved */
    return p;
}

static int nl_has(const u8 *list, u32 n, const char *alg) {
    u32 al = (u32)strlen(alg);
    u32 i = 0;
    while (i < n) {
        u32 j = i;
        while (j < n && list[j] != ',') j++;
        if (j - i == al && memcmp(list + i, alg, al) == 0) return 1;
        i = j + 1;
    }
    return 0;
}

/* host key algorithms this server can produce, most preferred first */
static const char *const HOST_ALGS[] = {
    "rsa-sha2-512", "rsa-sha2-256", "ssh-ed25519"
};

/* RFC 4253 section 7.1: the first client algorithm we also speak wins */
static int kex_select(const u8 *in, u32 len) {
    static const char *want[8] = {
        "diffie-hellman-group14-sha256", NULL,     /* NULL: host keys, see below */
        "aes256-ctr", "aes256-ctr",
        "hmac-sha2-256", "hmac-sha2-256",
        "none", "none"
    };
    u32 p = 1 + 16;                 /* msg number + cookie */
    if (len < 1 + 16 || in[0] != MSG_KEXINIT) return 0;
    for (int i = 0; i < 8; i++) {
        const u8 *nl;
        u32 n;
        if (!get_bytes(in, len, &p, &nl, &n)) return 0;
        if (i == 1) {
            /* server_host_key_algorithms: first entry of the client's
             * list that this server also holds a key for */
            u32 j = 0;
            int found = 0;
            while (j < n) {
                u32 k = j;
                while (k < n && nl[k] != ',') k++;
                for (u32 h = 0; h < sizeof(HOST_ALGS) / sizeof(HOST_ALGS[0]); h++) {
                    u32 al = (u32)strlen(HOST_ALGS[h]);
                    if (k - j == al && memcmp(nl + j, HOST_ALGS[h], al) == 0) {
                        g_host_alg = HOST_ALGS[h];
                        found = 1;
                        break;
                    }
                }
                if (found) break;
                j = k + 1;
            }
            if (!found) return 0;
        } else if (!nl_has(nl, n, want[i])) {
            return 0;
        }
    }
    return 1;
}

/* ---- the key exchange: banner to derived keys ---- */

static int ss_kex(void) {
    /* the KEXDH_REPLY grows with the host key: an RSA-4096 K_S is 535
     * bytes and its signature 532, so the reply tops out near 1340 */
    static u8 out[1408], in[SSRV_RD_CAP], cookie[16];
    static u8 sigblob[4 + 16 + 4 + RSA_KEY_BYTES];
    static u8 digest[64];
    /* ebin holds the raw mpint from the wire: a 2048-bit value with the top
     * bit set carries a 0x00 sign byte, so it is 257 bytes, not 256 */
    static u8 fbin[256], kbin[256], ebin[258], km[4 + 4 + 258];
    static u8 seed[32], pub[32], nk = MSG_NEWKEYS;
    static char v_c[SSRV_VERSION_CAP];
    static bn_t e, f, K, y, p, one, pm1;
    sha256_ctx_t hc;
    u32 n, plen = 0, elen, flen, klen, ksl, sgl, w, off, sl;
    const u8 *eb;

    /* send our banner first so neither side blocks on the other */
    if (!ss_send_raw((const u8 *)SSRV_LOCAL_ID "\r\n",
                     (u32)(sizeof(SSRV_LOCAL_ID "\r\n") - 1)))
        return 0;
    for (;;) {
        if (!ss_read_line(v_c, sizeof(v_c))) return 0;
        if (memcmp(v_c, "SSH-", 4) == 0) break;
    }
    if (memcmp(v_c, "SSH-2.0-", 8) != 0) {
        ss_disconnect(2, "protocol version 2 required");
        return 0;
    }

    for (int i = 0; i < 16; i++)
        cookie[i] = (u8)((rand() >> 6) ^ (rand() >> 13));

    n = kexinit_build(g_i_s, sizeof(g_i_s), cookie);
    if (!n) return 0;
    g_i_s_len = n;
    if (!ss_plain_send(g_i_s, n)) return 0;
    if (!ss_plain_recv(in, sizeof(in), &plen)) return 0;
    if (plen < 1 + 16 || in[0] != MSG_KEXINIT) return 0;
    if (plen > sizeof(g_i_c)) {
        ss_disconnect(2, "kexinit too large");
        return 0;
    }
    memcpy(g_i_c, in, plen);
    g_i_c_len = plen;
    if (!kex_select(g_i_c, g_i_c_len)) {
        ss_disconnect(2, "no common algorithm");
        return 0;
    }

    /* SSH_MSG_KEXDH_INIT: the client's group14 public value e */
    if (!ss_plain_recv(in, sizeof(in), &plen)) return 0;
    if (plen < 1 || in[0] != MSG_KEXDH_INIT) return 0;
    off = 1;
    if (!get_bytes(in, plen, &off, &eb, &elen)) return 0;
    if (elen > sizeof(ebin) || !bn_from_bin(&e, eb, elen)) return 0;
    memcpy(ebin, eb, elen);
    bn_copy(&p, dh_group14_p());
    bn_from_u64(&one, 1);
    bn_sub(&pm1, &p, &one);         /* reject e outside [2, p-2] */
    if (bn_cmp(&e, &one) <= 0 || bn_cmp(&e, &pm1) >= 0) {
        ss_disconnect(2, "e out of range");
        return 0;
    }

    dh_secret(&y);                  /* our private exponent */
    dh_public(&y, &f);              /* f = g^y mod p */
    if (!dh_shared(&y, &e, &K)) return 0;
    flen = bn_to_bin(&f, fbin, sizeof(fbin));
    klen = bn_to_bin(&K, kbin, sizeof(kbin));
    if (!flen || !klen) return 0;

    /* K_S: the machine identity negotiated in KEXINIT. RFC 8332 section 3
     * keeps the ssh-rsa blob format for both rsa-sha2-* algorithms */
    if (memcmp(g_host_alg, "rsa-", 4) == 0) {      /* rsa-sha2-* */
        ksl = rsa_key_blob(rsa_os_key(), g_kblob, sizeof(g_kblob));
        if (!ksl) return 0;
    } else {
        if (!ss_unhex(ED25519_SEED_HEX, seed, 32)) return 0;
        ed25519_public_key(seed, pub);
        ksl = 0;
        put_str(g_kblob, &ksl, "ssh-ed25519");
        put_bytes(g_kblob, &ksl, pub, 32);  /* K_S = string(alg) + string(pub) */
    }

    /* H = HASH(V_C || V_S || I_C || I_S || K_S || e || f || K) */
    sha256_init(&hc);
    h_bytes(&hc, (const u8 *)v_c, (u32)strlen(v_c));
    h_bytes(&hc, (const u8 *)SSRV_LOCAL_ID, (u32)strlen(SSRV_LOCAL_ID));
    h_bytes(&hc, g_i_c, g_i_c_len);
    h_bytes(&hc, g_i_s, g_i_s_len);
    h_bytes(&hc, g_kblob, ksl);
    h_mpint(&hc, ebin, elen);
    h_mpint(&hc, fbin, flen);
    h_mpint(&hc, kbin, klen);
    sha256_final(&hc, g_sid);

    /* SSH_MSG_KEXDH_REPLY: host key, f, signature over H. RSA signs the
     * hash of H with PKCS#1 v1.5 (RFC 8332 section 3), ed25519 signs H
     * directly; the signature blob is string(alg) || string(raw sig), so
     * the raw signature lands four bytes after the name and the inner
     * length is backfilled once we know it */
    if (memcmp(g_host_alg, "rsa-", 4) == 0) {      /* rsa-sha2-* */
        int big = g_host_alg[9] == '5';     /* rsa-sha2-512 vs -256 */
        if (big) sha512(g_sid, 32, digest);
        else sha256(g_sid, 32, digest);
        sgl = 0;
        put_str(sigblob, &sgl, g_host_alg);
        w = sgl + 4;                     /* raw signature offset */
        sl = rsa_sign(rsa_os_key(), big, digest, big ? 64 : 32,
                      sigblob + w, sizeof(sigblob) - w);
        if (!sl) return 0;
        put_u32(sigblob, &sgl, sl);
        sgl = w + sl;
    } else {
        sgl = 0;
        put_str(sigblob, &sgl, "ssh-ed25519");
        ed25519_sign(seed, g_sid, 32, sigblob + sgl + 4);
        put_u32(sigblob, &sgl, 64);
        sgl += 64;
    }

    n = 0;
    out[n++] = MSG_KEXDH_REPLY;
    put_bytes(out, &n, g_kblob, ksl);
    w = mpint_bytes(fbin, flen, out + n, sizeof(out) - n);
    if (!w) return 0;
    n += w;
    put_bytes(out, &n, sigblob, sgl);
    if (!ss_plain_send(out, n)) return 0;

    /* both sides switch: NEWKEYS in the clear, then sealed packets */
    if (!ss_plain_send(&nk, 1)) return 0;
    if (!ss_plain_recv(in, sizeof(in), &plen)) return 0;
    if (plen < 1 || in[0] != MSG_NEWKEYS) return 0;

    /* the KDF hashes K as its mpint encoding, length prefix included */
    klen = mpint_bytes(kbin, klen, km, sizeof(km));
    if (!klen) return 0;
    ssh_derive(km, klen, g_sid, 32, g_sid, 32, &g_keys);

    /* RFC 8308: the first sealed packet after NEWKEYS names the signature
     * algorithms this server accepts for userauth publickey, so a client
     * holding an rsa-sha2-* or ed25519 identity knows it may offer it
     * instead of guessing (OpenSSH then says "no mutual signature
     * algorithm" without this) */
    {
        static const char algs[] =
            "rsa-sha2-512,rsa-sha2-256,ssh-ed25519";
        static u8 ext[128];
        u32 e = 0;
        ext[e++] = MSG_EXT_INFO;
        put_u32(ext, &e, 1);                 /* one extension */
        put_str(ext, &e, "server-sig-algs");
        put_str(ext, &e, algs);
        if (!ss_send(ext, e)) return 0;
    }

    if (memcmp(g_host_alg, "rsa-", 4) == 0)
        console_printf("sshd: kex ok (group14-sha256, %s host key)\n",
                       g_host_alg);
    else
        console_puts("sshd: kex ok (group14-sha256, ed25519 host key)\n");
    return 1;
}

/* ---- userauth against the OS account database ---- */

static int ss_password_ok(const char *user, const char *pass) {
    int rc = auth_verify(user, pass);
    if (rc == -1) {                 /* first boot: /ETC does not exist yet */
        auth_init();
        rc = auth_verify(user, pass);
    }
    return rc == 0;
}

/* what a successful userauth request authenticated with: the RSA label
 * only when an rsa-sha2-* key was used, the legacy label otherwise */
static const char *ss_auth_label(const u8 *req, u32 len) {
    const u8 *b;
    u32 p = 1, n;

    if (!get_bytes(req, len, &p, &b, &n)) return NULL;   /* user */
    if (!get_bytes(req, len, &p, &b, &n)) return NULL;   /* service */
    if (!get_bytes(req, len, &p, &b, &n)) return NULL;   /* method */
    if (n != 9 || memcmp(b, "publickey", 9) != 0)
        return "password + ed25519";
    if (p >= len) return NULL;
    p++;                                 /* has_sig */
    if (!get_bytes(req, len, &p, &b, &n)) return NULL;   /* key algorithm */
    if (n >= 4 && memcmp(b, "rsa-", 4) == 0) {
        static const char tail[] = " user key";
        static char label[24];
        u32 c = n < sizeof(label) - sizeof(tail) ? n
                                               : sizeof(label) - sizeof(tail);
        memcpy(label, b, c);
        memcpy(label + c, tail, sizeof(tail) - 1);   /* "rsa-sha2-512 user key" */
        label[c + sizeof(tail) - 1] = 0;
        return label;
    }
    return "password + ed25519";
}

/* the account name a USERAUTH_REQUEST asks for (RFC 4252 section 5:
 * byte 1 is string(user)); it must exist in /ETC to open a session */
static int ss_req_user(const u8 *req, u32 len, char *out, u32 cap) {
    const u8 *b;
    u32 p = 1, n;

    if (!get_bytes(req, len, &p, &b, &n) || n == 0 || n >= cap) return 0;
    memcpy(out, b, n);
    out[n] = 0;
    return 1;
}

static int ss_service_auth(void) {
    static u8 in[4 + SSH_PACKET_MAX], rep[SSH_AUTH_MAX];
    static u8 seed[32], pub[32];
    ssh_auth_t auth;
    u32 n, plen = 0;

    if (!ss_recv(in, sizeof(in), &plen)) return 0;
    if (plen < 1 || in[0] != SSH_MSG_SERVICE_REQUEST) return 0;
    n = ssh_auth_service(in, plen, rep, sizeof(rep));
    if (!n || !ss_send(rep, n)) return 0;

    if (!ss_unhex(ED25519_SEED_HEX, seed, 32)) return 0;
    ed25519_public_key(seed, pub);
    n = rsa_key_blob(rsa_os_key(), g_kblob, sizeof(g_kblob));
    if (!n) return 0;
    auth.session_id = g_sid;
    auth.sid_len = 32;
    auth.user = NULL;              /* any account in /ETC: the name from
                                    * the request is verified per method */
    auth.password_ok = ss_password_ok;
    auth.auth_keys = pub;           /* the machine identity may log in */
    auth.auth_keys_n = 1;
    auth.auth_rsa = g_kblob;        /* and so may the RSA identity */
    auth.auth_rsa_n = n;

    for (int tries = 0; tries < 8; tries++) {
        const char *label;
        char want[33];
        if (!ss_recv(in, sizeof(in), &plen)) return 0;
        if (plen < 1 || in[0] != SSH_MSG_USERAUTH_REQUEST) return 0;
        if (!ss_req_user(in, plen, want, sizeof(want))) return 0;
        n = ssh_auth_request(&auth, in, plen, rep, sizeof(rep));
        if (!n || !ss_send(rep, n)) return 0;
        if (rep[0] == SSH_MSG_USERAUTH_SUCCESS) {
            label = ss_auth_label(in, plen);
            if (label)
                console_printf("sshd: userauth ok (%s)\n", label);
            /* the account authenticated now: open its session so the
             * shell sees the right name (whoami, permissions).  A name
             * that is not in /ETC never gets a shell. */
            if (auth_login_session(want) != 0) {
                console_printf("sshd: no such account: %s\n", want);
                return 0;
            }
            return 1;
        }
    }
    return 0;
}

/* ---- the session channel: terminal output, keystrokes, exec ---- */

/* one chunk of terminal output, wrapped as CHANNEL_DATA and split to the
 * packet size the client advertised when it opened the channel */
static int ss_push(const void *data, u32 n) {
    const u8 *b = (const u8 *)data;
    u32 sent = 0;

    while (sent < n) {
        u32 chunk = n - sent, p = 0;
        if (chunk > g_peer_mss - 9) chunk = g_peer_mss - 9;
        g_out[p++] = MSG_CHANNEL_DATA;
        put_u32(g_out, &p, g_peer);
        put_bytes(g_out, &p, b + sent, chunk);
        if (!ss_send(g_out, p)) return 0;
        sent += chunk;
    }
    return 1;
}

/* hand everything the console produced to the client */
static int ss_flush(void) {
    u32 n = g_obuf_n;
    g_obuf_n = 0;
    return ss_push(g_obuf, n);
}

/* console sink: forward printed characters to the client. The remote
 * terminal is raw and has no ONLCR of its own, so a bare LF has to be
 * turned into CRLF on the way out. */
static void ss_sink(char c) {
    if (!g_tty) return;
    if (c == '\r') return;
    if (c == '\n') {
        g_obuf[g_obuf_n++] = '\r';
        if (g_obuf_n == sizeof(g_obuf) && !ss_flush()) g_tty = 0;
    }
    g_obuf[g_obuf_n++] = (u8)c;
    if ((g_obuf_n == sizeof(g_obuf) || c == '\n') && !ss_flush()) g_tty = 0;
}

/* text the shell itself produces (prompt, echo): it goes through the same
 * buffer, so it can never overtake output the console already queued */
static int ss_tty(const char *s) {
    while (*s) {
        g_obuf[g_obuf_n++] = (u8)*s++;
        if (g_obuf_n == sizeof(g_obuf) && !ss_flush()) return 0;
    }
    return ss_flush();
}

/* one keystroke from the client: 0 = keep reading, 1 = a complete line
 * sits in g_line, 2 = EOF (Ctrl-D on an empty line), -1 = link is gone */
static int ss_typed(u8 c) {
    char echo[2];

    if (g_esc) {                     /* swallow ESC [ ... ; arrow keys etc. */
        if (c >= 0x40 && c <= 0x7E) g_esc = 0;
        return 0;
    }
    if (c == 0x1B) { g_esc = 1; return 0; }
    if (c == '\n' && g_last_cr) { g_last_cr = 0; return 0; }  /* CRLF tail */
    g_last_cr = (c == '\r');

    if (c == '\r' || c == '\n') {
        g_line[g_line_n] = 0;
        return ss_tty("\r\n") ? 1 : -1;
    }
    if (c == 0x03) {                 /* Ctrl-C: abandon the line */
        g_line_n = 0;
        g_line[0] = 0;
        return ss_tty("^C\r\n") ? 1 : -1;
    }
    if (c == 0x04)                   /* Ctrl-D: end of input */
        return g_line_n == 0 ? 2 : 0;
    if (c == 0x7F || c == 0x08) {    /* backspace */
        if (g_line_n) {
            g_line_n--;
            return ss_tty("\b \b") ? 0 : -1;
        }
        return 0;
    }
    if (c < 0x20 || c == '\t') return 0;      /* no tab completion yet */
    if (g_line_n + 1 >= sizeof(g_line)) return 0;    /* line is full */
    g_line[g_line_n++] = (char)c;
    echo[0] = (char)c;
    echo[1] = 0;
    return ss_tty(echo) ? 0 : -1;
}

/* Read typed input until a whole line arrives. Returns 1 with the line in
 * g_line, 2 on client EOF, 0 when the session is over. ss_recv gives up
 * after SSRV_TIMEOUT, which must not kill an idle session: only a closed
 * socket does. */
static int ss_read_cmd(void) {
    u32 plen = 0, off, n;
    const u8 *tb, *d;
    u32 tn, dn;
    u8 msg;
    int want, r;

    g_line_n = 0;
    g_line[0] = 0;
    g_esc = 0;
    for (;;) {
        if (!ss_flush()) return 0;
        if (!ss_recv(g_in, sizeof(g_in), &plen)) {
            if (tcp_is_closed(g_sock) || tcp_peer_closed(g_sock)) return 0;
            continue;
        }
        msg = g_in[0];
        if (msg == MSG_IGNORE || msg == MSG_DEBUG) continue;
        if (msg == MSG_DISCONNECT) return 0;
        if (msg == MSG_CHANNEL_CLOSE) {
            u32 p = 0;
            g_out[p++] = MSG_CHANNEL_CLOSE;
            put_u32(g_out, &p, g_peer);
            if (!ss_send(g_out, p)) return 0;
            return 0;
        }
        if (msg == MSG_CHANNEL_EOF) return 2;
        if (msg == MSG_CHANNEL_WINDOW_ADJUST) continue;
        if (msg == MSG_CHANNEL_DATA) {
            off = 1;
            if (!get_u32(g_in, plen, &off, &n)) return 0;      /* recipient */
            if (!get_bytes(g_in, plen, &off, &d, &dn)) return 0;
            for (u32 i = 0; i < dn; i++) {
                r = ss_typed(d[i]);
                if (r != 0) return r < 0 ? 0 : r;
            }
            continue;
        }
        if (msg == MSG_CHANNEL_REQUEST) {
            off = 1;
            if (!get_u32(g_in, plen, &off, &n)) return 0;      /* recipient */
            if (!get_bytes(g_in, plen, &off, &tb, &tn)) return 0;
            if (off >= plen) return 0;
            want = g_in[off++];
            /* window-change reports the new size; nothing to apply yet */
            if (want && tn == 13 && memcmp(tb, "window-change", 13) == 0) {
                u32 p = 0;
                g_out[p++] = MSG_CHANNEL_SUCCESS;
                put_u32(g_out, &p, g_peer);
                if (!ss_send(g_out, p)) return 0;
            } else if (want) {
                u32 p = 0;
                g_out[p++] = MSG_CHANNEL_FAILURE;
                put_u32(g_out, &p, g_peer);
                if (!ss_send(g_out, p)) return 0;
            }
            continue;
        }
        if (msg == MSG_GLOBAL_REQUEST) {
            off = 1;
            if (!get_bytes(g_in, plen, &off, &tb, &tn) || off >= plen)
                return 0;
            if (g_in[off]) {
                u32 p = 0;
                g_out[p++] = MSG_REQUEST_FAILURE;
                if (!ss_send(g_out, p)) return 0;
            }
            continue;
        }
        {                              /* RFC 5343: unaccounted for */
            u32 p = 0;
            g_out[p++] = MSG_UNIMPLEMENTED;
            put_u32(g_out, &p, g_in_seq - 1);
            if (!ss_send(g_out, p)) return 0;
        }
    }
}

/* RFC 4254 section 5.1: either side may send CHANNEL_CLOSE, and the peer
 * must answer with one. We are done with the channel, so announce it
 * ourselves instead of waiting for a CLOSE that may never come, then take
 * the peer's answer (bounded: a dead link is just as final). */
static void ss_close_channel(void) {
    u32 plen = 0, p;

    p = 0;
    g_out[p++] = MSG_CHANNEL_CLOSE;
    put_u32(g_out, &p, g_peer);
    if (!ss_send(g_out, p)) return;
    for (int i = 0; i < 4; i++) {
        if (!ss_recv(g_in, sizeof(g_in), &plen)) {
            if (tcp_is_closed(g_sock) || tcp_peer_closed(g_sock)) return;
            continue;
        }
        if (g_in[0] == MSG_CHANNEL_CLOSE || g_in[0] == MSG_DISCONNECT)
            return;
    }
}

/* The interactive shell: prompt, read a line, run it, repeat. Commands
 * run through the local shell so the session sees exactly the same
 * command set and the same output as the console in front of the machine.
 * Returns 1 on a clean close, 0 when the link died. */
static int ss_shell(void) {
    int rc;
    char *cmd;

    g_tty = 1;
    console_set_sink(ss_sink);
    if (!ss_tty("Xeno shell - type exit to close the session\r\n")) goto dead;

    for (;;) {
        if (!ss_tty("xeno$ ")) goto dead;
        rc = ss_read_cmd();
        if (rc == 0) goto dead;
        if (rc == 2) break;                    /* client: no more input */

        cmd = g_line;
        while (*cmd == ' ') cmd++;
        if (!*cmd) continue;                   /* empty line: ask again */
        if (strcmp(cmd, "exit") == 0) break;

        g_tty = 1;
        console_set_sink(ss_sink);
        shell_exec(cmd);                       /* output lands in g_obuf */
        g_tty = 0;
        console_set_sink(0);
        if (!ss_flush()) goto dead;
    }

    g_tty = 0;
    console_set_sink(0);
    if (!ss_flush()) return 0;
    {                                          /* exit-status 0, then EOF */
        u32 p = 0;
        g_out[p++] = MSG_CHANNEL_REQUEST;
        put_u32(g_out, &p, g_peer);
        put_str(g_out, &p, "exit-status");
        g_out[p++] = 0;                        /* want reply: FALSE */
        put_u32(g_out, &p, 0);
        if (!ss_send(g_out, p)) return 0;
        p = 0;
        g_out[p++] = MSG_CHANNEL_EOF;
        put_u32(g_out, &p, g_peer);
        if (!ss_send(g_out, p)) return 0;
    }
    ss_close_channel();
    return 1;

dead:
    g_tty = 0;
    console_set_sink(0);
    return 0;
}

/* ---- RFC 4254 session channel ---- */

static int ss_channel(void) {
    u8 *in = g_in, *out = g_out;     /* shared scratch, see the globals */
    static u8 cmd[256];
    u32 plen = 0, p, off, ch = 0, peer = 0, n;
    const u8 *tb;
    u32 tn;
    u8 msg;
    int want;

    /* wait for a session channel to be opened */
    for (;;) {
        if (!ss_recv(in, sizeof(g_in), &plen)) return 0;
        msg = in[0];
        if (msg == MSG_IGNORE || msg == MSG_DEBUG) continue;
        if (msg == MSG_DISCONNECT) return 0;
        if (msg == MSG_GLOBAL_REQUEST) {
            off = 1;
            if (!get_bytes(in, plen, &off, &tb, &tn) || off >= plen) return 0;
            if (in[off]) {          /* want a reply: decline politely */
                p = 0;
                out[p++] = MSG_REQUEST_FAILURE;
                if (!ss_send(out, p)) return 0;
            }
            continue;
        }
        if (msg != MSG_CHANNEL_OPEN) {
            /* RFC 5343 style: anything unaccounted for is unimplemented */
            p = 0;
            out[p++] = MSG_UNIMPLEMENTED;
            put_u32(out, &p, g_in_seq - 1);
            if (!ss_send(out, p)) return 0;
            continue;
        }
        break;
    }

    off = 1;
    if (!get_bytes(in, plen, &off, &tb, &tn)) return 0;
    if (!get_u32(in, plen, &off, &peer)) return 0;   /* client's channel */
    if (!get_u32(in, plen, &off, &n)) return 0;      /* its window */
    if (!get_u32(in, plen, &off, &n)) return 0;      /* its max packet */

    g_peer = peer;
    if (n < 64) n = 64;                              /* keep ss_push sane */
    if (n > SSH_PACKET_MAX) n = SSH_PACKET_MAX;
    g_peer_mss = n;

    if (tn != 7 || memcmp(tb, "session", 7) != 0) {
        p = 0;
        out[p++] = MSG_CHANNEL_OPEN_FAILURE;
        put_u32(out, &p, peer);
        put_u32(out, &p, 3);        /* SSH_OPEN_UNKNOWN_CHANNEL_TYPE */
        put_str(out, &p, "only session channels");
        put_str(out, &p, "");
        if (!ss_send(out, p)) return 0;
        return 0;
    }

    p = 0;
    out[p++] = MSG_CHANNEL_OPEN_CONFIRMATION;
    put_u32(out, &p, peer);         /* recipient = their channel */
    put_u32(out, &p, 0);            /* our channel */
    put_u32(out, &p, 65536);        /* our window */
    put_u32(out, &p, 512);          /* our max packet */
    if (!ss_send(out, p)) return 0;

    /* serve requests until the channel is closed */
    for (;;) {
        if (!ss_recv(in, sizeof(g_in), &plen)) return 0;
        msg = in[0];
        if (msg == MSG_IGNORE || msg == MSG_DEBUG) continue;
        if (msg == MSG_DISCONNECT) return 0;
        if (msg == MSG_CHANNEL_CLOSE) {
            p = 0;
            out[p++] = MSG_CHANNEL_CLOSE;
            put_u32(out, &p, peer);
            if (!ss_send(out, p)) return 0;
            return 1;
        }
        if (msg == MSG_CHANNEL_EOF || msg == MSG_CHANNEL_DATA ||
            msg == MSG_CHANNEL_WINDOW_ADJUST)
            continue;               /* stdin and window updates: ignored */
        if (msg == MSG_GLOBAL_REQUEST) {
            off = 1;
            if (!get_bytes(in, plen, &off, &tb, &tn) || off >= plen) return 0;
            if (in[off]) {
                p = 0;
                out[p++] = MSG_REQUEST_FAILURE;
                if (!ss_send(out, p)) return 0;
            }
            continue;
        }
        if (msg != MSG_CHANNEL_REQUEST) {
            p = 0;
            out[p++] = MSG_UNIMPLEMENTED;
            put_u32(out, &p, g_in_seq - 1);
            if (!ss_send(out, p)) return 0;
            continue;
        }

        /* RFC 4254 section 5.4: channel, request type, want reply */
        off = 1;
        if (!get_u32(in, plen, &off, &ch)) return 0;     /* our channel */
        if (!get_bytes(in, plen, &off, &tb, &tn)) return 0;
        if (off >= plen) return 0;
        want = in[off++];

        if (tn == 7 && memcmp(tb, "pty-req", 7) == 0) {
            /* RFC 4254 section 6.2: take any terminal, echo and line
             * editing are done by the session itself */
            console_printf("sshd: pty-req\n");
            if (want) {
                p = 0;
                out[p++] = MSG_CHANNEL_SUCCESS;
                put_u32(out, &p, peer);
                if (!ss_send(out, p)) return 0;
            }
            continue;
        }

        if (tn == 5 && memcmp(tb, "shell", 5) == 0) {
            console_printf("sshd: shell\n");
            if (want) {
                p = 0;
                out[p++] = MSG_CHANNEL_SUCCESS;
                put_u32(out, &p, peer);
                if (!ss_send(out, p)) return 0;
            }
            return ss_shell();      /* runs until exit, EOF or a dead link */
        }

        if (tn == 3 && memcmp(tb, "env", 3) == 0) {
            /* accepted and ignored: the shell has no environment yet */
            if (want) {
                p = 0;
                out[p++] = MSG_CHANNEL_SUCCESS;
                put_u32(out, &p, peer);
                if (!ss_send(out, p)) return 0;
            }
            continue;
        }

        if (tn == 13 && memcmp(tb, "window-change", 13) == 0) {
            if (want) {
                p = 0;
                out[p++] = MSG_CHANNEL_SUCCESS;
                put_u32(out, &p, peer);
                if (!ss_send(out, p)) return 0;
            }
            continue;
        }

        if (tn == 4 && memcmp(tb, "exec", 4) == 0) {
            const u8 *cb;
            u32 cn;
            if (!get_bytes(in, plen, &off, &cb, &cn)) return 0;
            if (cn >= sizeof(cmd)) cn = sizeof(cmd) - 1;
            memcpy(cmd, cb, cn);
            cmd[cn] = 0;
            console_printf("sshd: exec: %s\n", cmd);

            if (want) {
                p = 0;
                out[p++] = MSG_CHANNEL_SUCCESS;
                put_u32(out, &p, peer);
                if (!ss_send(out, p)) return 0;
            }
            /* the same command set as the local console: its output is
             * piped into the channel by the console sink */
            g_tty = 1;
            console_set_sink(ss_sink);
            shell_exec((char *)cmd);
            g_tty = 0;
            console_set_sink(0);
            if (!ss_flush()) return 0;

            p = 0;                  /* exit status 0, then EOF */
            out[p++] = MSG_CHANNEL_REQUEST;
            put_u32(out, &p, peer);
            put_str(out, &p, "exit-status");
            out[p++] = 0;           /* want reply: FALSE */
            put_u32(out, &p, 0);
            if (!ss_send(out, p)) return 0;
            p = 0;
            out[p++] = MSG_CHANNEL_EOF;
            put_u32(out, &p, peer);
            if (!ss_send(out, p)) return 0;

            /* the command is done: close the channel properly, the peer
             * answers with its own CLOSE and the session ends */
            ss_close_channel();
            return 1;
        }

        if (want) {                 /* subsystems and the like: refused */
            p = 0;
            out[p++] = MSG_CHANNEL_FAILURE;
            put_u32(out, &p, peer);
            if (!ss_send(out, p)) return 0;
        }
    }
}

/* ---- the entry point ---- */

/* The listener lives for the whole boot: kernel_main opens it once and
 * the shell idle loop polls it, so an outside ssh user@ip reaches the
 * shell without anyone typing a command at the console. */
static int g_lsock = -1;
static int g_port;                /* the port g_lsock listens on */
static int g_busy;                /* a session is being served right now */

int ssh_server_open(u16 port) {
    if (g_lsock >= 0) return 0;   /* already listening */
    if (!net_present()) {
        console_puts("sshd: no network device\n");
        return -1;
    }
    g_lsock = tcp_socket();
    if (g_lsock < 0) {
        console_puts("sshd: cannot allocate socket\n");
        g_lsock = -1;
        return -1;
    }
    if (tcp_listen(g_lsock, port) != 0) {
        console_puts("sshd: cannot listen\n");
        tcp_close(g_lsock);
        g_lsock = -1;
        return -1;
    }
    g_port = port;
    console_printf("sshd: listening on port %u\n", (u32)port);
    return 0;
}

/* run one session on an accepted connection; the listener stays open */
static int ssh_server_serve(int csock) {
    int rc;

    console_puts("sshd: connection accepted\n");

    dh_seed();                      /* entropy for cookie and exponents */
    g_sock = csock;
    memset(&g_rd, 0, sizeof(g_rd));
    g_out_seq = 0;
    g_in_seq = 0;
    g_peer = 0;
    g_peer_mss = 512;
    g_tty = 0;
    g_obuf_n = 0;
    g_line_n = 0;
    g_esc = 0;
    g_last_cr = 0;
    console_set_sink(0);            /* never forward into a dead session */

    rc = ss_kex();
    if (rc) rc = ss_service_auth();
    if (rc) rc = ss_channel();

    console_set_sink(0);
    g_tty = 0;
    console_puts(rc ? "sshd: session finished\n" : "sshd: session failed\n");
    return rc ? 0 : -1;
}

/* called from the shell idle loop: accept without blocking and serve
 * inline (the console waits during a session, as the sshd command did) */
void ssh_server_poll(void) {
    int csock;

    if (g_busy || g_lsock < 0) return;
    csock = tcp_accept_poll(g_lsock);
    if (csock < 0) return;
    g_busy = 1;
    ssh_server_serve(csock);
    tcp_close(csock);
    g_busy = 0;
}

/* the sshd shell command: wait for one client, serve it, come back */
int ssh_server_run(u16 port) {
    int csock, rc;

    if (g_busy) {
        console_puts("sshd: already running\n");
        return -1;
    }
    if (g_lsock >= 0 && g_port != (int)port) {
        tcp_close(g_lsock);        /* sshd <port>: leave the boot port */
        g_lsock = -1;
    }
    if (ssh_server_open(port) != 0) return -1;
    g_busy = 1;
    csock = tcp_accept(g_lsock, SSRV_ACCEPT_TO);
    if (csock < 0) {
        console_puts("sshd: no incoming connection\n");
        g_busy = 0;
        return -1;
    }
    rc = ssh_server_serve(csock);
    tcp_close(csock);
    g_busy = 0;
    return rc;
}
