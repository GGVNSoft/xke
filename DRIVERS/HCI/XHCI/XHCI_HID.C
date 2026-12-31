#include "XHCI_HID.H"
#include "XHCI_RING.H"
#include "XHCI.H"
#include "STDLIB.H"
#include "SERIAL.H"
#include "PRINTF.H"
#include "LOGGER.H"
#include "STRING.H"
#include "PIT.H"
#include "IO.H"
#include "VIDEO.H"
#include "USBENUM.H"


#define HID_MAX    8
#define TRBS       64
typedef struct {
    u8   used, ctrl, slot, dci, iface, kind, len, cycle, errors, armed;
    u32  producer;
    u64  retry_at;                   /* when a sick device is tried again */
    TRB *ring;
    u8  *buf;
    u8   prev[6];
} hid_dev_t;

static hid_dev_t devs[HID_MAX];
static int ndevs, nkbd, nmouse;

static u8  repeat_key;
static int mouse_x, mouse_y, mouse_buttons, mouse_acc_dx, mouse_acc_dy;
static u64 key_down_at[256]  = {0};
static u64 key_last_rep[256] = {0};
static int shift_held = 0;
static int ctrl_held  = 0;
static int caps_lock  = 0;

#define REPEAT_DELAY_MS  400
#define REPEAT_RATE_MS    40
#define HID_RETRY_MS    1000         /* second attempt at a silent device */


#define KEYQ_SIZE 64
static int keyq[KEYQ_SIZE];
static int kq_head = 0, kq_tail = 0;
static u32 hid_keys = 0;

static void keyq_push(int k) {
    int next = (kq_head + 1) % KEYQ_SIZE;
    if (next == kq_tail) return;
    keyq[kq_head] = k;
    kq_head = next;
    hid_keys++;
}

static int keyq_pop(void) {
    if (kq_tail == kq_head) return 0;
    int k = keyq[kq_tail];
    kq_tail = (kq_tail + 1) % KEYQ_SIZE;
    return k;
}


static const char hid_map[256] = {
    [0x04]='a',[0x05]='b',[0x06]='c',[0x07]='d',[0x08]='e',
    [0x09]='f',[0x0A]='g',[0x0B]='h',[0x0C]='i',[0x0D]='j',
    [0x0E]='k',[0x0F]='l',[0x10]='m',[0x11]='n',[0x12]='o',
    [0x13]='p',[0x14]='q',[0x15]='r',[0x16]='s',[0x17]='t',
    [0x18]='u',[0x19]='v',[0x1A]='w',[0x1B]='x',[0x1C]='y',
    [0x1D]='z',
    [0x1E]='1',[0x1F]='2',[0x20]='3',[0x21]='4',[0x22]='5',
    [0x23]='6',[0x24]='7',[0x25]='8',[0x26]='9',[0x27]='0',
    [0x28]='\n',[0x29]=0x1B,[0x2A]='\b',[0x2B]='\t',[0x2C]=' ',
    [0x2D]='-',[0x2E]='=',[0x2F]='[',[0x30]=']',[0x31]='\\',
    [0x33]=';',[0x34]='\'',[0x35]='`',[0x36]=',',[0x37]='.',
    [0x38]='/',
};

static const char hid_map_shift[256] = {
    [0x04]='A',[0x05]='B',[0x06]='C',[0x07]='D',[0x08]='E',
    [0x09]='F',[0x0A]='G',[0x0B]='H',[0x0C]='I',[0x0D]='J',
    [0x0E]='K',[0x0F]='L',[0x10]='M',[0x11]='N',[0x12]='O',
    [0x13]='P',[0x14]='Q',[0x15]='R',[0x16]='S',[0x17]='T',
    [0x18]='U',[0x19]='V',[0x1A]='W',[0x1B]='X',[0x1C]='Y',
    [0x1D]='Z',
    [0x1E]='!',[0x1F]='@',[0x20]='#',[0x21]='$',[0x22]='%',
    [0x23]='^',[0x24]='&',[0x25]='*',[0x26]='(',[0x27]=')',
    [0x2D]='_',[0x2E]='+',[0x2F]='{',[0x30]='}',[0x31]='|',
    [0x33]=':',[0x34]='"',[0x35]='~',[0x36]='<',[0x37]='>',
    [0x38]='?',
};

static u8 key_to_ascii(u8 key) {
    if (key >= 0x04 && key <= 0x1D) {
        int upper = shift_held ^ caps_lock;
        return (u8)(upper ? hid_map_shift[key] : hid_map[key]);
    }
    return (u8)(shift_held ? hid_map_shift[key] : hid_map[key]);
}

