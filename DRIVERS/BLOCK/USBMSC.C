#include "XHCI.H"
#include "USBMSC.H"
#include "XHCI.H"
#include "XHCI_RING.H"
#include "SERIAL.H"
#include "PRINTF.H"
#include "STRING.H"
#include "IO.H"
#include "PIT.H"

#define CBW_SIG 0x43425355u
#define CSW_SIG 0x53425355u

#define SCSI_TEST_UNIT_READY 0x00
#define SCSI_REQUEST_SENSE   0x03
#define SCSI_INQUIRY         0x12
#define SCSI_READ_CAPACITY10 0x25
#define SCSI_READ10          0x28
#define SCSI_WRITE10         0x2A
#define SCSI_SYNC_CACHE      0x35

#define MSC_CLASS    8
#define MSC_SUBCLASS 6
#define MSC_PROTO_BOT 0x50

#define BULK_RING_TRBS TRB_BULK_RING_TRBS

typedef struct {
    u32 sig;
    u32 tag;
    u32 data_len;
    u8  flags;
    u8  lun;
    u8  cb_len;
    u8  cb[16];
} __packed CBW;

typedef struct {
    u32 sig;
    u32 tag;
    u32 residue;
    u8  status;
} __packed CSW;

static int   ready = 0;
static u8    slot = 0;
static u8    in_dci = 0, out_dci = 0;
static u16   in_mps = 512, out_mps = 512;
static u32   tag = 1;
static u32   block_count = 0, block_size = 512;
static u8    msc_status;               /* last CSW status, for the log */

static TRB   in_ring[BULK_RING_TRBS] __aligned(64);
static TRB   out_ring[BULK_RING_TRBS] __aligned(64);
static u32   in_idx = 0, out_idx = 0;
static u8    in_cycle = 1, out_cycle = 1;

static u8    cbw_buf[64] __aligned(64);
static u8    csw_buf[64] __aligned(64);
static u8    data_buf[512] __aligned(64);

int  msc_ready(void)      { return ready; }
u32  msc_block_count(void){ return block_count; }
u32  msc_block_size(void) { return block_size; }

static int msc_ctrl;            /* the controller the stick hangs on */

static int bulk(u8 dci, void *buf, u32 len, int in, TRB *ring, u32 *idx, u8 *cycle) {
    int saved = xhci_current();
    xhci_select(msc_ctrl);
    int rc = xhci_bulk_transfer(slot, dci, buf, len, in, ring, BULK_RING_TRBS, idx, cycle);
    xhci_select(saved);
    return rc;
}
static int bulk_out(void *buf, u32 len) {
    return bulk(out_dci, buf, len, 0, out_ring, &out_idx, &out_cycle);
}
static int bulk_in(void *buf, u32 len) {
    return bulk(in_dci, buf, len, 1, in_ring, &in_idx, &in_cycle);
}

/* Which part of the Bulk-Only Transport gave up.  QEMU answers every
 * command, so a failure here only ever happens on real hardware and the
 * serial log is the only place to see it: name the phase instead of
 * returning a number nobody can map back to a wire event. */
static const char *msc_phase(int rc) {
    switch (rc) {
    case -1: return "command not accepted by the controller";
    case -2: return "data phase";
    case -3: return "status not read";
    case -4: return "bad status signature";
    case -5: return "status tag mismatch";
    case -6: return "device reported an error";
    default: return "ok";
    }
}

static void msc_log_fail(const u8 *cb, int rc, unsigned status) {
    kprintf("  MSC: cmd 0x%02x failed: %s", (unsigned)cb[0], msc_phase(rc));
    if (rc == -6) kprintf(" (status %u)", status);
    kprintf("\n");
}

static int scsi_cmd(const u8 *cb, u8 cb_len, void *data, u32 data_len, int dir_in, u8 lun) {
    CBW *cbw = (CBW *)cbw_buf;
    memset(cbw, 0, sizeof(CBW));
    cbw->sig = CBW_SIG;
    cbw->tag = tag++;
    cbw->data_len = data_len;
    cbw->flags = dir_in ? 0x80 : 0x00;
    cbw->lun = lun;
    cbw->cb_len = cb_len;
    for (int i = 0; i < cb_len && i < 16; i++) cbw->cb[i] = cb[i];

    int rc = 0;
    if (bulk_out(cbw, sizeof(CBW)) != 0) rc = -1;
    else if (data_len > 0) {
        rc = dir_in ? bulk_in(data, data_len) : bulk_out(data, data_len);
        if (rc != 0) rc = -2;
    }
    if (rc == 0) {
        memset(csw_buf, 0, sizeof(CSW));
        if (bulk_in(csw_buf, sizeof(CSW)) != 0) rc = -3;
        else {
            CSW *csw = (CSW *)csw_buf;
            if (csw->sig != CSW_SIG) rc = -4;
            else if (csw->tag != cbw->tag) rc = -5;
            else if (csw->status != 0) { msc_status = csw->status; rc = -6; }
        }
    }
    if (rc != 0) msc_log_fail(cb, rc, msc_status);
    return rc;
}

