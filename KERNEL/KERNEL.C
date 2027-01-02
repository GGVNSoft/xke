#include "INBV.H"
#include "GRFX.H"
#include "TYPES.H"
#include "STRING.H"
#include "IDT.H"
#include "PIC.H"
#include "PIT.H"
#include "SERIAL.H"
#include "LOGGER.H"
#include "CONSOLE.H"
#include "VIDEO.H"
#include "PCI.H"
#include "PRINTF.H"
#include "PCI_IDS.H"
#include "XHCI.H"
#include "XHCI_RING.H"
#include "XHCI_HID.H"
#include "SHELL.H"
#include "PS2.H"
#include "FAT32.H"
#include "USBMSC.H"
#include "ATA.H"
#include "NVME.H"
#include "BLKDEV.H"
#include "VFS.H"
#include "IO.H"
#include "SCHED.H"
#include "XDRV.H"
#include "NET.H"
#include "AUTH.H"
#include "SSHSRV.H"
#include "ACPI.H"

typedef struct {
    u64 fb_addr;
    u32 width;
    u32 height;
    u32 pitch;
    u32 bpp;
    u64 rsdp;           /* ACPI root pointer from the loader */
} BOOT_INFO;

void kernel_main(BOOT_INFO *info);
void (*kernel_main_ptr)(BOOT_INFO *) = kernel_main;

#include "FONT_REGS.H"


/* ---- USB device tree scan --------------------------------------------
 * A root port may hold a hub, and a hub may hold the keyboard, so the
 * scan walks the whole tree.  Route strings (hub port numbers packed
 * as four bit nibbles) and the transaction translator pointers let the
 * xHCI controller resolve devices that do not hang off a root port
 * directly.  The keyboard keeps its slot addressed; every other device
 * is released for the mass storage pass. */

#define USB_PATH_MAX 5            /* route string: five nibbles         */

static u8 usb_desc[18];           /* descriptor workspaces, shared by   */
static u8 usb_cfg[1024];           /* the recursive probes               */

/* bInterval -> xHCI interval (2^n * 125 us) */
static u8 usb_ep_interval(u8 speed, u8 raw) {
    if (speed >= 3) return (raw >= 1 && raw <= 16) ? (u8)(raw - 1) : 6;
    u32 units = (u32)(raw ? raw : 10) * 8;          /* frames -> 125 us */
    u8 n = 3;
    while (n < 10 && (2u << n) <= units) n++;
    return n;
}

/* Class specific control transfers to a hub.  Hub level requests carry
 * the device recipient (0xA0), port level requests the other
 * recipient (0xA3); SET/CLEAR are writes (0x23 / 0x20). */
static int usb_hub_get(u8 slot, u8 rtype, u8 req, u16 value, u16 index,
                       void *data, u16 len)
{
    u8 setup[8] = { rtype, req,
                    (u8)(value & 0xFF), (u8)(value >> 8),
                    (u8)(index & 0xFF), (u8)(index >> 8),
                    (u8)(len & 0xFF),   (u8)(len >> 8) };
    return xhci_ep0_transfer(slot, setup, data, len);
}

static int usb_hub_set(u8 slot, u8 rtype, u8 req, u16 value, u16 index) {
    u8 setup[8] = { rtype, req,
                    (u8)(value & 0xFF), (u8)(value >> 8),
                    (u8)(index & 0xFF), (u8)(index >> 8),
                    0, 0 };
    return xhci_ep0_no_data(slot, setup);
}

static int usb_probe_node(u8 root_port, u8 speed, const u8 *path, u8 depth,
                          u8 tt_slot, u8 tt_port);

/* The last hub walked by usb_scan_hub: xhci_set_hub_slot needs its port
 * count and TT think time for the slot context of a Configure Endpoint
 * command. */
static u8 hub_nports_seen;
static u8 hub_tt_think;

/* ---- hubs and ports the boot walk cannot wait for ---------------- *
 * The walk visits every port once, which is early: a keyboard sits
 * through its own power-on reset for a second or two, a device behind
 * a hub comes up after the hub itself has settled, and a port that
 * answers the first reset with silence often answers the second one.
 * QEMU has all of that finished before the first instruction, so a
 * single pass looks like enough there.
 *
 * Every hub the walk enters is remembered together with the child
 * ports it has already addressed, and usb_hotplug_poll() - called from
 * the USB HID poll, the one function every UI loop runs - comes back
 * for the rest: children that appeared later, and ports that failed
 * and deserve another try.  A budget keeps a port that reports a
 * connection but never answers from stalling the shell forever, and a
 * working device is never reset again. */
