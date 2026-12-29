/* Sample ELF64: Linux x64 syscall ABI (write(fd, buf, len), exit(code)) */
static long sys_write(int fd, const void *buf, unsigned long len) {
    long r;
    __asm__ volatile("int $0x80"
        : "=a"(r)
        : "a"(1), "D"(fd), "S"(buf), "d"(len)
        : "memory");
    return r;
}

void _start(void) {
    static const char msg[] = "hello from ELF!\n";
    sys_write(1, msg, sizeof(msg) - 1);
    __asm__ volatile("int $0x80" :: "a"(0x3C), "D"(0));
    __builtin_unreachable();
}
