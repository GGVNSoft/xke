#pragma once
#include "TYPES.H"
#include <stdarg.h>

typedef void (*kfmt_sink)(void *ctx, char c);

void kprintf(const char *fmt, ...);
void kcprintf(const char *fmt, ...);
int  kvformat(kfmt_sink sink, void *ctx, const char *fmt, va_list ap);