#define USB_PORT_MAX   16
#define USB_HUB_MAX     8
#define USB_TRY_MAX     3
#define USB_RETRY_MS 2000

typedef struct {
    u8  used, ctrl, slot, speed, root_port, depth, tt_slot, tt_port, nports;
    u8  path[USB_PATH_MAX];
    u8  tries[16];                 /* attempts made on each child port */
    u16 seen;                      /* child ports already addressed    */
} usb_hub_t;

static usb_hub_t usb_hubs[USB_HUB_MAX];

/* Remember a hub under its slot so the rescan can walk it again. */
static usb_hub_t *usb_hub_remember(u8 slot, u8 speed, u8 root_port,
                                   const u8 *path, u8 depth,
                                   u8 tt_slot, u8 tt_port) {
    u8 ctrl = (u8)xhci_current();
    int spare = -1;
    for (int i = 0; i < USB_HUB_MAX; i++) {
        usb_hub_t *h = &usb_hubs[i];
        if (h->used) {
            if (h->ctrl == ctrl && h->slot == slot) return h;
            continue;
        }
        if (spare < 0) spare = i;
    }
    if (spare < 0) return 0;       /* full: the rescan just misses it  */
    usb_hub_t *h = &usb_hubs[spare];
    memset(h, 0, sizeof(*h));
    h->used = 1;
    h->ctrl = ctrl;
    h->slot = slot;
    h->speed = speed;
    h->root_port = root_port;
    h->depth = depth;
    h->tt_slot = tt_slot;
    h->tt_port = tt_port;
    for (u8 i = 0; i < depth && i < USB_PATH_MAX; i++) h->path[i] = path[i];
    return h;
}

/* Forget every hub that hung off a root port that is now empty. */
static void usb_hubs_drop_port(u8 root_port) {
    for (int i = 0; i < USB_HUB_MAX; i++)
        if (usb_hubs[i].used && usb_hubs[i].root_port == root_port)
            usb_hubs[i].used = 0;
}

/* Reset one child port of a hub and address whatever is on it; shared
 * by the boot walk and the rescan so the two cannot drift apart. */
static int usb_hub_child(usb_hub_t *self, u8 hub_slot, u8 hub_speed,
                         u8 root_port, const u8 *path, u8 depth,
                         u8 tt_slot, u8 tt_port, u8 p, u16 ps);

/* Walk one hub: read its descriptor, reset every connected downstream
 * port and probe whatever appears there.  Every port is walked even
 * after a keyboard turns up: mass storage may sit next to it. */
static int usb_scan_hub(u8 hub_slot, u8 hub_speed, u8 root_port,
                        const u8 *path, u8 depth, u8 tt_slot, u8 tt_port)
{
    static u8 hdesc[32];
    static u8 st[4];

    /* The hub may need a moment after its set configuration before it
     * answers class requests: retry instead of dropping the subtree. */
    for (int t = 0; t < 3; t++) {
        if (usb_hub_get(hub_slot, 0xA0, 0x06, 0x2900, 0,
                        hdesc, sizeof(hdesc)) == 0) break;
        if (t == 2) {
            kprintf("  hub: descriptor read failed\n");
            return -1;              /* nothing walked: let a retry start
                                     * again from a clean slot        */
        }
        pit_msleep(100);
    }
    u8 nports = hdesc[2];
    if (nports > 15) nports = 15;
    kprintf("  hub: %u ports\n", (unsigned)nports);
    hub_nports_seen = nports;
    hub_tt_think    = (u8)((hdesc[3] >> 5) & 3);   /* wHubCharacteristics 6:5 */

    /* Keep the hub: the idle rescan comes back for its children. */
    usb_hub_t *self = usb_hub_remember(hub_slot, hub_speed, root_port,
                                       path, depth, tt_slot, tt_port);
    if (self) self->nports = nports;

    /* real hubs leave their ports unpowered until asked (QEMU does not) */
    for (u8 p = 1; p <= nports; p++)
        usb_hub_set(hub_slot, 0x23, 0x03, 0x0008, p);       /* PORT_POWER */
    pit_msleep((u32)hdesc[5] * 2 + 150);                    /* power good */

    for (u8 p = 1; p <= nports; p++) {
        if (usb_hub_get(hub_slot, 0xA3, 0x00, 0, p, st, sizeof(st)) != 0) {
            kprintf("  hub port %u: status read failed\n", (unsigned)p);
            if (self && self->tries[p] < 255) self->tries[p]++;
            continue;
        }
        u16 ps = (u16)(st[0] | (st[1] << 8));
        if (!(ps & 0x0001)) {              /* nothing attached: watch it
                                            * again should it turn up   */
            if (self) {
                self->seen &= ~(u16)(1u << p);
                self->tries[p] = 0;
            }
            continue;
        }

        usb_hub_child(self, hub_slot, hub_speed, root_port, path, depth,
                      tt_slot, tt_port, p, ps);
    }
    return 0;
}

