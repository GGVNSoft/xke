#include "XHCI_RING.H"
#include "XHCI.H"
#include "SERIAL.H"
#include "PRINTF.H"
#include "LOGGER.H"
#include "STRING.H"
#include "STDLIB.H"
#include "IO.H"
#include "PIT.H"

/* PORTSC bits we touch, and the write-1-to-clear change bits: a stale
 * read written back as is would swallow a pending connect, reset or link
 * change and leave the driver looking at a port that never reported what
 * it did. */
#define PORTSC_CHG        0x01FE0004u   /* PEDC CSC PEC WRC OCC PRC PLC CEC CAS */
#define PORTSC_CCS_BIT    (1u << 0)     /* device connected            */
#define PORTSC_PED_BIT    (1u << 1)     /* port enabled                */
#define PORTSC_PR_BIT     (1u << 4)     /* port reset in progress      */
#define PORTSC_PRC_BIT    (1u << 21)    /* reset change (W1C)          */
#define PORTSC_PP_BIT     (1u << 9)     /* port power                  */

/* Control bits a read-modify-write must never copy back into PORTSC.
 * PED is RW1S-clear: writing 1 disables the port, so acking PRC with a
 * read that still carries PED=1 (which is what a completed reset leaves
 * behind) switches the port off again and every Address Device aimed at
 * it fails with CC=4.  PR is RW1S-set: echoing it kicks off a second
 * reset, and bit 16 (LWS) latches the link state control.  Writing 0 to
 * all three has no effect, so masking them out of every write is free.
 * Same rule Linux applies through xhci_port_state_to_neutral(): only
 * RO and plain RW bits survive a write back. */
#define PORTSC_NECHO      ((1u << 1) | (1u << 4) | (1u << 16))
#define PORTSC_WMASK      (PORTSC_CHG | PORTSC_NECHO)

static void portsc_line(u8 port, u32 p) {
    kprintf("  port %2u: portsc=%08x ccs=%u ped=%u pp=%u pr=%u pls=%u spd=%u\n",
            (unsigned)port, p,
            (unsigned)(p & 1u), (unsigned)((p >> 1) & 1u),
            (unsigned)((p >> 9) & 1u), (unsigned)((p >> 4) & 1u),
            (unsigned)((p >> 5) & 0xFu), (unsigned)((p >> 10) & 0xFu));
}


typedef struct {
    u32 drop_flags;
    u32 add_flags;
    u32 rsvd[6];
} __packed ICC;                     /* one context at size 32            */

typedef struct {
    u32 dword0;  u32 dword1;  u32 dword2;  u32 dword3;
    u32 dword4;  u32 dword5;  u32 dword6;  u32 dword7;
} __packed SLOT_CONTEXT;

typedef struct {
    u32 dword0;  u32 dword1;  u32 dword2;  u32 dword3;
    u32 dword4;  u32 dword5;  u32 dword6;  u32 dword7;
} __packed EP_CONTEXT;

/* HCCPARAMS1.CSZ decides whether the controller walks contexts in 32 or
 * in 64 byte units: the input context is then ICC, slot, EP0 ... and the
 * output context slot, EP0 ... with that same stride.  QEMU reports 32,
 * the controller on the ROG board reports 64, so the buffers are picked
 * at run time and every access goes through the accessors below - reading
 * the slot context at offset 32 when the controller expects it at 64
 * hands it a zeroed EP context instead, which it rejects. */
#define CTX_EPS         31
#define CTX_IN_SIZE(c)  ((u32)(c) * (CTX_EPS + 2))   /* ICC + slot + EPs */
#define CTX_OUT_SIZE(c) ((u32)(c) * (CTX_EPS + 1))   /* slot + EPs       */

#define XHCI_PENDING_MAX 64
typedef struct {
    u64  dcbaa[512];                            /* one page each */
    TRB  cmd[CMD_RING_TRBS];
    TRB  evt[EVT_RING_TRBS];
    u64  erst[512];
    TRB  ep0[DCBAA_SIZE][EP0_RING_TRBS];
    u8   in[CTX_IN_SIZE(64)]                    __aligned(4096);
    u8   out[SLOT_CTX_MAX * CTX_OUT_SIZE(64)]   __aligned(4096);
} ctrl_dma_t;
_Static_assert(sizeof(ctrl_dma_t) <= XHCI_CTRL_STRIDE, "controller memory");

typedef struct {
    u8  csz, cmd_cycle, evt_cycle;
    u32 cmd_idx, evt_idx, op_base;
    u64 last_cmd;
    u32 ep0_idx[DCBAA_SIZE];
    u8  ep0_cycle[DCBAA_SIZE];
    TRB pending[XHCI_PENDING_MAX];
    int head, tail;
} ctrl_state_t;

static ctrl_state_t states[XHCI_MAX_CTRL];
static ctrl_state_t *st = &states[0];
static ctrl_dma_t *dma = (ctrl_dma_t *)XHCI_DMA_ADDR;
static u64 scratch_next = XHCI_SCRATCH_ADDR;    /* shared bump allocator */

void xhci_select(int i) {
    if (i < 0 || i >= XHCI_MAX_CTRL) return;
    xhci_select_info(i);
    st = &states[i];
    dma = (ctrl_dma_t *)(XHCI_DMA_ADDR + (u64)i * XHCI_CTRL_STRIDE);
}

#define dcbAA          (dma->dcbaa)
#define cmd_ring       (dma->cmd)
#define evt_ring       (dma->evt)
#define erst           (dma->erst)
#define ep0_ring       (dma->ep0)
#define in_ctx         (dma->in)
#define out_ctx        (dma->out)
#define ctx_csz        (st->csz)
#define cmd_ring_idx   (st->cmd_idx)
#define last_cmd_trb   (st->last_cmd)
#define evt_ring_idx   (st->evt_idx)
#define cmd_ring_cycle (st->cmd_cycle)
#define evt_ring_cycle (st->evt_cycle)
#define ep0_idx        (st->ep0_idx)
#define ep0_cycle      (st->ep0_cycle)
#define op_base        (st->op_base)
#define pending        (st->pending)
#define pending_head   (st->head)
#define pending_tail   (st->tail)

static ICC *ic_icc(void) { return (ICC *)(void *)in_ctx; }

static SLOT_CONTEXT *ic_slot(void) {
    return (SLOT_CONTEXT *)(void *)(in_ctx + ctx_csz);
}

static EP_CONTEXT *ic_ep(int i) {
    return (EP_CONTEXT *)(void *)(in_ctx + (u32)ctx_csz * (u32)(i + 2));
}

