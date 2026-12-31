#include "XHCI.H"
#include "SERIAL.H"
#include "LOGGER.H"
#include "IO.H"
#include "STRING.H"

static XHCI_INFO ctrls[XHCI_MAX_CTRL];
static int cur;
#define xhci (ctrls[cur])

int  xhci_current(void) { return cur; }
void xhci_select_info(int i) { if (i >= 0 && i < XHCI_MAX_CTRL) cur = i; }

/* The controller's registers must be reached uncached.  Both mappings
 * the loader leaves behind are write-back: the identity map that covers
 * anything below 4 GB (0x87) and the window it builds for "Above 4G
 * decoding" boards (0x83).  A write-back register read comes out of the
 * cache and a write-back register write is absorbed by it, so the first
 * USBCMD write never reaches the controller and the reset never
 * completes - the xHC then looks dead, while QEMU, which does not model
 * caches, runs the very same code happily.  The mapping below used to
 * bail out for anything the loader had already mapped, which is exactly
 * what it did for every BAR, so it never ran at all.
 *
 * The page that carries the registers only needs its caching bits
 * changed: PCD|PWT turns the entry uncached in place, at whatever level
 * it happens to live (1 GB, 2 MB or the 4 KB pages under a directory),
 * so nothing is re-allocated and no other mapping moves.  CR3 is
 * reloaded afterwards - the old translation is still in the TLB until
 * it is. */
#define XHCI_UC  0x18u                            /* PCD | PWT          */

static void map_mmio(u64 phys, u64 len) {
    static u64 next_page = XHCI_PT_ADDR;
    if (len == 0 || phys >= (1ULL << 48)) return;
    u64 first = phys & ~0x1FFFFFULL;
    u64 last  = (phys + len - 1) & ~0x1FFFFFULL;
    u64 cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    u64 *pml4 = (u64 *)(cr3 & ~0xFFFULL);
    int changed = 0;

    for (u64 region = first; region <= last; region += 0x200000ULL) {
        u64 i4 = (region >> 39) & 511;
        u64 i3 = (region >> 30) & 511;
        u64 i2 = (region >> 21) & 511;
        if (!(pml4[i4] & 1)) {                    /* no table at all   */
            memset((void *)next_page, 0, 4096);
            pml4[i4] = next_page | 3;
            next_page += 4096;
        }
        u64 *pdpt = (u64 *)(pml4[i4] & 0x000FFFFFFFFFF000ULL);
        if (!(pdpt[i3] & 1)) {                    /* first GB in range */
            u64 *pd = (u64 *)next_page;
            next_page += 4096;
            for (u64 k = 0; k < 512; k++)           /* P W PWT PCD PS   */
                pd[k] = (region & ~0x3FFFFFFFULL) + k * 0x200000ULL + 0x9B;
            pdpt[i3] = (u64)pd | 3;
            changed = 1;
            continue;
        }
        if (pdpt[i3] & 0x80) {                    /* 1 GB page: done   */
            if (!(pdpt[i3] & XHCI_UC)) { pdpt[i3] |= XHCI_UC; changed = 1; }
            continue;
        }
        u64 *pd = (u64 *)(pdpt[i3] & 0x000FFFFFFFFFF000ULL);
        u64 ent = pd[i2];
        if (ent & 0x80) {                         /* 2 MB page: in place */
            if (!(ent & XHCI_UC)) { pd[i2] = ent | XHCI_UC; changed = 1; }
            continue;
        }
        if (!(ent & 1)) {                         /* free slot: map it   */
            pd[i2] = region | 0x9B;               /* 2 MB, UC, kernel    */
            changed = 1;
            continue;
        }
        /* A directory of 4 KB pages: their PTEs pick the type, so set
         * the bits there too and leave the addresses alone. */
        pd[i2] |= XHCI_UC;
        u64 *pt = (u64 *)(ent & 0x000FFFFFFFFFF000ULL);
        for (u64 k = 0; k < 512; k++)
            if (pt[k] & 1) pt[k] |= XHCI_UC;
        changed = 1;
    }
    if (changed)
        __asm__ volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
}

static inline u32 rd32(u32 off) { return *(volatile u32 *)((u8 *)(u64)xhci.mmio_base + off); }
static inline u16 rd16(u32 off) { return *(volatile u16 *)((u8 *)(u64)xhci.mmio_base + off); }
static inline u8  rd8 (u32 off) { return *(volatile u8  *)((u8 *)(u64)xhci.mmio_base + off); }

/* The BAR holds the capability block, the operational registers, the
 * doorbell array and the runtime block - well under a megabyte on every
 * controller seen so far - but it can start close to the end of a 2 MB
 * page, so cover the page it lands in plus the ones a straddling BAR
 * would reach.  The window is MMIO either way; making it uncached costs
 * nothing but ordering we want anyway. */
