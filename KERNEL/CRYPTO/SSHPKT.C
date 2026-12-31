#include "SSHPKT.H"
#include "SHA256.H"
#include "HMAC.H"
#include "AES.H"
#include "STRING.H"

#define BLOCK 16

static u8 g_mac_in[4 + 4 + 1 + SSH_PACKET_MAX + 32];
static u8 g_plain[4 + 1 + SSH_PACKET_MAX + 32];

static void kdf_one(const u8 *k, u64 klen, const u8 *h, u64 hlen,
                    const u8 *sid, u64 sidlen, u8 x, u8 out[32]) {
    sha256_ctx_t c;
    sha256_init(&c);
    sha256_update(&c, k, klen);
    sha256_update(&c, h, hlen);
    sha256_update(&c, &x, 1);
    sha256_update(&c, sid, sidlen);
    sha256_final(&c, out);
}

void ssh_derive(const u8 *k, u64 klen, const u8 *h, u64 hlen,
                const u8 *sid, u64 sidlen, ssh_keys_t *out) {
    u8 t[32];

    kdf_one(k, klen, h, hlen, sid, sidlen, 'A', t);
    memcpy(out->ctr_c2s, t, 16);
    kdf_one(k, klen, h, hlen, sid, sidlen, 'B', t);
    memcpy(out->ctr_s2c, t, 16);
    kdf_one(k, klen, h, hlen, sid, sidlen, 'C', out->key_c2s);
    kdf_one(k, klen, h, hlen, sid, sidlen, 'D', out->key_s2c);
    kdf_one(k, klen, h, hlen, sid, sidlen, 'E', out->mac_c2s);
    kdf_one(k, klen, h, hlen, sid, sidlen, 'F', out->mac_s2c);
}

static void pad_fill(u32 seq, u8 *out, u32 n) {
    u32 s = 0x9E3779B9u ^ seq;
    for (u32 i = 0; i < n; i++) {
        s = s * 1664525u + 1013904223u;
        out[i] = (u8)(s >> 24);
    }
}

static void ctr_advance(u8 ctr[16], u32 blocks) {
    u32 carry = blocks;
    for (int i = 15; i >= 0 && carry; i--) {
        u64 v = (u64)ctr[i] + (carry & 0xff);
        ctr[i] = (u8)v;
        carry = (carry >> 8) + (u32)(v >> 8);
    }
}

u32 ssh_packet_seal(ssh_keys_t *keys, int c2s, u32 seq,
                    const u8 *payload, u32 plen, u8 *out, u32 cap) {
    if (plen > SSH_PACKET_MAX) return 0;

    u32 pad = BLOCK - ((5 + plen) % BLOCK);
    if (pad < 4) pad += BLOCK;
    u32 body = 1 + plen + pad;
    u32 total = 4 + body;
    if (cap < total + SSH_MAC_LEN) return 0;

    out[0] = (u8)(body >> 24);
    out[1] = (u8)(body >> 16);
    out[2] = (u8)(body >> 8);
    out[3] = (u8)body;
    out[4] = (u8)pad;
    memcpy(out + 5, payload, plen);
    pad_fill(seq, out + 5 + plen, pad);

    const u8 *mackey = c2s ? keys->mac_c2s : keys->mac_s2c;
    g_mac_in[0] = (u8)(seq >> 24);
    g_mac_in[1] = (u8)(seq >> 16);
    g_mac_in[2] = (u8)(seq >> 8);
    g_mac_in[3] = (u8)seq;
    memcpy(g_mac_in + 4, out, total);
    u8 mac[SSH_MAC_LEN];
    hmac_sha256(mackey, 32, g_mac_in, 4 + total, mac);

    aes_ctx_t ctx;
    u8 *ctr = c2s ? keys->ctr_c2s : keys->ctr_s2c;
    aes_setkey(&ctx, c2s ? keys->key_c2s : keys->key_s2c, 256);
    aes_ctr(&ctx, ctr, out, out, total);
    memcpy(out + total, mac, SSH_MAC_LEN);

    ctr_advance(ctr, total / BLOCK);
    return total + SSH_MAC_LEN;
}

