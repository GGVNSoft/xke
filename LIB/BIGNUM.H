#pragma once
#include "TYPES.H"

#define BN_LIMBS 64

typedef struct {
    u32 len;
    u64 w[BN_LIMBS];
} bn_t;

void bn_zero(bn_t *a);
void bn_from_u64(bn_t *a, u64 v);
void bn_copy(bn_t *d, const bn_t *s);
int  bn_is_zero(const bn_t *a);
u32  bn_bits(const bn_t *a);
int  bn_get_bit(const bn_t *a, u32 i);
int  bn_cmp(const bn_t *a, const bn_t *b);

void bn_add(bn_t *r, const bn_t *a, const bn_t *b);
void bn_sub(bn_t *r, const bn_t *a, const bn_t *b);
void bn_shl(bn_t *r, const bn_t *a, u32 n);
void bn_shr(bn_t *r, const bn_t *a, u32 n);
void bn_mul(bn_t *r, const bn_t *a, const bn_t *b);
void bn_divmod(bn_t *q, bn_t *r, const bn_t *a, const bn_t *b);
void bn_mod(bn_t *r, const bn_t *a, const bn_t *m);
void bn_modmul(bn_t *r, const bn_t *a, const bn_t *b, const bn_t *m);
void bn_modexp(bn_t *r, const bn_t *base, const bn_t *exp, const bn_t *m);

int  bn_from_hex(bn_t *r, const char *s);
void bn_to_hex(const bn_t *a, char *out, u64 cap);
u32  bn_to_bin(const bn_t *a, u8 *out, u32 cap);
int  bn_from_bin(bn_t *r, const u8 *in, u32 len);