static SLOT_CONTEXT *oc_slot(int s) {
    return (SLOT_CONTEXT *)(void *)(out_ctx + CTX_OUT_SIZE(ctx_csz) * (u32)s);
}

static EP_CONTEXT *oc_ep(int s, int i) {
    return (EP_CONTEXT *)(void *)(out_ctx + CTX_OUT_SIZE(ctx_csz) * (u32)s
                                       + (u32)ctx_csz * (u32)(i + 1));
}

static int xhci_context_init(void) {
    ctx_csz = xhci_get_csz();
    memset(dma, 0, sizeof(*dma));
    return 0;
}

u16 xhci_scan_ports_result = 0;

u32 xhci_op_base(void) { return op_base; }


static inline u32 rd32(u32 off) {
    return *(volatile u32 *)((u8 *)(u64)xhci_get_base() + off);
}
static inline void wr32(u32 off, u32 v) {
    *(volatile u32 *)((u8 *)(u64)xhci_get_base() + off) = v;
}
static inline void wr64(u32 off, u64 v) {
    *(volatile u64 *)((u8 *)(u64)xhci_get_base() + off) = v;
}

/* real time: a spin count expires in microseconds on a fast CPU */
static int wait_bits(u32 off, u32 mask, u32 want, u32 ms) {
    u64 end = pit_ticks() + ms;
    do {
        if ((rd32(off) & mask) == want) return 0;
        cpu_relax();
    } while (pit_ticks() < end);
    return -1;
}


static int xhci_send_command(u8 type, u8 slot_id,
                             u32 param_lo, u32 param_hi, u32 status)
{
    if (cmd_ring_idx >= CMD_RING_TRBS - 1) {
        /* The link TRB closes the segment with the cycle still in
         * effect; Toggle Cycle flips the controller for the next
         * pass, so it must be written before the cycle inverts. */
        cmd_ring[CMD_RING_TRBS - 1].control =
            (u32)cmd_ring_cycle | (1u << 1) | (TRB_LINK << 10);
        cmd_ring_idx = 0;
        cmd_ring_cycle ^= 1;
    }
    TRB *trb = &cmd_ring[cmd_ring_idx];
    last_cmd_trb = (u64)(u64)trb;
    trb->param   = (u64)param_lo | ((u64)param_hi << 32);
    trb->status  = status;
    trb->control = ((u32)type << 10) | (1u << 5)
                 | (u32)cmd_ring_cycle
                 | ((u32)slot_id << 24);
    cmd_ring_idx++;

    u32 dboff = xhci_get_dboff();
    *(volatile u32 *)((u8 *)(u64)xhci_get_base() + dboff + 0) = 0;
    mb();
    return 0;
}

int xhci_poll_event_hw(TRB *out) {
    volatile u32 ctrl = evt_ring[evt_ring_idx].control;
    if ((ctrl & 1) == evt_ring_cycle) {
        out->param   = evt_ring[evt_ring_idx].param;
        out->status  = evt_ring[evt_ring_idx].status;
        out->control = ctrl;
        evt_ring_idx++;
        if (evt_ring_idx >= EVT_RING_TRBS) { evt_ring_idx = 0; evt_ring_cycle ^= 1; }
        u32 ir0 = xhci_get_rtsoff() + 0x20;
        u64 erdp = (u64)(u64)&evt_ring[evt_ring_idx] | (1u << 3);
        wr64(ir0 + 0x18, erdp);
        mb();
        return 0;
    }
    return -1;
}

static int pending_count(void) { return pending_tail - pending_head; }
static void queue_pending(const TRB *evt) {
    if (pending_count() >= XHCI_PENDING_MAX - 1) return;
    pending[pending_tail % XHCI_PENDING_MAX] = *evt; pending_tail++;
}
static int pop_pending(TRB *out) {
    if (pending_count() == 0) return 0;
    *out = pending[pending_head % XHCI_PENDING_MAX]; pending_head++;
    if (pending_head == pending_tail) { pending_head = pending_tail = 0; }
    return 1;
}

int xhci_poll_event(TRB *out) {
    if (pop_pending(out)) return 0;
    return xhci_poll_event_hw(out);
}

static int evt_match(const TRB *e, u8 slot, u8 dci, u8 type) {
    if (type != 0xFF && (((e->control >> 10) & 0x3F) != type)) return 0;
    if (slot != 0xFF && (((e->control >> 24) & 0xFF) != slot)) return 0;
    if (dci  != 0xFF && (((e->control >> 16) & 0x1F) != dci))  return 0;
    return 1;
}

int xhci_wait_event_for(u8 slot, u8 dci, u8 type, TRB *out) {

    int n = pending_count();
    for (int i = 0; i < n; i++) {
        int pos = (pending_head + i) % XHCI_PENDING_MAX;
        if (evt_match(&pending[pos], slot, dci, type)) {
            *out = pending[pos];
            for (int j = i; j + 1 < n; j++)
                pending[(pending_head + j) % XHCI_PENDING_MAX] = pending[(pending_head + j + 1) % XHCI_PENDING_MAX];
            pending_tail--; if (pending_count() == 0) { pending_head = pending_tail = 0; }
            return 0;
        }
    }
    for (u64 end = pit_ticks() + 1000; pit_ticks() < end; ) {
        TRB evt;
        if (xhci_poll_event_hw(&evt) == 0) {
            if (evt_match(&evt, slot, dci, type)) { *out = evt; return 0; }
            queue_pending(&evt);
        } else cpu_relax();
    }
    return -1;
}


int xhci_wait_event_trb(u8 slot, u8 dci, u64 trb_addr, TRB *out) {
    int n = pending_count();
    for (int i = 0; i < n; i++) {
        int pos = (pending_head + i) % XHCI_PENDING_MAX;
        TRB *e = &pending[pos];
        if (evt_match(e, slot, dci, TRB_TRANSFER_EVENT) && e->param == trb_addr) {
            *out = *e;
            for (int j = i; j + 1 < n; j++)
                pending[(pending_head + j) % XHCI_PENDING_MAX] = pending[(pending_head + j + 1) % XHCI_PENDING_MAX];
            pending_tail--; if (pending_count() == 0) { pending_head = pending_tail = 0; }
            return 0;
        }
    }
    for (u64 end = pit_ticks() + 1000; pit_ticks() < end; ) {
        TRB evt;
        if (xhci_poll_event_hw(&evt) == 0) {
            if (evt_match(&evt, slot, dci, TRB_TRANSFER_EVENT)) {
                if (evt.param == trb_addr) { *out = evt; return 0; }
                kprintf("  xfer evt mismatch: param=%lx status=%x (want %lx)\n",
                        evt.param, evt.status, trb_addr);
                continue;
            }
            queue_pending(&evt);
        } else cpu_relax();
    }
    return -1;
}


