#include "INBV.H"
#include "VIDEO.H"
#include "HTTP.H"
#include "TLS.H"
#include "TYPES.H"
#include "IDT.H"
#include "PIC.H"
#include "SERIAL.H"
#include "PRINTF.H"
#include "SYSCALL.H"
#include "GUI.H"
#include "ASSERT.H"
#include "STRING.H"
#include "FCNTL.H"
#include "UNISTD.H"
#include "ELF.H"
#include "VFS.H"
#include "CONSOLE.H"

extern int errno;

static IDT_ENTRY idt[256];
static IDTR      idtr;
static irq_handler_t irq_handlers[16] = {0};

extern void *isr_stub_table[];

static void isr_dispatch(INT_FRAME *f);
void syscall_dispatch(INT_FRAME *f);
void (*isr_handler_ptr)(INT_FRAME *) = isr_dispatch;

void irq_register(u8 irq, irq_handler_t h) {
    if (irq < 16) irq_handlers[irq] = h;
}

static void idt_set_gate(int n, u64 handler, u16 cs, u8 attr) {
    assert(n >= 0 && n < 256);
    idt[n].isr_low    = (u16)(handler & 0xFFFF);
    idt[n].kernel_cs  = cs;
    idt[n].ist        = 0;
    idt[n].attributes = attr;
    idt[n].isr_mid    = (u16)((handler >> 16) & 0xFFFF);
    idt[n].isr_high   = (u32)(handler >> 32);
    idt[n].reserved   = 0;
}

/* Ring3 support: the boot GDT only carries the kernel selectors.  This
 * table keeps them numbered as the boot loader set them (kernel CS 0x10,
 * DS 0x18), adds a code/data pair with DPL 3 for user mode (CS 0x23,
 * DS 0x2B) and a TSS whose rsp0 is the ring0 stack every trap from
 * ring3 lands on.  Without the TSS an int 0x80 from CPL 3 would push
 * its frame onto the user's stack. */
static u64 gdt[8] __attribute__((aligned(16)));
static IDTR gdtr;

/* 64-bit TSS (104 bytes): rsp0 plus the unused rsp/ist slots. */
static struct __attribute__((packed)) {
    u32 reserved0;
    u64 rsp0, rsp1, rsp2;
    u64 ist[7];
    u64 reserved1;
    u16 reserved2;
    u8  reserved3[8];
    u16 iomap_base;
} tss __attribute__((aligned(16)));

/* The launcher arms rsp0 with the kernel stack it is running on just
 * before the iretq into ring3, so traps build their frames below the
 * launch frame instead of over the live shell call chain. */
void gdt_set_rsp0(u64 rsp) { tss.rsp0 = rsp; }

static void gdt_init(void) {
    gdt[0] = 0;
    gdt[1] = 0;
    gdt[2] = 0x00AF9A000000FFFFULL; /* kernel CS 0x10: L=1 DPL=0 exec */
    gdt[3] = 0x00CF92000000FFFFULL; /* kernel DS 0x18: G=1 DPL=0 RW  */
    gdt[4] = 0x00AFFA000000FFFFULL; /* user   CS 0x23: L=1 DPL=3 exec */
    gdt[5] = 0x00CFF2000000FFFFULL; /* user   DS 0x2B: G=1 DPL=3 RW  */

    /* TSS descriptor at 0x30: type 0x9 (available 64-bit TSS), limit
     * sizeof(tss)-1 so the whole structure is addressable. */
    u64 base = (u64)&tss;
    u64 lim  = sizeof(tss) - 1;
    gdt[6] = (lim & 0xFFFF) | ((base & 0xFFFF) << 16)
           | ((base & 0xFF0000ULL) << 16)
           | (0x89ULL << 40)
           | (((lim >> 16) & 0xF) << 48)
           | ((base & 0xFF000000ULL) << 32);
    gdt[7] = base >> 32;

    tss.rsp0      = 0;
    tss.iomap_base = (u16)sizeof(tss);   /* past the limit: no IO bitmap */

    gdtr.limit = (u16)(sizeof(gdt) - 1);
    gdtr.base  = (u64)&gdt[0];

    __asm__ volatile(
        "lgdt %0\n\t"
        "pushq $0x10\n\t"
        "leaq 1f(%%rip), %%rax\n\t"
        "pushq %%rax\n\t"
        "lretq\n\t"
        "1:\n\t"
        "movw $0x18, %%ax\n\t"
        "movw %%ax, %%ds\n\t"
        "movw %%ax, %%es\n\t"
        "movw %%ax, %%ss\n\t"
        "movw %%ax, %%fs\n\t"
        "movw %%ax, %%gs\n\t"
        "movw $0x30, %%ax\n\t"
        "ltr %%ax\n\t"
        :: "m"(gdtr) : "rax", "memory");
}

