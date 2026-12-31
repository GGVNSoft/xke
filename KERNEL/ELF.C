#include "ELF.H"
#include "FAT32.H"
#include "STRING.H"
#include "STDLIB.H"

#define ELFCLASS64   2
#define ELFDATA2LSB  1
#define EM_X86_64    0x3E
#define ET_EXEC      2
#define ET_DYN       3
#define PT_LOAD      1

typedef struct {
    u8  ident[16];
    u16 type;
    u16 machine;
    u32 version;
    u64 entry;
    u64 phoff;
    u64 shoff;
    u32 flags;
    u16 ehsize;
    u16 phentsize;
    u16 phnum;
    u16 shentsize;
    u16 shnum;
    u16 shstrndx;
} __packed Elf64_Ehdr;

typedef struct {
    u32 type;
    u32 flags;
    u64 offset;
    u64 vaddr;
    u64 paddr;
    u64 filesz;
    u64 memsz;
    u64 align;
} __packed Elf64_Phdr;

#define KERNEL_FLOOR 0x100000ull
#define KERNEL_TOP   0x10000ull
#define LOAD_MIN     0x400000ull

/* ELF userspace stack — fixed address, out of .bss.
 * Sits between XDRV image area (~0x144000) and HID ring (0x200000). */
#define ELF_STACK_ADDR 0x180000ULL
#define ELF_STACK_SIZE 0x40000ULL

/* Context restored by elf_syscall_exit */
u64 elf_saved_rsp;
u64 elf_saved_rip;
int elf_exit_code;

static int read_at(const char *path, u64 off, void *buf, u32 len) {
    u32 got = 0;
    if (fat32_read_file_at(path, (u32)off, (u8 *)buf, len, &got) != 0) return -1;
    if (got != len) return -1;
    return 0;
}

extern void reset_fd_table(void);
extern void reset_mmap_arena(void);
extern void gdt_set_rsp0(u64 rsp);   /* TSS rsp0, armed before ring3 entry */

void elf_syscall_exit(int code) {
    elf_exit_code = code;
    __asm__ volatile(
        "mov elf_saved_rsp(%%rip), %%rax\n\t"
        "mov elf_saved_rip(%%rip), %%rcx\n\t"
        "mov %%rax, %%rsp\n\t"
        "jmp *%%rcx\n\t"
        :: : "rax", "rcx", "memory"
    );
    __builtin_unreachable();
}

static int elf_launch(u64 entry, u64 *user_rsp) {
    /* Ring3, permanently: the iretq frame switches CPL to 3 with the
     * user selectors, and the TSS gets this kernel stack as rsp0 so
     * every trap the program makes (int 0x80, faults, IRQs) arrives
     * on ring0 below the launch frame instead of on the user stack. */
    u64 ktop;
    __asm__ volatile("mov %%rsp, %0" : "=r"(ktop));
    gdt_set_rsp0(ktop);
    __asm__ volatile(
        "mov %0, elf_saved_rsp(%%rip)\n\t"
        "lea 1f(%%rip), %%rax\n\t"
        "mov %%rax, elf_saved_rip(%%rip)\n\t"
        "pushq $0x2B\n\t"          /* user SS, RPL 3            */
        "pushq %1\n\t"             /* user RSP (argc/argv there)*/
        "pushq $0x202\n\t"         /* RFLAGS: interrupts on     */
        "pushq $0x23\n\t"          /* user CS, RPL 3            */
        "pushq %2\n\t"             /* entry point               */
        "iretq\n\t"
        "1:\n\t"
        :: "r"(ktop), "r"(user_rsp), "r"(entry)
        : "rax", "memory"
    );
    return 1;
}

int elf_load_and_run_args(const char *path, int argc, char **argv) {
    Elf64_Ehdr eh;
    if (read_at(path, 0, &eh, sizeof(eh)) != 0) return -1;

    if (eh.ident[0] != 0x7F || eh.ident[1] != 'E' ||
        eh.ident[2] != 'L'  || eh.ident[3] != 'F') return -2;
    if (eh.ident[4] != ELFCLASS64) return -3;
    if (eh.ident[5] != ELFDATA2LSB) return -4;
    if (eh.machine != EM_X86_64) return -5;
    if (eh.type != ET_EXEC && eh.type != ET_DYN) return -6;
    if (eh.phnum == 0) return -7;
    if (eh.phentsize < sizeof(Elf64_Phdr)) return -8;

    for (u16 i = 0; i < eh.phnum; i++) {
        Elf64_Phdr ph;
        u64 off = eh.phoff + (u64)i * eh.phentsize;
        if (read_at(path, off, &ph, sizeof(ph)) != 0) return -9;
        if (ph.type != PT_LOAD) continue;
        if (ph.memsz < ph.filesz) return -10;

        u64 dst = ph.vaddr;
        if (eh.type == ET_DYN) dst += LOAD_MIN;

        if (dst < KERNEL_TOP) return -11;
        if (dst + ph.memsz < dst) return -12;
        if (dst < KERNEL_TOP || (dst + ph.memsz > KERNEL_FLOOR && dst < KERNEL_FLOOR)) return -13;
        if (dst < HEAP_ADDR + HEAP_SIZE && dst + ph.memsz > HEAP_ADDR) return -15;

        {   /* kernel .bss now lives above 1 MB: keep programs off it */
            extern char __bss_start[], __bss_end[];
            if (dst < (u64)__bss_end && dst + ph.memsz > (u64)__bss_start) return -16;
        }

        u8 *p = (u8 *)(u64)dst;
        if (ph.filesz > 0) {
            if (read_at(path, ph.offset, p, (u32)ph.filesz) != 0) return -14;
        }
        for (u64 b = ph.filesz; b < ph.memsz; b++) p[b] = 0;
    }

    u64 base = (eh.type == ET_DYN) ? LOAD_MIN : 0;
    u64 entry_addr = base + eh.entry;

    /* Linux ABI stack: argc, argv[0..argc-1], NULL, envp-NULL */
    u64 *sp = (u64 *)(uintptr_t)(ELF_STACK_ADDR + ELF_STACK_SIZE);
    sp = (u64 *)((u64)sp & ~0xFULL);
    *--sp = 0;
    for (int i = argc - 1; i >= 0; i--)
        *--sp = (u64)(u64)argv[i];
    *--sp = (u64)argc;

    reset_fd_table();   /* clear leaked fds from previous programs */
    reset_mmap_arena(); /* reset brk/mmap arena for new userspace program */
    elf_launch(entry_addr, sp);
    return elf_exit_code;
}

int elf_load_and_run(const char *path) {
    char *a[1] = { (char *)path };
    return elf_load_and_run_args(path, 1, a);
}
