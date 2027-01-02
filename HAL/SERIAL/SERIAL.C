#include "SERIAL.H"
#include "IO.H"
#include "IDT.H"
#include "PIC.H"

#define COM1 0x3F8
static int mirror = 0;
static int mirroring = 0;

#define RX_MAX 256
static u8 rx_buf[RX_MAX];
static volatile u32 rx_head, rx_tail;
static int irq_on;


extern void console_putc(char c);
extern void console_log_char(char c);

void serial_init(void) {
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x80);
    outb(COM1 + 0, 0x03);
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);
    outb(COM1 + 2, 0xC7);
    outb(COM1 + 4, 0x0B);
}

void serial_mirror_to_console(int enable) { mirror = enable; }

static int tx_ready(void) { return inb(COM1 + 5) & 0x20; }

/* A machine whose COM1 is absent or stuck must not stop the boot: the
 * wait is bounded, and a port that never reports ready is latched as
 * dead so the log drops characters instead of hanging in the kernel's
 * first line, long before the timer starts moving the boot bar. */
static int uart_dead;

static void wait_tx(void) {
    if (uart_dead) return;
    for (u32 i = 0; i < 20000000; i++)
        if (tx_ready()) return;
    uart_dead = 1;
}

void serial_putc_raw(char c) {
    wait_tx();
    if (!uart_dead) outb(COM1, (u8)c);
}

int serial_in_mirror(void) { return mirroring; }

void serial_putc(char c) {
    serial_putc_raw(c);
    if (mirror) {
        mirroring = 1;
        console_putc(c);            /* the log is taken there, once */
        mirroring = 0;
    } else {
        console_log_char(c);        /* not mirrored: capture here   */
    }
}

void serial_puts(const char *s) {
    while (*s) serial_putc(*s++);
}

void serial_hex(u64 v, int digits) {
    static const char H[] = "0123456789ABCDEF";
    char buf[17];
    if (digits > 16) digits = 16;
    for (int i = 0; i < digits; i++)
        buf[digits - 1 - i] = H[(v >> (i * 4)) & 0xF];
    buf[digits] = 0;
    serial_puts(buf);
}

void serial_dec(u64 v) {
    char buf[21];
    int i = 20; buf[i] = 0;
    if (v == 0) { serial_putc('0'); return; }
    while (v && i > 0) { buf[--i] = '0' + (v % 10); v /= 10; }
    serial_puts(&buf[i]);
}

static void drain_rx(void) {
    while (inb(COM1 + 5) & 0x01) {
        u8 c = (u8)inb(COM1);
        u32 next = (rx_head + 1u) % RX_MAX;
        if (next != rx_tail) { rx_buf[rx_head] = c; rx_head = next; }
    }
}

static void serial_isr(INT_FRAME *frame) {
    (void)frame;
    drain_rx();
}

void serial_pump(void) {
    u64 flags;
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    drain_rx();
    __asm__ volatile("pushq %0; popfq" : : "r"(flags) : "memory");
}

void serial_enable_irq(void) {
    irq_register(4, serial_isr);
    pic_unmask(4);
    outb(COM1 + 1, 0x01);
    irq_on = 1;
}

int serial_try_getc(int *out) {
    u64 flags;
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    if (rx_head != rx_tail) {
        *out = rx_buf[rx_tail];
        rx_tail = (rx_tail + 1u) % RX_MAX;
        __asm__ volatile("pushq %0; popfq" : : "r"(flags) : "memory");
        return 1;
    }
    if (!(inb(COM1 + 5) & 0x01)) {
        __asm__ volatile("pushq %0; popfq" : : "r"(flags) : "memory");
        return 0;
    }
    *out = inb(COM1);
    __asm__ volatile("pushq %0; popfq" : : "r"(flags) : "memory");
    return 1;
}

int serial_poll(void) {
    int c;
    if (!serial_try_getc(&c)) return 0;
    if (c == '\r') c = '\n';
    if (c == 0x7F) c = '\b';
    return c;
}
