#include "setjmp.h"

int setjmp(jmp_buf env) {
    int r;
    __asm__ volatile(
        "mov %%rsp, (%%rdi)\n\t"
        "mov %%rbp,  8(%%rdi)\n\t"
        "mov %%rbx, 16(%%rdi)\n\t"
        "mov %%r12, 24(%%rdi)\n\t"
        "mov %%r13, 32(%%rdi)\n\t"
        "mov %%r14, 40(%%rdi)\n\t"
        "mov %%r15, 48(%%rdi)\n\t"
        "lea 1f(%%rip), %%rax\n\t"
        "mov %%rax, 56(%%rdi)\n\t"
        "xor %%eax, %%eax\n\t"
        "jmp 2f\n\t"
        "1: mov $1, %%eax\n\t"
        "2:\n\t"
        : "=a"(r) : "D"(env) : "memory"
    );
    return r;
}

void longjmp(jmp_buf env, int val) {
    __asm__ volatile(
        "mov (%%rdi), %%rsp\n\t"
        "mov  8(%%rdi), %%rbp\n\t"
        "mov 16(%%rdi), %%rbx\n\t"
        "mov 24(%%rdi), %%r12\n\t"
        "mov 32(%%rdi), %%r13\n\t"
        "mov 40(%%rdi), %%r14\n\t"
        "mov 48(%%rdi), %%r15\n\t"
        "mov %%esi, %%eax\n\t"
        "test %%eax, %%eax\n\t"
        "jnz 1f\n\t"
        "mov $1, %%eax\n\t"
        "1: jmp *56(%%rdi)\n\t"
        :: "D"(env), "S"(val) : "memory"
    );
    __builtin_unreachable();
}
