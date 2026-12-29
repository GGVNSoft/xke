#include "NET.H"
#include "PCI.H"
#include "STRING.H"
#include "PRINTF.H"
#include "PIT.H"

/* RTL8125 (8125A/B) and RTL8126 driver ported from Linux r8169.
 * Everything runs in polling mode: the interrupt mask stays at zero and
 * both checksums are computed in software, so TxConfig offload bits are
 * left clear.  Ring sizes are trimmed to fit into the .bss budget. */

#define R_MAC0            0x00
#define R_MAC4            0x04
#define R_MAR0            0x08
#define R_TXDESC_LO       0x20
#define R_TXDESC_HI       0x24
#define R_INT_CFG0        0x34
#define R_CHIPCMD         0x37
#define R_INTRMASK        0x38
#define R_INTRSTATUS      0x3C
#define R_TXCFG           0x40
#define R_RXCFG           0x44
#define R_CFG9346         0x50
#define R_CONFIG1         0x52
#define R_CONFIG2         0x53
#define R_CONFIG3         0x54
#define R_CONFIG5         0x56
#define R_EPHYAR          0x80
#define R_INT_CFG1        0x7A
#define R_TXPOLL          0x90
#define R_OCPDR           0xB0
#define R_GPHY_OCP        0xB8
#define R_MCU             0xD3
#define R_RXMAXSIZE       0xDA
#define R_CPLUSCMD        0xE0
#define R_INTRMITIGATE    0xE2
#define R_RXDESC_LO       0xE4
#define R_RXDESC_HI       0xE8
#define R_MISC            0xF0
#define R_MAC0_BKP        0x19E0
#define R_EEE_TXIDLE      0x6048

#define CmdReset          0x10
#define CmdRxEnb          0x08
#define CmdTxEnb          0x04
#define StopReq           0x80

#define Cfg9346_Unlock    0xC0
#define Cfg9346_Lock      0x00

#define NOW_IS_OOB        (1u << 7)
#define TX_EMPTY          (1u << 5)
#define RX_EMPTY          (1u << 4)
#define RXTX_EMPTY        (TX_EMPTY | RX_EMPTY)
#define LINK_LIST_RDY     (1u << 1)
#define RXDV_GATED_EN     (1u << 19)
#define Rdy_to_L23        (1u << 1)
#define ClkReqEn          (1u << 7)
#define ASPM_en           (1u << 0)
#define INT_CFG0_CLKREQEN (1u << 3)

#define DescOwn           (1u << 31)
#define RingEnd           (1u << 30)
#define FirstFrag         (1u << 29)
#define LastFrag          (1u << 28)

#define RxRWT             (1u << 22)
#define RxRES             (1u << 21)
#define RxRUNT            (1u << 20)
#define RxCRC             (1u << 19)

#define AcceptBroadcast   0x08
#define AcceptMulticast   0x04
#define AcceptMyPhys      0x02
#define AcceptAllPhys     0x01

#define TxDMAShift        8
#define TxInterFrameGapShift 24
#define TX_DMA_BURST      7
#define InterFrameGap     0x03

#define RX_FETCH_DFLT_8125 (8u << 27)
#define RX_DMA_BURST       (7u << 8)
#define RX_PAUSE_SLOT_ON   (1u << 11)

#define CPNormal_mode     (1u << 13)
#define CPRxVlan          (1u << 6)
#define CPRxChkSum        (1u << 5)
#define CPCMD_MASK        (CPNormal_mode | CPRxVlan | CPRxChkSum | 3u)

#define OCP_STD_PHY_BASE  0xA400u
#define OCPAR_FLAG        0x80000000u
#define EPHYAR_FLAG       0x80000000u

#define MII_BMCR          0x00
#define MII_BMSR          0x01
#define BMCR_ISOLATE      0x0400
#define BMCR_ANRESTART    0x0200
#define BMCR_ANENABLE     0x1000
#define BMCR_RESET        0x8000
#define BMSR_LINK         0x0004

#define TX_RING_SIZE      4
#define RX_RING_SIZE      16
#define BUF_SIZE          1536

#define MAC_VER_61        61
#define MAC_VER_63        63
#define MAC_VER_65        65
#define MAC_VER_66        66

typedef struct __attribute__((packed)) {
    u32 opts1;
    u32 opts2;
    u64 addr;
} rtl_desc_t;

typedef struct {
    u16 offset;
    u16 mask;
    u16 bits;
} ephy_info_t;

static rtl_desc_t tx_ring[TX_RING_SIZE] __attribute__((aligned(256)));
static rtl_desc_t rx_ring[RX_RING_SIZE] __attribute__((aligned(256)));
static u8 tx_bufs[TX_RING_SIZE][BUF_SIZE] __attribute__((aligned(16)));
static u8 rx_bufs[RX_RING_SIZE][BUF_SIZE] __attribute__((aligned(16)));
static u32 tx_tail;
static u32 rx_tail;
static u64 mmio_base;
static u32 mac_ver;
static u32 cp_cmd;
static u32 ocp_base;
static net_device_t rtl8125_dev;