/* Wait for the transfer event whose TRB pointer equals 'a' (the
 * completion).  'b', when non-zero, names an intermediate TRB of the
 * same transfer (the data stage): QEMU reports a short packet there
 * because of the ISP flag, but that event is not the completion, so it
 * is dropped instead of being matched. */
int xhci_wait_event_trb2(u8 slot, u8 dci, u64 a, u64 b, TRB *out) {
    int n = pending_count();
    for (int i = 0; i < n; i++) {
        int pos = (pending_head + i) % XHCI_PENDING_MAX;
        TRB *e = &pending[pos];
        if (!evt_match(e, slot, dci, TRB_TRANSFER_EVENT)) continue;
        if (e->param == a) {
            *out = *e;
            for (int j = i; j + 1 < n; j++)
                pending[(pending_head + j) % XHCI_PENDING_MAX] = pending[(pending_head + j + 1) % XHCI_PENDING_MAX];
            pending_tail--; if (pending_count() == 0) { pending_head = pending_tail = 0; }
            return 0;
        }
        if (b && e->param == b) {
            /* Intermediate data-stage event: discard and keep looking. */
            for (int j = i; j + 1 < n; j++)
                pending[(pending_head + j) % XHCI_PENDING_MAX] = pending[(pending_head + j + 1) % XHCI_PENDING_MAX];
            pending_tail--; if (pending_count() == 0) { pending_head = pending_tail = 0; }
            n--; i--;
        }
    }
    for (u64 end = pit_ticks() + 1000; pit_ticks() < end; ) {
        TRB evt;
        if (xhci_poll_event_hw(&evt) == 0) {
            if (evt_match(&evt, slot, dci, TRB_TRANSFER_EVENT)) {
                if (evt.param == a) { *out = evt; return 0; }
                continue;   /* stale or data-stage event: not a completion */
            }
            queue_pending(&evt);
        } else cpu_relax();
    }
    return -1;
}


int xhci_wait_event_param(u8 type, u64 trb_addr, TRB *out) {
    int n = pending_count();
    for (int i = 0; i < n; i++) {
        int pos = (pending_head + i) % XHCI_PENDING_MAX;
        TRB *e = &pending[pos];
        if ((((e->control >> 10) & 0x3F) == type) && e->param == trb_addr) {
            *out = *e;
            for (int j = i; j + 1 < n; j++)
                pending[(pending_head + j) % XHCI_PENDING_MAX] = pending[(pending_head + j + 1) % XHCI_PENDING_MAX];
            pending_tail--; if (pending_count() == 0) { pending_head = pending_tail = 0; }
            return 0;
        }
    }
    for (u64 end = pit_ticks() + 1000; pit_ticks() < end; ) {
        TRB evt;
        if (xhci_poll_event_hw(&evt) == 0) {
            if ((((evt.control >> 10) & 0x3F) == type) && evt.param == trb_addr) {
                *out = evt; return 0;
            }
            queue_pending(&evt);
        } else cpu_relax();
    }
    return -1;
}

int xhci_wait_event(TRB *out) {
    for (u64 end = pit_ticks() + 1000; pit_ticks() < end; ) {
        if (xhci_poll_event(out) == 0) return 0;
        cpu_relax();
    }
    return -1;
}


int xhci_ep0_transfer(u8 slot_id, u8 *setup, void *data, u16 len) {
    TRB *ring = ep0_ring[slot_id];
    u32 *idx = &ep0_idx[slot_id];
    u8  *cyc = &ep0_cycle[slot_id];

    /* A control transfer needs three consecutive TRBs and the last
     * slot of the segment is reserved for the link TRB, so wrap before
     * writing when they would not fit.  The link goes at the position
     * the controller parks on (the first unwritten TRB), otherwise it
     * would stop before ever reaching a link placed further down; it
     * targets the segment start and Toggle Cycle flips the controller
     * for the next pass. */
    if (*idx >= EP0_RING_TRBS - 3) {
        ring[*idx].param   = (u64)(u64)&ring[0];
        ring[*idx].control = (u32)*cyc | (1u << 1) | (TRB_LINK << 10);
        *idx = 0;
        *cyc ^= 1;
    }

    /* TRB field layout follows xhci_queue_ctrl_tx() from Linux: the
     * setup TRB carries the transfer type only when there is a data
     * stage (IN -> DATA_IN, OUT -> DATA_OUT), the data TRB never has
     * IOC (only ISP for IN so a short packet still interrupts) and the
     * status TRB points back opposite to the data stage. */
    u8 dir_in = (u8)(setup[0] & 0x80);
    u32 tx_type = 0;
    if (len > 0) tx_type = dir_in ? (3u << 16) : (2u << 16);

    TRB *trb = &ring[*idx];
    trb->param   = *(u64 *)setup;
    trb->status  = 8;
    trb->control = (TRB_SETUP << 10) | (1u << 6) | tx_type | (u32)*cyc;
    (*idx)++;
    trb = &ring[*idx];
    trb->param   = (u64)(u64)data;
    trb->status  = len;
    trb->control = (TRB_DATA << 10) | (u32)*cyc;
    if (dir_in) trb->control |= (1u << 2) | (1u << 16);
    (*idx)++;
    trb = &ring[*idx];
    trb->param   = 0;
    trb->status  = 0;
    trb->control = (TRB_STATUS << 10) | (1u << 5) | (u32)*cyc;
    if (!(len > 0 && dir_in)) trb->control |= (1u << 16);
    u64 status_trb = (u64)(u64)trb;
    (*idx)++;
    u64 data_trb = (u64)(u64)&ring[*idx - 2];

    u32 dboff = xhci_get_dboff();
    *(volatile u32 *)((u8 *)(u64)xhci_get_base() + dboff + 4 * slot_id) = 1;
    mb();

    TRB evt;
    if (xhci_wait_event_trb2(slot_id, 1, status_trb, data_trb, &evt) != 0) {
        kprintf("  ep0 transfer timeout (slot %u) idx=%u cyc=%u want=%lx\n",
                (unsigned)slot_id, (unsigned)*idx, (unsigned)*cyc, status_trb);
        /* QEMU wrote its ep0 dequeue pointer back into the device
         * context after the last completed transfer: shows where the
         * controller really parks and which cycle it expects. */
        EP_CONTEXT *dq = oc_ep(slot_id, 0);
        kprintf("    dq=%lx\n",
                ((u64)dq->dword3 << 32) | dq->dword2);
        for (u32 i = 0; i < EP0_RING_TRBS; i++)
            kprintf("    r[%u]=%lx/%x/%x\n", i, ring[i].param,
                    ring[i].status, ring[i].control);
        return -1;
    }
    if (((evt.status >> 24) & 0xFF) != XHCI_CC_SUCCESS) {
        kprintf("  ep0 transfer CC=%u (slot %u)\n",
                (unsigned)((evt.status >> 24) & 0xFF), (unsigned)slot_id);
        return -3;
    }
    return 0;
}

