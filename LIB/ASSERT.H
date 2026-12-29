#pragma once
#include "TYPES.H"

__noreturn void assert_fail(const char *expr, const char *file, int line);

#define assert(x) \
    ((x) ? (void)0 : assert_fail(#x, __FILE__, __LINE__))