static int key_special(u8 key) {
    switch (key) {
        case 0x4F: return KEY_RIGHT;
        case 0x50: return KEY_LEFT;
        case 0x51: return KEY_DOWN;
        case 0x52: return KEY_UP;
        case 0x4A: return KEY_HOME;
        case 0x4D: return KEY_END;
        case 0x4C: return KEY_DEL;
        case 0x4B: return KEY_PGUP;
        case 0x4E: return KEY_PGDN;
        default:   return 0;
    }
}


static int memchr_u8(const u8 *six, u8 key) {
    for (int i = 0; i < 6; i++)
        if (six[i] == key) return 1;
    return 0;
}

static void send_in(hid_dev_t *d) {
    TRB *trb = &d->ring[d->producer];
    trb->param   = (u64)d->buf;
    trb->status  = d->len;
    trb->control = (TRB_NORMAL << 10) | (1u << 5) | (u32)d->cycle;
    if (++d->producer >= TRBS - 1) {
        d->ring[TRBS - 1].param   = (u64)d->ring;
        d->ring[TRBS - 1].control = (u32)d->cycle | (1u << 1) | (TRB_LINK << 10);
        d->producer = 0;
        d->cycle ^= 1;
    }
    mb();
    *(volatile u32 *)((u8 *)(u64)xhci_get_base() + xhci_get_dboff() + 4 * d->slot) = d->dci;
    mb();
    d->armed = 1;                    /* one report is owed back to us */
}

/* The endpoint of each device is configured first, the class requests are
 * sent by xhci_hid_start(): a device may STALL one of them. */
int xhci_hid_add(u8 slot, u8 dci, u8 iface, int kind, u8 interval, u16 mps) {
    if (ndevs == HID_MAX) return -1;
    hid_dev_t *d = &devs[ndevs];
    memset(d, 0, sizeof(*d));
    d->ctrl = (u8)xhci_current();
    d->slot = slot;
    d->dci = dci;
    d->iface = iface;
    d->kind = (u8)kind;
    d->len = (u8)(mps && mps <= 64 ? mps : 8);
    d->cycle = 1;
    d->ring = (TRB *)(XHCI_HID_ADDR + (u64)ndevs * 0x1000);
    d->buf  = (u8 *)(XHCI_HID_ADDR + (u64)ndevs * 0x1000 + 0x800);
    memset(d->ring, 0, 0x1000);
    if (xhci_configure_endpoint_in(slot, dci, 7, mps, d->ring, interval) != 0)
        return -1;
    ndevs++;
    return 0;
}

void xhci_hid_start(u8 slot) {
    for (int i = 0; i < ndevs; i++) {
        hid_dev_t *d = &devs[i];
        if (d->used || d->ctrl != xhci_current() || d->slot != slot) continue;
        /* SET_PROTOCOL(boot) and SET_IDLE(0) name the interface */
        u8 setup[8] = { 0x21, 0x0B, 0, 0, d->iface, 0, 0, 0 };
        if (xhci_ep0_no_data(slot, setup) != 0) log_err("HID set protocol failed");
        setup[1] = 0x0A;
        if (d->kind == HID_KEYBOARD) (void)xhci_ep0_no_data(slot, setup);
        d->used = 1;
        if (d->kind == HID_KEYBOARD) nkbd++;
        else if (!nmouse++) {
            mouse_x = (int)video_get_width() / 2;
            mouse_y = (int)video_get_height() / 2;
        }
        send_in(d);
    }
}

static void process_keys(hid_dev_t *d, u64 now) {
    u8 mod = d->buf[0];
    const u8 *cur = d->buf + 2;
    shift_held = (mod & 0x22) ? 1 : 0;
    ctrl_held  = (mod & 0x11) ? 1 : 0;
    if (cur[0] == 1) return;                    /* roll over error */

    for (int i = 0; i < 6; i++) {
        u8 key = cur[i];
        if (key == 0 || memchr_u8(d->prev, key)) continue;

        key_down_at[key] = key_last_rep[key] = now;
        repeat_key = key;

        if (key == 0x39) { caps_lock = !caps_lock; continue; }
        if (key == 0x53 || key == 0x47) continue;

        if (ctrl_held) {
            if (key == 0x06) { keyq_push(KEY_CTRL_C); continue; }
            if (key == 0x0F) { keyq_push(KEY_CTRL_L); continue; }
            /* other Ctrl+letter: the classic control codes */
            if (key >= 0x04 && key <= 0x1D) keyq_push((u8)(key - 0x03));
            continue;
        }

        int sp = key_special(key);
        if (sp) { keyq_push(sp); continue; }

        u8 c = key_to_ascii(key);
        if (c) keyq_push(c);
    }
    if (repeat_key && !memchr_u8(cur, repeat_key) && memchr_u8(d->prev, repeat_key))
        repeat_key = 0;
    for (int i = 0; i < 6; i++) d->prev[i] = cur[i];
}

