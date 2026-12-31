#pragma once
#include "BIGNUM.H"

const bn_t *dh_group14_p(void);
void dh_seed(void);                /* seed the exponent generator (RTC + PIT) */
void dh_secret(bn_t *v);           /* a 2048-bit random exponent */
void dh_public(const bn_t *priv, bn_t *pub);
int  dh_shared(const bn_t *priv, const bn_t *peer, bn_t *k);