static inline u32 rd32(u32 off) { return *(volatile u32 *)(uintptr_t)(mmio_base + off); }
static inline void wr32(u32 off, u32 val) { *(volatile u32 *)(uintptr_t)(mmio_base + off) = val; }
static inline u16 rd16(u32 off) { return *(volatile u16 *)(uintptr_t)(mmio_base + off); }
static inline void wr16(u32 off, u16 val) { *(volatile u16 *)(uintptr_t)(mmio_base + off) = val; }
static inline u8 rd8(u32 off) { return *(volatile u8 *)(uintptr_t)(mmio_base + off); }
static inline void wr8(u32 off, u8 val) { *(volatile u8 *)(uintptr_t)(mmio_base + off) = val; }

static int wait8_low(u32 off, u32 mask, int tries) {
    while (tries--) {
        if (!(rd8(off) & mask)) return 0;
        pit_msleep(1);
    }
    return -1;
}

static int wait8_high(u32 off, u32 mask, int tries) {
    while (tries--) {
        if (rd8(off) & mask) return 0;
        pit_msleep(1);
    }
    return -1;
}

static int wait32_low(u32 off, u32 mask, int tries) {
    while (tries--) {
        if (!(rd32(off) & mask)) return 0;
        pit_msleep(1);
    }
    return -1;
}

static int wait32_high(u32 off, u32 mask, int tries) {
    while (tries--) {
        if (rd32(off) & mask) return 0;
        pit_msleep(1);
    }
    return -1;
}

/* MAC OCP window (register OCPDR). */
static void mac_ocp_write(u32 reg, u32 data) {
    if (reg & 0xFFFF0001u) return;
    wr32(R_OCPDR, OCPAR_FLAG | (reg << 15) | data);
}

static u16 mac_ocp_read(u32 reg) {
    if (reg & 0xFFFF0001u) return 0;
    wr32(R_OCPDR, reg << 15);
    return (u16)(rd32(R_OCPDR) & 0xFFFFu);
}

static void mac_ocp_modify(u32 reg, u16 mask, u16 set) {
    u16 val = mac_ocp_read(reg);
    mac_ocp_write(reg, (u16)((val & ~mask) | set));
}

/* PHY OCP window (register GPHY_OCP). */
static void phy_ocp_write(u32 reg, u32 data) {
    if (reg & 0xFFFF0001u) return;
    wr32(R_GPHY_OCP, OCPAR_FLAG | (reg << 15) | data);
    wait32_low(R_GPHY_OCP, OCPAR_FLAG, 10);
}

static int phy_ocp_read(u32 reg) {
    if (reg & 0xFFFF0001u) return 0;
    wr32(R_GPHY_OCP, reg << 15);
    if (wait32_high(R_GPHY_OCP, OCPAR_FLAG, 10) != 0) return 0;
    return (int)(rd32(R_GPHY_OCP) & 0xFFFFu);
}

/* Embedded EPHY register file (register EPHYAR). */
static void ephy_write(int reg, int val) {
    wr32(R_EPHYAR, EPHYAR_FLAG | ((u32)val & 0xFFFFu) | (((u32)reg & 0x1Fu) << 16));
    wait32_low(R_EPHYAR, EPHYAR_FLAG, 10);
}

static u16 ephy_read(int reg) {
    wr32(R_EPHYAR, ((u32)reg & 0x1Fu) << 16);
    if (wait32_high(R_EPHYAR, EPHYAR_FLAG, 10) != 0) return 0xFFFF;
    return (u16)(rd32(R_EPHYAR) & 0xFFFFu);
}

/* Clause 22 style access on top of the PHY OCP window.  Register 0x1f is
 * the page selector, exactly as r8169 implements it. */
static void phy_write(int reg, int value) {
    if (reg == 0x1F) {
        ocp_base = value ? ((u32)value << 4) : OCP_STD_PHY_BASE;
        return;
    }
    if (ocp_base != OCP_STD_PHY_BASE) reg -= 0x10;
    phy_ocp_write(ocp_base + (u32)reg * 2, (u32)(value & 0xFFFF));
}

static int phy_read(int reg) {
    if (reg == 0x1F) return ocp_base == OCP_STD_PHY_BASE ? 0 : (int)(ocp_base >> 4);
    if (ocp_base != OCP_STD_PHY_BASE) reg -= 0x10;
    return phy_ocp_read(ocp_base + (u32)reg * 2);
}

/* Paged helpers.  Linux restores the previous page (always zero in the
 * sequences used here), so every helper returns to page 0. */
static void phy_write_paged(int page, int reg, u16 val) {
    phy_write(0x1F, page);
    phy_write(reg, val);
    phy_write(0x1F, 0x0000);
}

static u16 phy_read_paged(int page, int reg) {
    phy_write(0x1F, page);
    return (u16)phy_read(reg);
}

static void phy_modify_paged(int page, int reg, u16 mask, u16 set) {
    u16 val = phy_read_paged(page, reg);
    phy_write(reg, (u16)((val & ~mask) | set));
    phy_write(0x1F, 0x0000);
}