int xhci_ep0_no_data(u8 slot_id, u8 *setup) {
    TRB *ring = ep0_ring[slot_id];
    u32 *idx = &ep0_idx[slot_id];
    u8  *cyc = &ep0_cycle[slot_id];

    /* Two TRBs (setup + status) and the last slot stays reserved for
     * the link TRB: wrap before writing when they would not fit.  The
     * link lands on the position the controller parks on. */
    if (*idx >= EP0_RING_TRBS - 2) {
        ring[*idx].param   = (u64)(u64)&ring[0];
        ring[*idx].control = (u32)*cyc | (1u << 1) | (TRB_LINK << 10);
        *idx = 0;
        *cyc ^= 1;
    }

    TRB *trb = &ring[*idx];
    trb->param   = *(u64 *)setup;
    trb->status  = 8;
    trb->control = (TRB_SETUP << 10) | (1u << 6) | (0u << 16) | (u32)*cyc;
    u64 setup_trb = (u64)(u64)trb;
    (*idx)++;
    trb = &ring[*idx];
    trb->param   = 0;
    trb->status  = 0;
    trb->control = (TRB_STATUS << 10) | (1u << 5) | (1u << 16) | (u32)*cyc;
    u64 status_trb = (u64)(u64)trb;
    (*idx)++;

    u32 dboff = xhci_get_dboff();
    *(volatile u32 *)((u8 *)(u64)xhci_get_base() + dboff + 4 * slot_id) = 1;
    mb();

    TRB evt;
    if (xhci_wait_event_trb2(slot_id, 1, status_trb, setup_trb, &evt) != 0) return -1;
    if (((evt.status >> 24) & 0xFF) != XHCI_CC_SUCCESS) return -3;
    return 0;
}


int xhci_enable_slot(u8 *slot_id) {
    log_progress_start("xhci enable slot");
    xhci_send_command(TRB_ENABLE_SLOT, 0, 0, 0, 0);
    u64 cmd_trb = last_cmd_trb;
    log_progress_tick();

    TRB evt;
    if (xhci_wait_event_param(TRB_CMD_COMPLETION, cmd_trb, &evt) != 0) {
        log_progress_fail("xhci enable slot", "timeout");
        return -1;
    }
    if (((evt.status >> 24) & 0xFF) != XHCI_CC_SUCCESS) {
        log_progress_fail("xhci enable slot", "controller error");
        return -3;
    }
    *slot_id = (u8)((evt.control >> 24) & 0xFF);
    /* CONFIG.MaxSlotsEn caps the ids the controller may hand out; the
     * per-slot contexts only cover SLOT_CTX_MAX of them. */
    if (*slot_id == 0 || *slot_id >= SLOT_CTX_MAX) {
        if (*slot_id) xhci_disable_slot(*slot_id);
        log_progress_fail("xhci enable slot", "slot id out of range");
        *slot_id = 0;
        return -1;
    }
    log_progress_ok("xhci enable slot");
    return 0;
}


int xhci_disable_slot(u8 slot_id) {
    if (slot_id == 0) return 0;
    xhci_send_command(TRB_DISABLE_SLOT, slot_id, 0, 0, 0);
    u64 cmd_trb = last_cmd_trb;
    TRB evt;
    if (xhci_wait_event_param(TRB_CMD_COMPLETION, cmd_trb, &evt) != 0) return -1;
    if (((evt.status >> 24) & 0xFF) != XHCI_CC_SUCCESS) return -2;
    return 0;
}