/* Address one device, read its descriptors, then either claim it as the
 * boot keyboard, walk it when it is a hub, or release the slot.
 * Returns 1 when the keyboard was found, 0 on a miss, -1 on error. */
static int usb_probe_node(u8 root_port, u8 speed, const u8 *path, u8 depth,
                          u8 tt_slot, u8 tt_port)
{
    u8 s = 0;
    if (xhci_enable_slot(&s) != 0) return -1;
    if (xhci_address_device(s, root_port, speed, path, depth,
                            tt_slot, tt_port) != 0) {
        xhci_disable_slot(s);
        return -1;
    }

    if (xhci_update_ep0_mps(s, speed) != 0)
        kprintf("  port %u: EP0 packet size not read\n", (unsigned)root_port);

    int got = -1;
    for (int i = 0; i < 3; i++) {
        if (xhci_get_device_descriptor(s, usb_desc, 18) == 0) { got = 0; break; }
        pit_msleep(200);
    }
    if (got != 0) { xhci_disable_slot(s); return -1; }

    u8 cfg9[9];
    if (xhci_get_config_descriptor(s, cfg9, 9) != 0) { xhci_disable_slot(s); return -1; }
    u16 total = (u16)(cfg9[2] | (cfg9[3] << 8));
    u16 want  = total > sizeof(usb_cfg) ? (u16)sizeof(usb_cfg) : total;
    if (xhci_get_config_descriptor(s, usb_cfg, want) != 0) { xhci_disable_slot(s); return -1; }

    kprintf("  port %u VID=0x%04x PID=0x%04x class=%u sub=%u proto=%u\n",
            (unsigned)root_port,
            (unsigned)(usb_desc[8]  | (usb_desc[9]  << 8)),
            (unsigned)(usb_desc[10] | (usb_desc[11] << 8)),
            usb_desc[4], usb_desc[5], usb_desc[6]);

    /* A hub may declare its class on the device descriptor, or, when it
     * shares the configuration with other functions (a keyboard or a
     * mouse with an internal hub for its lights and pass-through port),
     * on its interface while the device descriptor stays at class 0.
     * Look at both: an interface-level hub taken for a plain function
     * would have its children - the actual HID devices - never
     * enumerated at all. */
    int is_hub = (usb_desc[4] == 9);
    if (!is_hub) {
        u8 *q = usb_cfg, *qend = usb_cfg + want;
        while (q + 2 <= qend) {
            u8 dlen = q[0], dtype = q[1];
            if (dlen == 0 || q + dlen > qend) break;
            if (dtype == 4 && q[5] == 9) { is_hub = 1; break; }
            q += dlen;
        }
    }

    if (is_hub) {
        /* A hub keeps its slot: the children route through it and low
         * speed devices behind it name it as their translator. */
        if (xhci_set_configuration(s, usb_cfg[5]) != 0)
            kprintf("  hub: set configuration failed\n");
        int rc = usb_scan_hub(s, speed, root_port, path, depth,
                              tt_slot, tt_port);
        if (rc != 0) {
            /* Nothing was walked, so nothing hangs off this slot: give
             * it back, or the retry would address the same device twice
             * and the controller refuses a second slot for it. */
            xhci_disable_slot(s);
            return rc;
        }
        /* Set the hub flag only after the walk: Configure Endpoint is
         * a context command and on the real controller issuing it
         * first took the slot's endpoints down with it - the hub
         * descriptor read that opens the walk then hung until timeout.
         * Nothing in the walk needs the flag before it returns. */
        if (xhci_set_hub_slot(s, speed, hub_nports_seen, hub_tt_think) != 0)
            kprintf("  hub: DEV_HUB update failed\n");
        return 0;
    }

    /* Boot keyboards (3/1/1) and boot mice (3/1/2) only. Other HID
     * functions (RGB controllers, UPS, media keys) use report formats of
     * their own and must not be taken for a keyboard. One device may hold
     * both, e.g. a wireless receiver. */
    int kind = 0, hids = 0, hid_err = 0;
    u8  iface = 0;
    u8  *p = usb_cfg, *end = usb_cfg + want;
    while (p + 2 <= end) {
        u8 dlen = p[0], dtype = p[1];
        if (dlen == 0 || p + dlen > end) break;
        if (dtype == 4 && dlen >= 9) {
            kind = 0;
            if (p[3] == 0 && p[5] == 3 && p[6] == 1)        /* alt setting 0 */
                kind = p[7] == 1 ? HID_KEYBOARD : p[7] == 2 ? HID_MOUSE : 0;
            iface = p[2];
            kprintf("  iface: class=%u sub=%u proto=%u\n", p[5], p[6], p[7]);
        } else if (dtype == 5 && dlen >= 7 && kind &&
                   (p[2] & 0x80) && (p[3] & 0x03) == 0x03) {
            u16 mps = (u16)((p[4] | (p[5] << 8)) & 0x7FF);
            if (!hids && xhci_set_configuration(s, usb_cfg[5]) != 0) {
                hid_err = 1;            /* device still settling: retry */
                break;
            }
            if (xhci_hid_add(s, (u8)((p[2] & 0x0F) * 2 + 1), iface, kind,
                             usb_ep_interval(speed, p[6]), mps) == 0) {
                hids++;
                log_ok(kind == HID_KEYBOARD ? "USB keyboard found" : "USB mouse found");
            } else {
                log_err("USB HID endpoint setup failed");
                hid_err = 1;
            }
            kind = 0;                   /* one endpoint per interface */
        }
        p += dlen;
    }
    if (hids) {
        xhci_hid_start(s);
        return 1;                       /* keep the slot: it feeds HID */
    }

    /* A keyboard we could not bring up is worth another attempt: on
     * real hardware the first Configure Endpoint after a reset often
     * lands before the device has settled.  QEMU answers every time. */
    if (hid_err) {
        xhci_disable_slot(s);
        return -1;
    }

    /* A mass storage function - a stick, on a root port or behind a
     * hub: keep the slot and hand the configuration to the BOT driver.
     * The old separate storage pass re-addressed root ports only, so a
     * stick sitting behind a hub was never claimed.  -2 means the stick
     * is there but would not answer - no capacity yet, still powering
     * up - so the port is reported failed and the rescan gives it
     * another go, the way a keyboard that missed its first Configure
     * Endpoint does.  -1 means there is no storage function at all. */
    int msc = msc_bind(s, usb_cfg, want);
    if (msc == 0) return 0;               /* USBMSC owns it */
    xhci_disable_slot(s);
    return msc == -2 ? -1 : 0;
}

