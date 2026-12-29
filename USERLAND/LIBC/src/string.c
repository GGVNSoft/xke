#include "string.h"
#include "stdlib.h"

void *memset(void *d, int c, size_t n) {
    unsigned char *p = d; unsigned char v = (unsigned char)c;
    while (n--) *p++ = v;
    return d;
}
void *memcpy(void *d, const void *s, size_t n) {
    unsigned char *dp = d; const unsigned char *sp = s;
    while (n--) *dp++ = *sp++;
    return d;
}
void *memmove(void *d, const void *s, size_t n) {
    unsigned char *dp = d; const unsigned char *sp = s;
    if (dp < sp) { while (n--) *dp++ = *sp++; }
    else { dp += n; sp += n; while (n--) *--dp = *--sp; }
    return d;
}
int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *pa = a, *pb = b;
    while (n--) { if (*pa != *pb) return (int)*pa - (int)*pb; pa++; pb++; }
    return 0;
}
size_t strlen(const char *s) {
    size_t n = 0; while (*s++) n++; return n;
}
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *(const unsigned char *)a - *(const unsigned char *)b;
}
int strncmp(const char *a, const char *b, size_t n) {
    while (n-- && *a && *a == *b) { a++; b++; }
    if (n == (size_t)-1) return 0;
    return *(const unsigned char *)a - *(const unsigned char *)b;
}
char *strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) {} return r; }
char *strncpy(char *d, const char *s, size_t n) {
    char *r = d;
    while (n && (*d = *s)) { d++; s++; n--; }
    while (n--) *d++ = 0;
    return r;
}
char *strcat(char *d, const char *s) {
    char *r = d; while (*d) d++; while ((*d++ = *s++)) {} return r;
}
char *strchr(const char *s, int c) {
    while (*s) { if (*s == (char)c) return (char *)s; s++; }
    return (c == 0) ? (char *)s : NULL;
}
char *strrchr(const char *s, int c) {
    const char *last = NULL;
    while (*s) { if (*s == (char)c) last = s; s++; }
    if (c == 0) return (char *)s;
    return (char *)last;
}
char *strstr(const char *h, const char *n) {
    if (!*n) return (char *)h;
    size_t nl = strlen(n);
    while (*h) {
        if (*h == *n && strncmp(h, n, nl) == 0) return (char *)h;
        h++;
    }
    return NULL;
}
char *strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *r = malloc(n);
    if (r) memcpy(r, s, n);
    return r;
}
char *strerror(int err) {
    switch (err) {
        case 1:  return "Operation not permitted";
        case 2:  return "No such file or directory";
        case 5:  return "I/O error";
        case 9:  return "Bad file descriptor";
        case 12: return "Out of memory";
        case 13: return "Permission denied";
        case 22: return "Invalid argument";
        default: return "Unknown error";
    }
}
