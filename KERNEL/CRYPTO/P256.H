#pragma once
#include "TYPES.H"

/* out = scalar * point on NIST P-256; points are 04 || X || Y, point == 0
 * means the generator. Returns -1 for a bad point or an infinite result.
 * Not constant time: use with single-use (ephemeral) scalars only. */
int p256_mul(u8 out[65], const u8 scalar[32], const u8 *point);
