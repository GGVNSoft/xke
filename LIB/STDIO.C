#include "STDIO.H"
#include "PRINTF.H"
#include "CONSOLE.H"
#include <stdarg.h>


typedef struct { char *buf; u64 size; u64 pos; } snbuf_t;

static void _snk(void *ctx, char c) {
    snbuf_t *b = (snbuf_t *)ctx;
    if (b->buf && b->pos + 1 < b->size) b->buf[b->pos] = c;
    b->pos++;
}

int vsnprintf(char *buf, u64 size, const char *fmt, va_list ap) {
    snbuf_t b;
    b.buf = buf;
    b.size = size;
    b.pos = 0;

    int n = kvformat(_snk, &b, fmt, ap);
    if (b.buf && b.size) b.buf[(b.pos < b.size) ? b.pos : b.size - 1] = 0;
    return n;
}

int snprintf(char *buf, u64 size, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

int sprintf(char *buf, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, 0x7FFFFFFFULL, fmt, ap);
    va_end(ap);
    return n;
}


static void _con(void *ctx, char c) { (void)ctx; console_putc(c); }

int printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = kvformat(_con, 0, fmt, ap);
    va_end(ap);
    return n;
}

int puts(const char *s) {
    int n = 0;
    if (s) {
        while (s[n]) n++;
        console_puts(s);
    }
    console_putc('\n');
    return n;
}

int putchar(int c) {
    console_putc((char)c);
    return c;
}
