/* JIT is disabled (tccrun.c not compiled). Stubs satisfy the linker. */
#include "tcc.h"

ST_FUNC int tcc_run(TCCState *s1, int argc, char **argv) {
    (void)s1; (void)argc; (void)argv;
    fprintf(stderr, "tcc: -run (JIT) not supported on Xeno\n");
    return -1;
}

ST_FUNC void tcc_run_free(TCCState *s1) {
    (void)s1;
}