static void phy_modify(int reg, u16 mask, u16 set) {
    u16 val = (u16)phy_read(reg);
    phy_write(reg, (u16)((val & ~mask) | set));
}

/* r8168g_phy_param(): write parm to 0x13 and merge into 0x14 on page 0x0a43. */
static void r8168g_phy_param(u16 parm, u16 mask, u16 set) {
    u16 val;
    phy_write(0x1F, 0x0A43);
    phy_write(0x13, parm);
    val = (u16)phy_read(0x14);
    phy_write(0x14, (u16)((val & ~mask) | set));
    phy_write(0x1F, 0x0000);
}

static void ephy_init(const ephy_info_t *e, int len) {
    while (len-- > 0) {
        u16 w = (u16)((ephy_read(e->offset) & ~e->mask) | e->bits);
        ephy_write(e->offset, w);
        e++;
    }
}

static int wait_ll_share_fifo_ready(void) {
    return wait8_high(R_MCU, LINK_LIST_RDY, 50);
}

/* rtl_wait_txrx_fifo_empty() for the 8125 family. */
static int wait_txrx_fifo_empty(void) {
    int i;
    if (mac_ver == MAC_VER_61) {
        for (i = 0; i < 50; i++) {
            if ((rd8(R_MCU) & RXTX_EMPTY) == RXTX_EMPTY) return 0;
            pit_msleep(1);
        }
        return -1;
    }
    wr8(R_CHIPCMD, (u8)(rd8(R_CHIPCMD) | StopReq));
    for (i = 0; i < 50; i++) {
        if ((rd8(R_MCU) & RXTX_EMPTY) == RXTX_EMPTY) break;
        pit_msleep(1);
    }
    for (i = 0; i < 50; i++) {
        /* IntrMitigate has new functionality on RTL8125 */
        if ((rd16(R_INTRMITIGATE) & 0x0103u) == 0x0103u) return 0;
        pit_msleep(1);
    }
    return -1;
}

static void enable_rxdvgate(void) {
    wr32(R_MISC, rd32(R_MISC) | RXDV_GATED_EN);
    pit_msleep(2);
    wait_txrx_fifo_empty();
}

static void disable_rxdvgate(void) {
    wr32(R_MISC, rd32(R_MISC) & ~RXDV_GATED_EN);
}

static void pcie_state_l2l3_disable(void) {
    wr8(R_CONFIG3, (u8)(rd8(R_CONFIG3) & (u8)~Rdy_to_L23));
}

static void enable_exit_l1(void) {
    if (mac_ver >= MAC_VER_61) mac_ocp_modify(0xC0AC, 0, 0x1F80);
}

/* ASPM/clkreq are never turned on by this driver, so only the disabling
 * half of rtl_hw_aspm_clkreq_enable() is relevant. */
static void aspm_clkreq_disable(void) {
    if (mac_ver < MAC_VER_61) return;
    if (mac_ver == MAC_VER_65 || mac_ver == MAC_VER_66) {
        wr8(R_INT_CFG0, (u8)(rd8(R_INT_CFG0) & (u8)~INT_CFG0_CLKREQEN));
    } else {
        wr8(R_CONFIG2, (u8)(rd8(R_CONFIG2) & (u8)~ClkReqEn));
    }
    wr8(R_CONFIG5, (u8)(rd8(R_CONFIG5) & (u8)~ASPM_en));
    mac_ocp_modify(0xE092, 0x00FF, 0);
}

static void set_def_aspm_entry_latency(void) {
    /* L0 7us, L1 16us.  Linux writes it to PCI config 0x070f and falls
     * back to CSI; neither is reachable through our config accessors, and
     * the chip works with its reset default. */
}

static void eee_txidle_timer(void) {
    /* mtu 1500 + ETH_HLEN + 0x20 */
    wr16(R_EEE_TXIDLE, 1546);
}

static void eee_mac_config(void) {
    mac_ocp_modify(0xE040, 0, (1u << 1) | (1u << 0));
    if (mac_ver != MAC_VER_61) return;
    mac_ocp_modify(0xEB62, 0, (1u << 2) | (1u << 1));
}

