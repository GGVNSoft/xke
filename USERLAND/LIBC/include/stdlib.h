#pragma once
#include "types.h"

void *malloc(size_t n);
void free(void *p);
void *realloc(void *p, size_t n);
void *calloc(size_t n, size_t sz);

void exit(int code) __attribute__((noreturn));
void abort(void) __attribute__((noreturn));

int atoi(const char *s);
long strtol(const char *s, char **end, int base);
unsigned long strtoul(const char *s, char **end, int base);
double strtod(const char *s, char **end);
long double strtold(const char *s, char **end);
unsigned long long strtoull(const char *s, char **end, int base);
char *realpath(const char *path, char *resolved);


char *getenv(const char *name);

void qsort(void *base, size_t n, size_t sz, int (*cmp)(const void *, const void *));
int rand(void);
void srand(unsigned int seed);
#define RAND_MAX 0x7FFFFFFF
