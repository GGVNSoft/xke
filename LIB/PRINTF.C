#include "PRINTF.H"
#include "SERIAL.H"
#include "CONSOLE.H"
#include <stdarg.h>


static void _out_str(kfmt_sink f, void *ctx, const char *s) { while (*s) f(ctx, *s++); }

static void _out_uint(kfmt_sink f, void *ctx, u64 v, u32 base, int upper, int width, char pad, int left) {
    static const char L[] = "0123456789abcdef";
    static const char U[] = "0123456789ABCDEF";
    const char *digits = upper ? U : L;

    if (base < 2) base = 2;
    if (base > 16) base = 16;

    char buf[32];
    int n = 0;
    if (v == 0) buf[n++] = '0';
    while (v && n < (int)sizeof(buf)) { buf[n++] = digits[v % base]; v /= base; }

    int num = n;
    if (width < 0) width = 0;
    int pads = width - num;
    if (!left) while (pads-- > 0) f(ctx, pad);
    while (n--) f(ctx, buf[n]);
    if (left) while (pads-- > 0) f(ctx, pad);
}

static void _out_int(kfmt_sink f, void *ctx, s64 v, int width, char pad, int left) {
    int neg = v < 0;
    u64 mag = neg ? (0ull - (u64)v) : (u64)v;

    u64 t = mag;
    int num = 0;
    do { num++; t /= 10; } while (t);

    if (width < 0) width = 0;
    int pads = width - num - (neg ? 1 : 0);
    if (pads < 0) pads = 0;

    if (left) {
        if (neg) f(ctx, '-');
        _out_uint(f, ctx, mag, 10, 0, 0, ' ', 0);
        while (pads-- > 0) f(ctx, ' ');
    } else if (pad == '0') {
        if (neg) f(ctx, '-');
        while (pads-- > 0) f(ctx, '0');
        _out_uint(f, ctx, mag, 10, 0, 0, ' ', 0);
    } else {
        while (pads-- > 0) f(ctx, ' ');
        if (neg) f(ctx, '-');
        _out_uint(f, ctx, mag, 10, 0, 0, ' ', 0);
    }
}

static void _kvformat(kfmt_sink f, void *ctx, const char *fmt, va_list ap) {
    while (*fmt) {
        if (*fmt != '%') { f(ctx, *fmt++); continue; }
        fmt++;


        int width = 0, left = 0;
        char pad = ' ';
        if (*fmt == '-') { left = 1; fmt++; }
        if (*fmt == '0') { pad = '0'; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') {
            if (width < 1000000) width = width * 10 + (*fmt - '0');
            fmt++;
        }


        int is_long = 0;
        while (*fmt == 'l' || *fmt == 'h' || *fmt == 'z' || *fmt == 't') {
            if (*fmt == 'l') is_long++;
            fmt++;
        }

        switch (*fmt) {
            case 'c': f(ctx, (char)va_arg(ap, int)); fmt++; break;
            case 's': {
                const char *s = va_arg(ap, const char *);
                u64 n = 0;
                while (s && s[n]) n++;
                u32 padn = (width > 0 && (u64)width > n) ? (u32)width - (u32)n : 0;
                if (!left) while (padn--) f(ctx, pad);
                if (s) _out_str(f, ctx, s);
                if (left) {
                    padn = (width > 0 && (u64)width > n) ? (u32)width - (u32)n : 0;
                    while (padn--) f(ctx, pad);
                }
                fmt++; break;
            }
            case 'd':
                if (is_long) _out_int(f, ctx, (s64)va_arg(ap, s64), width, pad, left);
                else         _out_int(f, ctx, (s64)va_arg(ap, int), width, pad, left);
                fmt++; break;
            case 'u':
                if (is_long) _out_uint(f, ctx, va_arg(ap, u64), 10, 0, width, pad, left);
                else         _out_uint(f, ctx, (u64)va_arg(ap, unsigned), 10, 0, width, pad, left);
                fmt++; break;
            case 'x':
                if (is_long) _out_uint(f, ctx, va_arg(ap, u64), 16, 0, width, pad, left);
                else         _out_uint(f, ctx, (u64)va_arg(ap, unsigned), 16, 0, width, pad, left);
                fmt++; break;
            case 'X':
                if (is_long) _out_uint(f, ctx, va_arg(ap, u64), 16, 1, width, pad, left);
                else         _out_uint(f, ctx, (u64)va_arg(ap, unsigned), 16, 1, width, pad, left);
                fmt++; break;
            case 'p': {
                f(ctx, '0'); f(ctx, 'x');
                _out_uint(f, ctx, (u64)(uintptr_t)va_arg(ap, void *), 16, 0, 16, '0', left);
                fmt++;
            } break;
            case '%': f(ctx, '%'); fmt++; break;
            case 0:   f(ctx, '%'); goto done;
            default:  f(ctx, '%'); f(ctx, *fmt++); break;
        }
    }
done:
    ;
}


typedef struct { kfmt_sink f; void *ctx; int n; } kfmt_cnt_t;

static void _count(void *p, char c) {
    kfmt_cnt_t *k = (kfmt_cnt_t *)p;
    k->n++;
    k->f(k->ctx, c);
}

int kvformat(kfmt_sink sink, void *ctx, const char *fmt, va_list ap) {
    kfmt_cnt_t k = { sink, ctx, 0 };
    _kvformat(_count, &k, fmt, ap);
    return k.n;
}


static void _sc(void *ctx, char c) { (void)ctx; serial_putc(c); }
void kprintf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    _kvformat(_sc, 0, fmt, ap);
    va_end(ap);
}


static void _cc(void *ctx, char c) { (void)ctx; console_putc(c); }
void kcprintf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    _kvformat(_cc, 0, fmt, ap);
    va_end(ap);
}