static void process_repeat(u64 now) {
    u8 k = repeat_key;
    if (!k || k == 0x39 || k == 0x53 || k == 0x47 || ctrl_held) return;
    if (now - key_down_at[k] < REPEAT_DELAY_MS) return;
    if (now - key_last_rep[k] < REPEAT_RATE_MS) return;
    key_last_rep[k] = now;
    int sp = key_special(k);
    if (sp) { keyq_push(sp); return; }
    u8 c = key_to_ascii(k);
    if (c) keyq_push(c);
}

static void process_mouse(hid_dev_t *d) {
    int dx = (int)(signed char)d->buf[1];
    int dy = (int)(signed char)d->buf[2];
    mouse_buttons = d->buf[0] & 0x07;
    mouse_acc_dx += dx;
    mouse_acc_dy += dy;
    xhci_mouse_set_position(mouse_x + dx, mouse_y + dy);
}

static void hid_tick(u64 now) {
    int saved = xhci_current();
    for (int c = 0; c < XHCI_MAX_CTRL; c++) {
        int have = 0;
        for (int i = 0; i < ndevs; i++) have |= devs[i].used && devs[i].ctrl == c;
        if (!have) continue;
        xhci_select(c);
        TRB evt;
        while (xhci_poll_event(&evt) == 0) {
            if (((evt.control >> 10) & 0x3F) != TRB_TRANSFER_EVENT) continue;
            u8 slot = (u8)(evt.control >> 24), dci = (u8)((evt.control >> 16) & 0x1F);
            u8 cc = (u8)(evt.status >> 24);
            for (int i = 0; i < ndevs; i++) {
                hid_dev_t *d = &devs[i];
                if (!d->used || d->ctrl != c || d->slot != slot || d->dci != dci) continue;
                d->armed = 0;                    /* that TRB is spent */
                if (cc == XHCI_CC_SUCCESS || cc == 13) {
                    d->errors = 0;
                    if (d->kind == HID_KEYBOARD) process_keys(d, now);
                    else process_mouse(d);
                } else if (d->errors < 255) {
                    d->errors++;
                }
                if (d->errors > 8) {
                    /* Not answering: unplugged, halted or still coming
                     * up.  Staying quiet for good would leave a
                     * keyboard that recovers dead until the next
                     * reset, and re-arming at once would turn a sick
                     * device into an event storm - QEMU never reports
                     * a bad transfer, so neither showed up there.
                     * One attempt a second instead. */
                    d->retry_at = now + HID_RETRY_MS;
                } else {
                    send_in(d);
                }
                break;
            }
        }
        /* A device that backed off gets its next attempt here: no
         * event is coming for it, so the loop above never will. */
        for (int i = 0; i < ndevs; i++) {
            hid_dev_t *d = &devs[i];
            if (!d->used || d->ctrl != c || d->armed) continue;
            if (d->errors <= 8 || now < d->retry_at) continue;
            send_in(d);
        }
    }
    xhci_select(saved);
    process_repeat(now);
}

int xhci_hid_ready(void) { return nkbd > 0; }
u32 xhci_hid_key_count(void) { return hid_keys; }

int xhci_hid_poll(void) {
    usb_hotplug_poll();              /* a device may still be coming up */
    if (!ndevs) return 0;
    hid_tick(pit_ticks());
    return keyq_pop();
}

int xhci_mouse_ready(void) { return nmouse > 0; }

int xhci_mouse_poll(int *dx, int *dy, int *buttons) {
    if (!nmouse) {
        if (dx) *dx = 0;
        if (dy) *dy = 0;
        if (buttons) *buttons = 0;
        return 0;
    }
    hid_tick(pit_ticks());
    int had = (mouse_acc_dx || mouse_acc_dy);
    if (dx) *dx = mouse_acc_dx;
    if (dy) *dy = mouse_acc_dy;
    if (buttons) *buttons = mouse_buttons;
    mouse_acc_dx = 0;
    mouse_acc_dy = 0;
    return had;
}

void xhci_mouse_position(int *x, int *y) {
    if (x) *x = mouse_x;
    if (y) *y = mouse_y;
}

void xhci_mouse_set_position(int x, int y) {
    mouse_x = x;
    mouse_y = y;
    if (mouse_x < 0) mouse_x = 0;
    if (mouse_y < 0) mouse_y = 0;
    if ((u32)mouse_x >= video_get_width())  mouse_x = (int)video_get_width()  - 1;
    if ((u32)mouse_y >= video_get_height()) mouse_y = (int)video_get_height() - 1;
}
