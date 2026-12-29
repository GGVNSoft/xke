#include "assert.h"
#include "stdio.h"
#include "stdlib.h"

void __assert_fail(const char *expr, const char *file, int line) {
    fprintf(stderr, "assert: %s at %s:%d\n", expr, file, line);
    abort();
}
