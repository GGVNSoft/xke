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

typedef struct {
    u64 fb_addr;
    u32 width;
    u32 height;
    u32 pitch;
    u32 bpp;
} BOOT_INFO;

void kernel_main(BOOT_INFO *info);
void (*kernel_main_ptr)(BOOT_INFO *) = kernel_main;

extern unsigned char psf_font_data[];
extern unsigned int  psf_font_data_len;


/* ---- USB device tree scan --------------------------------------------
 * A root port may hold a hub, and a hub may hold the keyboard, so the
 * scan walks the whole tree.  Route strings (hub port numbers packed
 * as four bit nibbles) and the transaction translator pointers let the
 * xHCI controller resolve devices that do not hang off a root port
 * directly.  The keyboard keeps its slot addressed; every other device
 * is released for the mass storage pass. */

#define USB_PATH_MAX 5            /* route string: five nibbles         */

static u8 usb_desc[18];           /* descriptor workspaces, shared by   */
static u8 usb_cfg[512];           /* the recursive probes               */

static int usb_kbd_found;
static u8  kbd_slot, kbd_dci, kbd_cfgval;
static u8  kbd_mps = 8, kbd_intv = 7;


/* Endpoint interval for the xHCI Endpoint Context: high speed takes the
 * descriptor exponent as is, full/low speed encodes the frame count as
 * n where 2^(n-1) frames cover the requested period. */
static u8 usb_ep_interval(u8 speed, u8 raw) {
    if (speed >= 3) return (raw >= 1 && raw <= 16) ? raw : 7;
    u8 n = 1;
    while (n < 16 && (1u << (n - 1)) < (u32)(raw ? raw : 10)) n++;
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
            return 0;
        }
        pit_msleep(100);
    }
    u8 nports = hdesc[2];
    if (nports > 8) nports = 8;
    kprintf("  hub: %u ports\n", (unsigned)nports);
    hub_nports_seen = nports;
    hub_tt_think    = (u8)((hdesc[3] >> 5) & 3);   /* wHubCharacteristics 6:5 */

    for (u8 p = 1; p <= nports; p++) {
        if (usb_hub_get(hub_slot, 0xA3, 0x00, 0, p, st, sizeof(st)) != 0) {
            kprintf("  hub port %u: status read failed\n", (unsigned)p);
            continue;
        }
        u16 ps = (u16)(st[0] | (st[1] << 8));
        if (!(ps & 0x0001)) continue;              /* nothing attached  */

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
            continue;
        }

        u8 cspeed = (ps & 0x0400) ? 3 : ((ps & 0x0200) ? 2 : 1);
        kprintf("  hub port %u: device at speed=%u\n", (unsigned)p, cspeed);

        u8 cpath[USB_PATH_MAX];
        u8 cdepth = (u8)(depth + 1);
        if (cdepth > USB_PATH_MAX) continue;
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

        usb_probe_node(root_port, cspeed, cpath, cdepth,
                       ctt_slot, ctt_port);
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
        /* Set the hub flag only after the walk: Configure Endpoint is
         * a context command and on the real controller issuing it
         * first took the slot's endpoints down with it - the hub
         * descriptor read that opens the walk then hung until timeout.
         * Nothing in the walk needs the flag before it returns. */
        if (xhci_set_hub_slot(s, speed, hub_nports_seen, hub_tt_think) != 0)
            kprintf("  hub: DEV_HUB update failed\n");
        return rc;
    }

    /* Walk the configuration for the boot keyboard interface and its
     * interrupt IN endpoint.  A later interface must not clear the
     * match (the old code reassigned it on every interface). */
    int  iface_kbd = 0;
    u8   hid_dci = 0, hid_mps = 8, hid_intv = 7;
    u8  *p = usb_cfg, *end = usb_cfg + want;
    while (p + 2 <= end) {
        u8 dlen = p[0], dtype = p[1];
        if (dlen == 0 || p + dlen > end) break;
        if (dtype == 4) {
            iface_kbd = (p[5] == 3 && (p[6] == 1 || p[6] == 0)
                                && (p[7] == 1 || p[7] == 0));
            kprintf("  iface: class=%u sub=%u proto=%u\n", p[5], p[6], p[7]);
        } else if (dtype == 5) {
            u8 ea = p[2];
            u16 mps = (u16)(p[4] | (p[5] << 8));
            kprintf("  ep: addr=0x%02x attr=0x%02x mps=%u interval=%u\n",
                    ea, p[3], mps & 0x7FF, p[6]);
            if (iface_kbd && !hid_dci && (ea & 0x80)
                          && ((p[3] & 0x03) == 0x03)) {
                hid_dci = (u8)((ea & 0x0F) * 2 + 1);
                hid_mps = (u8)(mps & 0x7FF);
                hid_intv = p[6];
            }
        }
        p += dlen;
    }

    if (hid_dci) {
        kbd_slot      = s;
        kbd_dci       = hid_dci;
        kbd_cfgval    = usb_cfg[5];
        kbd_mps       = hid_mps ? hid_mps : 8;
        kbd_intv      = usb_ep_interval(speed, hid_intv);
        usb_kbd_found = 1;
        return 1;                    /* keep the slot: it feeds HID    */
    }

    /* A mass storage function - a stick, on a root port or behind a
     * hub: keep the slot and hand the configuration to the BOT driver.
     * The old separate storage pass re-addressed root ports only, so a
     * stick sitting behind a hub was never claimed. */
    if (msc_bind(s, usb_cfg, want) == 0) return 0;   /* USBMSC owns it */

    xhci_disable_slot(s);
    return 0;
}