/* Reset one child port of a hub and address whatever is on it: shared
 * by the boot walk and by the rescan below, so a device that was not
 * ready the first time is handled exactly the way one that was is. */
static int usb_hub_child(usb_hub_t *self, u8 hub_slot, u8 hub_speed,
                         u8 root_port, const u8 *path, u8 depth,
                         u8 tt_slot, u8 tt_port, u8 p, u16 ps)
{
    static u8 st[4];

    /* Reset the downstream port.  QEMU finishes it inside the SET
     * FEATURE call, real hubs raise C_PORT_RESET within 500 ms. */
    usb_hub_set(hub_slot, 0x23, 0x03, 0x0004, p);  /* PORT_RESET */
    int done = 0;
    for (int t = 0; t < 50; t++) {
        if (usb_hub_get(hub_slot, 0xA3, 0x00, 0, p, st, sizeof(st)) != 0)
            break;
        ps  = (u16)(st[0] | (st[1] << 8));
        u16 pc = (u16)(st[2] | (st[3] << 8));
        if (pc & 0x0010) { done = 1; break; }   /* C_PORT_RESET     */
        pit_msleep(10);
    }
    usb_hub_set(hub_slot, 0x23, 0x01, 0x0010, p);  /* clear C_RESET */
    if (!done) {
        kprintf("  hub port %u: reset timeout\n", (unsigned)p);
        if (self && self->tries[p] < 255) self->tries[p]++;
        return -1;
    }

    pit_msleep(20);                            /* reset recovery */
    u8 cspeed = (ps & 0x0400) ? 3 : ((ps & 0x0200) ? 2 : 1);
    kprintf("  hub port %u: device at speed=%u\n", (unsigned)p, cspeed);

    u8 cpath[USB_PATH_MAX];
    u8 cdepth = (u8)(depth + 1);
    if (cdepth > USB_PATH_MAX) {                /* too deep to route */
        if (self) self->seen |= (u16)(1u << p);
        return -1;
    }
    for (u8 i = 0; i < depth; i++) cpath[i] = path[i];
    cpath[depth] = p;

    /* Low and full speed children cross a transaction translator:
     * behind a high speed hub it is the hub itself, further down it
     * is the translator of the high speed hub above. */
    u8 ctt_slot = 0, ctt_port = 0;
    if (cspeed < 3) {
        if (hub_speed >= 3) { ctt_slot = hub_slot; ctt_port = p; }
        else                { ctt_slot = tt_slot;  ctt_port = tt_port; }
    }

    int rc = usb_probe_node(root_port, cspeed, cpath, cdepth,
                            ctt_slot, ctt_port);
    if (self) {
        if (rc >= 0) self->seen |= (u16)(1u << p);
        else if (self->tries[p] < 255) self->tries[p]++;
    }
    return rc;
}