static int scsi_test_unit_ready(u8 lun) {
    u8 cb[6] = { SCSI_TEST_UNIT_READY, lun,0,0,0,0 };
    return scsi_cmd(cb, 6, 0, 0, 0, lun);
}

static int scsi_request_sense(u8 lun) {
    u8 cb[6] = { SCSI_REQUEST_SENSE, lun,0,0,18,0 };
    u8 sense[18]; memset(sense,0,sizeof(sense));
    return scsi_cmd(cb, 6, sense, 18, 1, lun);
}

static int scsi_inquiry(u8 lun) {
    u8 cb[6] = { SCSI_INQUIRY, lun,0,0,36,0 };
    memset(data_buf,0,36);
    return scsi_cmd(cb, 6, data_buf, 36, 1, lun);
}

static int scsi_read_capacity(u8 lun) {
    u8 cb[10] = { SCSI_READ_CAPACITY10, lun,0,0,0,0,0,0,0,0 };
    u8 resp[8]; memset(resp,0,sizeof(resp));
    int rc = scsi_cmd(cb, 10, resp, 8, 1, lun);
    if (rc != 0) return rc;
    u32 last = ((u32)resp[0]<<24)|((u32)resp[1]<<16)|((u32)resp[2]<<8)|resp[3];
    u32 bsize= ((u32)resp[4]<<24)|((u32)resp[5]<<16)|((u32)resp[6]<<8)|resp[7];
    block_count = last + 1;
    block_size = bsize ? bsize : 512;
    return 0;
}

int msc_read_sectors(u32 lba, u32 count, void *buf) {
    if (!ready) return -1;
    u8 *out = (u8 *)buf;
    for (u32 s = 0; s < count; s++) {
        u32 cur = lba + s;
        u8 cb[10] = { SCSI_READ10, 0,
            (u8)(cur>>24),(u8)(cur>>16),(u8)(cur>>8),(u8)cur,
            0,0,1,0 };
        int rc = scsi_cmd(cb, 10, out + s * block_size, block_size, 1, 0);
        if (rc != 0) return rc;
    }
    return 0;
}

int msc_write_sectors(u32 lba, u32 count, const void *buf) {
    if (!ready) return -1;
    const u8 *in = (const u8 *)buf;
    for (u32 s = 0; s < count; s++) {
        u32 cur = lba + s;
        u8 cb[10] = { SCSI_WRITE10, 0,
            (u8)(cur>>24),(u8)(cur>>16),(u8)(cur>>8),(u8)cur,
            0,0,1,0 };
        int rc = scsi_cmd(cb, 10, (void *)(in + s * block_size), block_size, 0, 0);
        if (rc != 0) return rc;
    }
    return 0;
}

int msc_flush(void) {
    if (!ready) return 0;
    u8 cb[10] = { SCSI_SYNC_CACHE, 0,0,0,0,0,0,0,0,0 };
    return scsi_cmd(cb, 10, 0, 0, 0, 0);
}

/* Claim a device whose configuration carries the mass storage BOT
 * interface.  The slot is already addressed by the probe walk - on a
 * root port or behind a hub - so only the interface is set up here.
 * The old separate pass re-addressed root ports only, which is why a
 * stick plugged behind a hub was never found.
 * Returns -1 when the configuration holds no BOT interface (the caller
 * releases the slot, there is nothing to come back to), -2 when it does
 * but the stick would not answer: the caller then reports the port
 * failed, so the rescan resets and re-enumerates it a moment later -
 * a second go is what a stick that was still powering up needs, and
 * QEMU, which answers at once, never shows either case. */
