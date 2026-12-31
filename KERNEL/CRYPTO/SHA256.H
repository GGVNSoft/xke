#pragma once
#include "TYPES.H"

typedef struct {
    u32 h[8];
    u64 len;
    u8  buf[64];
    u32 fill;
} sha256_ctx_t;

void sha256_init(sha256_ctx_t *c);
void sha256_update(sha256_ctx_t *c, const void *data, u64 len);
void sha256_final(sha256_ctx_t *c, u8 out[32]);
void sha256(const void *data, u64 len, u8 out[32]);
void sha256_hex(const u8 d[32], char out[65]);
