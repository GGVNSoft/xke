#include "HMAC.H"
#include "SHA256.H"

#define IPAD 0x36
#define OPAD 0x5c

void hmac_sha256(const void *key, u64 key_len,
                 const void *data, u64 data_len,
                 u8 out[32]) {
    u8 k[64];
    u8 pad[64];
    u8 inner[32];
    sha256_ctx_t c;

    for (int i = 0; i < 64; i++) k[i] = 0;
    if (key_len > 64) {
        sha256(key, key_len, k);
    } else {
        const u8 *kp = (const u8 *)key;
        for (u64 i = 0; i < key_len; i++) k[i] = kp[i];
    }

    for (int i = 0; i < 64; i++) pad[i] = (u8)(k[i] ^ IPAD);
    sha256_init(&c);
    sha256_update(&c, pad, 64);
    sha256_update(&c, data, data_len);
    sha256_final(&c, inner);

    for (int i = 0; i < 64; i++) pad[i] = (u8)(k[i] ^ OPAD);
    sha256_init(&c);
    sha256_update(&c, pad, 64);
    sha256_update(&c, inner, 32);
    sha256_final(&c, out);
}
