#pragma once
#include "types.h"
typedef s8  int8_t;
typedef s16 int16_t;
typedef s32 int32_t;
typedef s64 int64_t;
typedef u8  uint8_t;
typedef u16 uint16_t;
typedef u32 uint32_t;
typedef u64 uint64_t;
/* use builtin types — match types.h (long / unsigned long on x86_64) */
typedef long          intptr_t;
typedef unsigned long uintptr_t;
typedef s64 intmax_t;
typedef u64 uintmax_t;
#define INT8_MIN   (-128)
#define INT8_MAX   127
#define INT16_MIN  (-32768)
#define INT16_MAX  32767
#define INT32_MIN  (-2147483647-1)
#define INT32_MAX  2147483647
#define INT64_MIN  (-9223372036854775807LL-1)
#define INT64_MAX  9223372036854775807LL
#define UINT32_MAX 4294967295U
#define UINT64_MAX 18446744073709551615ULL
