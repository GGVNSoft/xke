#include "NET.H"
#include "PCI.H"
#include "STRING.H"
#include "PRINTF.H"

#define RTL_VENDOR 0x10EC
#define RTL_DEVICE 0x8139

#define REG_MAC       0x00
#define REG_TXSTATUS0 0x10
#define REG_TXADDR0   0x20
#define REG_RXBUF     0x30
#define REG_CMD       0x37
#define REG_RXBUF_PTR 0x38
#define REG_INTRMASK  0x3C
#define REG_INTRSTAT  0x3E
#define REG_TXCONFIG  0x40
#define REG_RXCONFIG  0x44
#define REG_CFG9346   0x50
#define REG_CONFIG1   0x52

#define CMD_RX_BUF_EMPTY 0x01
#define CMD_TX_ENABLE    0x04
#define CMD_RX_ENABLE    0x08
#define CMD_RESET        0x10

#define RX_BUFFER_SIZE 8192
#define RX_BUFFER_PAD  (16 + 1500)
#define RX_RING_SIZE   (RX_BUFFER_SIZE + RX_BUFFER_PAD)
#define TX_BUFFER_SIZE 1536
#define TX_SLOTS 4

static u8 rx_buffer[RX_RING_SIZE] __attribute__((aligned(16)));
static u8 tx_buffer[TX_SLOTS][TX_BUFFER_SIZE] __attribute__((aligned(16)));
static u32 io_base;
static u32 rx_offset;
static u32 tx_slot;
static net_device_t rtl8139_dev;

static u8 inb(u16 port) { u8 value; __asm__ volatile("inb %1,%0":"=a"(value):"Nd"(port)); return value; }
static void outb(u16 port, u8 value) { __asm__ volatile("outb %0,%1"::"a"(value),"Nd"(port)); }
static void outw(u16 port, u16 value) { __asm__ volatile("outw %0,%1"::"a"(value),"Nd"(port)); }
static void outl(u16 port, u32 value) { __asm__ volatile("outl %0,%1"::"a"(value),"Nd"(port)); }

int rtl8139_send(const u8 *data, u32 len) {
    if (!data || len == 0 || len > TX_BUFFER_SIZE) return -1;
    u32 slot = tx_slot;
    memset(tx_buffer[slot], 0, TX_BUFFER_SIZE);
    memcpy(tx_buffer[slot], data, len);
    if (len < 60) len = 60;

    u16 port = (u16)(io_base + REG_TXSTATUS0 + slot * 4);
    outl((u16)(io_base + REG_TXADDR0 + slot * 4), (u32)(uintptr_t)tx_buffer[slot]);
    outl(port, len & 0x1FFFu);

    tx_slot = (tx_slot + 1) % TX_SLOTS;
    (void)port;
    return 0;
}

int rtl8139_recv(u8 *buf, u32 maxlen) {
    if (!buf) return -1;
    if (inb((u16)(io_base + REG_CMD)) & CMD_RX_BUF_EMPTY) return 0;

    u8 *packet = rx_buffer + rx_offset;
    u16 status = (u16)(packet[0] | ((u16)packet[1] << 8));
    u16 length = (u16)(packet[2] | ((u16)packet[3] << 8));
    if (!(status & 0x01) || length < 14 || length > 1600) {
        outw((u16)(io_base + REG_RXBUF_PTR), (u16)rx_offset);
        return 0;
    }

    u32 payload_len = length;
    if (payload_len > 4) payload_len -= 4;
    u32 copy_len = payload_len;
    if (copy_len > maxlen) copy_len = maxlen;
    memcpy(buf, packet + 4, copy_len);

    u32 advance = ((u32)length + 4 + 3) & ~3u;
    rx_offset = (rx_offset + advance) % RX_BUFFER_SIZE;
    outw((u16)(io_base + REG_RXBUF_PTR), (u16)(rx_offset - 16));
    return (int)copy_len;
}

int rtl8139_init(void) {
    pci_device_t *d = pci_find_device(RTL_VENDOR, RTL_DEVICE);
    if (!d) return -1;

    pci_enable_memory_space(d);
    pci_enable_bus_master(d);

    u32 bar0 = d->bar[0];
    if (!(bar0 & 1u)) { kprintf("[rtl8139] no I/O BAR\n"); return -1; }
    io_base = bar0 & ~3u;
    if (io_base == 0 || io_base > 0xFFFFu - 0x100u) return -1;

    kprintf("[rtl8139] found io=0x%x\n", io_base);

    outb((u16)(io_base + REG_CFG9346), 0xC0);
    outb((u16)(io_base + REG_CMD), CMD_RESET);
    for (volatile int i = 0; i < 100000; i++) if (!(inb((u16)(io_base + REG_CMD)) & CMD_RESET)) break;
    outb((u16)(io_base + REG_CONFIG1), 0x00);

    memset(rx_buffer, 0, sizeof(rx_buffer));
    memset(tx_buffer, 0, sizeof(tx_buffer));
    rx_offset = 0;
    tx_slot = 0;

    outl((u16)(io_base + REG_RXBUF), (u32)(uintptr_t)rx_buffer);
    outl((u16)(io_base + REG_RXCONFIG), 0x0F);
    outl((u16)(io_base + REG_TXCONFIG), 0x03000700u);
    outw((u16)(io_base + REG_RXBUF_PTR), 0xFFF0u);
    outw((u16)(io_base + REG_INTRMASK), 0);
    outw((u16)(io_base + REG_INTRSTAT), 0xFFFFu);
    outb((u16)(io_base + REG_CMD), CMD_RX_ENABLE | CMD_TX_ENABLE);
    outb((u16)(io_base + REG_CFG9346), 0x00);

    memset(&rtl8139_dev, 0, sizeof(rtl8139_dev));
    rtl8139_dev.name[0]='e'; rtl8139_dev.name[1]='t'; rtl8139_dev.name[2]='h'; rtl8139_dev.name[3]='1';
    for (int i = 0; i < 6; i++) rtl8139_dev.mac[i] = inb((u16)(io_base + REG_MAC + i));
    rtl8139_dev.present = 1;
    rtl8139_dev.send = rtl8139_send;
    rtl8139_dev.recv = rtl8139_recv;
    net_register(&rtl8139_dev);

    kprintf("[rtl8139] MAC %x:%x:%x:%x:%x:%x\n",
            rtl8139_dev.mac[0], rtl8139_dev.mac[1], rtl8139_dev.mac[2],
            rtl8139_dev.mac[3], rtl8139_dev.mac[4], rtl8139_dev.mac[5]);
    return 0;
}
