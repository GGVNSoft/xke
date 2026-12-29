#pragma once
#include "TYPES.H"
#include <stdarg.h>

int printf(const char *fmt, ...);
int puts(const char *s);
int putchar(int c);

int sprintf(char *buf, const char *fmt, ...);
int snprintf(char *buf, u64 size, const char *fmt, ...);
int vsnprintf(char *buf, u64 size, const char *fmt, va_list ap);