static int  usb_nctrl;
static u8  usb_port_state[XHCI_MAX_CTRL][USB_PORT_MAX];  /* 0 new, 1 ok, 2 dead */
static u8  usb_port_fails[XHCI_MAX_CTRL][USB_PORT_MAX];
static u64 usb_port_retry[XHCI_MAX_CTRL][USB_PORT_MAX];

/* How the boot walk left a root port: addressed, or failed and due for
 * another try in USB_RETRY_MS. */
static void usb_port_seen(int ci, u8 port, int ok) {
    if (ci < 0 || ci >= XHCI_MAX_CTRL || !port || port > USB_PORT_MAX) return;
    u8 i = (u8)(port - 1);
    if (ok) { usb_port_state[ci][i] = 1; return; }
    usb_port_state[ci][i] = 2;
    if (usb_port_fails[ci][i] < 255) usb_port_fails[ci][i]++;
    usb_port_retry[ci][i] = pit_ticks() + USB_RETRY_MS;
}

/* Address the children of every hub already walked that carry a device
 * now but did not when it went past.  A child that was addressed stays
 * alone - resetting it would take a working keyboard down with it. */
static void usb_hub_rescan(int ci) {
    static u8 st[4];
    for (int hi = 0; hi < USB_HUB_MAX; hi++) {
        usb_hub_t *h = &usb_hubs[hi];
        if (!h->used || h->ctrl != ci || !h->nports) continue;
        for (u8 p = 1; p <= h->nports && p < 16; p++) {
            u16 bit = (u16)(1u << p);
            if (h->seen & bit) continue;                /* done with it */
            if (usb_hub_get(h->slot, 0xA3, 0x00, 0, p, st, sizeof(st)) != 0) {
                if (h->tries[p] < 255) h->tries[p]++;
                continue;
            }
            u16 ps = (u16)(st[0] | (st[1] << 8));
            if (!(ps & 0x0001)) {                       /* still empty  */
                h->seen &= ~bit;
                h->tries[p] = 0;
                continue;
            }
            if (h->tries[p] >= USB_TRY_MAX) continue;   /* gave up      */
            kprintf("  hub port %u: came up late\n", (unsigned)p);
            usb_hub_child(h, h->slot, h->speed, h->root_port, h->path,
                          h->depth, h->tt_slot, h->tt_port, p, ps);
        }
    }
}

/* Called from the USB HID poll, which every UI loop runs: watch the
 * root ports and the hubs for anything that turns up after the boot
 * walk has been and gone. */
