#pragma once
#include "TYPES.H"

#define RAND_MAX 0x7FFFFFFF

#define HEAP_ADDR 0x300000ULL
#define HEAP_SIZE (512ULL * 1024ULL)

void *malloc(u64 size);
void  free(void *ptr);
void *calloc(u64 count, u64 size);
void *realloc(void *ptr, u64 size);
void  heap_stats(u64 *total, u64 *free_bytes, u64 *largest);

int   abs(int v);
int   atoi(const char *s);
long  strtol(const char *s, char **end, int base);
unsigned long strtoul(const char *s, char **end, int base);

void  srand(u32 seed);
int   rand(void);
