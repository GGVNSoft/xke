#pragma once
#include "TYPES.H"

int elf_load_and_run(const char *path);
int elf_load_and_run_args(const char *path, int argc, char **argv);
void elf_syscall_exit(int code);