int xhci_address_device(u8 slot_id, u8 port_id, u8 speed,
                        const u8 *path, u8 depth,
                        u8 tt_slot, u8 tt_port) {
    log_progress_start("xhci address device");

    u8 cc = XHCI_CC_USB_TX_ERROR;
    u32 route = 0, mps = 0;
    SLOT_CONTEXT *sl = NULL;
    EP_CONTEXT *e0 = NULL;

    /* Two attempts: the controller answers USB_TRANSACTION_ERROR both
     * when the device never answered the setup packet and when the port
     * it was told to use was not ready, and a second reset is cheap
     * compared to a device left unaddressed.  A refused attempt does not
     * move the slot out of the state Enable Slot left it in, so the
     * command is legal to repeat. */
    for (int attempt = 0; attempt < 2; attempt++) {
        if (attempt) {
            kprintf("  Address Device CC = %u, retrying on port %u\n",
                    (unsigned)cc, (unsigned)port_id);
            /* port_id is a root port number even for devices behind a
             * hub (the slot context wants the root port the hub hangs
             * off), so resetting it here would yank the hub and every
             * device below it.  The downstream port was reset by the hub
             * driver before the port status was read; only a device
             * directly on the root port gets its reset from us. */
            if (depth == 0 && xhci_port_reset(port_id) != 0) break;
        } else if (depth == 0 && !(xhci_portsc(port_id) & PORTSC_PED_BIT)) {
            /* Spec 4.5.4: Address Device is only legal on an enabled
             * port, and a port only enables out of a reset.  Callers
             * reset first; take the reset here when one did not, instead
             * of handing the controller a command a disabled port
             * answers with CC=4. */
            if (xhci_port_reset(port_id) != 0) break;
        }
        if (depth == 0) {
            u32 p = xhci_portsc(port_id);
            /* a reset can settle the link at another speed */
            if (p & PORTSC_CCS_BIT) speed = (u8)((p >> 10) & 0xF);
        }

        TRB *ring = ep0_ring[slot_id];
        for (int i = 0; i < EP0_RING_TRBS; i++) ring[i].param = ring[i].status = ring[i].control = 0;
        ring[EP0_RING_TRBS - 1].param   = (u64)&ring[0];
        ring[EP0_RING_TRBS - 1].control = 1u | (1u << 1) | (TRB_LINK << 10);
        ep0_idx[slot_id] = 0; ep0_cycle[slot_id] = 1;

        memset(in_ctx, 0, CTX_IN_SIZE(ctx_csz));
        ic_icc()->add_flags = (1u << 0) | (1u << 1);

        /* Slot context DW0: LAST_CTX(1) for the control endpoint, the
         * route string and the speed.  The route string packs the hub
         * port numbers from the root port down as four bit nibbles,
         * root-most first, so the controller can resolve devices behind
         * hubs.  DW1 carries the root hub port, DW2 the TT slot/port for
         * low and full speed devices hanging behind a high speed hub. */
        route = 0;
        for (u8 i = 0; i < depth && i < 5; i++)
            route |= ((u32)path[i] & 0xFu) << (4 * i);

        sl = ic_slot();
        sl->dword0  = (1u << 27) | route;
        sl->dword0 |= ((u32)speed << 20);
        sl->dword1  = ((u32)port_id << 16);
        sl->dword2  = (u32)tt_slot | ((u32)tt_port << 8);

        /* EP0 max packet size by speed (spec 6.2.2.1: SS 512, LS 8,
         * FS/HS 64). */
        /* full speed: 8 is safe until the descriptor says otherwise */
        mps = (speed >= 4) ? 512 : (speed == 3 ? 64 : 8);
        e0 = ic_ep(0);
        e0->dword1 = (mps << 16) | (3u << 1) | (4u << 3);
        e0->dword2 = (u32)(u64)&ep0_ring[slot_id][0] | 1;
        e0->dword3 = (u32)((u64)&ep0_ring[slot_id][0] >> 32);
        e0->dword4 = 8;

        dcbAA[slot_id] = (u64)(u64)oc_slot(slot_id);

        xhci_send_command(TRB_ADDRESS_DEVICE, slot_id,
                          (u32)(u64)in_ctx,
                          (u32)((u64)in_ctx >> 32), 0);
        u64 cmd_trb = last_cmd_trb;
        log_progress_tick();

        TRB evt;
        if (xhci_wait_event_param(TRB_CMD_COMPLETION, cmd_trb, &evt) != 0) {
            log_progress_fail("xhci address device", "timeout");
            return -1;
        }
        cc = (u8)((evt.status >> 24) & 0xFF);
        if (cc == XHCI_CC_SUCCESS) {
            log_progress_ok("xhci address device");
            pit_msleep(10);             /* SetAddress recovery time */
            return 0;
        }
        /* anything but a silent device is a layout or state problem a
         * second reset will not change */
        if (cc != XHCI_CC_USB_TX_ERROR) break;
    }

    /* One dump of exactly what we handed the controller, so a completion
     * code can be traced back to the field it rejected: the speed and
     * the EP0 packet size have to agree with PORTSC, LAST_CTX has to
     * match the endpoints we describe, the contexts have to sit at the
     * stride HCCPARAMS1.CSZ announces, and the port itself has to be
     * powered, enabled and holding a device when the command runs. */
    kprintf("  Address Device CC = %u (speed=%u port=%u route=%x mps=%u csz=%u)\n",
            (unsigned)cc, (unsigned)speed, (unsigned)port_id,
            (unsigned)route, (unsigned)mps, (unsigned)xhci_get_csz());
    if (sl && e0)
        kprintf("    slot=%08x %08x %08x %08x ep0=%08x %08x %08x %08x %08x\n",
                sl->dword0, sl->dword1, sl->dword2, sl->dword3,
                e0->dword0, e0->dword1, e0->dword2, e0->dword3, e0->dword4);
    kprintf("    dcbAA[%u]=%p icc=%p sp=%u\n", (unsigned)slot_id,
            (void *)dcbAA[slot_id], (void *)in_ctx,
            (unsigned)xhci_get_scratchpad());
    portsc_line(port_id, xhci_portsc(port_id));
    log_progress_fail("xhci address device", "controller error");
    return -3;
}


int xhci_set_hub_slot(u8 slot_id, u8 speed, u8 nports, u8 tt_think) {
    memset(in_ctx, 0, CTX_IN_SIZE(ctx_csz));

    /* Configure Endpoint replaces the whole device context, so the input
     * one has to mirror what the controller keeps for the slot - the slot
     * context and every endpoint - the way Linux builds it with
     * xhci_slot_copy.  Copying only the slot word leaves the endpoint
     * contexts zeroed, and real controllers reject that with CC=17
     * (Parameter Error); QEMU never checks. */
    memcpy(ic_slot(), oc_slot(slot_id), CTX_OUT_SIZE(ctx_csz));
    ic_icc()->add_flags = (1u << 0);                /* SLOT_FLAG */
    SLOT_CONTEXT *sl = ic_slot();
    sl->dword0 |= (1u << 26);                       /* DEV_HUB */
    sl->dword3 = 0;                                 /* slot state: like after reset */

    /* Above 0.95 the controller wants the hub's port count in the slot
     * context, and below a 1.0 revision - or under a high speed hub -
     * the TT think time as well.  A hub claiming zero ports (the field
     * we never filled) is what made Configure Endpoint come back CC=17
     * on the real controller. */
    if (xhci_get_hciversion() > 0x95) {
        u32 ports = nports ? (u32)nports : 1u;
        sl->dword1 = (sl->dword1 & 0x00FFFFFFu) | (ports << 24);
        if (xhci_get_hciversion() < 0x100 || speed == 2)
            sl->dword2 |= ((u32)(tt_think & 3u)) << 16;
    }

    xhci_send_command(TRB_CONFIGURE_EP, slot_id,
                      (u32)(u64)in_ctx,
                      (u32)((u64)in_ctx >> 32), 0);
    u64 cmd_trb = last_cmd_trb;
    TRB evt;
    if (xhci_wait_event_param(TRB_CMD_COMPLETION, cmd_trb, &evt) != 0) {
        kprintf("  hub slot: configure timeout\n");
        return -1;
    }
    if (((evt.status >> 24) & 0xFF) != XHCI_CC_SUCCESS) {
        kprintf("  hub slot: configure CC=%u\n",
                (unsigned)((evt.status >> 24) & 0xFF));
        return -2;
    }
    return 0;
}


int xhci_get_device_descriptor(u8 slot_id, u8 *buf, u16 len) {
    log_progress_start("xhci get descriptor");
    u8 setup[8] = { 0x80, 0x06, 0x00, 0x01, 0x00, 0x00,
                    (u8)(len & 0xFF), (u8)(len >> 8) };
    if (xhci_ep0_transfer(slot_id, setup, buf, len) != 0) {
        log_progress_fail("xhci get descriptor", "transfer failed");
        return -1;
    }
    log_progress_ok("xhci get descriptor");
    return 0;
}

int xhci_get_config_descriptor(u8 slot_id, u8 *buf, u16 len) {
    log_progress_start("xhci get config");
    u8 setup[8] = { 0x80, 0x06, 0x00, 0x02, 0x00, 0x00,
                    (u8)(len & 0xFF), (u8)(len >> 8) };
    if (xhci_ep0_transfer(slot_id, setup, buf, len) != 0) {
        log_progress_fail("xhci get config", "transfer failed");
        return -1;
    }
    log_progress_ok("xhci get config");
    return 0;
}

