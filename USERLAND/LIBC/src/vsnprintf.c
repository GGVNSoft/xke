#include "stdio.h"
#include "string.h"
#include "types.h"
#include <stdarg.h>

typedef struct { char *buf; size_t size; size_t pos; } snbuf_t;
static void _snk(void *ctx, char c) {
    snbuf_t *b = ctx;
    if (b->buf && b->pos + 1 < b->size) b->buf[b->pos] = c;
    b->pos++;
}

/* Возвращает число выведенных символов.  Возврат vsnprintf — это то, сколько
 * символов было бы записано без усечения (C99 7.19.6.5): от него зависит,
 * куда запишется следующий кусок.  TCC двигает размер своего CString ровно
 * на это значение (cstr_vprintf), поэтому недоучёт цифр при %d/%x превращался
 * в налезающие друг на друга строки и мусор в пребдефах компилятора. */
static int _out(u64 v, int base, int upper, char pad, int width,
                int left, int prec, void (*f)(void *, char), void *ctx) {
    static const char L[] = "0123456789abcdef";
    static const char U[] = "0123456789ABCDEF";
    const char *d = upper ? U : L;
    char tmp[32]; int n = 0; int total = 0;
    if (!v && prec == 0) return 0;      /* %.d при нуле не печатает ничего */
    if (!v) tmp[n++] = '0';
    while (v && n < (int)sizeof(tmp)) { tmp[n++] = d[v % base]; v /= base; }
    /* точность у чисел — минимальное число цифр, добиваем нулями */
    while (n < prec && n < (int)sizeof(tmp)) tmp[n++] = '0';
    int pads = width - n;
    if (!left) while (pads-- > 0) { f(ctx, pad); total++; }
    while (n--) { f(ctx, tmp[n]); total++; }
    if (left) while (pads-- > 0) { f(ctx, pad); total++; }
    return total;
}

static int _vformat(void (*f)(void *, char), void *ctx, const char *fmt, va_list ap) {
    int count = 0;
    while (*fmt) {
        if (*fmt != '%') { f(ctx, *fmt++); count++; continue; }
        fmt++;
        int width = 0, left = 0, prec = -1; char pad = ' ';
        if (*fmt == '-') { left = 1; fmt++; }
        if (*fmt == '0') { pad = '0'; fmt++; }
        if (*fmt == '*') {
            width = va_arg(ap, int);
            if (width < 0) { left = 1; width = -width; }
            fmt++;
        } else {
            while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt++ - '0'); }
        }
        /* точность: .N или .* ; нужна TCC для "%.*s" и "%.2s" */
        if (*fmt == '.') {
            fmt++;
            if (*fmt == '*') { prec = va_arg(ap, int); fmt++; }
            else {
                prec = 0;
                while (*fmt >= '0' && *fmt <= '9') prec = prec * 10 + (*fmt++ - '0');
            }
            if (prec < 0) prec = -1;
        }
        int is_long = 0;
        int is_short = 0;
        while (*fmt == 'l' || *fmt == 'h' || *fmt == 'z' ||
               *fmt == 't' || *fmt == 'j') {
            if (*fmt == 'l') is_long++;
            else if (*fmt == 'h') is_short++;
            else is_long++;             /* z/t/j — это size_t/ptrdiff_t: 64 бита */
            fmt++;
        }
        (void)is_short;
        int c = *fmt++;
        if (c == 'd' || c == 'i') {
            s64 v = is_long ? va_arg(ap, s64) : (s64)va_arg(ap, int);
            int neg = v < 0;
            if (neg) { f(ctx, '-'); count++; v = -v; }
            count += _out((u64)v, 10, 0, pad, width - neg, left, prec, f, ctx);
        } else if (c == 'u') {
            u64 v = is_long ? va_arg(ap, u64) : (u64)va_arg(ap, unsigned);
            count += _out(v, 10, 0, pad, width, left, prec, f, ctx);
        } else if (c == 'x') {
            u64 v = is_long ? va_arg(ap, u64) : (u64)va_arg(ap, unsigned);
            count += _out(v, 16, 0, pad, width, left, prec, f, ctx);
        } else if (c == 'o') {
            u64 v = is_long ? va_arg(ap, u64) : (u64)va_arg(ap, unsigned);
            count += _out(v, 8, 0, pad, width, left, prec, f, ctx);
        } else if (c == 'X') {
            u64 v = is_long ? va_arg(ap, u64) : (u64)va_arg(ap, unsigned);
            count += _out(v, 16, 1, pad, width, left, prec, f, ctx);
        } else if (c == 'p') {
            f(ctx, '0'); f(ctx, 'x'); count += 2;
            count += _out((u64)(uintptr_t)va_arg(ap, void *), 16, 0,
                          '0', 16, 0, -1, f, ctx);
        } else if (c == 's') {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            int n = 0;
            while (s[n]) n++;
            if (prec >= 0 && prec < n) n = prec;
            int pads = width - n;
            if (!left) while (pads-- > 0) { f(ctx, ' '); count++; }
            for (int i = 0; i < n; i++) { f(ctx, s[i]); count++; }
            if (left) while (pads-- > 0) { f(ctx, ' '); count++; }
        } else if (c == 'c') {
            f(ctx, (char)va_arg(ap, int)); count++;
        } else if (c == '%') {
            f(ctx, '%'); count++;
        } else { f(ctx, '%'); f(ctx, c); count += 2; }
    }
    return count;
}

int vsnprintf(char *buf, size_t n, const char *fmt, va_list ap) {
    snbuf_t b = { buf, n, 0 };
    int r = _vformat(_snk, &b, fmt, ap);
    if (buf && n) buf[(b.pos < n) ? b.pos : n - 1] = 0;
    return r;
}
int snprintf(char *buf, size_t n, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vsnprintf(buf, n, fmt, ap);
    va_end(ap); return r;
}
int sprintf(char *buf, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vsnprintf(buf, 0x7FFFFFFFULL, fmt, ap);
    va_end(ap); return r;
}