void idt_init(void) {
    gdt_init();   /* user segments and TSS before the first ring3 entry */
    for (int i = 0; i < 256; i++) {
        idt[i].isr_low = idt[i].kernel_cs = idt[i].ist = 0;
        idt[i].attributes = idt[i].isr_mid = idt[i].isr_high = idt[i].reserved = 0;
    }
    for (int i = 0; i < 48; i++)
        idt_set_gate(i, (u64)isr_stub_table[i], 0x10, 0x8E);
    /* DPL 3: user mode reaches the syscall gate with int 0x80. */
    idt_set_gate(0x80, (u64)isr_stub_table[48], 0x10, 0xEF);

    idtr.base  = (u64)&idt[0];
    idtr.limit = (u16)(sizeof(idt) - 1);
    __asm__ volatile("lidt %0" :: "m"(idtr));
}

static const char *vec_name(u64 v) {
    switch (v) {
        case 0:  return "#DE divide error";
        case 1:  return "#DB debug";
        case 2:  return "NMI";
        case 3:  return "#BP breakpoint";
        case 4:  return "#OF overflow";
        case 5:  return "#BR bound";
        case 6:  return "#UD invalid opcode";
        case 7:  return "#NM no math coprocessor";
        case 8:  return "#DF double fault";
        case 10: return "#TS invalid TSS";
        case 11: return "#NP segment not present";
        case 12: return "#SS stack fault";
        case 13: return "#GP general protection";
        case 14: return "#PF page fault";
        case 16: return "#MF x87 FP";
        case 17: return "#AC alignment check";
        case 18: return "#MC machine check";
        case 19: return "#XM SIMD FP";
        case 20: return "#VE virtualisation";
        case 21: return "#CP control protection";
        default: return "(unknown)";
    }
}

/* Context the launcher saved for the run in progress: a ring3 fault
 * hands control back there instead of halting the machine. */
extern u64 elf_saved_rsp;
extern u64 elf_saved_rip;
extern int elf_exit_code;

static void isr_dispatch(INT_FRAME *f) {
    if (f->vector == 0x80) { syscall_dispatch(f); return; }
    if (f->vector >= 32 && f->vector < 48) {
        u8 irq = (u8)(f->vector - 32);
        if (irq_handlers[irq]) irq_handlers[irq](f);
        pic_eoi(irq);
        return;
    }

    /* A fault whose frame carries CPL 3 belongs to the userspace
     * program, not to the kernel: kill it and retarget the iretq at
     * the saved continuation, so the shell gets its prompt back with
     * a signal-like exit status. */
    if ((f->cs & 3u) == 3u) {
        kprintf("\nXeno: program fault: %s (vec %u) rip=0x%lx\n",
                vec_name(f->vector), (unsigned)f->vector, f->rip);
        elf_exit_code = -(128 + (int)f->vector);
        f->rip    = elf_saved_rip;
        f->rsp    = elf_saved_rsp;
        f->cs     = 0x10;
        f->ss     = 0x18;
        f->rflags = 0x202;
        return;
    }

    inbv_stop();                /* a crash must be visible */
    if ((f->cs & 3) == 0) {     /* kernel fault inside a GRFX window */
        video_redirect_off();
        video_set_hold(0);
    }
    kprintf("\n=== EXCEPTION ===\n");
    kprintf("vec      = 0x%02x  %s\n", (unsigned)f->vector, vec_name(f->vector));
    kprintf("err_code = 0x%04x\n", (unsigned)f->err_code);
    kprintf("rip      = 0x%016lx\n", f->rip);
    kprintf("cs       = 0x%04x\n", (unsigned)f->cs);
    kprintf("rflags   = 0x%016lx\n", f->rflags);
    kprintf("rax=0x%016lx  rbx=0x%016lx  rcx=0x%016lx\n", f->rax, f->rbx, f->rcx);
    kprintf("rdx=0x%016lx  rsi=0x%016lx  rdi=0x%016lx\n", f->rdx, f->rsi, f->rdi);
    kprintf("=================\n");
    kprintf("Xeno: halted\n");
    for (;;) __asm__ volatile("cli; hlt");
}

/* ELF userspace memory arena */
static u64 mmap_cur = 0x2000000ULL;

void reset_mmap_arena(void) { mmap_cur = 0x2000000ULL; }
static u64 mmap_end = 0xE000000ULL;
void syscall_set_mmap_end(u64 end) { mmap_end = end; }

extern void (*net_idle_hook)(void);
extern void console_pump(void);
extern int console_getc_timeout(u32 timeout_ms);

