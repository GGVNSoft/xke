#include "STDLIB.H"
#include "ERRNO.H"
#include "ASSERT.H"
#include "STRING.H"

int errno;

#define HDR_SIZE    16ULL
#define FTR_SIZE    16ULL
#define MIN_PAYLOAD 16ULL
#define ALIGNMENT   16ULL

typedef struct blk {
    u64 size;
    u64 inuse;
} blk_t;

static blk_t *free_list;
static int    heap_ready;

static blk_t *blk_hdr(void *p)   { return (blk_t *)((u8 *)p - HDR_SIZE); }
static void  *blk_pay(blk_t *h)  { return (void *)((u8 *)h + HDR_SIZE); }
static blk_t *blk_ftr(blk_t *h)  { return (blk_t *)((u8 *)h + HDR_SIZE + h->size); }
static blk_t *blk_after(blk_t *h) { return (blk_t *)((u8 *)h + HDR_SIZE + h->size + FTR_SIZE); }
static blk_t *heap_lo(void)      { return (blk_t *)(uintptr_t)HEAP_ADDR; }
static blk_t *heap_hi(void)      { return (blk_t *)(uintptr_t)(HEAP_ADDR + HEAP_SIZE); }

static blk_t *link_next(blk_t *h)          { return *(blk_t **)blk_pay(h); }
static void   link_set(blk_t *h, blk_t *n) { *(blk_t **)blk_pay(h) = n; }

static void set_footer(blk_t *h) {
    blk_t *f = blk_ftr(h);
    f->size = h->size;
    f->inuse = h->inuse;
}

static void heap_init(void) {
    blk_t *h = heap_lo();
    h->size = HEAP_SIZE - HDR_SIZE - FTR_SIZE;
    h->inuse = 0;
    set_footer(h);
    link_set(h, NULL);
    free_list = h;
    heap_ready = 1;
}

static void free_unlink(blk_t *h) {
    blk_t **pp = &free_list;
    while (*pp) {
        if (*pp == h) { *pp = link_next(h); return; }
        pp = (blk_t **)blk_pay(*pp);
    }
    assert(0 && "free block is not on the free list");
}

static void free_insert(blk_t *h) {
    blk_t **pp = &free_list;
    while (*pp && (uintptr_t)*pp < (uintptr_t)h) pp = (blk_t **)blk_pay(*pp);
    link_set(h, *pp);
    *pp = h;
}

static void blk_split(blk_t *h, u64 need) {
    u64 rest = h->size - need;
    if (rest < HDR_SIZE + MIN_PAYLOAD + FTR_SIZE) return;

    blk_t *n = (blk_t *)((u8 *)h + HDR_SIZE + need + FTR_SIZE);
    n->size = rest - HDR_SIZE - FTR_SIZE;
    n->inuse = 0;
    set_footer(n);

    blk_t *nn = blk_after(n);
    if ((uintptr_t)nn + HDR_SIZE <= (uintptr_t)heap_hi() && nn->inuse == 0) {
        free_unlink(nn);
        n->size += HDR_SIZE + nn->size + FTR_SIZE;
        set_footer(n);
    }

    h->size = need;
    set_footer(h);
    free_insert(n);
}

void *malloc(u64 size) {
    if (!heap_ready) heap_init();

    u64 need = (size + ALIGNMENT - 1) & ~(ALIGNMENT - 1);
    if (need < MIN_PAYLOAD) need = MIN_PAYLOAD;
    if (need > HEAP_SIZE) { errno = ENOMEM; return NULL; }

    for (blk_t *h = free_list; h; h = link_next(h)) {
        if (h->size < need) continue;
        blk_split(h, need);
        free_unlink(h);
        h->inuse = 1;
        set_footer(h);
        return blk_pay(h);
    }

    errno = ENOMEM;
    return NULL;
}

void free(void *p) {
    if (!p) return;
    if (!heap_ready) heap_init();

    blk_t *h = blk_hdr(p);
    assert((uintptr_t)h >= HEAP_ADDR);
    assert((uintptr_t)h + HDR_SIZE <= HEAP_ADDR + HEAP_SIZE);
    assert(((uintptr_t)p & (ALIGNMENT - 1)) == 0);
    assert(h->inuse == 1);

    h->inuse = 0;
    set_footer(h);

    blk_t *n = blk_after(h);
    if ((uintptr_t)n + HDR_SIZE <= (uintptr_t)heap_hi() && n->inuse == 0) {
        free_unlink(n);
        h->size += HDR_SIZE + n->size + FTR_SIZE;
        set_footer(h);
    }

    if ((uintptr_t)h > (uintptr_t)heap_lo()) {
        blk_t *pf = (blk_t *)((u8 *)h - FTR_SIZE);
        if (pf->inuse == 0) {
            blk_t *prev = (blk_t *)((u8 *)h - FTR_SIZE - pf->size - HDR_SIZE);
            assert((uintptr_t)prev >= HEAP_ADDR);
            free_unlink(prev);
            prev->size += HDR_SIZE + h->size + FTR_SIZE;
            set_footer(prev);
            h = prev;
        }
    }

    free_insert(h);
}