int ssh_packet_open(ssh_keys_t *keys, int c2s, u32 seq,
                    const u8 *pkt, u32 len, u8 *payload, u32 cap,
                    u32 *out_plen) {
    /* smallest valid packet: length + pad length + 4 bytes padding + MAC,
     * the block alignment below then rounds the encrypted part up */
    if (len < 4 + 1 + 4 + SSH_MAC_LEN) return 0;
    u32 enc = len - SSH_MAC_LEN;
    if (enc % BLOCK) return 0;
    if (enc > 4 + 1 + SSH_PACKET_MAX + 32) return 0;

    aes_ctx_t ctx;
    u8 *ctr = c2s ? keys->ctr_c2s : keys->ctr_s2c;
    aes_setkey(&ctx, c2s ? keys->key_c2s : keys->key_s2c, 256);
    aes_ctr(&ctx, ctr, pkt, g_plain, enc);

    u32 body = ((u32)g_plain[0] << 24) | ((u32)g_plain[1] << 16) |
               ((u32)g_plain[2] << 8) | (u32)g_plain[3];
    if (body != enc - 4 || body < 1 + 4) return 0;
    u32 pad = g_plain[4];
    if (pad < 4 || 1 + pad > body) return 0;
    u32 plen = body - 1 - pad;
    if (plen > cap) return 0;

    g_mac_in[0] = (u8)(seq >> 24);
    g_mac_in[1] = (u8)(seq >> 16);
    g_mac_in[2] = (u8)(seq >> 8);
    g_mac_in[3] = (u8)seq;
    memcpy(g_mac_in + 4, g_plain, 4 + body);
    u8 mac[SSH_MAC_LEN];
    const u8 *mackey = c2s ? keys->mac_c2s : keys->mac_s2c;
    hmac_sha256(mackey, 32, g_mac_in, 4 + 4 + body, mac);

    const u8 *expect = pkt + enc;
    int ok = 1;
    for (u32 i = 0; i < SSH_MAC_LEN; i++)
        if (mac[i] != expect[i]) ok = 0;
    if (!ok) return 0;

    memcpy(payload, g_plain + 5, plen);
    ctr_advance(ctr, enc / BLOCK);
    if (out_plen) *out_plen = plen;
    return 1;
}

/* ---- unencrypted packets of the kex phase (RFC 4253 section 6) ---- */

u32 ssh_packet_seal_plain(u32 seq, const u8 *payload, u32 plen,
                          u8 *out, u32 cap) {
    if (!payload && plen) return 0;
    u32 pad = 8 - ((5 + plen) % 8);     /* no cipher: pad to 8, not 16 */
    if (pad < 4) pad += 8;
    u32 body = 1 + plen + pad;
    u32 total = 4 + body;
    if (cap < total) return 0;

    out[0] = (u8)(body >> 24);
    out[1] = (u8)(body >> 16);
    out[2] = (u8)(body >> 8);
    out[3] = (u8)body;
    out[4] = (u8)pad;
    memcpy(out + 5, payload, plen);
    pad_fill(seq, out + 5 + plen, pad);
    return total;
}

int ssh_packet_open_plain(const u8 *pkt, u32 len, u8 *payload, u32 cap,
                          u32 *out_plen) {
    if (!pkt || len < 4 + 1 + 4 || len % 8) return 0;
    u32 body = ((u32)pkt[0] << 24) | ((u32)pkt[1] << 16) |
               ((u32)pkt[2] << 8) | (u32)pkt[3];
    if (body != len - 4 || body < 1 + 4) return 0;
    u32 pad = pkt[4];
    if (pad < 4 || 1 + pad > body) return 0;
    u32 plen = body - 1 - pad;
    if (plen > cap) return 0;
    memcpy(payload, pkt + 5, plen);
    if (out_plen) *out_plen = plen;
    return 1;
}

/* the sealed length field is encrypted too, so decrypt the first four
 * bytes with the current counter to learn how many bytes to read */
u32 ssh_packet_wire_len(const ssh_keys_t *keys, int c2s, const u8 *enc4) {
    aes_ctx_t ctx;
    u8 hdr[4];
    u32 body;

    if (!keys || !enc4) return 0;
    aes_setkey(&ctx, c2s ? keys->key_c2s : keys->key_s2c, 256);
    aes_ctr(&ctx, c2s ? keys->ctr_c2s : keys->ctr_s2c, enc4, hdr, 4);
    body = ((u32)hdr[0] << 24) | ((u32)hdr[1] << 16) |
           ((u32)hdr[2] << 8) | (u32)hdr[3];
    if (body < 1 + 4 || body > 1 + SSH_PACKET_MAX + 19) return 0;
    if ((4 + body) % BLOCK) return 0;
    return 4 + body + SSH_MAC_LEN;
}