void usb_hotplug_poll(void) {
    if (!usb_nctrl) return;
    static u64 next_scan;
    u64 now = pit_ticks();
    if (now < next_scan) return;
    next_scan = now + USB_RETRY_MS;

    int saved = xhci_current();
    for (int ci = 0; ci < usb_nctrl; ci++) {
        xhci_select(ci);
        u8 n = xhci_get_max_ports();
        if (n > USB_PORT_MAX) n = USB_PORT_MAX;
        for (u8 port = 1; port <= n; port++) {
            u8 i = (u8)(port - 1);
            u32 portsc = xhci_portsc(port);
            if (!(portsc & 1)) {                       /* gone: watch  */
                if (usb_port_state[ci][i]) {           /* it again     */
                    usb_port_state[ci][i] = 0;
                    usb_port_fails[ci][i] = 0;
                    usb_hubs_drop_port(port);
                }
                continue;
            }
            u8 st = usb_port_state[ci][i];
            if (st == 1) continue;                     /* working      */
            if (st == 2) {
                if (usb_port_fails[ci][i] >= USB_TRY_MAX) continue;
                if (now < usb_port_retry[ci][i]) continue;
            }
            u8 speed = (u8)((portsc >> 10) & 0xF);
            kprintf("  port %u connected late, speed=%u\n",
                    (unsigned)port, speed);
            int rc = -1;
            if (xhci_port_reset(port) == 0) {
                portsc = xhci_portsc(port);
                if (portsc & 1) {
                    speed = (u8)((portsc >> 10) & 0xF);
                    rc = usb_probe_node(port, speed, 0, 0, 0, 0);
                }
            }
            if (rc < 0) kprintf("  port %u: probe failed\n", (unsigned)port);
            usb_port_seen(ci, port, rc >= 0);
        }
        usb_hub_rescan(ci);
    }
    xhci_select(saved);
}

