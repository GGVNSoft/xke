#pragma once
#include "TYPES.H"

typedef struct {
    u32 h[4];
    u64 len;
    u8  buf[64];
    u32 fill;
} md5_ctx_t;

void md5_init(md5_ctx_t *c);
void md5_update(md5_ctx_t *c, const void *data, u64 len);
void md5_final(md5_ctx_t *c, u8 out[16]);
void md5(const void *data, u64 len, u8 out[16]);
void md5_hex(const u8 d[16], char out[33]);
