#include "SSHCLI.H"
#include "VERSION.H"
#include "SSHPKT.H"
#include "USRAUTH.H"
#include "ED25519.H"
#include "SHA256.H"
#include "SHA512.H"
#include "RSA.H"
#include "DH.H"
#include "BIGNUM.H"
#include "TCP.H"
#include "NET.H"
#include "HTTP.H"
#include "DNS.H"
#include "PIT.H"
#include "CONSOLE.H"
#include "SERIAL.H"
#include "PS2.H"
#include "XHCI_HID.H"
#include "STRING.H"
#include "STDLIB.H"
#include "IO.H"

/* The client half of Xeno's SSHv2: it mirrors the server in SSHSRV.C -
 * same dialect (group14-sha256, aes256-ctr, hmac-sha2-256), same packet
 * layer - and adds what a client needs: verify the host key before any
 * secret is sent, authenticate with the machine identity or a password,
 * then run a remote command or attach an interactive shell.
 *
 * Static buffers are shared aggressively (one wire buffer, one payload
 * buffer, one reply read per phase) because the kernel image has to stay
 * below the VGA aperture at 0xA0000. */

/* SSH message numbers, RFC 4253 / 4254 */
#define MSG_DISCONNECT          1
#define MSG_IGNORE              2
#define MSG_DEBUG               4
#define MSG_KEXINIT            20
#define MSG_NEWKEYS            21
#define MSG_KEXDH_INIT         30
#define MSG_KEXDH_REPLY        31
#define MSG_EXT_INFO            7
#define MSG_GLOBAL_REQUEST     80
#define MSG_REQUEST_FAILURE    82
#define MSG_CHANNEL_OPEN       90
#define MSG_CHANNEL_OPEN_CONFIRMATION 91
#define MSG_CHANNEL_OPEN_FAILURE      92
#define MSG_CHANNEL_WINDOW_ADJUST     93
#define MSG_CHANNEL_DATA              94
#define MSG_CHANNEL_EXTENDED_DATA     95
#define MSG_CHANNEL_EOF               96
#define MSG_CHANNEL_CLOSE             97
#define MSG_CHANNEL_REQUEST           98
#define MSG_CHANNEL_SUCCESS           99
#define MSG_CHANNEL_FAILURE          100

#define CLI_LOCAL_ID    "SSH-2.0-Xeno_" XENO_VERSION   /* V_C, no CR/LF */
#define CLI_TIMEOUT     30000u       /* ms for one read during kex/auth */
#define CLI_WIN         65536u       /* receive window we advertise */
#define CLI_MSS         1408u        /* largest payload we can reassemble */

/* host key algorithms this client can verify, most preferred first */
static const char *const CLI_HOST_ALGS[] = {
    "ssh-ed25519", "rsa-sha2-512", "rsa-sha2-256"
};

/* ---- state of one session ---- */

static int  g_sock;
static u8   g_rd[512];              /* stream reassembly buffer */
static u32  g_rd_have;
static u8   g_in[4 + SSH_PACKET_MAX];  /* one payload, every phase */
static u8   g_out[4 + 832];         /* one outgoing payload */
static u8   g_pkt[4 + SSH_PACKET_MAX + 64]; /* one wire packet */
static u32  g_out_seq, g_in_seq;     /* RFC 4253 sequence numbers */
static u32  g_plen;                 /* payload length of the last g_in */
static ssh_keys_t g_keys;
static sha256_ctx_t g_hc;           /* incremental exchange hash H */
static char g_v_c[64], g_v_s[64];   /* version strings, without CR/LF */
static u8   g_sid[32];              /* session id = first exchange hash */
static const char *g_host_alg;      /* negotiated host key algorithm */
static u32  g_peer;                 /* the server's channel number */
static u32  g_win;                  /* receive window left */
static u32  g_status;               /* exit status from the remote */
static int  g_tilde;                /* interactive: ESC-like '~' seen */
static int  g_at_line_start;        /* interactive: '~' may start an escape */

/* the group14 exchange needs three bignums alive until K is hashed */
static bn_t g_y, g_f, g_K;

/* ---- wire helpers (the same layout as SSHSRV.C) ---- */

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

/* mpint on the wire, RFC 4253 section 5: leading zeros stripped, a sign
 * byte added when the top bit is set; includes the length prefix */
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

/* every field of H is length prefixed */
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

