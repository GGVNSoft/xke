#pragma once
#include "types.h"

static inline long _syscall0(long nr) {
    long r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(nr) : "memory"); return r;
}
static inline long _syscall1(long nr, long a1) {
    long r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(nr), "D"(a1) : "memory"); return r;
}
static inline long _syscall2(long nr, long a1, long a2) {
    long r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(nr), "D"(a1), "S"(a2) : "memory"); return r;
}
static inline long _syscall3(long nr, long a1, long a2, long a3) {
    long r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(nr), "D"(a1), "S"(a2), "d"(a3) : "memory"); return r;
}