void syscall_dispatch(INT_FRAME *f) {
    u64 nr = f->rax;
    u64 a1 = f->rdi;
    u64 a2 = f->rsi;
    u64 a3 = f->rdx;

    switch (nr) {

    case SYS_READ: {
        int fd = (int)a1;
        long r;
        /* fd 0 is the console: programs launched with "run" type on the
         * local keyboard (or the serial line), everything else is a file */
        if (fd == 0) r = console_read((char *)a2, (int)a3);
        else r = read(fd, (void *)a2, (unsigned long)a3);
        f->rax = (u64)r;
    } break;

    case SYS_WRITE: {
        int fd = (int)a1;
        if (fd == 1 || fd == 2) {
            const char *s = (const char *)a2;
            u64 len = a3, i = 0;
            /* console_putc mirrors to serial and the ssh sink as well,
             * so stdout is visible on the screen, on the wire and in
             * the logsave buffer at once */
            while (i < len) { console_putc(s[i]); i++; }
            f->rax = i;
        } else {
            long r = write(fd, (const void *)a2, (unsigned long)a3);
            f->rax = (u64)r;
        }
    } break;

    case SYS_OPEN: {
        int r = open((const char *)a1, (int)a2, (int)a3);
        f->rax = (u64)(long)r;
    } break;

    case SYS_STAT: {
        /* Linux x86_64 struct stat = 144 bytes; st_mode @24, st_size @48 */
        VFS_DIRENT d;
        if (vfs_stat((const char *)a1, &d) == 0) {
            u8 *p = (u8 *)a2;
            for (int i = 0; i < 144; i++) p[i] = 0;
            *(u32 *)(p + 24) = d.is_dir ? 0040755u : 0100644u;
            *(u64 *)(p + 48) = (u64)d.size;
            *(u64 *)(p + 56) = 4096;
            f->rax = 0;
        } else {
            f->rax = (u64)-1;
        }
    } break;

    case SYS_FSTAT: {
        /* fstat(fd, buf) — заглушка: fake regular file, size 0 */
        u8 *p = (u8 *)a2;
        for (int i = 0; i < 144; i++) p[i] = 0;
        *(u32 *)(p + 24) = 0100644u;
        *(u64 *)(p + 56) = 4096;
        f->rax = 0;
    } break;

    case SYS_CLOSE: {
        f->rax = (u64)close((int)a1);
    } break;

    case SYS_LSEEK: {
        f->rax = (u64)lseek((int)a1, (long)a2, (int)a3);
    } break;

    case SYS_MMAP: {
        u64 len = (a2 + 0xFFFULL) & ~0xFFFULL;
        if (len == 0 || mmap_cur + len > mmap_end) {
            kprintf("[MMAP] FAIL cur=0x%x len=0x%x end=0x%x\n",
                    (unsigned)mmap_cur, (unsigned)len, (unsigned)mmap_end);
            f->rax = (u64)-1; break;
        }
        void *mp = (void *)mmap_cur;
        mmap_cur += len;
        memset(mp, 0, len);
        kprintf("[MMAP] -> 0x%x (cur now 0x%x)\n", (unsigned)(u64)mp, (unsigned)mmap_cur);
        f->rax = (u64)mp;
    } break;

    case SYS_MUNMAP:
        f->rax = 0;
        break;

    case SYS_GETTIMEOFDAY: {
        /* struct timeval { u64 tv_sec; u64 tv_usec; } */
        u64 *tv = (u64 *)a1;
        if (tv) { tv[0] = 0; tv[1] = 0; }
        f->rax = 0;
    } break;

    case SYS_BRK: {
        if (a1 == 0) { f->rax = mmap_cur; break; }
        if (a1 < 0x2000000ULL || a1 > mmap_end) {
            kprintf("[BRK] FAIL (out of range)\n");
            f->rax = (u64)-1; break;
        }
        u64 newtop = (a1 + 0xFFFULL) & ~0xFFFULL;
        if (newtop > mmap_cur)
            memset((void *)mmap_cur, 0, newtop - mmap_cur);
        mmap_cur = newtop;
        f->rax = mmap_cur;
    } break;

    case SYS_EXIT:
        elf_syscall_exit((int)a1);
        break;

    case SYS_XENO_PUTC:
        serial_putc((char)a1);
        f->rax = 1;
        break;

    case SYS_XENO_PUTS: {
        const char *s = (const char *)a1;
        u64 i = 0;
        if (s) while (s[i]) { serial_putc(s[i]); i++; }
        f->rax = i;
    } break;

    case SYS_XENO_GUI:
        f->rax = (u64)gui_syscall(a1, a2);
        break;

    case SYS_XENO_CON:
        f->rax = (u64)console_xeno((long)a1, (long)a2, (long)a3);
        break;

    case SYS_XENO_HTTP:
        net_idle_hook = console_pump;       /* do not lose keystrokes */
        tls_set_quiet(1);
        f->rax = (u64)(long)http_request((xeno_http_req_t *)a1);
        tls_set_quiet(0);
        net_idle_hook = 0;
        break;

    case SYS_XENO_KEY:
        f->rax = (u64)(long)console_getc_timeout((u32)a1);
        break;

    default:
        f->rax = (u64)-1;
        break;
    }
}
