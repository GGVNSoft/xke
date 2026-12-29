#include "NET.H"
#include "PCI.H"
#include "STRING.H"
#include "PRINTF.H"
#include "PIT.H"

#define E1000_CTRL    0x0000
#define E1000_STATUS  0x0008
#define E1000_EERD    0x0014
#define E1000_ICR     0x00C0
#define E1000_IMS     0x00D0
#define E1000_IMC     0x00D8
#define E1000_RCTL    0x0100
#define E1000_TCTL    0x0400
#define E1000_TIPG    0x0410
#define E1000_RDBAL   0x2800
#define E1000_RDBAH   0x2804
#define E1000_RDLEN   0x2808
#define E1000_RDH     0x2810
#define E1000_RDT     0x2818
#define E1000_TDBAL   0x3800
#define E1000_TDBAH   0x3804
#define E1000_TDLEN   0x3808
#define E1000_TDH     0x3810
#define E1000_TDT     0x3818
#define E1000_RAL     0x5400
#define E1000_RAH     0x5404

#define E1000_CTRL_RST (1u << 26)
#define E1000_CTRL_SLU (1u << 6)
#define E1000_STATUS_LU (1u << 1)

/*8-entry rings: the driver polls constantly, so8 in flight is plenty
 * (12 KB each way) and it keeps the kernel image under the VGA aperture */
#define TX_RING_SIZE 8
#define RX_RING_SIZE 8
#define BUF_SIZE 1536

typedef struct __attribute__((packed)) {
    u64 buf_addr;
    u16 length;
    u8 cso;
    u8 cmd;
    u8 status;
    u8 css;
    u16 special;
} e1000_tx_desc_t;

typedef struct __attribute__((packed)) {
    u64 buf_addr;
    u16 length;
    u16 checksum;
    u8 status;
    u8 errors;
    u16 special;
} e1000_rx_desc_t;

static e1000_tx_desc_t tx_ring[TX_RING_SIZE] __attribute__((aligned(16)));
static e1000_rx_desc_t rx_ring[RX_RING_SIZE] __attribute__((aligned(16)));
static u8 tx_bufs[TX_RING_SIZE][BUF_SIZE] __attribute__((aligned(16)));
static u8 rx_bufs[RX_RING_SIZE][BUF_SIZE] __attribute__((aligned(16)));
static u32 tx_tail;
static u32 rx_tail;
static u64 mmio_base;
static net_device_t e1000_dev;

static inline u32 e1000_rd(u32 off) { return *(volatile u32 *)(uintptr_t)(mmio_base + off); }
static inline void e1000_wr(u32 off, u32 value) { *(volatile u32 *)(uintptr_t)(mmio_base + off) = value; }

static int e1000_read_eeprom_word(u8 addr, u16 *out) {
    e1000_wr(E1000_EERD, ((u32)addr << 8) | 1);
    for (int i = 0; i < 100000; i++) {
        u32 value = e1000_rd(E1000_EERD);
        if (value & (1u << 4)) { *out = (u16)(value >> 16); return 0; }
    }
    return -1;
}

static int e1000_read_mac(u8 mac[6]) {
    u32 ral = e1000_rd(E1000_RAL);
    u32 rah = e1000_rd(E1000_RAH);
    mac[0] = (u8)(ral & 0xFF); mac[1] = (u8)((ral >> 8) & 0xFF);
    mac[2] = (u8)((ral >> 16) & 0xFF); mac[3] = (u8)((ral >> 24) & 0xFF);
    mac[4] = (u8)(rah & 0xFF); mac[5] = (u8)((rah >> 8) & 0xFF);
    int nonzero = 0;
    for (int i = 0; i < 6; i++) if (mac[i]) nonzero = 1;
    if (nonzero) return 0;

    u16 w0, w1, w2;
    if (e1000_read_eeprom_word(0, &w0) != 0) return -1;
    if (e1000_read_eeprom_word(1, &w1) != 0) return -1;
    if (e1000_read_eeprom_word(2, &w2) != 0) return -1;
    mac[0] = (u8)(w0 & 0xFF); mac[1] = (u8)(w0 >> 8);
    mac[2] = (u8)(w1 & 0xFF); mac[3] = (u8)(w1 >> 8);
    mac[4] = (u8)(w2 & 0xFF); mac[5] = (u8)(w2 >> 8);
    return 0;
}

static void e1000_setup_tx(void) {
    memset(tx_ring, 0, sizeof(tx_ring));
    memset(tx_bufs, 0, sizeof(tx_bufs));
    for (int i = 0; i < TX_RING_SIZE; i++) {
        tx_ring[i].buf_addr = (u64)(uintptr_t)tx_bufs[i];
        tx_ring[i].status = 0x01;
    }
    e1000_wr(E1000_TDBAL, (u32)(uintptr_t)tx_ring);
    e1000_wr(E1000_TDBAH, (u32)((uintptr_t)tx_ring >> 32));
    e1000_wr(E1000_TDLEN, sizeof(tx_ring));
    e1000_wr(E1000_TDH, 0);
    e1000_wr(E1000_TDT, 0);
    e1000_wr(E1000_TIPG, 0x0060200A);
    e1000_wr(E1000_TCTL, (1u << 1) | (1u << 3) | (0x10u << 4) | (0x40u << 12));
    tx_tail = 0;
}

