#include "ASSERT.H"
#include "PRINTF.H"
#include "IO.H"

__noreturn void assert_fail(const char *expr, const char *file, int line) {
    kprintf("assert failed: %s\n  at %s:%d\n  system halted\n",
            expr, file, line);
    for (;;) hlt();
}
