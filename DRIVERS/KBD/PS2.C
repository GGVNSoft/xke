#include "PS2.H"
#include "IO.H"
#include "VIDEO.H"
#include "XHCI_HID.H"

#define PS2_DATA 0x60
#define PS2_STAT 0x64

static int shift_held = 0;
static int ctrl_held  = 0;
static int caps_lock  = 0;
static int extended   = 0;

static const char ps2_ascii[128] = {
    [0x01]=0x1B, [0x0E]='\b', [0x0F]=0x09, [0x1C]='\n',
    [0x02]='1',[0x03]='2',[0x04]='3',[0x05]='4',[0x06]='5',
    [0x07]='6',[0x08]='7',[0x09]='8',[0x0A]='9',[0x0B]='0',
    [0x0C]='-',[0x0D]='=',[0x1A]='[',[0x1B]=']',
    [0x27]=';',[0x28]='\'',[0x29]='`',[0x2B]='\\',[0x33]=',',[0x34]='.',[0x35]='/',
    [0x39]=' ',
    [0x10]='q',[0x11]='w',[0x12]='e',[0x13]='r',[0x14]='t',[0x15]='y',[0x16]='u',[0x17]='i',[0x18]='o',[0x19]='p',
    [0x1E]='a',[0x1F]='s',[0x20]='d',[0x21]='f',[0x22]='g',[0x23]='h',[0x24]='j',[0x25]='k',[0x26]='l',
    [0x2C]='z',[0x2D]='x',[0x2E]='c',[0x2F]='v',[0x30]='b',[0x31]='n',[0x32]='m',
};

static char shifted(char c, int sc) {
    if (c >= 'a' && c <= 'z') return (caps_lock ^ shift_held) ? (c - 32) : c;
    if (c >= 'A' && c <= 'Z') return (caps_lock ^ shift_held) ? (c + 32) : c;
    if (shift_held) {
        if (sc >= 0x02 && sc <= 0x0D) {
            static const char shifted_num[12] = { '!','@','#','$','%','^','&','*','(',')','_','+' };
            return shifted_num[sc - 0x02];
        }
        switch (c) {
            case '`': return '~'; case '\\': return '|';
            case '[': return '{'; case ']': return '}';
            case ';': return ':'; case '\'': return '"';
            case ',': return '<'; case '.': return '>'; case '/': return '?';
        }
    }
    return c;
}

static int kbd_present = 0;
static u32 kbd_keys = 0;

static int mouse_present = 0;
static int mouse_x = 640, mouse_y = 400;
static int mouse_buttons = 0;
static u8 mouse_pkt[3];
static int mouse_pkt_idx = 0;

static int ps2_wait_write(void) {
    int t = 100000;
    while (t--) {
        u8 st = inb(PS2_STAT);
        if (st == 0xFF) return 0;
        if (!(st & 0x02)) return 1;
        io_wait();
    }
    return 0;
}
static int ps2_wait_read(void) {
    int t = 100000;
    while (t--) {
        u8 st = inb(PS2_STAT);
        if (st == 0xFF) return 0;
        if (st & 0x01) return 1;
        io_wait();
    }
    return 0;
}

static int ps2_flush_input(void) {
    for (int i = 0; i < 64; i++) {
        u8 st = inb(PS2_STAT);
        if (st == 0xFF) return -1;
        if (!(st & 0x01)) return 0;
        (void)inb(PS2_DATA);
    }
    return 0;
}

static int ps2_kbd_cmd(u8 cmd, int expect_ack) {
    if (!ps2_wait_write()) return -1;
    outb(PS2_DATA, cmd);
    if (!expect_ack) return 0;
    for (int i = 0; i < 8; i++) {
        if (!ps2_wait_read()) return -1;
        u8 r = inb(PS2_DATA);
        if (r == 0xFA) return 0;
        if (r == 0xFE) return -1;
    }
    return -1;
}