#define XHCI_MMIO_SPAN  0x400000ULL

int xhci_init(u64 bar0) {
    map_mmio(bar0, XHCI_MMIO_SPAN);
    xhci.mmio_base = bar0;

    u32 cap0 = rd32(0x00);
    xhci.caplength  = (u8)(cap0 & 0xFF);
    xhci.hciversion = (u16)((cap0 >> 16) & 0xFFFF);
    log_progress_tick();

    u32 hcsparams1 = rd32(0x04);
    xhci.hcsparams1 = hcsparams1;
    xhci.max_slots = (u8)( hcsparams1        & 0xFF);
    xhci.max_intrs = (u16)((hcsparams1 >>  8) & 0x7FF);
    xhci.max_ports = (u8)((hcsparams1 >> 24) & 0xFF);
    log_progress_tick();

    u32 hccparams1 = rd32(0x10);
    xhci.hccparams1 = hccparams1;
    xhci.ac64 = (u8)( hccparams1       & 1);
    u8 csz_bit = (u8)((hccparams1 >> 2) & 1);
    xhci.csz  = csz_bit ? 64 : 32;
    xhci.xecp = (hccparams1 >> 16) & 0xFFFF;
    log_progress_tick();

    /* HCSPARAMS2 spreads the number of scratchpad buffers the xHC wants
     * over two fields: bits 21:16 carry the high part and bits 31:27 the
     * low five bits (Linux xhci-caps.h HCS_MAX_SCRATCHPAD).  A non-zero
     * value obliges us to point DCBAA[0] at a buffer array; zero means
     * the controller keeps its scratch data on chip. */
    u32 hcsparams2 = rd32(0x08);
    xhci.hcsparams2 = hcsparams2;
    xhci.scratchpad = (u16)(((hcsparams2 >> 16) & 0x3E0u) |
                            ((hcsparams2 >> 27) & 0x1Fu));

    xhci.dboff  = rd32(0x14);
    xhci.rtsoff = rd32(0x18);
    log_progress_tick();

    xhci.pagesize = rd32((u32)xhci.caplength + 0x08);
    log_progress_tick();

    (void)rd16; (void)rd8;
    return 0;
}

void xhci_dump(void) {
    serial_puts("  mmio_base = 0x"); serial_hex(xhci.mmio_base, 16); serial_puts("\n");
    serial_puts("  caplength = 0x"); serial_hex(xhci.caplength, 2);   serial_puts("\n");
    serial_puts("  hciversion= 0x"); serial_hex(xhci.hciversion, 4);  serial_puts("\n");
    serial_puts("  max_slots = ");   serial_dec(xhci.max_slots);        serial_puts("\n");
    serial_puts("  max_intrs = ");   serial_dec(xhci.max_intrs);        serial_puts("\n");
    serial_puts("  max_ports = ");   serial_dec(xhci.max_ports);        serial_puts("\n");
    serial_puts("  scratchpad = ");   serial_dec(xhci.scratchpad);       serial_puts("\n");
    serial_puts("  ac64      = ");   serial_dec(xhci.ac64);             serial_puts("\n");
    serial_puts("  csz       = ");   serial_dec(xhci.csz);              serial_puts("\n");
    serial_puts("  hcsparams1= 0x"); serial_hex(xhci.hcsparams1, 8);    serial_puts("\n");
    serial_puts("  hcsparams2= 0x"); serial_hex(xhci.hcsparams2, 8);    serial_puts("\n");
    serial_puts("  hccparams1= 0x"); serial_hex(xhci.hccparams1, 8);    serial_puts("\n");
    serial_puts("  dboff     = 0x"); serial_hex(xhci.dboff, 8);         serial_puts("\n");
    serial_puts("  rtsoff    = 0x"); serial_hex(xhci.rtsoff, 8);        serial_puts("\n");
    serial_puts("  xecp      = 0x"); serial_hex(xhci.xecp, 8);          serial_puts("\n");
    serial_puts("  pagesize  = 0x"); serial_hex(xhci.pagesize, 8);      serial_puts("\n");
}

u64 xhci_get_base(void)      { return xhci.mmio_base; }
u8  xhci_get_caplength(void){ return xhci.caplength; }
u16 xhci_get_hciversion(void){ return xhci.hciversion; }
u32 xhci_get_rtsoff(void)   { return xhci.rtsoff;   }
u8  xhci_get_max_slots(void){ return xhci.max_slots;}
u8  xhci_get_max_ports(void){ return xhci.max_ports;}
u8  xhci_get_csz(void)      { return xhci.csz;       }
u16 xhci_get_scratchpad(void){ return xhci.scratchpad;}
u32 xhci_get_pagesize(void) { return xhci.pagesize;  }
u32 xhci_get_dboff(void)    { return xhci.dboff;    }