static void hw_start_8125_common(void) {
    pcie_state_l2l3_disable();

    wr16(0x382, 0x221B);
    wr8(0x4500, 0);
    wr16(0x4800, 0);

    mac_ocp_modify(0xD40A, 0x0010, 0x0000);          /* disable UPS */

    wr8(R_CONFIG1, (u8)(rd8(R_CONFIG1) & (u8)~0x10));

    mac_ocp_write(0xC140, 0xFFFF);
    mac_ocp_write(0xC142, 0xFFFF);

    mac_ocp_modify(0xD3E2, 0x0FFF, 0x03A9);
    mac_ocp_modify(0xD3E4, 0x00FF, 0x0000);
    mac_ocp_modify(0xE860, 0x0000, 0x0080);

    mac_ocp_modify(0xEB58, 0x0001, 0x0000);          /* old tx descriptor format */

    if (mac_ver == MAC_VER_65 || mac_ver == MAC_VER_66)
        wr8(0xD8, (u8)(rd8(0xD8) & (u8)~0x02));

    if (mac_ver == MAC_VER_65 || mac_ver == MAC_VER_66)
        mac_ocp_modify(0xE614, 0x0700, 0x0400);
    else if (mac_ver == MAC_VER_63)
        mac_ocp_modify(0xE614, 0x0700, 0x0200);
    else
        mac_ocp_modify(0xE614, 0x0700, 0x0300);

    if (mac_ver == MAC_VER_63)
        mac_ocp_modify(0xE63E, 0x0C30, 0x0000);
    else
        mac_ocp_modify(0xE63E, 0x0C30, 0x0020);

    mac_ocp_modify(0xC0B4, 0x0000, 0x000C);
    mac_ocp_modify(0xEB6A, 0x00FF, 0x0033);
    mac_ocp_modify(0xEB50, 0x03E0, 0x0040);
    mac_ocp_modify(0xE056, 0x00F0, 0x0030);
    mac_ocp_modify(0xE040, 0x1000, 0x0000);
    mac_ocp_modify(0xEA1C, 0x0003, 0x0001);
    if (mac_ver == MAC_VER_65 || mac_ver == MAC_VER_66)
        mac_ocp_modify(0xEA1C, 0x0300, 0x0000);
    else
        mac_ocp_modify(0xEA1C, 0x0004, 0x0000);
    mac_ocp_modify(0xE0C0, 0x4F0F, 0x4403);
    mac_ocp_modify(0xE052, 0x0080, 0x0068);
    mac_ocp_modify(0xD430, 0x0FFF, 0x047F);

    mac_ocp_modify(0xEA1C, 0x0004, 0x0000);
    mac_ocp_modify(0xEB54, 0x0000, 0x0001);
    pit_delay_us(1);
    mac_ocp_modify(0xEB54, 0x0001, 0x0000);
    wr16(0x1880, (u16)(rd16(0x1880) & (u16)~0x0030));

    mac_ocp_write(0xE098, 0xC302);

    /* rtl_loop_wait_low(&rtl_mac_ocp_e00e_cond, 1000, 10) */
    {
        int i;
        for (i = 0; i < 10; i++) {
            if (!(mac_ocp_read(0xE00E) & (1u << 13))) break;
            pit_msleep(1);
        }
    }

    eee_mac_config();
    disable_rxdvgate();
}

static void hw_start_8125a_2(void) {
    static const ephy_info_t e_info[] = {
        { 0x04, 0xFFFF, 0xD000 }, { 0x0A, 0xFFFF, 0x8653 },
        { 0x23, 0xFFFF, 0xAB66 }, { 0x20, 0xFFFF, 0x9455 },
        { 0x21, 0xFFFF, 0x99FF }, { 0x29, 0xFFFF, 0xFE04 },

        { 0x44, 0xFFFF, 0xD000 }, { 0x4A, 0xFFFF, 0x8653 },
        { 0x63, 0xFFFF, 0xAB66 }, { 0x60, 0xFFFF, 0x9455 },
        { 0x61, 0xFFFF, 0x99FF }, { 0x69, 0xFFFF, 0xFE04 },
    };

    set_def_aspm_entry_latency();
    ephy_init(e_info, (int)(sizeof(e_info) / sizeof(e_info[0])));
    hw_start_8125_common();
}

static void hw_start_8125b(void) {
    static const ephy_info_t e_info[] = {
        { 0x0B, 0xFFFF, 0xA908 }, { 0x1E, 0xFFFF, 0x20EB },
        { 0x4B, 0xFFFF, 0xA908 }, { 0x5E, 0xFFFF, 0x20EB },
        { 0x22, 0x0030, 0x0020 }, { 0x62, 0x0030, 0x0020 },
    };

    set_def_aspm_entry_latency();
    ephy_init(e_info, (int)(sizeof(e_info) / sizeof(e_info[0])));
    hw_start_8125_common();
}

static void hw_start_8126a(void) {
    set_def_aspm_entry_latency();
    hw_start_8125_common();
}

static void hw_start_8125(void) {
    int i;

    wr8(R_INT_CFG0, 0x00);

    /* disable interrupt coalescing */
    if (mac_ver == MAC_VER_61) {
        for (i = 0xA00; i < 0xB00; i += 4) wr32((u32)i, 0);
    } else {
        for (i = 0xA00; i < 0xA80; i += 4) wr32((u32)i, 0);
        wr16(R_INT_CFG1, 0x0000);
    }

    if (mac_ver == MAC_VER_61) hw_start_8125a_2();
    else if (mac_ver == MAC_VER_63) hw_start_8125b();
    else hw_start_8126a();
}