static void e1000_setup_rx(void) {
    memset(rx_ring, 0, sizeof(rx_ring));
    memset(rx_bufs, 0, sizeof(rx_bufs));
    for (int i = 0; i < RX_RING_SIZE; i++) rx_ring[i].buf_addr = (u64)(uintptr_t)rx_bufs[i];
    e1000_wr(E1000_RDBAL, (u32)(uintptr_t)rx_ring);
    e1000_wr(E1000_RDBAH, (u32)((uintptr_t)rx_ring >> 32));
    e1000_wr(E1000_RDLEN, sizeof(rx_ring));
    e1000_wr(E1000_RDH, 0);
    e1000_wr(E1000_RDT, RX_RING_SIZE - 1);
    e1000_wr(E1000_RCTL, (1u << 1) | (1u << 3) | (1u << 4) | (1u << 15));
    rx_tail = 0;
}

int e1000_send(const u8 *data, u32 len) {
    if (!data || len > BUF_SIZE) return -1;
    u32 idx = tx_tail;
    e1000_tx_desc_t *d = &tx_ring[idx];
    memcpy(tx_bufs[idx], data, len);
    d->length = (u16)len;
    d->cso = 0; d->css = 0; d->special = 0; d->status = 0;
    d->cmd = (1u << 0) | (1u << 1) | (1u << 3);   /* EOP | IFCS | RS */
    tx_tail = (tx_tail + 1) % TX_RING_SIZE;
    e1000_wr(E1000_TDT, tx_tail);
    return 0;
}

int e1000_recv(u8 *buf, u32 maxlen) {
    if (!buf) return -1;
    u32 idx = rx_tail;
    e1000_rx_desc_t *d = &rx_ring[idx];
    if (!(d->status & 0x01)) return 0;

    u32 len = d->length;
    if (len > maxlen) len = maxlen;
    memcpy(buf, rx_bufs[idx], len);
    d->status = 0;
    e1000_wr(E1000_RDT, idx);
    rx_tail = (rx_tail + 1) % RX_RING_SIZE;
    return (int)len;
}

int e1000_init(void) {
    pci_device_t *d = pci_find_device(0x8086, 0x100E);
    if (!d) d = pci_find_device(0x8086, 0x1004);
    if (!d) d = pci_find_device(0x8086, 0x10D3);
    if (!d) d = pci_find_device(0x8086, 0x1533);
    if (!d) d = pci_find_device(0x8086, 0x1539);
    if (!d) return -1;

    pci_enable_memory_space(d);
    pci_enable_bus_master(d);

    u64 bar0 = d->bar[0] & ~0xFu;
    if (((d->bar[0] >> 1) & 3u) == 2u) bar0 |= (u64)d->bar[1] << 32;
    if (bar0 == 0) return -1;
    mmio_base = bar0;
    kprintf("[e1000] found %x:%x mmio=0x%x\n", d->vendor_id, d->device_id, (u32)bar0);

    e1000_wr(E1000_IMC, 0xFFFFFFFFu);
    e1000_wr(E1000_CTRL, e1000_rd(E1000_CTRL) | E1000_CTRL_RST);
    pit_msleep(1);
    e1000_wr(E1000_CTRL, e1000_rd(E1000_CTRL) | E1000_CTRL_SLU);

    /* Link gate: a board may carry several controllers and the cable can
     * sit in any of them.  Registering a link-less one would waste the
     * single net_device slot, so hand the probe over to the next driver. */
    {
        int linked = 0;
        for (int t = 0; t < 2000; t++) {
            if (e1000_rd(E1000_STATUS) & E1000_STATUS_LU) { linked = 1; break; }
            pit_msleep(1);
        }
        if (!linked) {
            kprintf("[e1000] %x:%x has no link, skipping\n", d->vendor_id, d->device_id);
            e1000_wr(E1000_RCTL, 0);
            e1000_wr(E1000_TCTL, 0);
            return -1;
        }
    }

    u8 mac[6];
    if (e1000_read_mac(mac) != 0) memset(mac, 0, sizeof(mac));
    u32 ral = mac[0] | ((u32)mac[1] << 8) | ((u32)mac[2] << 16) | ((u32)mac[3] << 24);
    u32 rah = mac[4] | ((u32)mac[5] << 8);
    e1000_wr(E1000_RAL, ral);
    e1000_wr(E1000_RAH, rah | (1u << 31));

    kprintf("[e1000] MAC %x:%x:%x:%x:%x:%x\n",
            mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    e1000_setup_tx();
    e1000_setup_rx();
    e1000_wr(E1000_ICR, 0xFFFFFFFFu);
    e1000_wr(E1000_IMS, (1u << 0) | (1u << 7));

    memset(&e1000_dev, 0, sizeof(e1000_dev));
    e1000_dev.name[0]='e'; e1000_dev.name[1]='t'; e1000_dev.name[2]='h'; e1000_dev.name[3]='0';
    memcpy(e1000_dev.mac, mac, 6);
    e1000_dev.present = 1;
    e1000_dev.send = e1000_send;
    e1000_dev.recv = e1000_recv;
    net_register(&e1000_dev);
    return 0;
}
