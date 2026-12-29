#include "stdlib.h"
#include "string.h"
#include "syscall.h"
#include "errno.h"

/* brk-based bump allocator with a small free list */
typedef struct blk { struct blk *next; size_t size; } blk_t;
static blk_t *free_list = NULL;
static unsigned long heap_base = 0;
static unsigned long heap_top  = 0;

static unsigned long _brk(unsigned long new_top) {
    long r = _syscall1(12, (long)new_top);
    return (r < 0) ? heap_top : (unsigned long)r;
}

static void heap_init(void) {
    if (heap_base) return;
    heap_base = _brk(0);
    heap_top  = heap_base;
}

void *malloc(size_t n) {
    heap_init();
    size_t need = (n + 15) & ~(size_t)15;
    if (need < 16) need = 16;

    /* try free list */
    blk_t **pp = &free_list;
    while (*pp) {
        if ((*pp)->size >= need) {
            blk_t *b = *pp; *pp = b->next;
            return (void *)(b + 1);
        }
        pp = &(*pp)->next;
    }

    /* bump */
    unsigned long new_top = _brk(heap_top + need + sizeof(blk_t));
    if (new_top < heap_top + need + sizeof(blk_t)) {
        errno = ENOMEM;
        return NULL;
    }
    blk_t *b = (blk_t *)heap_top;
    heap_top = new_top;
    b->size = need;
    b->next = NULL;
    return (void *)(b + 1);
}

void free(void *p) {
    if (!p) return;
    blk_t *b = ((blk_t *)p) - 1;
    b->next = free_list;
    free_list = b;
}

void *realloc(void *p, size_t n) {
    if (!p) return malloc(n);
    if (n == 0) { free(p); return NULL; }
    blk_t *b = ((blk_t *)p) - 1;
    if (b->size >= n) return p;
    void *q = malloc(n);
    if (!q) return NULL;
    memcpy(q, p, b->size);
    free(p);
    return q;
}

void *calloc(size_t n, size_t sz) {
    size_t total = n * sz;
    if (n && total / n != sz) { errno = ENOMEM; return NULL; }
    void *p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}

char *getenv(const char *name) {
    (void)name;
    return NULL;
}

static int _dv(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return -1;
}

unsigned long strtoul(const char *s, char **end, int base) {
    const char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\n') p++;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') p++;
    if (base == 0) {
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { base = 16; p += 2; }
        else if (p[0] == '0') { base = 8; p++; }
        else base = 10;
    } else if (base == 16 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;

    unsigned long acc = 0;
    int any = 0;
    for (;;) {
        int d = _dv(*p);
        if (d < 0 || d >= base) break;
        acc = acc * (unsigned long)base + (unsigned long)d;
        any = 1; p++;
    }
    if (end) *end = (char *)(any ? p : s);
    return neg ? (0UL - acc) : acc;
}

long strtol(const char *s, char **end, int base) {
    return (long)strtoul(s, end, base);
}

int atoi(const char *s) { return (int)strtol(s, NULL, 10); }

void qsort(void *base, size_t n, size_t sz, int (*cmp)(const void *, const void *)) {
    unsigned char *b = base;
    for (size_t i = 1; i < n; i++) {
        unsigned char tmp[256];
        memcpy(tmp, b + i * sz, sz);
        size_t j = i;
        while (j > 0 && cmp(b + (j - 1) * sz, tmp) > 0) {
            memcpy(b + j * sz, b + (j - 1) * sz, sz);
            j--;
        }
        memcpy(b + j * sz, tmp, sz);
    }
}

static unsigned long _rand_state = 0x12345678;
void srand(unsigned int seed) { _rand_state = seed ? seed : 1; }
int rand(void) {
    _rand_state = _rand_state * 6364136223846793005ULL + 1442695040888963407ULL;
    return (int)((_rand_state >> 33) & 0x7FFFFFFF);
}
