#pragma once
#include "TYPES.H"

/* RFC 7748 X25519: out = scalar * point (all 32 bytes, little endian) */
void x25519(u8 out[32], const u8 scalar[32], const u8 point[32]);