static void hw_start(void) {
    u32 rxcfg;

    wr8(R_CFG9346, Cfg9346_Unlock);
    aspm_clkreq_disable();

    wr16(R_CPLUSCMD, (u16)cp_cmd);
    eee_txidle_timer();

    hw_start_8125();

    enable_exit_l1();
    aspm_clkreq_disable();

    wr16(R_RXMAXSIZE, (u16)BUF_SIZE);

    wr32(R_TXDESC_HI, (u32)((uintptr_t)tx_ring >> 32));
    wr32(R_TXDESC_LO, (u32)(uintptr_t)tx_ring);
    wr32(R_RXDESC_HI, (u32)((uintptr_t)rx_ring >> 32));
    wr32(R_RXDESC_LO, (u32)(uintptr_t)rx_ring);

    wr8(R_CFG9346, Cfg9346_Lock);
    rd8(R_CHIPCMD);                                  /* PCI write commit */

    wr8(R_CHIPCMD, CmdTxEnb | CmdRxEnb);

    if (mac_ver == MAC_VER_61)
        rxcfg = RX_FETCH_DFLT_8125 | RX_DMA_BURST;
    else
        rxcfg = RX_FETCH_DFLT_8125 | RX_DMA_BURST | RX_PAUSE_SLOT_ON;
    wr32(R_RXCFG, rxcfg);

    wr32(R_TXCFG, (TX_DMA_BURST << TxDMAShift) | (InterFrameGap << TxInterFrameGapShift));

    /* accept broadcast, own and all multicast frames */
    wr32(R_MAR0 + 4, 0xFFFFFFFFu);
    wr32(R_MAR0 + 0, 0xFFFFFFFFu);
    rxcfg = rd32(R_RXCFG);
    wr32(R_RXCFG, (rxcfg & ~0x0Fu) | (AcceptAllPhys | AcceptMyPhys |
                                      AcceptMulticast | AcceptBroadcast));

    /* polling: keep interrupts masked and acknowledge whatever is pending */
    wr32(R_INTRMASK, 0);
    wr32(R_INTRSTATUS, 0xFFFFFFFFu);
}

static void hw_init_8125(void) {
    enable_rxdvgate();

    wr8(R_CHIPCMD, (u8)(rd8(R_CHIPCMD) & (u8)~(CmdTxEnb | CmdRxEnb)));
    pit_msleep(1);
    wr8(R_MCU, (u8)(rd8(R_MCU) & (u8)~NOW_IS_OOB));

    mac_ocp_modify(0xE8DE, (u16)(1u << 14), 0);
    wait_ll_share_fifo_ready();

    mac_ocp_write(0xC0AA, 0x07D0);
    mac_ocp_write(0xC0A6, 0x0150);
    mac_ocp_write(0xC01E, 0x5555);
    wait_ll_share_fifo_ready();
}

static void hw_reset(void) {
    wr8(R_CHIPCMD, CmdReset);
    wait8_low(R_CHIPCMD, CmdReset, 100);
}

static void rar_set(const u8 mac[6]) {
    wr8(R_CFG9346, Cfg9346_Unlock);
    wr32(R_MAC4, mac[4] | ((u32)mac[5] << 8));
    rd8(R_CHIPCMD);
    wr32(R_MAC0, mac[0] | ((u32)mac[1] << 8) |
                 ((u32)mac[2] << 16) | ((u32)mac[3] << 24));
    rd8(R_CHIPCMD);
    wr8(R_CFG9346, Cfg9346_Lock);
}

static void read_mac_from_reg(u32 reg, u8 mac[6]) {
    int i;
    for (i = 0; i < 6; i++) mac[i] = rd8((u32)reg + (u32)i);
}

static int mac_is_valid(const u8 mac[6]) {
    int i, nonzero = 0;
    for (i = 0; i < 6; i++) if (mac[i]) nonzero = 1;
    if (!nonzero) return 0;
    if (mac[0] & 1) return 0;                       /* multicast/broadcast */
    return 1;
}

static void rtl8168g_disable_aldps(void) {
    phy_modify_paged(0x0A43, 0x10, (1u << 2), 0);
}

static void rtl8168g_enable_gphy_10m(void) {
    phy_modify_paged(0x0A44, 0x11, 0, (1u << 11));
}

static void rtl8125_legacy_force_mode(void) {
    phy_modify_paged(0x0A5B, 0x12, (1u << 15), 0);
}

static void rtl8168g_config_eee_phy(void) {
    phy_modify_paged(0x0A43, 0x11, 0, (1u << 4));
}

static void rtl8168h_config_eee_phy(void) {
    rtl8168g_config_eee_phy();
    phy_modify_paged(0x0A4A, 0x11, 0x0000, 0x0200);
    phy_modify_paged(0x0A42, 0x14, 0x0000, 0x0080);
}

static void rtl8125a_config_eee_phy(void) {
    rtl8168h_config_eee_phy();
    phy_modify_paged(0x0A6D, 0x12, 0x0001, 0x0000);
    phy_modify_paged(0x0A6D, 0x14, 0x0010, 0x0000);
}

static void rtl8125b_config_eee_phy(void) {
    phy_modify_paged(0x0A6D, 0x12, 0x0001, 0x0000);
    phy_modify_paged(0x0A6D, 0x14, 0x0010, 0x0000);
    phy_modify_paged(0x0A42, 0x14, 0x0080, 0x0000);
    phy_modify_paged(0x0A4A, 0x11, 0x0200, 0x0000);
}