void kernel_main(BOOT_INFO *info) {
    /* the splash first, so the very first stage is on screen even if
     * the serial port below swallows the boot */
    if (info)
        inbv_start(info->fb_addr, info->width, info->height, info->pitch, info->bpp);
    inbv_mark(1);

    serial_init();

    log_info("Xeno: boot");
    inbv_mark(2);
    task_init();


    log_progress_start("IDT setup");
    idt_init();
    log_progress_ok("IDT ready");
    inbv_mark(3);


    log_progress_start("PIC setup");
    pic_init();
    serial_enable_irq();
    log_progress_ok("PIC ready");
    inbv_mark(4);


    log_progress_start("PIT setup");
    pit_init(1000);
    sti();
    {
        u64 t0 = pit_ticks();
        delay_loop(2000000);
        u64 t1 = pit_ticks();
        kprintf("  pit ticks: %u -> %u\n", (unsigned)t0, (unsigned)t1);
    }
    log_progress_ok("PIT ready");
    inbv_mark(5);                       /* from here the bar moves */

    ps2_init();
    inbv_mark(6);


    int tty_mode = !info || !info->fb_addr || !info->width || !info->height
                || !info->pitch || !info->bpp;

    if (!tty_mode) {
        kprintf("  fb_addr = 0x%p\n", (void *)info->fb_addr);
        kprintf("  width   = %u\n", info->width);
        kprintf("  height  = %u\n", info->height);
        kprintf("  pitch   = %u\n", info->pitch);
        kprintf("  bpp     = %u\n", info->bpp);

        log_progress_start("video init");
        if (console_init(info->fb_addr, info->width, info->height, info->pitch,
                         info->bpp, g_font_table[0].data, g_font_table[0].len) != 0) {
            log_progress_fail("video init", "psf_init failed");
            tty_mode = 1;
        } else {
            log_progress_ok("video ready");
        }
    }
    inbv_mark(7);

    if (tty_mode) {
        log_info("TTY mode: no framebuffer, console on serial");
    } else {
        video_set_back_buffer((u8 *)0x800000);

        console_clear();
    }

    serial_mirror_to_console(1);

    console_banner("Xeno  -  x86-64", 0x003388CCu);
    if (!tty_mode) {
        console_printf("  fb=%p  %ux%u@%u  font=%ux%u\n",
                       (void *)info->fb_addr,
                       info->width, info->height, info->bpp,
                       video_font_width(), video_font_height());
    }


    inbv_mark(8);
    log_info("PCI scan");
    pci_scan();
    log_ok("PCI scan done");
    inbv_mark(9);

    log_progress_start("ACPI tables");
    {
        int arc = acpi_init(info ? info->rsdp : 0);
        if (arc == 0) log_progress_ok("ACPI ready");
        else log_progress_fail("ACPI tables",
                               arc == -1 ? "RSDP not found"
                               : arc == -2 ? "FADT not found" : "no PM1a_CNT");
    }
    inbv_mark(10);


    log_progress_start("xHCI init");
    u64 xhci_bars[XHCI_MAX_CTRL];
    int nxhci = pci_find_usb_all(PCI_USB_XHCI, xhci_bars, XHCI_MAX_CTRL);
    usb_nctrl = nxhci;                 /* the rescan walks these too   */
    if (nxhci == 0) { log_progress_fail("xHCI init", "not found"); goto shell; }
    if (nxhci > XHCI_MAX_CTRL) nxhci = XHCI_MAX_CTRL;

    /* every controller gets its own rings; a keyboard may sit on any */
    for (int ci = 0; ci < nxhci; ci++) {
        if (ci > 0) log_progress_start("xHCI init");
        xhci_select(ci);
        xhci_init(xhci_bars[ci]);
        log_progress_ok("xHCI ready");
        xhci_dump();

        if (xhci_rings_init() != 0) { log_err("xHCI rings failed"); continue; }
        log_ok("xHCI rings ready");
        u8 max_ports = xhci_get_max_ports();
        for (u8 port = 1; port <= max_ports; port++) {
            u32 portsc = xhci_portsc(port);
            if (!(portsc & 1)) continue;

            /* The spec only allows Address Device right after a port
             * reset: firmware hands the port over in an arbitrary state
             * and real devices only return to default state by reset. */
            if (xhci_port_reset(port) != 0) {
                kprintf("  port %u: reset failed\n", (unsigned)port);
                continue;
            }
            portsc = xhci_portsc(port);
            if (!(portsc & 1)) continue;

            u8 speed = (u8)((portsc >> 10) & 0xF);
            kprintf("  port %u connected, speed=%u\n", (unsigned)port, speed);
            int rc = usb_probe_node(port, speed, 0, 0, 0, 0);
            if (rc < 0)
                kprintf("  port %u: probe failed\n", (unsigned)port);
            usb_port_seen(ci, port, rc >= 0);
        }
    }

    if (!xhci_hid_ready()) log_info("no USB keyboard (PS/2 only)");
    if (!xhci_mouse_ready()) log_info("no USB mouse (PS/2 AUX only)");
    inbv_mark(11);

shell:
    inbv_mark(12);


    console_printf("\n");


    pit_msleep(2000);


    if (msc_ready())
        fat32_set_block(msc_read_sectors, msc_write_sectors, msc_flush);


    blkdev_reset();

    if (ata_init() == 0 && ata_present()) {
        blkdev_register("ata", "ATA/IDE (PIO)", ata_block_count(), 512,
                        ata_read_sectors, ata_write_sectors, ata_flush);
        log_ok("ATA disk registered");
    }

    int nvrc = nvme_init();
    if (nvrc == 0) {
        blkdev_register("nvme", nvme_model(), nvme_block_count(), 512,
                        nvme_read_sectors, nvme_write_sectors, nvme_flush);
        log_ok("NVMe disk registered");
    } else {
        log_info("NVMe not found");
    }

    if (msc_ready()) {
        blkdev_register("usb", "USB mass storage", msc_block_count(), msc_block_size(),
                        msc_read_sectors, msc_write_sectors, msc_flush);
        log_ok("USB-MSC disk registered");
    }


    if (blkdev_mount_auto() != 0)
        log_info("no FAT32 volume on any block device");

    vfs_init();
    log_ok("VFS ready (ramfs at /tmp)");
    inbv_mark(13);

    if (fat32_mounted()) auth_init();

    log_progress_start("network init");
    net_init();
    if (net_present()) log_progress_ok("network ready");
    else log_info("no supported NIC");

    /* listen from boot: an outside ssh user@ip reaches the shell with
     * no console command needed (the idle loop calls ssh_server_poll) */
    if (net_present() && fat32_mounted()) ssh_server_open(22);

    if (fat32_mounted()) {
        int xdrv_loaded = xdrv_autoload("/SYSX/DRIVERS");
        xdrv_loaded += xdrv_autoload("/XKE/SYSX/DRIVERS");
        kprintf("[xdrv] autoload: %d loaded\n", xdrv_loaded);
    }
    inbv_mark(14);

    inbv_stop();
    if (info && info->width && info->height && fat32_mounted())
        console_sync_screen_to_ini("/SYSX/SETTINGS.INI",
                                   info->width, info->height);
    console_reload_font_from_ini("/SYSX/SETTINGS.INI");
    if (grfx_autostart()) grfx_run();       /* leaving it gives the shell */
    shell_run();


    cli();
    for (;;) hlt();
}
