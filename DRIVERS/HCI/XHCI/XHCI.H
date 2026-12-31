#pragma once
#include "TYPES.H"

#define XHCI_MAX_CTRL 4
/* DMA memory of the USB stack: fixed, identity mapped, above the console
 * back buffer and below the user mmap arena. It must survive forever. */
#define XHCI_DMA_ADDR     0x01C00000ULL     /* 128 KB per controller */
#define XHCI_CTRL_STRIDE  0x00020000ULL
#define XHCI_HID_ADDR     0x01C80000ULL     /* HID rings and reports  */
#define XHCI_PT_ADDR      0x01C90000ULL     /* MMIO page tables       */
#define XHCI_SCRATCH_ADDR 0x01CA0000ULL     /* scratchpad buffers     */
#define XHCI_DMA_END      0x02000000ULL

int  xhci_current(void);
void xhci_select_info(int i);
#include "TYPES.H"

typedef struct {
    u64 mmio_base;
    u8  caplength;
    u16 hciversion;
    u8  max_slots;
    u16 max_intrs;
    u8  max_ports;
    u8  ac64;
    u8  csz;
    u16 scratchpad;   /* HCSPARAMS2 Max Scratchpad Buffers,0 = none      */
    u32 hccparams1;
    u32 hcsparams1;
    u32 hcsparams2;
    u32 dboff;
    u32 rtsoff;
    u32 xecp;
    u32 pagesize;
} XHCI_INFO;

int  xhci_init(u64 bar0);
void xhci_dump(void);
u8   xhci_get_csz(void);
u16  xhci_get_scratchpad(void);
u32  xhci_get_pagesize(void);


u64 xhci_get_base(void);
u8  xhci_get_caplength(void);
u16 xhci_get_hciversion(void);
u32 xhci_get_rtsoff(void);
u8  xhci_get_max_slots(void);
u8  xhci_get_max_ports(void);
u32 xhci_get_dboff(void);