static void rtl8125a_2_hw_phy_config(void) {
    int i;

    phy_modify_paged(0x0AD4, 0x17, 0x0000, 0x0010);
    phy_modify_paged(0x0AD1, 0x13, 0x03FF, 0x03FF);
    phy_modify_paged(0x0AD3, 0x11, 0x003F, 0x0006);
    phy_modify_paged(0x0AC0, 0x14, 0x1100, 0x0000);
    phy_modify_paged(0x0ACC, 0x10, 0x0003, 0x0002);
    phy_modify_paged(0x0AD4, 0x10, 0x00E7, 0x0044);
    phy_modify_paged(0x0AC1, 0x12, 0x0080, 0x0000);
    phy_modify_paged(0x0AC8, 0x10, 0x0300, 0x0000);
    phy_modify_paged(0x0AC5, 0x17, 0x0007, 0x0002);
    phy_write_paged(0x0AD4, 0x16, 0x00A8);
    phy_write_paged(0x0AC5, 0x16, 0x01FF);
    phy_modify_paged(0x0AC8, 0x15, 0x00F0, 0x0030);

    phy_write(0x1F, 0x0B87);
    phy_write(0x16, 0x80A2);
    phy_write(0x17, 0x0153);
    phy_write(0x16, 0x809C);
    phy_write(0x17, 0x0153);
    phy_write(0x1F, 0x0000);

    phy_write(0x1F, 0x0A43);
    phy_write(0x13, 0x81B3);
    phy_write(0x14, 0x0043);
    phy_write(0x14, 0x00A7);
    phy_write(0x14, 0x00D6);
    phy_write(0x14, 0x00EC);
    phy_write(0x14, 0x00F6);
    phy_write(0x14, 0x00FB);
    phy_write(0x14, 0x00FD);
    phy_write(0x14, 0x00FF);
    phy_write(0x14, 0x00BB);
    phy_write(0x14, 0x0058);
    phy_write(0x14, 0x0029);
    phy_write(0x14, 0x0013);
    phy_write(0x14, 0x0009);
    phy_write(0x14, 0x0004);
    phy_write(0x14, 0x0002);
    for (i = 0; i < 25; i++) phy_write(0x14, 0x0000);
    phy_write(0x1F, 0x0000);

    r8168g_phy_param(0x8257, 0xFFFF, 0x020F);
    r8168g_phy_param(0x80EA, 0xFFFF, 0x7843);

    phy_modify_paged(0x0D06, 0x14, 0x0000, 0x2000);

    r8168g_phy_param(0x81A2, 0x0000, 0x0100);

    phy_modify_paged(0x0B54, 0x16, 0xFF00, 0xDB00);
    phy_modify_paged(0x0A45, 0x12, 0x0001, 0x0000);
    phy_modify_paged(0x0A5D, 0x12, 0x0000, 0x0020);
    phy_modify_paged(0x0AD4, 0x17, 0x0010, 0x0000);
    phy_modify_paged(0x0A86, 0x15, 0x0001, 0x0000);
    rtl8168g_enable_gphy_10m();

    rtl8168g_disable_aldps();
    rtl8125a_config_eee_phy();
}

static void rtl8125b_hw_phy_config(void) {
    int i;

    phy_modify_paged(0x0A44, 0x11, 0x0000, 0x0800);
    phy_modify_paged(0x0AC4, 0x13, 0x00F0, 0x0090);
    phy_modify_paged(0x0AD3, 0x10, 0x0003, 0x0001);

    phy_write(0x1F, 0x0B87);
    phy_write(0x16, 0x80F5);
    phy_write(0x17, 0x760E);
    phy_write(0x16, 0x8107);
    phy_write(0x17, 0x360E);
    phy_write(0x16, 0x8551);
    phy_modify(0x17, 0xFF00, 0x0800);
    phy_write(0x1F, 0x0000);

    phy_modify_paged(0x0BF0, 0x10, 0xE000, 0xA000);
    phy_modify_paged(0x0BF4, 0x13, 0x0F00, 0x0300);

    for (i = 0; i < 10; i++) r8168g_phy_param((u16)(0x8044 + i * 6), 0xFFFF, 0x2417);

    phy_modify_paged(0x0A4C, 0x15, 0x0000, 0x0040);
    phy_modify_paged(0x0BF8, 0x12, 0xE000, 0xA000);

    rtl8125_legacy_force_mode();
    rtl8168g_disable_aldps();
    rtl8125b_config_eee_phy();
}

/* genphy_soft_reset(): restart autoneg and wait for the PHY to come back. */
static void phy_soft_reset(void) {
    u16 val = (u16)phy_read(MII_BMCR);
    int i;

    phy_write(MII_BMCR, (u16)((val & (u16)~BMCR_ISOLATE) | BMCR_RESET |
                               BMCR_ANRESTART | BMCR_ANENABLE));
    for (i = 0; i < 500; i++) {
        if (!(phy_read(MII_BMCR) & BMCR_RESET)) return;
        pit_msleep(1);
    }
    kprintf("[rtl8125] PHY soft reset timeout\n");
}

/* Poll the PHY link status bit.  BMSR bit 2 is latched low, so it is read
 * twice per attempt before the value is used. */