int xhci_set_configuration(u8 slot_id, u8 config_value) {
    log_progress_start("xhci set config");
    u8 setup[8] = { 0x00, 0x09, config_value, 0x00, 0x00, 0x00, 0x00, 0x00 };
    if (xhci_ep0_no_data(slot_id, setup) != 0) {
        log_progress_fail("xhci set config", "transfer failed");
        return -1;
    }
    log_progress_ok("xhci set config");
    return 0;
}


int xhci_configure_endpoint_in(u8 slot_id, u8 dci, u8 ep_type,
                               u16 maxpacket, void *ring_ptr, u8 interval)
{
    memset(in_ctx, 0, CTX_IN_SIZE(ctx_csz));
    ic_icc()->add_flags = (1u << 0) | (1u << dci);


    SLOT_CONTEXT *sl = ic_slot();
    *sl = *oc_slot(slot_id);
    /* Context Entries is the index of the last valid context: the DCI */
    u32 entries = (oc_slot(slot_id)->dword0 >> 27) & 0x1F;
    if (dci > entries) entries = dci;
    sl->dword0 = (sl->dword0 & ~(0x1Fu << 27)) | (entries << 27);

    int ep_idx = dci - 1;
    EP_CONTEXT *ep = ic_ep(ep_idx);
    ep->dword0 = ((u32)interval << 16);
    ep->dword1 = ((u32)maxpacket << 16)
               | (3u << 1)
               | ((u32)ep_type << 3);
    ep->dword2 = (u32)(u64)ring_ptr | 1;
    ep->dword3 = (u32)((u64)ring_ptr >> 32);
    /* Max ESIT Payload | Average TRB Length: real schedulers need both */
    ep->dword4 = ((u32)maxpacket << 16) | maxpacket;

    xhci_send_command(TRB_CONFIGURE_EP, slot_id,
                      (u32)(u64)in_ctx,
                      (u32)((u64)in_ctx >> 32), 0);
    u64 cmd_trb = last_cmd_trb;
    TRB evt;
    if (xhci_wait_event_param(TRB_CMD_COMPLETION, cmd_trb, &evt) != 0) return -1;
    if (((evt.status >> 24) & 0xFF) != XHCI_CC_SUCCESS) return -2;
    return 0;
}


int xhci_configure_bulk(u8 slot_id, u8 in_dci, u16 in_mps, void *in_ring, u8 out_dci, u16 out_mps, void *out_ring) {
    memset(in_ctx, 0, CTX_IN_SIZE(ctx_csz));
    ic_icc()->add_flags = (1u << 0) | (1u << in_dci) | (1u << out_dci);
    SLOT_CONTEXT *sl = ic_slot();
    *sl = *oc_slot(slot_id);
    u32 entries = in_dci > out_dci ? in_dci : out_dci; if (entries > 31) entries = 31;
    sl->dword0 = (sl->dword0 & ~(0x1Fu << 27)) | (entries << 27);
    int in_idx = in_dci - 1;
    EP_CONTEXT *iep = ic_ep(in_idx);
    iep->dword1 = ((u32)in_mps << 16) | (3u << 1) | (6u << 3);
    iep->dword2 = (u32)(u64)in_ring | 1;
    iep->dword3 = (u32)((u64)in_ring >> 32);
    iep->dword4 = in_mps;
    int out_idx = out_dci - 1;
    EP_CONTEXT *oep = ic_ep(out_idx);
    oep->dword1 = ((u32)out_mps << 16) | (3u << 1) | (2u << 3);
    oep->dword2 = (u32)(u64)out_ring | 1;
    oep->dword3 = (u32)((u64)out_ring >> 32);
    oep->dword4 = out_mps;
    xhci_send_command(TRB_CONFIGURE_EP, slot_id, (u32)(u64)in_ctx, (u32)((u64)in_ctx >> 32), 0);
    u64 cmd_trb = last_cmd_trb;
    TRB evt;
    if (xhci_wait_event_param(TRB_CMD_COMPLETION, cmd_trb, &evt) != 0) return -1;
    if (((evt.status >> 24) & 0xFF) != XHCI_CC_SUCCESS) return -2;
    return 0;
}

int xhci_bulk_transfer(u8 slot_id, u8 dci, void *buf, u32 len, int dir_in, TRB *ring, u32 ring_trbs, u32 *idx, u8 *cycle) {
    (void)dir_in;
    /* The last slot of the segment is reserved for the link TRB, so
     * wrap before writing the normal TRB when it would land there. */
    if (*idx >= ring_trbs - 1) {
        ring[ring_trbs - 1].param   = (u64)(u64)&ring[0];
        ring[ring_trbs - 1].control = (u32)*cycle | (1u << 1) | (TRB_LINK << 10);
        *idx = 0;
        *cycle ^= 1;
    }
    TRB *trb = &ring[*idx];
    trb->param   = (u64)(u64)buf;
    trb->status  = len;
    trb->control = (TRB_NORMAL << 10) | (1u << 5) | (u32)*cycle;
    (*idx)++;
    u64 trb_addr = (u64)(u64)trb;
    u32 dboff = xhci_get_dboff();
    *(volatile u32 *)((u8 *)(u64)xhci_get_base() + dboff + 4 * slot_id) = dci;
    mb();
    TRB evt;
    if (xhci_wait_event_trb(slot_id, dci, trb_addr, &evt) != 0) return -1;
    u8 cc = (u8)((evt.status >> 24) & 0xFF);
    if (cc != XHCI_CC_SUCCESS && cc != 13) return -2;
    return 0;
}

u32 xhci_portsc(u8 port) {
    if (!port) return 0;
    return rd32(op_base + 0x400 + (port - 1) * 0x10);
}