static int ps2_detect_keyboard(void) {
    if (ps2_flush_input() != 0) return 0;


    if (ps2_wait_write()) {
        outb(PS2_STAT, 0x20);
        if (ps2_wait_read()) {
            u8 cfg = inb(PS2_DATA);
            if (cfg != 0xFF) {
                u8 nc = (u8)((cfg & ~0x01) | 0x40);
                if (nc != cfg && ps2_wait_write()) {
                    outb(PS2_STAT, 0x60);
                    if (ps2_wait_write()) outb(PS2_DATA, nc);
                }
            }
        }
    }

    for (int attempt = 0; attempt < 2; attempt++) {
        if (!ps2_wait_write()) return 0;
        outb(PS2_DATA, 0xEE);
        for (int i = 0; i < 8; i++) {
            if (!ps2_wait_read()) break;
            u8 r = inb(PS2_DATA);
            if (r == 0xEE) {


                if (ps2_kbd_cmd(0xF0, 1) == 0) {
                    if (ps2_wait_write()) outb(PS2_DATA, 0x02);
                    for (int j = 0; j < 4; j++) {
                        if (!ps2_wait_read()) break;
                        if (inb(PS2_DATA) == 0xFA) break;
                    }
                }
                ps2_kbd_cmd(0xF4, 1);
                return 1;
            }
            if (r == 0xFA) continue;
            if (r == 0xFE) break;
        }
    }
    return 0;
}

static int ps2_mouse_cmd(u8 cmd) {
    if (!ps2_wait_write()) return -1;
    outb(PS2_STAT, 0xD4);
    if (!ps2_wait_write()) return -1;
    outb(PS2_DATA, cmd);
    for (int i = 0; i < 8; i++) {
        if (!ps2_wait_read()) return -1;
        u8 r = inb(PS2_DATA);
        if (r == 0xFA) return 0;
        if (r == 0xFE) return -1;
    }
    return -1;
}

int ps2_mouse_init(void) {
    mouse_present = 0;
    mouse_pkt_idx = 0;
    mouse_buttons = 0;
    mouse_x = (int)(video_get_width() / 2);
    mouse_y = (int)(video_get_height() / 2);
    if (ps2_flush_input() != 0) return -1;

    if (!ps2_wait_write()) return -1;
    outb(PS2_STAT, 0xA8);
    for (int i = 0; i < 4; i++) {
        if (!ps2_wait_read()) break;
        if (inb(PS2_DATA) == 0xFA) break;
    }

    if (ps2_wait_write()) {
        outb(PS2_STAT, 0x20);
        if (ps2_wait_read()) {
            u8 cfg = inb(PS2_DATA);
            if (cfg != 0xFF) {
                u8 nc = (u8)((cfg | 0x02u) & ~0x20u);
                if (ps2_wait_write()) outb(PS2_STAT, 0x60);
                if (ps2_wait_write()) outb(PS2_DATA, nc);
            }
        }
    }

    if (ps2_mouse_cmd(0xFF) != 0) return -1;
    for (int i = 0; i < 4; i++) {
        if (!ps2_wait_read()) break;
        u8 r = inb(PS2_DATA);
        if (r == 0xAA) break;
    }
    if (ps2_mouse_cmd(0xF3) != 0) return -1;
    if (ps2_mouse_cmd(100) != 0) return -1;
    if (ps2_mouse_cmd(0xF4) != 0) return -1;
    ps2_flush_input();
    mouse_present = 1;
    return 0;
}