void kernel_main(BOOT_INFO *info) {
    serial_init();

    /* Kernel bss extends past 0xA0000 (VGA aperture). If VGA aperture
     * is MMIO-not-RAM, writes there don't persist. Zero it so bss
     * variables in this range behave. If VGA aperture is writable
     * RAM, this is also correct (we don't use VGA text mode). */
    memset((void *)0xA0000, 0, 0x20000);
    log_info("Xeno: boot");
    task_init();


    log_progress_start("IDT setup");
    idt_init();
    log_progress_ok("IDT ready");


    log_progress_start("PIC setup");
    pic_init();
    serial_enable_irq();
    log_progress_ok("PIC ready");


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

    ps2_init();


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
                         info->bpp, psf_font_data, psf_font_data_len) != 0) {
            log_progress_fail("video init", "psf_init failed");
            tty_mode = 1;
        } else {
            log_progress_ok("video ready");
        }
    }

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


    log_info("PCI scan");
    pci_scan();
    log_ok("PCI scan done");


    log_progress_start("xHCI init");
    u64 xhci_bars[4];
    int nxhci = pci_find_usb_all(PCI_USB_XHCI, xhci_bars, 4);
    if (nxhci == 0) { log_progress_fail("xHCI init", "not found"); goto shell; }

    /* A board may carry several xHCI hosts and the keyboard can sit in
     * any of them.  Bring up every controller and walk it whole: mass
     * storage may sit on any port of any of them, so the walk must not
     * stop at the first keyboard. */
    for (int ci = 0; ci < nxhci; ci++) {
        if (ci > 0) log_progress_start("xHCI init");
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
            if (usb_probe_node(port, speed, 0, 0, 0, 0) < 0)
                kprintf("  port %u: probe failed\n", (unsigned)port);
        }
    }

    if (!usb_kbd_found) {
        log_info("no USB keyboard (PS/2 only)");
    } else if (xhci_set_configuration(kbd_slot, kbd_cfgval) != 0) {
        log_err("set config failed");
    } else if (xhci_hid_init(kbd_slot, kbd_dci, kbd_intv, kbd_mps) != 0) {
        log_err("HID init failed");
    } else {
        log_ok("xHCI HID ready");
    }

shell:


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

    shell_run();


    cli();
    for (;;) hlt();
}
