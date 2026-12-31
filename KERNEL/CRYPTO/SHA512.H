#pragma once
#include "TYPES.H"

typedef struct {
    u64 h[8];
    u64 len;
    u8  buf[128];
    u32 fill;
} sha512_ctx_t;

void sha512_init(sha512_ctx_t *c);
void sha512_update(sha512_ctx_t *c, const void *data, u64 len);
void sha512_final(sha512_ctx_t *c, u8 out[64]);
void sha512(const void *data, u64 len, u8 out[64]);
void sha512_hex(const u8 d[64], char out[129]);