int ps2_mouse_poll(int *dx, int *dy, int *buttons) {
    if (!mouse_present) return 0;
    int moved = 0;
    for (int budget = 16; budget > 0; budget--) {
        u8 st = inb(PS2_STAT);
        if (st == 0xFF || !(st & 0x01)) break;
        if (!(st & 0x20)) break;
        u8 b = inb(PS2_DATA);
        if (mouse_pkt_idx == 0 && !(b & 0x08)) continue;
        mouse_pkt[mouse_pkt_idx++] = b;
        if (mouse_pkt_idx < 3) continue;
        mouse_pkt_idx = 0;
        /* movement is 9 bit: the sign bits live in the first byte */
        int sx = (int)mouse_pkt[1] - ((mouse_pkt[0] << 4) & 0x100);
        int sy = (int)mouse_pkt[2] - ((mouse_pkt[0] << 3) & 0x100);
        mouse_buttons = mouse_pkt[0] & 7;
        mouse_x += sx;
        mouse_y -= sy;
        if (mouse_x < 0) mouse_x = 0;
        if (mouse_y < 0) mouse_y = 0;
        if ((u32)mouse_x >= video_get_width()) mouse_x = (int)video_get_width() - 1;
        if ((u32)mouse_y >= video_get_height()) mouse_y = (int)video_get_height() - 1;
        if (dx) *dx = sx;
        if (dy) *dy = sy;
        if (buttons) *buttons = mouse_buttons;
        moved = 1;
        break;
    }
    return moved;
}

void ps2_mouse_position(int *x, int *y) {
    if (x) *x = mouse_x;
    if (y) *y = mouse_y;
}

void ps2_mouse_set_position(int x, int y) {
    mouse_x = x;
    mouse_y = y;
    if (mouse_x < 0) mouse_x = 0;
    if (mouse_y < 0) mouse_y = 0;
    if ((u32)mouse_x >= video_get_width()) mouse_x = (int)video_get_width() - 1;
    if ((u32)mouse_y >= video_get_height()) mouse_y = (int)video_get_height() - 1;
}

void ps2_init(void) {
    shift_held = ctrl_held = caps_lock = extended = 0;
    kbd_keys = 0;
    kbd_present = ps2_detect_keyboard();
    ps2_mouse_init();
}

int ps2_keyboard_present(void) { return kbd_present; }
u32 ps2_key_count(void) { return kbd_keys; }

static int ps2_emit(int k) { if (k) kbd_keys++; return k; }

int ps2_poll(void) {
    int budget = 32;
    while (budget--) {
        u8 st = inb(PS2_STAT);
        if (st == 0xFF) return 0;
        if (!(st & 0x01)) return 0;
        if (st & 0x20) break;

        u8 sc = inb(PS2_DATA);

        if (sc == 0xE0) { extended = 1; continue; }
        if (sc == 0xE1) { extended = 2; continue; }

        int release = sc & 0x80;
        u8 code = sc & 0x7F;

        if (extended) {
            int ext = extended; extended = 0; (void)ext;
            if (code == 0x1D) { ctrl_held = release ? 0 : 1; return 0; }
            if (release) return 0;
            switch (code) {
                case 0x48: return ps2_emit(KEY_UP);
                case 0x50: return ps2_emit(KEY_DOWN);
                case 0x4B: return ps2_emit(KEY_LEFT);
                case 0x4D: return ps2_emit(KEY_RIGHT);
                case 0x47: return ps2_emit(KEY_HOME);
                case 0x4F: return ps2_emit(KEY_END);
                case 0x53: return ps2_emit(KEY_DEL);
                default: return 0;
            }
        }

        if (code == 0x1D) { ctrl_held = release ? 0 : 1; continue; }
        if (code == 0x2A || code == 0x36) { shift_held = release ? 0 : 1; continue; }
        if (code == 0x3A) { if (!release) caps_lock = !caps_lock; continue; }

        if (release) continue;
        if (code >= 128) continue;

        char c = ps2_ascii[code];
        if (c == 0) continue;

        if (ctrl_held) {
            if (c == 'c' || c == 'C') return ps2_emit(KEY_CTRL_C);
            if (c == 'l' || c == 'L') return ps2_emit(KEY_CTRL_L);
            /* everything else reaches programs as the classic control
             * byte (Ctrl+S = 0x13, Ctrl+X = 0x18, ...), the same value
             * the serial line delivers; the shell ignores those */
            return ps2_emit(c & 0x1F);
        }

        return ps2_emit(shifted(c, code));
    }
    return 0;
}
