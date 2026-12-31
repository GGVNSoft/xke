#pragma once
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef signed char s8;
typedef signed short s16;
typedef signed int s32;
typedef signed long long s64;

typedef u64 size_t;
typedef s64 ssize_t;
typedef s64 off_t;
typedef int pid_t;
typedef unsigned int mode_t;
typedef unsigned long uintptr_t;
typedef long intptr_t;

#ifndef NULL
#define NULL ((void *)0)
#endif