void *calloc(u64 count, u64 size) {
    u64 total = count * size;
    if (count && total / count != size) { errno = ENOMEM; return NULL; }

    void *p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}

void *realloc(void *p, u64 size) {
    if (!p) return malloc(size);
    if (size == 0) { free(p); return NULL; }

    blk_t *h = blk_hdr(p);
    assert(h->inuse == 1);

    u64 need = (size + ALIGNMENT - 1) & ~(ALIGNMENT - 1);
    if (need < MIN_PAYLOAD) need = MIN_PAYLOAD;

    if (h->size >= need) { blk_split(h, need); return p; }

    void *q = malloc(size);
    if (!q) return NULL;
    memcpy(q, p, h->size);
    free(p);
    return q;
}

void heap_stats(u64 *total, u64 *free_bytes, u64 *largest) {
    if (!heap_ready) heap_init();

    u64 f = 0, l = 0;
    for (blk_t *h = free_list; h; h = link_next(h)) {
        f += h->size;
        if (h->size > l) l = h->size;
    }

    if (total)      *total = HEAP_SIZE - HDR_SIZE - FTR_SIZE;
    if (free_bytes) *free_bytes = f;
    if (largest)    *largest = l;
}

static int digit_value(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return -1;
}

static int is_space(int c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

static u64 str_to_u(const char *s, char **end, int base, int *neg, int *ovf) {
    const char *p = s;
    int any = 0;

    *neg = 0;
    *ovf = 0;

    while (is_space((unsigned char)*p)) p++;
    if (*p == '+' || *p == '-') { *neg = (*p == '-'); p++; }

    if (base == 0) {
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X') &&
            digit_value((unsigned char)p[2]) >= 0 &&
            digit_value((unsigned char)p[2]) < 16) {
            base = 16;
            p += 2;
        } else if (p[0] == '0') {
            base = 8;
        } else {
            base = 10;
        }
    } else if (base == 16 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') &&
               digit_value((unsigned char)p[2]) >= 0 &&
               digit_value((unsigned char)p[2]) < 16) {
        p += 2;
    }

    if (base < 2 || base > 36) {
        errno = EINVAL;
        if (end) *end = (char *)s;
        *neg = 0;
        return 0;
    }

    u64 acc = 0;
    for (;;) {
        int d = digit_value((unsigned char)*p);
        if (d < 0 || d >= base) break;
        if (acc > (0xFFFFFFFFFFFFFFFFULL - (u64)d) / (u64)base) *ovf = 1;
        acc = acc * (u64)base + (u64)d;
        any = 1;
        p++;
    }

    if (end) *end = (char *)(any ? p : s);
    if (!any) *neg = 0;
    return acc;
}

long strtol(const char *s, char **end, int base) {
    int neg = 0, ovf = 0;
    u64 v = str_to_u(s, end, base, &neg, &ovf);

    if (ovf) {
        errno = ERANGE;
        return neg ? (-0x7FFFFFFFFFFFFFFFLL - 1) : 0x7FFFFFFFFFFFFFFFLL;
    }
    if (neg) {
        if (v > 0x8000000000000000ULL) { errno = ERANGE; return -0x7FFFFFFFFFFFFFFFLL - 1; }
        return -(long)v;
    }
    if (v > 0x7FFFFFFFFFFFFFFFULL) { errno = ERANGE; return 0x7FFFFFFFFFFFFFFFLL; }
    return (long)v;
}

unsigned long strtoul(const char *s, char **end, int base) {
    int neg = 0, ovf = 0;
    u64 v = str_to_u(s, end, base, &neg, &ovf);

    if (ovf) { errno = ERANGE; return 0xFFFFFFFFFFFFFFFFULL; }
    if (neg) v = 0ULL - v;
    return (unsigned long)v;
}

int atoi(const char *s) { return (int)strtol(s, 0, 10); }

int abs(int v) { return v < 0 ? -v : v; }

static u64 rand_state = 0x9E3779B97F4A7C15ULL;

void srand(u32 seed) {
    rand_state = (u64)seed * 6364136223846793005ULL + 1442695040888963407ULL;
    if (!rand_state) rand_state = 1;
}

int rand(void) {
    rand_state = rand_state * 6364136223846793005ULL + 1442695040888963407ULL;
    return (int)((rand_state >> 33) & 0x7FFFFFFF);
}