int msc_bind(u8 s, const u8 *cfg, u16 len) {
    int is_msc = 0;
    u8  in_d = 0, out_d = 0; u16 in_m = 512, out_m = 512;
    const u8 *p = cfg, *end = cfg + len;
    while (p + 2 <= end) {
        u8 dlen = p[0], dtype = p[1];
        if (dlen == 0 || p + dlen > end) break;
        if (dtype == 4) { is_msc = (p[5] == MSC_CLASS && p[6] == MSC_SUBCLASS && p[7] == MSC_PROTO_BOT); }
        else if (dtype == 5) {
            u8 ea = p[2]; u8 attr = p[3] & 0x03; u16 mps = (u16)(p[4] | (p[5] << 8)) & 0x7FF;
            u8 dci = (u8)((ea & 0x0F) * 2 + ((ea & 0x80) ? 1 : 0));
            if (is_msc && attr == 2) {
                if (ea & 0x80) { in_d = dci; in_m = mps; }
                else { out_d = dci; out_m = mps; }
            }
        }
        p += dlen;
    }
    if (!is_msc || !in_d || !out_d) return -1;
    if (xhci_set_configuration(s, cfg[5]) != 0) return -2;   /* settling */

    msc_ctrl = xhci_current();
    slot = s; in_dci = in_d; out_dci = out_d; in_mps = in_m; out_mps = out_m;
    in_idx = out_idx = 0; in_cycle = out_cycle = 1;

    for (int i = 0; i < BULK_RING_TRBS; i++) { in_ring[i].param=in_ring[i].status=in_ring[i].control=0; out_ring[i].param=out_ring[i].status=out_ring[i].control=0; }
    in_ring[BULK_RING_TRBS-1].param = (u64)&in_ring[0]; in_ring[BULK_RING_TRBS-1].control = 1u|(1u<<1)|(6u<<10);
    out_ring[BULK_RING_TRBS-1].param = (u64)&out_ring[0]; out_ring[BULK_RING_TRBS-1].control = 1u|(1u<<1)|(6u<<10);

    if (xhci_configure_bulk(slot, in_dci, in_mps, in_ring, out_dci, out_mps, out_ring) != 0) {
        kprintf("  MSC: configure bulk failed\n");
        return -2;
    }

    /* A stick is still inside its own power-on sequence when the first
     * command reaches it: TEST_UNIT_READY answers "not ready" for a
     * second or two on real hardware while QEMU replies at once, so the
     * old tight loop burned all five attempts inside a millisecond and
     * went on to register a disk with an unknown capacity - zero blocks.
     * Each step now waits between attempts and says what it got, so a
     * serial trace from a machine that refuses to mount names the step
     * that stopped answering instead of leaving nothing at all. */
    block_count = 0;
    block_size  = 512;

    int ready_tur = 0;
    for (int i = 0; i < 4; i++) {
        int rc = scsi_test_unit_ready(0);
        if (rc == 0) { ready_tur = 1; break; }
        kprintf("  MSC: unit not ready (%s), try %d\n", msc_phase(rc), i + 1);
        scsi_request_sense(0);
        pit_msleep(250);
    }
    if (!ready_tur) kprintf("  MSC: unit never reported ready, trying capacity anyway\n");

    int inq = -1;
    for (int i = 0; i < 2; i++) {
        inq = scsi_inquiry(0);
        if (inq == 0) break;
        pit_msleep(250);
    }
    if (inq == 0) {
        static char vend[9], prod[17];
        memcpy(vend, data_buf + 8, 8);  vend[8]  = 0;
        memcpy(prod, data_buf + 16, 16); prod[16] = 0;
        for (int i = 7; i >= 0 && vend[i] == ' '; i--) vend[i] = 0;
        for (int i = 15; i >= 0 && prod[i] == ' '; i--) prod[i] = 0;
        kprintf("  MSC: %s %s\n", vend, prod);
    } else {
        kprintf("  MSC: inquiry failed (%s)\n", msc_phase(inq));
    }

    int cap = -1;
    for (int i = 0; i < 3; i++) {
        cap = scsi_read_capacity(0);
        if (cap == 0 && block_count) break;
        kprintf("  MSC: read capacity failed (%s), try %d\n",
                msc_phase(cap), i + 1);
        scsi_request_sense(0);
        pit_msleep(350);
    }
    if (cap != 0 || block_count == 0) {
        /* No capacity, no disk: registering it anyway would hand the
         * shell a volume whose first read fails, and the port rescan
         * gets another three goes at the same stick. */
        kprintf("  MSC: no capacity (blocks=%u), retrying the port\n",
                (unsigned)block_count);
        return -2;
    }

    ready = 1;
    serial_puts("  USB-MSC ready  blocks="); serial_dec(block_count); serial_puts(" size="); serial_dec(block_size); serial_puts("\n");
    return 0;
}