static int wait_link(int timeout_ms) {
    int i;
    for (i = 0; i < timeout_ms; i++) {
        u16 bmsr;
        phy_read(MII_BMSR);
        bmsr = (u16)phy_read(MII_BMSR);
        if (bmsr & BMSR_LINK) return 0;
        pit_msleep(1);
    }
    return -1;
}

static void setup_tx(void) {
    u32 i;
    memset(tx_ring, 0, sizeof(tx_ring));
    memset(tx_bufs, 0, sizeof(tx_bufs));
    for (i = 0; i < TX_RING_SIZE; i++)
        tx_ring[i].addr = (u64)(uintptr_t)tx_bufs[i];
    tx_tail = 0;
}

static void setup_rx(void) {
    u32 i;
    memset(rx_ring, 0, sizeof(rx_ring));
    memset(rx_bufs, 0, sizeof(rx_bufs));
    for (i = 0; i < RX_RING_SIZE; i++) {
        u32 eor = (i == RX_RING_SIZE - 1) ? RingEnd : 0;
        rx_ring[i].addr = (u64)(uintptr_t)rx_bufs[i];
        rx_ring[i].opts1 = DescOwn | eor | BUF_SIZE;
    }
    rx_tail = 0;
}

int rtl8125_send(const u8 *data, u32 len) {
    u32 idx, opts1, i;

    if (!data || len == 0 || len > BUF_SIZE) return -1;

    idx = tx_tail;
    /* wait until the controller released the slot */
    for (i = 0; i < 1000 && (tx_ring[idx].opts1 & DescOwn); i++) pit_msleep(1);
    if (tx_ring[idx].opts1 & DescOwn) return -1;

    memcpy(tx_bufs[idx], data, len);
    tx_ring[idx].opts2 = 0;
    tx_ring[idx].addr = (u64)(uintptr_t)tx_bufs[idx];

    opts1 = len;
    if (idx == TX_RING_SIZE - 1) opts1 |= RingEnd;
    opts1 |= DescOwn | FirstFrag | LastFrag;
    tx_ring[idx].opts1 = opts1;

    tx_tail = (tx_tail + 1) % TX_RING_SIZE;
    wr16(R_TXPOLL, 1);
    return 0;
}

int rtl8125_recv(u8 *buf, u32 maxlen) {
    u32 idx, status, len, copy;
    rtl_desc_t *d;
    int ret = 0;

    if (!buf) return -1;

    idx = rx_tail;
    d = &rx_ring[idx];
    status = d->opts1;
    if (status & DescOwn) return 0;

    len = status & 0x3FFFu;
    if (len > 4) {
        len -= 4;                                    /* strip FCS */
        if (status & (RxRES | RxRWT | RxRUNT | RxCRC)) {
            /* runt/error frame: drop it */
        } else if ((status & (FirstFrag | LastFrag)) != (FirstFrag | LastFrag)) {
            /* incoming fragment: symptom of an over-mtu frame */
        } else {
            copy = len;
            if (copy > maxlen) copy = maxlen;
            memcpy(buf, rx_bufs[idx], copy);
            ret = (int)copy;
        }
    }

    d->opts2 = 0;
    d->opts1 = DescOwn | ((idx == RX_RING_SIZE - 1) ? RingEnd : 0) | BUF_SIZE;
    rx_tail = (idx + 1) % RX_RING_SIZE;
    return ret;
}

static u32 mac_version_from_xid(u32 xid) {
    if ((xid & 0x7CF) == 0x609) return MAC_VER_61;
    if ((xid & 0x7CF) == 0x641) return MAC_VER_63;
    if ((xid & 0x7CF) == 0x649) return MAC_VER_65;
    if ((xid & 0x7CF) == 0x64A) return MAC_VER_66;
    return 0;
}