int xhci_port_reset(u8 port) {
    if (!port) return -1;
    u32 addr = op_base + 0x400 + (u32)(port - 1) * 0x10;

    u32 v = rd32(addr);
    if (!(v & PORTSC_CCS_BIT)) return -1;       /* nothing connected */

    wr32(addr, (v & ~PORTSC_WMASK) | PORTSC_PRC_BIT);   /* drop a stale PRC */
    int t;
    for (t = 0; t < 50 && (rd32(addr) & PORTSC_PRC_BIT); t++)
        pit_msleep(1);
    if (t == 50)
        kprintf("  port %u: stale reset change never cleared\n",
                (unsigned)port);

    wr32(addr, (rd32(addr) & ~PORTSC_WMASK) | PORTSC_PR_BIT);   /* set PR */
    for (t = 0; t < 100; t++) {                 /* up to 1 s         */
        u32 p = rd32(addr);
        if (p & PORTSC_PRC_BIT) {               /* PRC: reset done   */
            wr32(addr, (p & ~PORTSC_WMASK) | PORTSC_PRC_BIT);  /* ack */
            break;
        }
        pit_msleep(10);
    }
    if (t == 100) return -1;

    u32 after = rd32(addr);
    u32 spd = (after >> 10) & 0xFu;
    if (!(after & PORTSC_CCS_BIT) || !(after & PORTSC_PED_BIT) ||
        !(after & PORTSC_PP_BIT) || spd == 0) {
        /* A port that comes out of reset without power, without the
         * device still there, without being enabled or without a speed
         * the controller can name cannot carry the setup packet the
         * Address Device command is about to send, and the controller
         * reports that as a silent device. */
        kprintf("  port %u: port not usable after reset\n", (unsigned)port);
        portsc_line(port, after);
    }

    /* USB 2.0 recovery time after reset: the device is still coming out
     * of reset and will not answer at its default address yet.  The xHCI
     * spec leaves that interval to software (section 4.6.4), so wait it
     * out here instead of handing the controller a command aimed at a
     * device that is not ready - QEMU resets instantly and hides this. */
    pit_msleep(100);
    return 0;
}

/* A controller with a port power switch (HCSPARAMS2.PSW) leaves its
 * ports unpowered after a controller reset, and an unpowered port never
 * enables no matter how well the device is seated.  The hub driver
 * powers every port before it looks at any of them; we do the same. */
static void xhci_power_ports(void) {
    u8 n = xhci_get_max_ports();
    u32 on = 0;
    for (u8 i = 1; i <= n; i++) {
        u32 addr = op_base + 0x400 + (u32)(i - 1) * 0x10;
        u32 p = rd32(addr);
        if (p & PORTSC_PP_BIT) continue;
        wr32(addr, (p & ~PORTSC_WMASK) | PORTSC_PP_BIT);
        on++;
    }
    if (on)
        kprintf("  xhci: powered %u of %u ports\n",
                (unsigned)on, (unsigned)n);
}

/* One line per port worth looking at: every connected port, plus any
 * port that is enabled, unpowered or parked in a link state an idle
 * healthy port never has.  Told apart this way, a device that does not
 * answer and a port that never came up stop looking the same. */
static void xhci_dump_ports(void) {
    u8 n = xhci_get_max_ports();
    u32 conn = 0;
    for (u8 i = 1; i <= n; i++) {
        u32 p = xhci_portsc(i);
        u32 ccs = p & PORTSC_CCS_BIT;
        u32 ped = p & PORTSC_PED_BIT;
        u32 pp  = p & PORTSC_PP_BIT;
        u32 pls = (p >> 5) & 0xFu;
        if (ccs) conn++;
        /* idle and healthy: nothing there, not enabled, powered, link
         * state U0, Disabled or RxDetect - the states an unused port
         * parks in.  Anything else (Polling without a device, U1-U3,
         * Inactive, HotReset, Compliance) is worth a line. */
        if (!ccs && !ped && pp && (pls == 0 || pls == 4 || pls == 5)) continue;
        portsc_line(i, p);
    }
    kprintf("  ports: %u total, %u connected\n",
            (unsigned)n, (unsigned)conn);
}

void xhci_scan_ports(void) {
    serial_puts("  scanning ports...\n");
    u8 max_ports = xhci_get_max_ports();
    for (u8 i = 1; i <= max_ports; i++) {
        u32 portsc = rd32(op_base + 0x400 + (i - 1) * 0x10);
        if (portsc & 1) {
            u32 speed = (portsc >> 10) & 0xF;
            kprintf("  port %u connected, speed=%u\n", (unsigned)i, (unsigned)speed);
            xhci_scan_ports_result = (u16)((speed << 8) | i);
            return;
        }
    }
    serial_puts("  no device connected\n");
}

void xhci_dump_event(TRB *evt) {
    kprintf("  evt.param  = 0x%016lx\n", evt->param);
    kprintf("  evt.status = 0x%08x\n", evt->status);
    kprintf("  evt.ctrl   = 0x%08x\n", evt->control);
}


/* Take the controller away from the firmware (USB Legacy Support). Until
 * then SMM keeps driving it for PS/2 emulation and fights with us. */
static void xhci_bios_handoff(void) {
    u32 off = (rd32(0x10) >> 16) << 2;
    for (int guard = 0; off && guard < 64; guard++) {
        u32 cap = rd32(off);
        if ((cap & 0xFF) == 1) {
            if (cap & (1u << 16)) {                     /* BIOS owns it */
                wr32(off, cap | (1u << 24));
                if (wait_bits(off, 1u << 16, 0, 1000) != 0) {
                    kprintf("  xhci: firmware kept the controller, forcing\n");
                    wr32(off, rd32(off) & ~(1u << 16));
                }
            }
            /* all SMIs off, pending ones acknowledged */
            u32 ctl = rd32(off + 4);
            ctl &= (7u << 1) | (0xFFu << 5) | (7u << 17);
            wr32(off + 4, ctl | (7u << 29));
            return;
        }
        u32 next = (cap >> 8) & 0xFF;
        if (!next) break;
        off += next << 2;
    }
}

static int xhci_reset(void) {
    op_base = xhci_get_caplength();
    log_progress_start("xhci reset");
    xhci_bios_handoff();
    wr32(op_base + 0x00, rd32(op_base + 0x00) & ~1u);       /* stop first */
    (void)wait_bits(op_base + 0x04, 1u, 1u, 100);           /* HCHalted   */
    wr32(op_base + 0x00, rd32(op_base + 0x00) | (1u << 1));
    pit_msleep(2);              /* Intel: no register access right away */
    log_progress_tick();
    if (wait_bits(op_base + 0x00, 1u << 1, 0, 1000) != 0) {
        log_progress_fail("xhci reset", "HCRST stuck");
        kprintf("  xhci: usbcmd=%08x usbsts=%08x (reset never ran)\n",
                rd32(op_base + 0x00), rd32(op_base + 0x04));
        return -1;
    }
    if (wait_bits(op_base + 0x04, 1u << 11, 0, 1000) != 0) {
        log_progress_fail("xhci reset", "CNR stuck");
        kprintf("  xhci: usbcmd=%08x usbsts=%08x\n",
                rd32(op_base + 0x00), rd32(op_base + 0x04));
        return -1;
    }
    log_progress_ok("xhci reset");
    return 0;
}

