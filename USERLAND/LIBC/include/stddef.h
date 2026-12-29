#ifndef _STDDEF_H
#define _STDDEF_H

typedef unsigned long size_t;
typedef long ptrdiff_t;
typedef unsigned int wchar_t;

#ifndef NULL
#define NULL ((void *)0)
#endif

#define offsetof(type, field) __builtin_offsetof(type, field)

#endif