int rtl8125_init(void) {
    pci_device_t *d;
    u64 bar0 = 0;
    u32 txconfig, xid;
    u8 mac[6];
    int i;

    d = pci_find_device(0x10EC, 0x8125);
    if (!d) d = pci_find_device(0x10EC, 0x8126);
    if (!d) return -1;

    pci_enable_memory_space(d);
    pci_enable_bus_master(d);

    /* RTL8125 hands the firmware an I/O BAR in slot 0 on some boards, so
     * the register file is not necessarily at bar[0]: take the first
     * memory BAR the way r8169 does (pci_select_bars + ffs) and follow a
     * 64-bit pair to its high half.  Mapping an I/O BAR as MMIO reads RAM
     * instead of the chip, which is what an XID that changes between
     * boots looks like. */
    int bar_idx = -1;
    for (int i = 0; i < 6; i++) {
        u32 b = d->bar[i];
        if (b == 0 || b == 0xFFFFFFFFu) continue;
        if (b & 1u) continue;                      /* I/O space, never a
                                                     * register window    */
        u64 a = (u64)(b & ~0xFu);
        int lo = i;                                /* low dword of a pair */
        if (((b >> 1) & 3u) == 2u) {                /* 64-bit memory BAR  */
            if (i + 1 >= 6) continue;
            a |= (u64)d->bar[i + 1] << 32;
            i++;
        }
        if (a == 0) continue;
        /* the size probe has to hit the low dword: that is where the
         * address bits live, while the high half of a window below 4 GB
         * has none and only echoes the written ones back */
        bar_idx = lo; bar0 = a;
        break;
    }
    if (bar_idx < 0) { kprintf("[rtl8125] no MMIO BAR\n"); return -1; }

    /* Raw config space and the size mask the function reports for the
     * BAR we picked.  The mask comes from writing all ones and reading
     * the register back, so it also states the alignment a sane base has
     * to satisfy: a base that does not fit the mask never came from this
     * function, and every access below would then touch foreign memory
     * instead of chip state.  Read-only, the probe is restored before we
     * map anything. */
    u32 cmd_save = pci_read32(d->bus, d->slot, d->func, 0x04);
    u32 bar_off  = (u32)(0x10 + bar_idx * 4);
    pci_write32(d->bus, d->slot, d->func, 0x04, cmd_save & ~0x7u);
    pci_write32(d->bus, d->slot, d->func, bar_off, 0xFFFFFFFFu);
    u32 bar_mask = pci_read32(d->bus, d->slot, d->func, bar_off);
    pci_write32(d->bus, d->slot, d->func, bar_off, d->bar[bar_idx]);
    pci_write32(d->bus, d->slot, d->func, 0x04, cmd_save);

    kprintf("[rtl8125] cfg %u:%u:%u cmd=%04x bar=%08x %08x %08x %08x %08x %08x\n",
            (unsigned)d->bus, (unsigned)d->slot, (unsigned)d->func,
            (unsigned)(cmd_save & 0xFFFFu),
            d->bar[0], d->bar[1], d->bar[2], d->bar[3], d->bar[4], d->bar[5]);
    kprintf("[rtl8125] mmio bar[%d]=0x%llx mask=%08x\n",
            bar_idx, bar0, bar_mask);
    if ((bar_mask != 0 && bar_mask != 0xFFFFFFFFu) &&
        ((u32)bar0 & ~(bar_mask | 0xFu)) != 0)
        kprintf("[rtl8125] BAR %d 0x%llx does not fit mask %08x\n",
                bar_idx, bar0, bar_mask);

    mmio_base = bar0;
    ocp_base = OCP_STD_PHY_BASE;

    txconfig = rd32(R_TXCFG);
    if (txconfig == 0xFFFFFFFFu) { kprintf("[rtl8125] PCI read failed\n"); return -1; }
    kprintf("[rtl8125] txconfig=%08x\n", txconfig);

    xid = (txconfig >> 20) & 0xFCF;
    mac_ver = mac_version_from_xid(xid);
    if (mac_ver == 0) {
        mac_ver = MAC_VER_63;
        kprintf("[rtl8125] unknown XID %x, assuming 8125B\n", xid);
    }

    kprintf("[rtl8125] found %x:%x xid=%x ver=%u mmio=0x%llx\n",
            d->vendor_id, d->device_id, xid, mac_ver, bar0);

    cp_cmd = rd16(R_CPLUSCMD) & CPCMD_MASK;

    wr32(R_INTRMASK, 0);
    wr32(R_INTRSTATUS, 0xFFFFFFFFu);
    rd8(R_CHIPCMD);

    hw_init_8125();
    hw_reset();

    read_mac_from_reg(R_MAC0_BKP, mac);
    if (!mac_is_valid(mac)) read_mac_from_reg(R_MAC0, mac);
    if (!mac_is_valid(mac)) {
        kprintf("[rtl8125] can't read MAC address, using a local one\n");
        mac[0] = 0x02; mac[1] = 0x58; mac[2] = 0x4E;
        mac[3] = 0x4F; mac[4] = 0x00; mac[5] = 0x01;
    }
    rar_set(mac);

    if (mac_ver == MAC_VER_61) rtl8125a_2_hw_phy_config();
    else if (mac_ver == MAC_VER_63) rtl8125b_hw_phy_config();
    phy_write(0x1F, 0x0000);
    phy_soft_reset();

    setup_tx();
    setup_rx();
    hw_start();

    if (wait_link(5000) != 0) {
        kprintf("[rtl8125] no link on %x:%x, skipping\n", d->vendor_id, d->device_id);
        wr8(R_CHIPCMD, (u8)(rd8(R_CHIPCMD) & (u8)~(CmdTxEnb | CmdRxEnb)));
        return -1;
    }

    memset(&rtl8125_dev, 0, sizeof(rtl8125_dev));
    for (i = 0; i < 4; i++) rtl8125_dev.name[i] = "eth0"[i];
    for (i = 0; i < 6; i++) rtl8125_dev.mac[i] = mac[i];
    rtl8125_dev.present = 1;
    rtl8125_dev.send = rtl8125_send;
    rtl8125_dev.recv = rtl8125_recv;
    net_register(&rtl8125_dev);

    kprintf("[rtl8125] MAC %x:%x:%x:%x:%x:%x link up\n",
            mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return 0;
}