static int cli_unhex(const char *s, u8 *out, int n) {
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

static int cli_send_raw(const u8 *data, u32 n) {
    return tcp_send(g_sock, data, n) == (int)n;
}

/* pull exactly n bytes, buffering whatever arrived ahead; timeout is the
 * budget for one fill */
static int cli_read_to(u8 *dst, u32 n, u32 timeout) {
    u32 got = 0;
    while (got < n) {
        if (g_rd_have) {
            u32 take = g_rd_have < n - got ? g_rd_have : n - got;
            memcpy(dst + got, g_rd, take);
            got += take;
            g_rd_have -= take;
            memmove(g_rd, g_rd + take, g_rd_have);
        } else {
            int k = tcp_recv_wait(g_sock, g_rd, sizeof(g_rd), timeout);
            if (k <= 0) return 0;
            g_rd_have = (u32)k;
        }
    }
    return 1;
}

/* read one LF terminated line, strip CR/LF, tolerate pre-banner junk */
static int cli_read_line(char *dst, u32 cap, u32 timeout) {
    for (;;) {
        for (u32 i = 0; i < g_rd_have; i++) {
            if (g_rd[i] == '\n') {
                u32 c = i < cap - 1 ? i : cap - 1;
                memcpy(dst, g_rd, c);
                if (c && dst[c - 1] == '\r') c--;
                dst[c] = 0;
                g_rd_have -= i + 1;
                memmove(g_rd, g_rd + i + 1, g_rd_have);
                return 1;
            }
        }
        if (g_rd_have == sizeof(g_rd)) return 0;
        int k = tcp_recv_wait(g_sock, g_rd + g_rd_have,
                              sizeof(g_rd) - g_rd_have, timeout);
        if (k <= 0) return 0;
        g_rd_have += (u32)k;
    }
}

static const char *cli_link_error(void) {
    if (tcp_is_closed(g_sock) || tcp_peer_closed(g_sock))
        return "connection closed";
    return "timed out";
}

/* ---- unencrypted packets of the kex phase ---- */

static int cli_plain_send(const u8 *payload, u32 plen) {
    u32 n = ssh_packet_seal_plain(g_out_seq++, payload, plen, g_pkt,
                                  sizeof(g_pkt));
    if (!n) return 0;
    return cli_send_raw(g_pkt, n);
}

/* 1 = packet, 0 = link dead or malformed, -1 = nothing arrived yet */
static int cli_plain_recv(u8 *out, u32 cap, u32 *plen, u32 timeout) {
    u8 hdr[4];
    u32 body;

    if (!cli_read_to(hdr, 4, timeout)) return -1;
    body = ((u32)hdr[0] << 24) | ((u32)hdr[1] << 16) |
           ((u32)hdr[2] << 8) | (u32)hdr[3];
    if (body < 1 + 4 || 4 + body > sizeof(g_pkt) || (4 + body) % 8)
        return 0;
    memcpy(g_pkt, hdr, 4);
    if (!cli_read_to(g_pkt + 4, body, CLI_TIMEOUT)) return 0;
    if (!ssh_packet_open_plain(g_pkt, 4 + body, out, cap, plen)) return 0;
    g_in_seq++;
    return 1;
}

static int cli_disconnect(u32 code, const char *why) {
    u32 p = 0;
    g_out[p++] = MSG_DISCONNECT;
    put_u32(g_out, &p, code);
    put_str(g_out, &p, why);
    put_str(g_out, &p, "");
    return cli_plain_send(g_out, p);
}

/* ---- sealed packets after NEWKEYS ---- */

static int cli_send(const u8 *payload, u32 plen) {
    u32 n = ssh_packet_seal(&g_keys, 1, g_out_seq++, payload, plen, g_pkt,
                            sizeof(g_pkt));
    if (!n) return 0;
    return cli_send_raw(g_pkt, n);
}

/* 1 = packet, 0 = link dead, -1 = nothing arrived within timeout */
static int cli_recv(u8 *out, u32 cap, u32 *plen, u32 timeout) {
    u8 hdr[4];
    u32 total;

    if (!cli_read_to(hdr, 4, timeout)) return -1;
    total = ssh_packet_wire_len(&g_keys, 0, hdr);   /* server to client */
    if (!total || total > sizeof(g_pkt)) return 0;
    memcpy(g_pkt, hdr, 4);
    if (!cli_read_to(g_pkt + 4, total - 4, CLI_TIMEOUT)) return 0;
    if (!ssh_packet_open(&g_keys, 0, g_in_seq, g_pkt, total, out, cap, plen))
        return 0;
    g_in_seq++;
    return 1;
}

/* read one sealed packet into the shared payload buffer, skipping the
 * noise a server may interleave; would-block comes back as -1 */
static int cli_recv_msg(u32 timeout) {
    for (;;) {
        int r = cli_recv(g_in, sizeof(g_in), &g_plen, timeout);
        if (r <= 0) return r;
        if (g_in[0] == MSG_IGNORE || g_in[0] == MSG_DEBUG ||
            g_in[0] == MSG_EXT_INFO)
            continue;
        return 1;
    }
}

/* ---- console line reader (prompts, trust-on-first-use) ---- */

/* Read one line with echo.  hidden = 1 hides the characters (password).
 * Returns 0 when the operator aborted with Ctrl-C. */
static int cli_console_line(char *dst, u32 cap, int hidden) {
    u32 n = 0;

    for (;;) {
        int k = serial_poll();
        if (!k) k = ps2_poll();
        if (!k) k = xhci_hid_poll();
        if (!k) { net_poll(); hlt(); continue; }

        if (k == KEY_CTRL_C) { console_puts("^C\n"); return 0; }
        if (k == '\r' || k == '\n') {
            dst[n] = 0;
            console_puts("\n");
            return 1;
        }
        if (k == '\b' || k == 0x7F) {
            if (n) {
                n--;
                console_puts("\b \b");
            }
            continue;
        }
        if (k < 0x20 || k >= 0x7F) continue;     /* arrows and friends */
        if (n + 1 >= cap) continue;
        dst[n++] = (char)k;
        if (hidden) console_putc('*');
        else        console_putc((char)k);
    }
}

/* ---- base64 for the key fingerprint ---- */

static void cli_b64(const u8 *in, u32 n, char *out) {
    static const char T[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    u32 o = 0;
    for (u32 i = 0; i < n; i += 3) {
        u32 v = (u32)in[i] << 16;
        if (i + 1 < n) v |= (u32)in[i + 1] << 8;
        if (i + 2 < n) v |= (u32)in[i + 2];
        out[o++] = T[(v >> 18) & 63];
        out[o++] = T[(v >> 12) & 63];
        out[o++] = (i + 1 < n) ? T[(v >> 6) & 63] : '=';
        out[o++] = (i + 2 < n) ? T[v & 63] : '=';
    }
    while (o && out[o - 1] == '=') o--;          /* OpenSSH style */
    out[o] = 0;
}

/* ---- KEXINIT ---- */

/* one algorithm per list: the whole dialect this client speaks */
static u32 kexinit_build(u8 *out, u32 cap, const u8 cookie[16]) {
    u32 p = 0;
    if (cap < 240) return 0;
    out[p++] = MSG_KEXINIT;
    memcpy(out + p, cookie, 16);
    p += 16;
    put_str(out, &p, "diffie-hellman-group14-sha256");
    put_str(out, &p, "ssh-ed25519,rsa-sha2-512,rsa-sha2-256");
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

/* RFC 4253 section 7.1: both sides must derive the same choice, and the
 * host key algorithm follows the client's preference order */
static int kex_select(const u8 *in, u32 len) {
    u32 p = 1 + 16;
    if (len < 1 + 16 || in[0] != MSG_KEXINIT) return 0;
    for (int i = 0; i < 8; i++) {
        const u8 *nl;
        u32 n;
        if (!get_bytes(in, len, &p, &nl, &n)) return 0;
        if (i == 0) {
            if (!nl_has(nl, n, "diffie-hellman-group14-sha256")) return 0;
        } else if (i == 1) {
            g_host_alg = NULL;
            for (u32 h = 0; h < sizeof(CLI_HOST_ALGS) / sizeof(CLI_HOST_ALGS[0]);
                 h++) {
                if (nl_has(nl, n, CLI_HOST_ALGS[h])) {
                    g_host_alg = CLI_HOST_ALGS[h];
                    break;
                }
            }
            if (!g_host_alg) return 0;
        } else if (i == 2 || i == 3) {
            if (!nl_has(nl, n, "aes256-ctr")) return 0;
        } else if (i == 4 || i == 5) {
            if (!nl_has(nl, n, "hmac-sha2-256")) return 0;
        } else {
            if (!nl_has(nl, n, "none")) return 0;
        }
    }
    return 1;
}

/* ---- trust on first use ---- */

/* OpenSSH style: show the fingerprint of the key that just verified the
 * exchange and ask before it becomes known for this session.  Returns 1
 * to continue. */
static int cli_host_key_prompt(const char *host, const u8 *ks, u32 klen) {
    static u8 fp[32];
    static char line[16], b64buf[64];
    sha256_ctx_t c;

    sha256_init(&c);
    sha256_update(&c, ks, klen);
    sha256_final(&c, fp);
    cli_b64(fp, 32, b64buf);

    console_printf("\nThe authenticity of host '%s' can't be established.\n",
                   host);
    if (memcmp(g_host_alg, "rsa-", 4) == 0)
        console_printf("%s key fingerprint is SHA256:%s.\n", g_host_alg, b64buf);
    else
        console_printf("ED25519 key fingerprint is SHA256:%s.\n", b64buf);
    console_puts("Are you sure you want to continue (yes/no)? ");

    if (!cli_console_line(line, sizeof(line), 0)) return 0;
    if (strcmp(line, "yes") != 0) {
        console_puts("Host key verification failed.\n");
        return 0;
    }
    return 1;
}

/* ---- the key exchange: banner to derived keys ---- */

/* H = HASH(V_C || V_S || I_C || I_S || K_S || e || f || K).  V and the
 * two KEXINITs are hashed as they stream by, so only the reply itself
 * has to stay in the buffer. */
static int cli_kex(const char *host) {
    /* the cookie's 16 bytes are long spent by the time the signature is
     * checked, so the same scratch doubles as the digest */
    static u8 scratch[64], ebin[264], fbin[258], kbin[256];
    static u8 nk = MSG_NEWKEYS;
    u8 *in = g_in, *out = g_out;
    u32 n, plen = 0, elen, flen, klen, w, off;
    const u8 *fb, *ksb, *sigb;
    u32 ksn, sign;
    bn_t one, pm1;                  /* range check, dead before return */
    int r;

    /* banner both ways, then our KEXINIT, then theirs: hashing follows
     * the same order the RFC fixes for H */
    if (!cli_send_raw((const u8 *)CLI_LOCAL_ID "\r\n",
                      (u32)(sizeof(CLI_LOCAL_ID "\r\n") - 1)))
        return 0;
    for (;;) {
        if (!cli_read_line(g_v_s, sizeof(g_v_s), CLI_TIMEOUT)) return 0;
        if (memcmp(g_v_s, "SSH-", 4) == 0) break;
    }
    if (memcmp(g_v_s, "SSH-2.0-", 8) != 0) {
        cli_disconnect(2, "protocol version 2 required");
        console_puts("ssh: remote is not SSH-2.0\n");
        return 0;
    }
    memcpy(g_v_c, CLI_LOCAL_ID, sizeof(CLI_LOCAL_ID));

    sha256_init(&g_hc);
    h_bytes(&g_hc, (const u8 *)g_v_c, (u32)strlen(g_v_c));
    h_bytes(&g_hc, (const u8 *)g_v_s, (u32)strlen(g_v_s));

    for (int i = 0; i < 16; i++)
        scratch[i] = (u8)((rand() >> 6) ^ (rand() >> 13));
    n = kexinit_build(out, sizeof(g_out), scratch);
    if (!n) return 0;
    if (!cli_plain_send(out, n)) return 0;
    h_bytes(&g_hc, out, n);                     /* I_C */

    r = cli_plain_recv(in, sizeof(g_in), &plen, CLI_TIMEOUT);
    if (r <= 0) { console_printf("ssh: kex: %s\n", cli_link_error()); return 0; }
    if (plen < 1 + 16 || in[0] != MSG_KEXINIT) {
        console_puts("ssh: kex: expected KEXINIT\n");
        return 0;
    }
    if (!kex_select(in, plen)) {
        cli_disconnect(2, "no common algorithm");
        console_puts("ssh: no common algorithm with the server\n");
        return 0;
    }
    h_bytes(&g_hc, in, plen);                   /* I_S */

    /* SSH_MSG_KEXDH_INIT: our group14 public value e */
    dh_seed();
    dh_secret(&g_y);
    dh_public(&g_y, &g_K);                     /* temp: e lives in g_K */
    elen = bn_to_bin(&g_K, ebin, sizeof(ebin));
    if (!elen) return 0;

    w = mpint_bytes(ebin, elen, out + 1, sizeof(g_out) - 1);
    if (!w) return 0;
    out[0] = MSG_KEXDH_INIT;
    if (!cli_plain_send(out, 1 + w)) return 0;

    /* SSH_MSG_KEXDH_REPLY: K_S, f and the signature over H */
    r = cli_plain_recv(in, sizeof(g_in), &plen, CLI_TIMEOUT);
    if (r <= 0) { console_printf("ssh: kex: %s\n", cli_link_error()); return 0; }
    if (plen < 1 || in[0] != MSG_KEXDH_REPLY) {
        console_puts("ssh: kex: expected KEXDH_REPLY\n");
        return 0;
    }
    off = 1;
    if (!get_bytes(in, plen, &off, &ksb, &ksn) ||
        !get_bytes(in, plen, &off, &fb, &flen)) return 0;
    if (flen > sizeof(fbin)) return 0;
    memcpy(fbin, fb, flen);

    /* f must be a plausible DH value: reject 1 and anything >= p-1 */
    if (!bn_from_bin(&g_f, fbin, flen)) return 0;
    bn_from_u64(&one, 1);
    bn_copy(&pm1, dh_group14_p());
    bn_sub(&pm1, &pm1, &one);
    if (bn_cmp(&g_f, &one) <= 0 || bn_cmp(&g_f, &pm1) >= 0) {
        cli_disconnect(2, "f out of range");
        console_puts("ssh: kex: f out of range\n");
        return 0;
    }

    if (!dh_shared(&g_y, &g_f, &g_K)) return 0;
    klen = bn_to_bin(&g_K, kbin, sizeof(kbin));
    if (!klen) return 0;

    /* finish H and take the session id from its first value */
    h_bytes(&g_hc, ksb, ksn);
    h_mpint(&g_hc, ebin, elen);
    h_mpint(&g_hc, fbin, flen);
    h_mpint(&g_hc, kbin, klen);
    sha256_final(&g_hc, g_sid);

    /* the signature over H, in the blob format of the negotiated
     * algorithm (RFC 8332 keeps the ssh-rsa key blob for rsa-sha2-*) */
    if (!get_bytes(in, plen, &off, &sigb, &sign) || sign < 8) return 0;
    {
        u32 sp = 0;
        const u8 *salg, *sraw;
        u32 sln, srl;
        if (!get_bytes(sigb, sign, &sp, &salg, &sln) ||
            !get_bytes(sigb, sign, &sp, &sraw, &srl)) return 0;
        if (sln != strlen(g_host_alg) ||
            memcmp(salg, g_host_alg, sln) != 0) {
            console_puts("ssh: host key signature algorithm mismatch\n");
            return 0;
        }

        int ok = 0;
        if (memcmp(g_host_alg, "rsa-", 4) == 0) {
            /* K_S = string "ssh-rsa" || mpint e || mpint n: verify
             * straight out of the blob, rsa_verify skips sign bytes */
            u32 kp = 0;
            const u8 *alg, *ebn, *nbn;
            u32 algn, elnn, nlen;
            int big = g_host_alg[9] == '5';     /* rsa-sha2-512 vs -256 */
            if (!get_bytes(ksb, ksn, &kp, &alg, &algn) ||
                algn != 7 || memcmp(alg, "ssh-rsa", 7) != 0 ||
                !get_bytes(ksb, ksn, &kp, &ebn, &elnn) ||
                !get_bytes(ksb, ksn, &kp, &nbn, &nlen)) {
                console_puts("ssh: bad RSA host key blob\n");
                return 0;
            }
            if (big) sha512(g_sid, 32, scratch);
            else     sha256(g_sid, 32, scratch);
            ok = rsa_verify(nbn, nlen, ebn, elnn, big, scratch,
                            big ? 64 : 32, sraw, srl);
        } else {
            u32 kp = 0;
            const u8 *alg, *pub;
            u32 algn, publ;
            if (!get_bytes(ksb, ksn, &kp, &alg, &algn) ||
                algn != 11 || memcmp(alg, "ssh-ed25519", 11) != 0 ||
                !get_bytes(ksb, ksn, &kp, &pub, &publ) || publ != 32) {
                console_puts("ssh: bad ed25519 host key blob\n");
                return 0;
            }
            ok = ed25519_verify(pub, g_sid, 32, sraw);
        }
        if (!ok) {
            console_puts(
                "\nWARNING: REMOTE HOST IDENTIFICATION HAS CHANGED!\n"
                "Someone could be eavesdropping on you right now "
                "(man-in-the-middle attack)!\n");
            return 0;
        }
    }

    /* the key verified: ask before trusting it for this session */
    if (!cli_host_key_prompt(host, ksb, ksn)) return 0;

    /* both sides switch: NEWKEYS in the clear, then sealed packets */
    if (!cli_plain_send(&nk, 1)) return 0;
    r = cli_plain_recv(in, sizeof(g_in), &plen, CLI_TIMEOUT);
    if (r <= 0 || plen < 1 || in[0] != MSG_NEWKEYS) {
        console_puts("ssh: kex: expected NEWKEYS\n");
        return 0;
    }

    /* the KDF hashes K as its mpint encoding, length prefix included;
     * ebin is dead by now and large enough to hold it */
    klen = mpint_bytes(kbin, klen, ebin, sizeof(ebin));
    if (!klen) return 0;
    ssh_derive(ebin, klen, g_sid, 32, g_sid, 32, &g_keys);
    return 1;
}

/* ---- userauth ---- */

/* Try the machine's ed25519 identity first (no prompt when the server
 * knows it), fall back to an interactive password.  Returns 1 on
 * SSH_MSG_USERAUTH_SUCCESS. */
static int cli_userauth(const char *user, const char *host) {
    static u8 req[256], prefix[256], sigin[4 + 32 + 256];
    u8 seed[32], pub[32], password[80], sig[64];
    u32 n;
    int r;

    n = ssh_auth_build_service(req, sizeof(req));
    if (!n || !cli_send(req, n)) return 0;
    do {
        r = cli_recv_msg(CLI_TIMEOUT);
        if (r <= 0) { console_printf("ssh: %s\n", cli_link_error()); return 0; }
    } while (g_in[0] == SSH_MSG_USERAUTH_BANNER);
    if (g_in[0] != SSH_MSG_SERVICE_ACCEPT) {
        console_puts("ssh: userauth service refused\n");
        return 0;
    }

    if (!cli_unhex(ED25519_SEED_HEX, seed, 32)) return 0;
    ed25519_public_key(seed, pub);

    /* RFC 4252 section 7: probe the key, sign only when the server says
     * it is authorised for this account */
    n = ssh_auth_pubkey_prefix(prefix, sizeof(prefix), user,
                               "ssh-connection", pub, 0);
    if (!n || !cli_send(prefix, n)) return 0;
    r = cli_recv_msg(CLI_TIMEOUT);
    if (r <= 0) { console_printf("ssh: %s\n", cli_link_error()); return 0; }

    if (g_in[0] == SSH_MSG_USERAUTH_PK_OK) {
        n = ssh_auth_pubkey_prefix(prefix, sizeof(prefix), user,
                                   "ssh-connection", pub, 1);
        if (!n) return 0;
        u32 sl = ssh_auth_sig_input(g_sid, 32, prefix, n, sigin,
                                    sizeof(sigin));
        if (!sl) return 0;
        ed25519_sign(seed, sigin, sl, sig);
        n = ssh_auth_build_publickey(req, sizeof(req), prefix, n, sig);
        if (!n || !cli_send(req, n)) return 0;
        r = cli_recv_msg(CLI_TIMEOUT);
        if (r <= 0) { console_printf("ssh: %s\n", cli_link_error()); return 0; }
        if (g_in[0] == SSH_MSG_USERAUTH_SUCCESS) return 1;
    }

    /* no key accepted: ask for a password like the real ssh does */
    console_printf("%s@%s's password: ", user, host);
    if (!cli_console_line((char *)password, sizeof(password), 1)) {
        console_puts("ssh: permission denied\n");
        return 0;
    }
    n = ssh_auth_build_password(req, sizeof(req), user, "ssh-connection",
                                (const char *)password);
    memset(password, 0, sizeof(password));
    if (!n) { console_puts("ssh: cannot build password request\n"); return 0; }
    if (!cli_send(req, n)) { console_puts("ssh: cannot send password\n"); return 0; }
    r = cli_recv_msg(CLI_TIMEOUT);
    if (r <= 0) { console_printf("ssh: %s\n", cli_link_error()); return 0; }
    if (g_in[0] == SSH_MSG_USERAUTH_SUCCESS) return 1;
    if (g_in[0] == SSH_MSG_USERAUTH_FAILURE)
        console_puts("ssh: permission denied\n");
    else
        console_printf("ssh: unexpected message %u\n", (u32)g_in[0]);
    return 0;
}

/* ---- session channel ---- */

static int cli_channel_open(void) {
    u32 p = 0, n;
    int r;

    g_out[p++] = MSG_CHANNEL_OPEN;
    put_str(g_out, &p, "session");
    put_u32(g_out, &p, 0);            /* our channel */
    put_u32(g_out, &p, CLI_WIN);
    put_u32(g_out, &p, CLI_MSS);
    if (!cli_send(g_out, p)) {
        console_puts("ssh: cannot open channel\n");
        return 0;
    }

    r = cli_recv_msg(CLI_TIMEOUT);
    if (r <= 0) { console_printf("ssh: %s\n", cli_link_error()); return 0; }
    if (g_in[0] == MSG_CHANNEL_OPEN_FAILURE) {
        console_puts("ssh: the server refused the session channel\n");
        return 0;
    }
    if (g_in[0] != MSG_CHANNEL_OPEN_CONFIRMATION) {
        console_printf("ssh: unexpected message %u\n", (u32)g_in[0]);
        return 0;
    }

    p = 1;
    if (!get_u32(g_in, g_plen, &p, &n)) goto bad;
    if (!get_u32(g_in, g_plen, &p, &n)) goto bad;  /* theirs */
    g_peer = n;
    if (!get_u32(g_in, g_plen, &p, &n)) goto bad;  /* their window */
    if (!get_u32(g_in, g_plen, &p, &n)) goto bad;  /* max packet */
    g_win = CLI_WIN;
    return 1;
bad:
    console_puts("ssh: malformed channel confirmation\n");
    return 0;
}

/* one CHANNEL_DATA chunk from the local console */
static int cli_channel_send(const u8 *data, u32 n) {
    u32 p = 0;
    if (n > 700) n = 700;
    g_out[p++] = MSG_CHANNEL_DATA;
    put_u32(g_out, &p, g_peer);
    put_bytes(g_out, &p, data, n);
    return cli_send(g_out, p);
}

/* account for received data against our window, adjusting when it runs
 * low so the server never stalls on a long output */
static void cli_window_take(u32 n) {
    if (g_win > n) g_win -= n; else g_win = 0;
    if (g_win < CLI_WIN / 2) {
        u32 p = 0;
        g_out[p++] = MSG_CHANNEL_WINDOW_ADJUST;
        put_u32(g_out, &p, g_peer);
        put_u32(g_out, &p, CLI_WIN / 2);
        cli_send(g_out, p);
        g_win += CLI_WIN / 2;
    }
}

/* close the channel the polite way: announce it and take the answer */
static void cli_channel_close(void) {
    u32 p = 0;

    p = 0;
    g_out[p++] = MSG_CHANNEL_CLOSE;
    put_u32(g_out, &p, g_peer);
    if (!cli_send(g_out, p)) return;
    for (int i = 0; i < 4; i++) {
        int r = cli_recv_msg(3000);
        if (r <= 0) return;
        if (g_in[0] == MSG_CHANNEL_CLOSE) return;
    }
}

/* decline a global request the way RFC 4254 wants */
static void cli_global_refuse(void) {
    u32 p = 1;
    const u8 *tb;
    u32 tn;
    if (!get_bytes(g_in, g_plen, &p, &tb, &tn) ||
        p >= g_plen)
        return;
    if (!g_in[p]) return;                       /* no reply wanted */
    p = 0;
    g_out[p++] = MSG_REQUEST_FAILURE;
    cli_send(g_out, p);
}

/* print one CHANNEL_DATA / EXTENDED_DATA payload from the shared buffer */
static void cli_print_data(u32 off) {
    u32 n, dn;
    const u8 *d;

    if (!get_u32(g_in, g_plen, &off, &n)) return;
    if (g_in[0] == MSG_CHANNEL_EXTENDED_DATA) {
        if (!get_u32(g_in, g_plen, &off, &n)) return; /* type */
    }
    if (!get_bytes(g_in, g_plen, &off, &d, &dn)) return;
    for (u32 i = 0; i < dn; i++) console_putc((char)d[i]);
    cli_window_take(dn);
}

/* exit-status from a CHANNEL_REQUEST in the shared buffer */
static void cli_take_status(u32 off) {
    const u8 *tb;
    u32 tn, n;

    if (!get_u32(g_in, g_plen, &off, &n)) return;   /* recipient */
    if (!get_bytes(g_in, g_plen, &off, &tb, &tn)) return;
    if (tn == 11 && memcmp(tb, "exit-status", 11) == 0) {
        if (off < g_plen) off++;        /* want reply byte */
        if (get_u32(g_in, g_plen, &off, &n)) g_status = n;
    }
}

/* exec mode: run one remote command, print everything it produces */
static int cli_exec(const char *cmd) {
    u32 p = 0;
    int r, done = 0;

    g_out[p++] = MSG_CHANNEL_REQUEST;
    put_u32(g_out, &p, g_peer);
    put_str(g_out, &p, "exec");
    g_out[p++] = 1;                          /* want reply */
    put_str(g_out, &p, cmd);
    if (!cli_send(g_out, p)) {
        console_puts("ssh: cannot send exec request\n");
        return 0;
    }

    while (!done) {
        r = cli_recv_msg(CLI_TIMEOUT);
        if (r <= 0) { console_printf("ssh: %s\n", cli_link_error()); return 0; }

        switch (g_in[0]) {
        case MSG_CHANNEL_SUCCESS:
            break;
        case MSG_CHANNEL_FAILURE:
            console_puts("ssh: the command was refused\n");
            return 0;
        case MSG_CHANNEL_DATA:
        case MSG_CHANNEL_EXTENDED_DATA:
            cli_print_data(1);
            break;
        case MSG_CHANNEL_REQUEST:
            cli_take_status(1);
            break;
        case MSG_CHANNEL_EOF:
            cli_channel_close();
            done = 1;
            break;
        case MSG_CHANNEL_CLOSE:
            p = 0;
            g_out[p++] = MSG_CHANNEL_CLOSE;
            put_u32(g_out, &p, g_peer);
            cli_send(g_out, p);
            done = 1;
            break;
        case MSG_GLOBAL_REQUEST:
            cli_global_refuse();
            break;
        case MSG_DISCONNECT:
            console_puts("ssh: the server disconnected\n");
            return 0;
        default:
            break;                            /* window adjusts and such */
        }
    }
    return 1;
}

/* ---- interactive shell ---- */

/* RFC 4254 style escape: '~' at the start of a line followed by '.'
 * closes the session, exactly like the ssh everyone knows */
static int cli_interactive_key(int k) {
    if (g_tilde) {
        g_tilde = 0;
        if (k == '.') return -1;              /* quit */
        if (k == '~') { u8 c = '~'; return cli_channel_send(&c, 1), 0; }
        { u8 b[2]; b[0] = '~'; b[1] = (u8)k; cli_channel_send(b, 2); }
        g_at_line_start = 0;
        return 0;
    }
    if (g_at_line_start && k == '~') { g_tilde = 1; return 0; }
    g_at_line_start = 0;

    if (k == KEY_CTRL_C) { u8 c = 0x03; return cli_channel_send(&c, 1), 0; }
    if (k == KEY_CTRL_L) { u8 c = 0x0C; return cli_channel_send(&c, 1), 0; }
    if (k == '\r' || k == '\n') {
        u8 c = '\r';
        g_at_line_start = 1;
        return cli_channel_send(&c, 1), 0;
    }
    if (k == '\b') { u8 c = 0x7F; return cli_channel_send(&c, 1), 0; }

    if (k >= 0x20 && k < 0x7F) {
        u8 c = (u8)k;
        return cli_channel_send(&c, 1), 0;
    }

    /* the cursor keys and friends become the escape sequences the
     * remote line editor expects */
    {
        static const struct { int key; const char *seq; } map[] = {
            { KEY_UP,    "\033[A" }, { KEY_DOWN,  "\033[B" },
            { KEY_RIGHT, "\033[C" }, { KEY_LEFT,  "\033[D" },
            { KEY_HOME,  "\033[H" }, { KEY_END,   "\033[F" },
            { KEY_DEL,   "\033[3~" }, { KEY_PGUP, "\033[5~" },
            { KEY_PGDN,  "\033[6~" },
        };
        for (u32 i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
            if (k == map[i].key) {
                cli_channel_send((const u8 *)map[i].seq,
                                 (u32)strlen(map[i].seq));
                return 0;
            }
        }
    }
    return 0;
}

static int cli_shell(void) {
    u32 p = 0;
    int r, done = 0;

    /* a terminal, so the remote side can address us as a tty */
    p = 0;
    g_out[p++] = MSG_CHANNEL_REQUEST;
    put_u32(g_out, &p, g_peer);
    put_str(g_out, &p, "pty-req");
    g_out[p++] = 1;
    put_str(g_out, &p, "xterm");
    put_u32(g_out, &p, 80);            /* columns  */
    put_u32(g_out, &p, 24);            /* rows     */
    put_u32(g_out, &p, 0);             /* width px */
    put_u32(g_out, &p, 0);             /* height px */
    put_bytes(g_out, &p, "", 0);       /* terminal modes */
    if (!cli_send(g_out, p)) return 0;
    r = cli_recv_msg(CLI_TIMEOUT);
    if (r <= 0) { console_printf("ssh: %s\n", cli_link_error()); return 0; }
    if (g_in[0] == MSG_CHANNEL_FAILURE)
        console_puts("ssh: no pty, continuing without\n");

    p = 0;
    g_out[p++] = MSG_CHANNEL_REQUEST;
    put_u32(g_out, &p, g_peer);
    put_str(g_out, &p, "shell");
    g_out[p++] = 1;
    if (!cli_send(g_out, p)) return 0;

    g_tilde = 0;
    g_at_line_start = 1;

    while (!done) {
        /* keys first: they are what the operator is waiting for */
        int k = serial_poll();
        if (!k) k = ps2_poll();
        if (!k) k = xhci_hid_poll();
        if (k) {
            if (cli_interactive_key(k) < 0) {
                cli_channel_close();       /* '~.' escape: bye politely */
                done = 1;
                break;
            }
        }

        /* then whatever the remote printed; a quiet link must not eat
         * the keystrokes, so the header read waits at most 50 ms */
        r = cli_recv(g_in, sizeof(g_in), &g_plen, done ? CLI_TIMEOUT : 50);
        if (r == -1) {
            if (tcp_is_closed(g_sock) || tcp_peer_closed(g_sock)) {
                console_puts("\nssh: connection closed\n");
                return 0;
            }
            net_poll();
            continue;                              /* nothing yet      */
        }
        if (r <= 0) { console_printf("\nssh: %s\n", cli_link_error()); return 0; }

        /* noise never reaches the channel machinery */
        if (g_in[0] == MSG_IGNORE || g_in[0] == MSG_DEBUG ||
            g_in[0] == MSG_EXT_INFO)
            continue;

        switch (g_in[0]) {
        case MSG_CHANNEL_DATA:
        case MSG_CHANNEL_EXTENDED_DATA:
            cli_print_data(1);
            break;
        case MSG_CHANNEL_REQUEST:
            cli_take_status(1);
            break;
        case MSG_CHANNEL_EOF:
            cli_channel_close();
            done = 1;
            break;
        case MSG_CHANNEL_CLOSE:
            p = 0;
            g_out[p++] = MSG_CHANNEL_CLOSE;
            put_u32(g_out, &p, g_peer);
            cli_send(g_out, p);
            done = 1;
            break;
        case MSG_GLOBAL_REQUEST:
            cli_global_refuse();
            break;
        case MSG_DISCONNECT:
            console_puts("\nssh: the server disconnected\n");
            return 0;
        default:
            break;
        }
    }
    return 1;
}

/* ---- argument parsing and entry point ---- */

static int cli_parse(const char *args, char *user, u32 ulen,
                     char *host, u32 hlen, u32 *port,
                     const char **cmd) {
    const char *p = args;
    u32 n;

    strcpy(user, "root");
    *port = 22;
    *cmd = NULL;

    while (*p == ' ') p++;
    if (p[0] == '-' && p[1] == 'p') {
        p += 2;
        while (*p == ' ') p++;
        u32 v = 0;
        if (*p < '0' || *p > '9') return 0;
        while (*p >= '0' && *p <= '9') {
            v = v * 10 + (u32)(*p - '0');
            if (v > 65535) return 0;
            p++;
        }
        *port = v;
        while (*p == ' ') p++;
    }

    n = 0;
    while (p[n] && p[n] != ' ') n++;
    if (!n || n >= hlen) return 0;

    const char *at = NULL;
    for (u32 i = 0; i < n; i++) if (p[i] == '@') at = p + i;
    if (at) {
        u32 ul = (u32)(at - p);
        if (!ul || ul >= ulen) return 0;
        memcpy(user, p, ul);
        user[ul] = 0;
        memcpy(host, at + 1, n - ul - 1);
        host[n - ul - 1] = 0;
    } else {
        memcpy(host, p, n);
        host[n] = 0;
    }

    p += n;
    while (*p == ' ') p++;
    if (*p) *cmd = p;
    return 1;
}

int ssh_client_run(const char *args) {
    static char user[32], host[64];
    u32 port = 22;
    const char *cmd = NULL;
    u32 ip = 0;
    int r, rc = -1;

    if (!args || !cli_parse(args, user, sizeof(user), host, sizeof(host),
                            &port, &cmd)) {
        console_puts("usage: ssh [-p port] [user@]host [command]\n");
        return -1;
    }
    if (!net_present()) {
        console_puts("ssh: no network device\n");
        return -1;
    }
    if (!is_ip_literal(host, &ip)) {
        if (dns_resolve(host, &ip, 3000) != 1) {
            console_printf("ssh: could not resolve %s\n", host);
            return -1;
        }
    }

    g_sock = tcp_socket();
    if (g_sock < 0) {
        console_puts("ssh: cannot allocate socket\n");
        return -1;
    }
    console_printf("ssh: connecting to %s:%u ...\n", host, (u32)port);
    r = tcp_connect(g_sock, ip, (u16)port);
    if (r != 0) {
        console_printf("ssh: connection failed (%d)\n", r);
        tcp_close(g_sock);
        return -1;
    }

    g_rd_have = 0;
    g_out_seq = 0;
    g_in_seq = 0;
    g_status = 0;

    if (!cli_kex(host)) goto out;
    if (!cli_userauth(user, host)) goto out;
    if (!cli_channel_open()) goto out;

    if (cmd) r = cli_exec(cmd);
    else     r = cli_shell();
    if (!r) goto out;

    if (cmd && g_status)
        console_printf("ssh: remote exit status %u\n", g_status);
    rc = 0;

out:
    tcp_close(g_sock);
    return rc;
}