/* An xHC that reports scratchpad buffers keeps saved state in memory it
 * expects us to own: DCBAA[0] then holds the address of an array with
 * one pointer per buffer, and every buffer is one Pagesize register wide
 * (that register counts 4 KB pages, so a value of 1 means 4 KB).  With
 * DCBAA[0] left at zero the controller has nowhere to put that state and
 * writes it to physical address zero instead. */
static int xhci_setup_scratchpad(void) {
    u16 n = xhci_get_scratchpad();
    if (!n) return 0;
    u32 pages = xhci_get_pagesize() & 0xFFFFu;
    if (pages == 0 || (pages & (pages - 1)) != 0) pages = 1;    /* 4 KB */
    u64 bytes = (u64)pages << 12;
    u64 base = (scratch_next + bytes - 1) & ~(bytes - 1);
    u64 array = base;                                   /* up to 2 pages */
    base += (2 * 4096 + bytes - 1) & ~(bytes - 1);
    if (base + n * bytes > XHCI_DMA_END) return -1;
    u64 *sp = (u64 *)array;
    for (u16 i = 0; i < n; i++, base += bytes) {
        memset((void *)base, 0, bytes);
        sp[i] = base;
    }
    scratch_next = base;
    dcbAA[0] = array;
    kprintf("  xhci: %u scratchpad buffers x %u bytes\n", (unsigned)n, (unsigned)bytes);
    return 0;
}

static int xhci_setup_dcbaa(void) {
    for (int i = 0; i < DCBAA_SIZE; i++) dcbAA[i] = 0;
    if (xhci_setup_scratchpad() != 0) {
        kprintf("  xhci: scratchpad out of memory\n");
        return -1;
    }
    log_progress_start("xhci dcbaa");
    wr64(op_base + 0x30, (u64)(u64)dcbAA);
    log_progress_tick();
    log_progress_ok("xhci dcbaa");
    return 0;
}

static void xhci_setup_command_ring(void) {
    log_progress_start("xhci cmd ring");
    for (int i = 0; i < CMD_RING_TRBS; i++)
        cmd_ring[i].param = cmd_ring[i].status = cmd_ring[i].control = 0;
    cmd_ring[CMD_RING_TRBS - 1].param   = (u64)&cmd_ring[0];
    cmd_ring[CMD_RING_TRBS - 1].control = 1u | (1u << 1) | (TRB_LINK << 10);
    wr64(op_base + 0x18, (u64)(u64)&cmd_ring[0] | 1u);
    cmd_ring_idx = 0;
    cmd_ring_cycle = 1;
    log_progress_tick();
    log_progress_ok("xhci cmd ring");
}

static void xhci_setup_event_ring(void) {
    log_progress_start("xhci evt ring");
    for (int i = 0; i < EVT_RING_TRBS; i++)
        evt_ring[i].param = evt_ring[i].status = evt_ring[i].control = 0;
    erst[0] = (u64)&evt_ring[0];
    erst[1] = EVT_RING_TRBS;
    u32 ir0 = xhci_get_rtsoff() + 0x20;
    wr32(ir0 + 0x08, 1);
    wr64(ir0 + 0x10, (u64)(u64)&erst[0]);
    wr64(ir0 + 0x18, (u64)(u64)&evt_ring[0]);
    wr32(op_base + 0x00, rd32(op_base + 0x00) | (1u << 2));
    evt_ring_idx = 0;
    evt_ring_cycle = 1;
    log_progress_tick();
    log_progress_ok("xhci evt ring");
}

static void xhci_config(void) {
    log_progress_start("xhci config");
    u32 slots = xhci_get_max_slots();
    if (slots > SLOT_CTX_MAX) slots = SLOT_CTX_MAX;
    wr32(op_base + 0x38, slots);            /* CONFIG.MaxSlotsEn */
    log_progress_ok("xhci config");
}

static void xhci_run(void) {
    log_progress_start("xhci run");
    wr32(op_base + 0x00, rd32(op_base + 0x00) | 1u);
    if (wait_bits(op_base + 0x04, 1u, 0, 100) != 0) {
        log_progress_fail("xhci run", "HCH stuck"); return;
    }
    log_progress_ok("xhci run");
}

int xhci_rings_init(void) {
    if (xhci_reset() != 0) return -1;
    for (u32 i = 0; i < DCBAA_SIZE; i++) { ep0_idx[i] = 0; ep0_cycle[i] = 1; }
    if (xhci_context_init() != 0) return -1;
    if (xhci_setup_dcbaa() != 0) return -1;
    xhci_setup_command_ring();
    xhci_setup_event_ring();
    xhci_config();
    xhci_run();
    /* Power the ports, then give them the debounce interval a hub driver
     * would: right after a controller reset the connections are still
     * settling and a port scanned too early reports a device that has
     * not stabilised yet. */
    xhci_power_ports();
    pit_msleep(200);
    xhci_dump_ports();
    return 0;
}

void xhci_rings_dump(void) {
    kprintf("  dcbAA     = 0x%p\n", (void *)dcbAA);
    kprintf("  cmd_ring  = 0x%p\n", (void *)cmd_ring);
    kprintf("  evt_ring  = 0x%p\n", (void *)evt_ring);
    kprintf("  erst      = 0x%p\n", (void *)erst);
}

/* Full speed only: read bMaxPacketSize0 and tell the controller (Evaluate
 * Context). Without it an 8 byte device truncates every descriptor. */
int xhci_update_ep0_mps(u8 slot_id, u8 speed) {
    static u8 head[8] __aligned(64);
    if (speed != 1) return 0;
    u8 setup[8] = { 0x80, 0x06, 0x00, 0x01, 0x00, 0x00, 8, 0 };
    if (xhci_ep0_transfer(slot_id, setup, head, 8) != 0) return -1;
    u32 mps = head[7];
    if (mps != 16 && mps != 32 && mps != 64) return 0;
    memset(in_ctx, 0, CTX_IN_SIZE(ctx_csz));
    ic_icc()->add_flags = 1u << 1;
    EP_CONTEXT *e = ic_ep(0);
    *e = *oc_ep(slot_id, 0);
    e->dword0 = 0;
    e->dword1 = (mps << 16) | (3u << 1) | (4u << 3);
    xhci_send_command(13 /* Evaluate Context */, slot_id,
                      (u32)(u64)in_ctx, (u32)((u64)in_ctx >> 32), 0);
    TRB evt;
    if (xhci_wait_event_param(TRB_CMD_COMPLETION, last_cmd_trb, &evt) != 0) return -1;
    return ((evt.status >> 24) & 0xFF) == XHCI_CC_SUCCESS ? 0 : -1;
}
