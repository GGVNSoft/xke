#include "SHELL.H"
#include "VERSION.H"
#include "CONSOLE.H"
#include "VIDEO.H"
#include "SERIAL.H"
#include "XHCI.H"
#include "XHCI_HID.H"
#include "PCI.H"
#include "IO.H"
#include "STRING.H"
#include "PIT.H"
#include "RTC.H"
#include "ACPI.H"
#include "PS2.H"
#include "FAT32.H"
#include "ELF.H"
#include "PRINTF.H"
#include "USBMSC.H"
#include "NVME.H"
#include "ATA.H"
#include "BLKDEV.H"
#include "VFS.H"
#include "RAMFS.H"
#include "SCHED.H"
#include "XDRV.H"
#include "NET.H"
#include "DNS.H"
#include "HTTP.H"
#include "HTML.H"
#include "EXPLORER.H"
#include "AUTH.H"
#include "STDLIB.H"
#include "FCNTL.H"
#include "MD5.H"
#include "AES.H"
#include "SHA256.H"
#include "HMAC.H"
#include "DH.H"
#include "SSHPKT.H"
#include "SHA512.H"
#include "ED25519.H"
#include "RSA.H"
#include "USRAUTH.H"
#include "SSHCLI.H"
#include "SSHSRV.H"
#include "UNISTD.H"
#include "INVOKER.H"
#include "GRFX.H"
#include "FONT_REGS.H"


static char line[128];
static int len = 0, cursor = 0;
static int line_x, line_y;


#define HIST_SIZE 4
#define HIST_COLS 64
static char history[HIST_SIZE][HIST_COLS];
static int hist_count = 0;
static int hist_index = 0;


#define PROMPT_COLOR 0x0078D4FFu

static void prompt(void) {
    u32 saved = console_get_fg();
    console_set_fg(PROMPT_COLOR);
    console_puts("> ");
    console_set_fg(saved);
    line_x = console_get_x();
    line_y = console_get_y();
}


/* Repaint the edit line. Everything is drawn into the video back buffer, so
 * the frame has to be presented here: without video_flip() the keystrokes
 * stay invisible and only appear once the next console_putc() flushes the
 * dirty ring - i.e. the whole line shows up after Enter instead of while it
 * is being typed, which leaves the user guessing what they are writing. */
static void redraw_line(void) {
    u32 fw = video_font_width();
    u32 fh = video_font_height();
    u32 sw = video_get_width();
    u32 start_x = line_x;
    u32 start_y = line_y;
    u32 fg = console_get_fg();
    u32 bg = console_get_bg();

    video_fill_rect(start_x, start_y, sw, start_y + fh, bg);  /* one dirty rect */

    for (int i = 0; i < len; i++)
        video_draw_glyph(psf_ascii_glyph(line[i]), start_x + i * fw, start_y, fg, bg);

    u32 cx = start_x + cursor * fw;
    if (cursor < len)
        video_draw_glyph(psf_ascii_glyph(line[cursor]), cx, start_y, bg, fg);
    else
        video_draw_glyph(psf_ascii_glyph(' '), cx, start_y, fg, fg);

    console_set_cursor(start_x + len * fw, start_y);
    video_flip();
}


static void add_history(const char *cmd) {
    if (len == 0) return;
    int n = len;                                  /* fits the history row */
    if (n > HIST_COLS - 1) n = HIST_COLS - 1;
    if (hist_count < HIST_SIZE) {
        for (int i = 0; i <= n; i++) history[hist_count][i] = cmd[i];
        hist_count++;
    } else {
        for (int i = 1; i < HIST_SIZE; i++)
            for (int j = 0; j < HIST_COLS; j++) history[i-1][j] = history[i][j];
        for (int i = 0; i <= n; i++) history[HIST_SIZE - 1][i] = cmd[i];
    }
    hist_index = hist_count;
}


typedef struct { const char *name; const char *desc; } HELP_CMD;

static const HELP_CMD HELP_CMDS[] = {
    { "help",    "this message (see --column/--row)" },
    { "clear",   "clear screen" },
    { "echo",    "print text (**gray** markup)" },
    { "color",   "set colors <fg> <bg> (hex)" },
    { "screen",  "current screen resolution" },
    { "font",    "list or switch the console font [name]" },
    { "grfx",    "desktop (graphical shell)" },
    { "about",   "about Xeno" },
    { "lspci",   "list PCI devices" },
    { "xhci",    "xHCI info" },
    { "acpi",    "ACPI tables" },
    { "battery", "battery status (ACPI PNP0C0A)" },
    { "poweroff","power off via ACPI (S5)" },
    { "kbd",     "keyboard info" },
    { "mt",      "mouse test: 5s of movement logging" },
    { "msc",     "USB mass storage info (USB-MSC)" },
    { "nvme",    "NVMe info" },
    { "disks",   "list detected block devices" },
    { "mem",     "memory info" },
    { "date",    "CMOS real-time clock" },
    { "ps",      "list scheduler tasks" },
    { "xdrv",    "load XDRV .SYS driver <path>" },
    { "xdrvlist","list loaded XDRV drivers" },
    { "ping",    "ICMP ping [a.b.c.d]" },
    { "netinfo", "network controller + addresses" },
    { "ip",      "ip [a.b.c.d[/mask] [gw a.b.c.d] [dns a.b.c.d]]" },
    { "dhcp",    "ask the network for an address again" },
    { "httpget", "HTTP GET http://a.b.c.d[:port]/path" },
    { "httptext", "HTTP GET and strip HTML to console text" },
    { "mount",   "mount FAT32 [ata|nvme|usb]" },
    { "fsinfo",  "filesystem info" },
    { "df",      "disk space: total, used, free" },
    { "du",      "size of a directory tree [dir]" },
    { "vfs",     "list mounts (fat32 / ramfs)" },
    { "ls",      "list directory [path]" },
    { "tree",    "recursive folder tree [path] [depth]" },
    { "find",    "find files by name <name> [dir]" },
    { "login",   "login <user> <password>" },
    { "logout",  "log out" },
    { "whoami",  "current login" },
    { "uname",   "kernel name" },
    { "users",   "list local users" },
    { "g0vadd",  "add local user <name> <password>" },
    { "cat",     "print file <f>" },
    { "grep",    "print matching lines [-n] <pattern> <f>" },
    { "head",    "first lines <f> [n]" },
    { "tail",    "last lines <f> [n]" },
    { "wc",      "count lines, words, bytes <f>" },
    { "which",   "where a command lives <cmd>" },
    { "history", "the lines typed at this console" },
    { "md5",     "md5 hash <text>" },
    { "aes",     "aes-256-cbc/ctr demo <text>" },
    { "sha256",  "sha256 hash <text>" },
    { "sha512",  "sha512 hash <text>" },
    { "hmac",    "hmac-sha256 demo <text>" },
    { "dh",      "diffie-hellman group14 key exchange" },
    { "ssh2",    "ssh transport demo: kex + sealed packet" },
    { "sshauth", "ssh userauth demo: password + ed25519 key" },
    { "sshd",    "run the ssh server [port] (kex + userauth + exec)" },
    { "ssh",     "ssh [-p port] [user@]host [command] - remote session" },
    { "ed25519", "ed25519 sign/verify demo [text]" },
    { "rsa",     "rsa-4096 sign/verify demo [text]" },
    { "stat",    "file info <path>" },
    { "cd",      "change directory [path]" },
    { "pwd",     "working directory" },
    { "mkdir",   "make directory <d>" },
    { "rmdir",   "remove empty dir <d>" },
    { "rm",      "delete file <f> [-r <dir>]" },
    { "touch",   "create empty <f>" },
    { "mv",      "move/rename <s> <d>" },
    { "cp",      "copy <s> <d> [-r <srcdir> <dstdir>]" },
    { "write",   "write text <f> <t>" },
    { "append",  "append text <f> <t>" },
    { "logsave", "save log to file [f]" },
    { "run",     "run ELF64 executable <file> (any extension)" },
    { "xedit",   "text editor [file]" },
    { "xfw",     "file viewer [-x|-i] <file> [off] [len]" },
    { "xcp",     "hex/dec/bin calculator" },
    { "settings","system info + INI settings [get|set|del <k> [v]]" },
    { "fasm",    "assemble: fasm <in> <out> (flat assembler)" },
    { "tcc",     "compile C: tcc [args] (tinycc, self-hosted)" },
    { "invoker", "package manager: list, -i <pkg>, -r <pkg>, --upall" },
    { "zip",     "list a ZIP archive <f>" },
    { "unzip",   "unpack a ZIP archive <f> [dir]" },
    { "uptime",  "time since boot" },
    { "sleep",   "pause <ms>" },
    { "reboot",  "reboot machine" },
};

static int help_arg_int(const char *args, const char *long_name, const char *short_name, int dflt) {
    const char *p = args;
    int ln = 0; while (long_name[ln]) ln++;
    int sn = 0; while (short_name[sn]) sn++;
    while (*p) {
        while (*p == ' ') p++;
        int match = 0;
        if (ln > 0 && strncmp(p, long_name, ln) == 0) { p += ln; match = 1; }
        else if (sn > 0 && strncmp(p, short_name, sn) == 0) { p += sn; match = 1; }
        if (match) {
            while (*p == ' ' || *p == '=') p++;
            char *end = 0;
            long v = strtol(p, &end, 10);
            if (end != p && v >= 0 && v <= 1000000) return (int)v;
        }
        while (*p && *p != ' ') p++;
    }
    return dflt;
}

static void cmd_help(char *args) {
    const int n = (int)(sizeof(HELP_CMDS) / sizeof(HELP_CMDS[0]));
    const int col_width = 22;
    const u32 fw = video_font_width();
    u32 screen_cols = fw ? video_get_width() / fw : 80;
    int cols = help_arg_int(args ? args : "", "--column", "-c", 1);
    int rows = help_arg_int(args ? args : "", "--row",    "-r", 0);
    if (cols < 1) cols = 1;
    int max_fit = (int)(screen_cols / (u32)col_width); if (max_fit < 1) max_fit = 1;
    if (cols > max_fit) cols = max_fit;
    if (cols > n) cols = n;
    int rows_per_col = rows > 0 ? rows : (n + cols - 1) / cols;

    console_print_markup("**Xeno shell** — type a command.\n");
    console_print_markup("  help [--column N] [--row M]   layout command list in N columns / M rows\n");
    console_printf("  %d commands, %d column(s)%s\n", n, cols, rows > 0 ? "" : " (auto)");
    console_putc('\n');

    for (int r = 0; r < rows_per_col; r++) {
        for (int c = 0; c < cols; c++) {
            int idx = c * rows_per_col + r;
            if (idx >= n) continue;
            console_puts("  ");
            console_puts(HELP_CMDS[idx].name);
            int len = 0; while (HELP_CMDS[idx].name[len]) len++;
            int pad_to = (cols > 1) ? col_width - 2 : col_width - 2;
            for (int i = len; i < pad_to; i++) console_putc(' ');
            if (cols == 1) console_puts(HELP_CMDS[idx].desc);
        }
        console_putc('\n');
    }
    console_print_markup("\n**Hotkeys:** Ctrl+C cancel, Ctrl+L clear\n");
}

static void cmd_color(char *args) {
    u32 fg = 0xFFFFFF, bg = 0x101010;
    char *p = args;
    while (*p == ' ') p++;
    if (*p) {
        fg = 0;
        while (*p && *p != ' ') {
            char c = *p++; fg *= 16;
            if (c >= '0' && c <= '9') fg += c - '0';
            else if (c >= 'a' && c <= 'f') fg += c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') fg += c - 'A' + 10;
        }
    }
    while (*p == ' ') p++;
    if (*p) {
        bg = 0;
        while (*p && *p != ' ') {
            char c = *p++; bg *= 16;
            if (c >= '0' && c <= '9') bg += c - '0';
            else if (c >= 'a' && c <= 'f') bg += c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') bg += c - 'A' + 10;
        }
    }
    console_set_fg(fg);
    console_set_bg(bg);
    console_printf("fg=0x%x bg=0x%x\n", fg, bg);
}

static void cmd_font(const char *args) {
    const char *p = args; while (*p == ' ') p++;
    if (!*p) { console_font_list(); return; }
    /* take only the first token, ignore trailing spaces */
    char name[64]; int k = 0;
    while (*p && *p != ' ' && k < (int)sizeof(name) - 1) name[k++] = *p++;
    name[k] = 0;
    int rc = console_set_font(name);
    if (rc == 0)
        console_printf("font: %s (%ux%u)\n", name,
                       video_font_width(), video_font_height());
    else if (rc == -1)
        console_printf("font: unknown '%s' (try: font)\n", name);
    else
        console_printf("font: cannot load '%s' (%d)\n", name, rc);
}

static void cmd_mt(void) {
    console_puts("Mouse test: move mouse, click buttons. 5 sec.\n");
    if (xhci_mouse_ready()) console_puts("device: xHCI Boot Mouse\n");
    else if (ps2_keyboard_present()) console_puts("device: PS/2 AUX\n");
    else console_puts("device: (none detected)\n");

    u64 t0 = pit_ticks();
    int lx = -1, ly = -1, lb = -1;
    int events = 0;
    while (pit_ticks() - t0 < 5000) {
        int dx = 0, dy = 0, bt = 0;
        if (xhci_mouse_ready()) xhci_mouse_poll(&dx, &dy, &bt);
        else ps2_mouse_poll(&dx, &dy, &bt);

        int mx = 0, my = 0;
        if (xhci_mouse_ready()) xhci_mouse_position(&mx, &my);
        else ps2_mouse_position(&mx, &my);

        if (mx != lx || my != ly || bt != lb) {
            console_printf("mouse: x=%d y=%d btn=%d (dx=%d dy=%d)\n", mx, my, bt, dx, dy);
            lx = mx; ly = my; lb = bt;
            events++;
        }
        pit_msleep(50);
    }
    console_printf("done (%d change(s))\n", events);
}

static void cmd_grfx(void) {
    int rc = grfx_run();
    if (rc == -1) console_puts("grfx: already running\n");
    else if (rc == -2) console_puts("grfx: needs a 32 bpp framebuffer\n");
    else if (rc == -3) console_puts("grfx: screen must be 640x400 .. 3840x2160\n");
}

static void cmd_screen(void) {
    console_printf("screen: %ux%u @ %u bpp\n",
                   video_get_width(), video_get_height(), video_get_bpp());
}

static char cwd[256] = "/";

static void shell_path(const char *in, char *out) {
    const int OUT_CAP = FAT32_MAX_PATH;

    char work[512]; int w = 0;
    if (!in) in = "";
    if (!(in[0] == '/' || in[0] == '\\')) {
        int c = 0; while (cwd[c] && w < 500) { work[w++] = cwd[c++]; }
        if (w == 0 || work[w-1] != '/') work[w++] = '/';
    } else work[w++] = '/';
    int i = 0; while (in[i] && w < 500) { work[w++] = in[i++]; }
    work[w] = 0;

    char compstore[512]; int cs = 0;
    char *names[128]; int nn = 0;
    int wi = 0; int len = w;
    while (wi < len) {
        while (wi < len && (work[wi] == '/' || work[wi] == '\\')) wi++;
        int st = wi; while (wi < len && work[wi] != '/' && work[wi] != '\\') wi++;
        int cl = wi - st; if (cl == 0) continue;
        if (cl == 1 && work[st] == '.') continue;
        if (cl == 2 && work[st] == '.' && work[st+1] == '.') { if (nn > 0) nn--; continue; }
        if (cs + cl + 1 <= (int)sizeof(compstore)) {
            char *nm = &compstore[cs];
            for (int k = 0; k < cl; k++) compstore[cs + k] = work[st + k];
            compstore[cs + cl] = 0; cs += cl + 1;
            if (nn < 128) names[nn++] = nm;
        }
    }

    int o = 0;
    if (o < OUT_CAP - 1) out[o++] = '/';
    for (int k = 0; k < nn && o < OUT_CAP - 1; k++) {
        int j = 0; while (names[k][j] && o < OUT_CAP - 1) out[o++] = names[k][j++];
        if (o < OUT_CAP - 1) out[o++] = '/';
    }
    if (o > 1) o--;
    out[o] = 0;
    if (o == 0) { out[0] = '/'; out[1] = 0; }
}

static int two_args(const char *args, char *a, char *b) {
    const char *p = args; while (*p == ' ') p++;
    int n = 0; while (*p && *p != ' ') { if (n < FAT32_MAX_NAME-1) a[n++] = *p; p++; } a[n] = 0;
    while (*p == ' ') p++;
    int m = 0; while (*p && *p != ' ') { if (m < FAT32_MAX_NAME-1) b[m++] = *p; p++; } b[m] = 0;
    return (n > 0 && m > 0) ? 0 : -1;
}

/* Resolve the idx-th space separated argument against the working
 * directory into `out` (FAT32_MAX_PATH). Returns -1 when there is no
 * such argument, so a command can tell "missing" from "wrong path". */
static int shell_arg_path(const char *args, int idx, char *out) {
    const char *p = args;
    int n = 0;
    for (;;) {
        while (*p == ' ') p++;
        if (!*p) return -1;
        if (n == idx) break;
        while (*p && *p != ' ') p++;
        n++;
    }
    char tmp[FAT32_MAX_PATH];
    int k = 0;
    while (*p && *p != ' ' && k < FAT32_MAX_PATH - 1) tmp[k++] = *p++;
    tmp[k] = 0;
    if (!k) return -1;
    shell_path(tmp, out);
    return 0;
}

static void ls_cb(const VFS_DIRENT *e, void *ctx) {
    (void)ctx;
    console_printf("  %s", e->name);
    int len = 0; while (e->name[len]) len++;
    for (int i = len; i < 24; i++) console_putc(' ');
    console_printf(" %s %8u\n", e->is_dir ? "<DIR>" : "    ", e->size);
}

static int cmd_mount_fs(void) {
    if (fat32_mounted()) return 0;
    int rc;
    if (blkdev_count() > 0) {
        rc = blkdev_mount_auto();
    } else {
        rc = fat32_init();
        if (rc == 0) console_print_markup("**fs:** FAT32 mounted\n");
    }
    if (rc != 0) { console_print_markup("**fs:** mount failed\n"); return rc; }
    return 0;
}

static void cmd_date(void) {
    rtc_time_t time;
    char formatted[32];
    if (rtc_read(&time) != 0) { console_puts("date: RTC read failed\n"); return; }
    rtc_format(&time, formatted, sizeof(formatted));
    console_printf("%s\n", formatted);
    kprintf("%s\n", formatted);
}

static void cmd_xdrv(const char *arg) {
    const char *p = arg; while (*p == ' ') p++;
    if (!*p) { console_puts("usage: xdrv <path.sys>\n"); return; }
    if (!fat32_mounted() && cmd_mount_fs() != 0) return;

    char path[FAT32_MAX_PATH];
    shell_path(p, path);
    int result = xdrv_load(path);
    if (result == XDRV_OK) console_puts("xdrv: loaded\n");
    else { console_printf("xdrv: failed (%d)\n", result); }
}

static void cmd_xdrvlist(void) {
    int n = xdrv_loaded_count();
    console_printf("XDRV drivers: %d\n", n);
    kprintf("XDRV drivers: %d\n", n);
    for (int i = 0; i < n; i++) {
        const char *name = xdrv_loaded_name(i);
        int status = xdrv_loaded_status(i);
        console_printf("[%d] %-38s %s\n", i, name, status == 1 ? "OK" : "FAILED");
        kprintf("[xdrv] %d %s %s\n", i, name, status == 1 ? "OK" : "FAILED");
    }
}

static int parse_ipv4(const char *text, u32 *out) {
    if (!text || !text[0]) return -1;
    u32 parts[4];
    const char *p = text;
    for (int i = 0; i < 4; i++) {
        u32 value = 0;
        int digits = 0;
        while (*p >= '0' && *p <= '9') {
            value = value * 10 + (u32)(*p - '0');
            if (value > 255) return -1;
            p++; digits++;
        }
        if (!digits) return -1;
        parts[i] = value;
        if (i != 3 && *p++ != '.') return -1;
    }
    if (*p) return -1;
    *out = NET_IP(parts[0], parts[1], parts[2], parts[3]);
    return 0;
}

static void cmd_ping(const char *arg) {
    const char *p = arg; while (*p == ' ') p++;
    u32 ip = NET_IP(10,0,2,2);
    if (*p && parse_ipv4(p, &ip) != 0) { console_puts("usage: ping [a.b.c.d]\n"); return; }
    if (!net_present()) { console_puts("ping: no network device\n"); return; }

    console_printf("PING %u.%u.%u.%u\n", NET_IP_STR(ip));
    kprintf("PING %u.%u.%u.%u\n", NET_IP_STR(ip));
    for (u16 seq = 1; seq <= 4; seq++) {
        icmp_ping(ip, seq);
        u64 start = pit_ticks();
        while (pit_ticks() - start < 500) { net_poll(); pit_msleep(5); }
    }
}

static void cmd_httpget(const char *arg) {
    const char *p = arg; while (*p == ' ') p++;
    if (!*p) { console_puts("usage: httpget http[s]://host[:port]/path\n"); return; }
    if (!net_present()) { console_puts("httpget: no network device\n"); return; }

    static u8 response[32768];
    int n = http_get_url(p, response, sizeof(response) - 1, 1);
    if (n < 0) { console_printf("httpget: failed (%d)\n", n); return; }
    response[n] = 0;
    console_puts((const char *)response);
    if (n == 0 || response[n - 1] != '\n') console_putc('\n');
}

static void cmd_httptext(const char *arg) {
    const char *p = arg; while (*p == ' ') p++;
    if (!*p) { console_puts("usage: httptext http://a.b.c.d[:port]/path\n"); return; }
    if (!net_present()) { console_puts("httptext: no network device\n"); return; }

    static u8 response[512];
    static char text[512];
    int n = http_get_url(p, response, (u32)sizeof(response) - 1, 1);
    if (n < 0) { console_printf("httptext: failed (%d)\n", n); return; }

    int t = html_strip_to_text((const char *)response, (u32)n, text,
                               (u32)sizeof(text));
    if (t < 0) { console_puts("httptext: strip failed\n"); return; }

    console_puts(text);
    if (t == 0 || text[t - 1] != '\n') console_putc('\n');

    char preview[81];
    int k = 0;
    while (k < 80 && text[k]) {
        preview[k] = (text[k] == '\n') ? ' ' : text[k];
        k++;
    }
    preview[k] = 0;
    kprintf("[httptext] text=%d preview=%s\n", t, preview);
}

static void cmd_netinfo(void) {
    const u8 *mac = net_mac();
    console_printf("net: %s %s\n", net_name(), net_present() ? "present" : "none");
    if (mac) console_printf("MAC: %x:%x:%x:%x:%x:%x\n", mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);
    console_printf("IP: %u.%u.%u.%u  mask=%u.%u.%u.%u  gateway=%u.%u.%u.%u\n",
                   NET_IP_STR(net_my_ip()), NET_IP_STR(net_netmask()),
                   NET_IP_STR(net_gateway()));
}

/* ip                      show the current address
 * ip <a.b.c.d[/mask]>     set a static address (gateway and DNS stay
 *                         unless given as "gw a.b.c.d" / "dns a.b.c.d") */
static void cmd_ip(const char *arg) {
    const char *p = arg; while (*p == ' ') p++;
    if (!*p) {
        console_printf("IP: %u.%u.%u.%u  mask=%u.%u.%u.%u  gateway=%u.%u.%u.%u  dns=%u.%u.%u.%u\n",
                       NET_IP_STR(net_my_ip()), NET_IP_STR(net_netmask()),
                       NET_IP_STR(net_gateway()), NET_IP_STR(dns_get_server()));
        console_puts("usage: ip <a.b.c.d[/mask]> [gw a.b.c.d] [dns a.b.c.d]\n");
        return;
    }
    if (!net_present()) { console_puts("ip: no network device\n"); return; }

    char word[40];
    int n = 0;
    while (*p && *p != ' ' && n < (int)sizeof(word) - 1) word[n++] = *p++;
    word[n] = 0;

    /* address, optionally with a /prefix length */
    char *slash = NULL;
    for (int i = 0; word[i]; i++) if (word[i] == '/') { slash = word + i; break; }
    if (slash) *slash = 0;
    u32 addr, mask = net_netmask();
    if (parse_ipv4(word, &addr) != 0) {
        console_puts("usage: ip <a.b.c.d[/mask]> [gw a.b.c.d] [dns a.b.c.d]\n");
        return;
    }
    if (slash) {
        u32 bits = 0;
        for (const char *q = slash + 1; *q; q++) {
            if (*q < '0' || *q > '9' || bits > 32) {
                console_puts("ip: mask must be /0../32\n");
                return;
            }
            bits = bits * 10 + (u32)(*q - '0');
        }
        if (bits > 32) { console_puts("ip: mask must be /0../32\n"); return; }
        mask = bits ? (0xFFFFFFFFu << (32 - bits)) : 0;
    }

    while (*p == ' ') p++;
    while (*p) {
        char key[8];
        int k = 0;
        while (*p && *p != ' ' && k < (int)sizeof(key) - 1) key[k++] = *p++;
        key[k] = 0;
        while (*p == ' ') p++;
        char val[40];
        int v = 0;
        while (*p && *p != ' ' && v < (int)sizeof(val) - 1) val[v++] = *p++;
        val[v] = 0;
        while (*p == ' ') p++;
        u32 extra;
        if (parse_ipv4(val, &extra) != 0) {
            console_puts("ip: expected an address after gw/dns\n");
            return;
        }
        if (strcmp(key, "gw") == 0) net_set_gateway(extra);
        else if (strcmp(key, "dns") == 0) dns_set_server(extra);
        else {
            console_puts("usage: ip <a.b.c.d[/mask]> [gw a.b.c.d] [dns a.b.c.d]\n");
            return;
        }
    }

    net_set_ip(addr);
    net_set_netmask(mask);
    console_printf("IP: %u.%u.%u.%u  mask=%u.%u.%u.%u  gateway=%u.%u.%u.%u  dns=%u.%u.%u.%u\n",
                   NET_IP_STR(net_my_ip()), NET_IP_STR(net_netmask()),
                   NET_IP_STR(net_gateway()), NET_IP_STR(dns_get_server()));
}

static void cmd_dhcp(const char *arg) {
    (void)arg;
    if (!net_present()) { console_puts("dhcp: no network device\n"); return; }
    console_puts("DHCP: asking...\n");
    if (dhcp_configure(5000) == 0) console_puts("DHCP: ok\n");
    else console_puts("DHCP: no answer, see the [dhcp] lines in the log\n");
}

static void cmd_tree(const char *arg) {
    const char *p = arg; while (*p == ' ') p++;
    if (!fat32_mounted() && cmd_mount_fs() != 0) return;

    char input[FAT32_MAX_PATH];
    int k = 0;
    while (*p && *p != ' ' && k < FAT32_MAX_PATH - 1) input[k++] = *p++;
    input[k] = 0;
    while (*p == ' ') p++;
    int depth = 3;
    if (*p >= '0' && *p <= '9') { depth = *p - '0'; p++; }

    char path[FAT32_MAX_PATH];
    shell_path(k ? input : ".", path);
    explorer_tree(path, depth);
}

static int split_two(const char *input, char *a, u32 amax, char *b, u32 bmax) {
    const char *p = input; while (*p == ' ') p++;
    u32 k = 0; while (*p && *p != ' ' && k + 1 < amax) a[k++] = *p++; a[k] = 0;
    while (*p == ' ') p++;
    k = 0; while (*p && k + 1 < bmax) b[k++] = *p++; b[k] = 0;
    return a[0] && b[0] ? 0 : -1;
}

static void cmd_login(const char *arg) {
    char user[AUTH_USER_MAX], pass[AUTH_PASS_MAX];
    if (split_two(arg, user, sizeof(user), pass, sizeof(pass)) != 0) { console_puts("usage: login <user> <password>\n"); return; }
    if (!fat32_mounted() && cmd_mount_fs() != 0) return;
    int result = auth_login(user, pass);
    if (result == 0) console_printf("login: OK as %s\n", auth_username());
    else console_printf("login: failed (%d)\n", result);
}

static void cmd_g0vadd(const char *arg) {
    char user[AUTH_USER_MAX], pass[AUTH_PASS_MAX];
    if (split_two(arg, user, sizeof(user), pass, sizeof(pass)) != 0) { console_puts("usage: g0vadd <user> <password>\n"); return; }
    if (!fat32_mounted() && cmd_mount_fs() != 0) return;
    int result = auth_add_user(user, pass, ROLE_USER);
    console_printf("g0vadd: %s (%d)\n", result == 0 ? "OK" : "failed", result);
}

static void cmd_users(void) {
    auth_user_t users[8];
    int n = auth_list_users(users, 8);
    console_printf("users: %d\n", n);
    for (int i = 0; i < n; i++) console_printf("%s uid=%d role=%d\n", users[i].name, users[i].uid, users[i].role);
}

static void cmd_ps(void) {
    int n = task_count();
    console_printf("tasks: %d\n", n);
    kprintf("tasks: %d\n", n);
    for (int i = 0; i < n; i++) {
        task_t *t = task_get(i);
        if (!t) continue;
        console_printf("[%u] %-22s %-4s sw=%u ticks=%u\n",
                       (unsigned)t->id, t->name, task_state_name(t->state),
                       (unsigned)t->switches, (unsigned)t->ticks);
        kprintf("[%u] %s %s sw=%u ticks=%u\n",
                (unsigned)t->id, t->name, task_state_name(t->state),
                (unsigned)t->switches, (unsigned)t->ticks);
    }
}

static void cmd_ls(const char *path) {
    const char *p = path; while (*p == ' ') p++;
    char ap[FAT32_MAX_PATH]; shell_path(p, ap);
    int rc = vfs_list(ap, ls_cb, 0);
    if (rc != 0) console_printf("ls: cannot list %s\n", ap);
}

static void cmd_md5(const char *args) {
    const char *p = args; while (*p == ' ') p++;
    if (*p == 0) { console_puts("usage: md5 <text>\n"); return; }
    u8 d[16];
    md5(p, strlen(p), d);
    char hex[33];
    md5_hex(d, hex);
    console_printf("md5 = %s\n", hex);
}

#define AES_DEMO_MAX 112

static void cmd_aes(const char *args) {
    const char *p = args; while (*p == ' ') p++;
    if (*p == 0) { console_puts("usage: aes <text>\n"); return; }

    static const char iv_str[] = "Xeno AES-256 IV!";
    u8 key[32], iv[16];
    for (int i = 0; i < 32; i++) key[i] = (u8)i;
    for (int i = 0; i < 16; i++) iv[i] = (u8)iv_str[i];

    u64 len = strlen(p);
    if (len > AES_DEMO_MAX) len = AES_DEMO_MAX;
    u64 padded = (len + 15) & ~15ULL;
    if (padded == 0) padded = 16;

    u8 pt[128], ct[128], back[128];
    for (u64 i = 0; i < padded; i++) pt[i] = (i < len) ? (u8)p[i] : 0;

    aes_ctx_t ctx;
    aes_setkey(&ctx, key, 256);
    aes_cbc_encrypt(&ctx, iv, pt, ct, padded);
    aes_cbc_decrypt(&ctx, iv, ct, back, padded);
    back[len] = 0;

    console_puts("ct = ");
    for (u64 i = 0; i < padded; i++) console_printf("%02x", ct[i]);
    console_putc('\n');

    int ok = 1;
    for (u64 i = 0; i < len; i++) if (back[i] != pt[i]) ok = 0;
    console_printf("pt = %s\n", back);
    console_printf("aes-256-cbc roundtrip %s\n", ok ? "ok" : "FAILED");

    u8 ctr_out[128], ctr_back[128];
    aes_ctr(&ctx, iv, pt, ctr_out, padded);
    aes_ctr(&ctx, iv, ctr_out, ctr_back, padded);
    int ctr_ok = 1;
    for (u64 i = 0; i < len; i++) if (ctr_back[i] != pt[i]) ctr_ok = 0;
    console_puts("ctr = ");
    for (u64 i = 0; i < padded; i++) console_printf("%02x", ctr_out[i]);
    console_putc('\n');
    console_printf("aes-256-ctr roundtrip %s\n", ctr_ok ? "ok" : "FAILED");
}

static void cmd_sha256(const char *args) {
    const char *p = args; while (*p == ' ') p++;
    if (*p == 0) { console_puts("usage: sha256 <text>\n"); return; }
    u8 d[32];
    sha256(p, strlen(p), d);
    char hex[65];
    sha256_hex(d, hex);
    console_printf("sha256 = %s\n", hex);
}

static void cmd_sha512(const char *args) {
    const char *p = args; while (*p == ' ') p++;
    if (*p == 0) { console_puts("usage: sha512 <text>\n"); return; }
    u8 d[64];
    sha512(p, strlen(p), d);
    char hex[129];
    sha512_hex(d, hex);
    console_printf("sha512 = %s\n", hex);
}

static void cmd_hmac(const char *args) {
    static const char key[] = "Xeno HMAC-SHA256 key!";
    const char *p = args; while (*p == ' ') p++;
    if (*p == 0) { console_puts("usage: hmac <text>\n"); return; }
    u8 d[32];
    hmac_sha256(key, strlen(key), p, strlen(p), d);
    char hex[65];
    sha256_hex(d, hex);
    console_printf("hmac-sha256 = %s\n", hex);
}

static bn_t g_dh_x, g_dh_y, g_dh_A, g_dh_B;

static void cmd_dh(const char *args) {
    static bn_t k1, k2;
    static char buf[560];
    bn_t *x = &g_dh_x, *y = &g_dh_y, *A = &g_dh_A, *B = &g_dh_B;
    (void)args;

    dh_seed();
    dh_secret(x);
    dh_secret(y);

    console_puts("dh: group14 2048-bit prime, g=2\n");
    dh_public(x, A);
    dh_public(y, B);

    bn_to_hex(A, buf, sizeof(buf)); buf[16] = 0;
    console_printf("dh: A = %s...\n", buf);
    bn_to_hex(B, buf, sizeof(buf)); buf[16] = 0;
    console_printf("dh: B = %s...\n", buf);

    int ok = dh_shared(x, B, &k1) && dh_shared(y, A, &k2) &&
             bn_cmp(&k1, &k2) == 0;
    bn_to_hex(&k1, buf, sizeof(buf)); buf[16] = 0;
    console_printf("dh: K = %s...\n", buf);
    console_printf("dh: client and server %s\n", ok ? "agree: ok" : "FAILED");
}

/* one DH group14 exchange: derive the transport keys and the session id */
static int shell_kex(ssh_keys_t *keys, u8 sid[32]) {
    static bn_t K;
    static u8 ab[2][256], kb[256];
    bn_t *x = &g_dh_x, *y = &g_dh_y, *A = &g_dh_A, *B = &g_dh_B;
    u32 alen, klen;

    dh_seed();
    dh_secret(x);
    dh_secret(y);
    dh_public(x, A);
    dh_public(y, B);
    if (!dh_shared(x, B, &K)) return 0;

    klen = bn_to_bin(&K, kb, sizeof(kb));
    alen = bn_to_bin(A, ab[0], sizeof(ab[0]));
    u32 blen = bn_to_bin(B, ab[1], sizeof(ab[1]));

    sha256_ctx_t c;
    sha256_init(&c);
    sha256_update(&c, "XenoSSHv2", 9);
    sha256_update(&c, ab[0], alen);
    sha256_update(&c, ab[1], blen);
    sha256_final(&c, sid);

    ssh_derive(kb, klen, sid, 32, sid, 32, keys);
    return 1;
}

static void cmd_ssh2(const char *args) {
    static u8 payload[32], pkt[192], back[64];
    u8 sid[32];
    ssh_keys_t base, tx, rx;
    u32 plen = 0;
    (void)args;

    if (!shell_kex(&base, sid)) {
        console_puts("ssh2: kex failed\n");
        return;
    }

    console_puts("ssh2: kex ok, keys derived (aes-256-ctr + hmac-sha256)\n");

    tx = base;
    rx = base;
    memcpy(payload, "hello from xeno", 15);
    u32 n = ssh_packet_seal(&tx, 1, 0, payload, 15, pkt, sizeof(pkt));
    if (!n) { console_puts("ssh2: seal failed\n"); return; }
    console_printf("ssh2: sealed %u bytes\n", n);

    if (ssh_packet_open(&rx, 1, 0, pkt, n, back, sizeof(back), &plen) == 1 &&
        plen == 15 && memcmp(back, payload, 15) == 0)
        console_puts("ssh2 packet roundtrip ok\n");
    else
        console_puts("ssh2 packet roundtrip FAILED\n");

    rx = base;
    pkt[6] ^= 0x01;
    if (ssh_packet_open(&rx, 1, 0, pkt, n, back, sizeof(back), &plen) == 0)
        console_puts("ssh2 tamper rejected: ok\n");
    else
        console_puts("ssh2 tamper rejected: FAILED\n");
}

static void shell_hex(const u8 *d, u64 n, char *out) {
    static const char H[] = "0123456789abcdef";
    for (u64 i = 0; i < n; i++) {
        out[2 * i] = H[d[i] >> 4];
        out[2 * i + 1] = H[d[i] & 15];
    }
    out[2 * n] = 0;
}

static int shell_unhex(const char *s, u8 *out, int n) {
    for (int i = 0; i < n; i++) {
        int hi = s[2 * i], lo = s[2 * i + 1];
        if (!hi || !lo) return 0;
        hi = hi >= '0' && hi <= '9' ? hi - '0' : (hi | 32) - 'a' + 10;
        lo = lo >= '0' && lo <= '9' ? lo - '0' : (lo | 32) - 'a' + 10;
        if (hi < 0 || hi > 15 || lo < 0 || lo > 15) return 0;
        out[i] = (u8)((hi << 4) | lo);
    }
    return 1;
}

static void cmd_ed25519(const char *args) {
    const char *p = args; while (*p == ' ') p++;
    u8 seed[32], pub[32], sig[64];
    char hex[129];
    u64 len = strlen(p);

    if (!shell_unhex(ED25519_SEED_HEX, seed, 32)) {
        console_puts("ed25519: seed error\n");
        return;
    }
    ed25519_public_key(seed, pub);
    ed25519_sign(seed, p, len, sig);

    shell_hex(seed, 32, hex);
    console_printf("ed25519: seed %s\n", hex);
    shell_hex(pub, 32, hex);
    console_printf("ed25519: pub  %s\n", hex);
    shell_hex(sig, 64, hex);
    console_printf("ed25519: sig  %s\n", hex);

    if (ed25519_verify(pub, p, len, sig))
        console_puts("ed25519: verify ok\n");
    else
        console_puts("ed25519: verify FAILED\n");

    sig[0] ^= 0x01;                         /* a flipped bit must fail */
    if (!ed25519_verify(pub, p, len, sig))
        console_puts("ed25519: tamper rejected: ok\n");
    else
        console_puts("ed25519: tamper rejected: FAILED\n");
}

/* RSA-4096 host key demo: sign a digest with the frozen machine key,
 * check it with the public key, then flip a bit and check it fails */
static void cmd_rsa(const char *args) {
    const char *p = args; while (*p == ' ') p++;
    const rsa_key_t *k = rsa_os_key();
    u8 digest[64], sig[RSA_KEY_BYTES], nbuf[RSA_KEY_BYTES], ebuf[16];
    char hex[65];
    u32 sl, nl, el, dlen;
    int big;

    big = strlen(p) > 48;                   /* long text: sign with sha-512 */
    dlen = big ? 64 : 32;
    if (big) sha512(p, strlen(p), digest);
    else sha256(p, strlen(p), digest);

    nl = rsa_key_n(k, nbuf, sizeof(nbuf));
    el = rsa_key_e(k, ebuf, sizeof(ebuf));
    shell_hex(nbuf, nl > 16 ? 16 : nl, hex);
    console_printf("rsa: n    %u bytes, %s...\n", nl, hex);
    console_printf("rsa: e    %u bytes\n", el);

    sl = rsa_sign(k, big, digest, dlen, sig, sizeof(sig));
    if (!sl) {
        console_puts("rsa: sign FAILED\n");
        return;
    }
    shell_hex(sig, 16, hex);
    console_printf("rsa: sig  %u bytes, %s...\n", sl, hex);

    if (rsa_verify(nbuf, nl, ebuf, el, big, digest, dlen, sig, sl))
        console_puts("rsa: verify ok\n");
    else
        console_puts("rsa: verify FAILED\n");

    sig[sl / 2] ^= 0x01;                    /* a flipped bit must fail */
    if (!rsa_verify(nbuf, nl, ebuf, el, big, digest, dlen, sig, sl))
        console_puts("rsa: tamper rejected: ok\n");
    else
        console_puts("rsa: tamper rejected: FAILED\n");
}

/* password policy for sshauth: the real OS user database */
static int sshauth_password(const char *user, const char *pass) {
    int rc = auth_verify(user, pass);
    if (rc == -1) {
        auth_init();                /* first boot: /ETC does not exist yet */
        rc = auth_verify(user, pass);
    }
    return rc == 0;
}

/* one round trip through the sealed packet layer, client to server */
static int sshauth_c2s(ssh_keys_t *tx, ssh_keys_t *rx, u32 *seq,
                       const u8 *req, u32 rlen, u8 *out, u32 cap, u32 *olen) {
    static u8 pkt[4 + SSH_PACKET_MAX + 64];
    u32 n = ssh_packet_seal(tx, 1, (*seq)++, req, rlen, pkt, sizeof(pkt));
    if (!n) return 0;
    return ssh_packet_open(rx, 1, *seq - 1, pkt, n, out, cap, olen);
}

/* one round trip through the sealed packet layer, server to client */
static int sshauth_s2c(ssh_keys_t *tx, ssh_keys_t *rx, u32 *seq,
                       const u8 *rep, u32 rlen, u8 *out, u32 cap, u32 *olen) {
    static u8 pkt[4 + SSH_PACKET_MAX + 64];
    u32 n = ssh_packet_seal(tx, 0, (*seq)++, rep, rlen, pkt, sizeof(pkt));
    if (!n) return 0;
    return ssh_packet_open(rx, 0, *seq - 1, pkt, n, out, cap, olen);
}

/* RFC 4252 flow: service request, password, publickey (probe, sign,
 * unknown key, forged signature), all sealed inside SSH binary packets */
static void cmd_sshauth(const char *args) {
    static u8 sid[32];
    static u8 prefix[SSH_AUTH_MAX], req[SSH_AUTH_MAX], rep[SSH_AUTH_MAX];
    static u8 smsg[4 + 64 + SSH_AUTH_MAX], sig[64];
    static u8 key[32], other[32], seed[32], oseed[32];
    static u8 in[SSH_AUTH_MAX], outb[SSH_AUTH_MAX];
    ssh_keys_t base, c_tx, s_rx, s_tx, c_rx;
    ssh_auth_t srv;
    u32 c_seq = 0, s_seq = 0, n, m, r, plen = 0;
    (void)args;

    if (!fat32_mounted() && cmd_mount_fs() != 0) {
        console_puts("sshauth: no filesystem\n");
        return;
    }
    if (!shell_kex(&base, sid)) {
        console_puts("sshauth: kex failed\n");
        return;
    }
    c_tx = s_rx = s_tx = c_rx = base;

    if (!shell_unhex(ED25519_SEED_HEX, seed, 32)) {
        console_puts("sshauth: seed error\n");
        return;
    }
    ed25519_public_key(seed, key);
    memcpy(oseed, seed, 32);
    oseed[0] ^= 0x01;               /* a second identity, not authorised */
    ed25519_public_key(oseed, other);

    srv.session_id = sid;
    srv.sid_len = 32;
    srv.user = "root";
    srv.password_ok = sshauth_password;
    srv.auth_keys = key;
    srv.auth_keys_n = 1;

    /* 1. request the ssh-userauth service */
    n = ssh_auth_build_service(req, sizeof(req));
    if (!n || !sshauth_c2s(&c_tx, &s_rx, &c_seq, req, n, in, sizeof(in), &plen))
        goto transport_fail;
    r = ssh_auth_service(in, plen, rep, sizeof(rep));
    if (!r || !sshauth_s2c(&s_tx, &c_rx, &s_seq, rep, r, outb, sizeof(outb), &plen))
        goto transport_fail;
    if (plen < 1 || outb[0] != SSH_MSG_SERVICE_ACCEPT) {
        console_puts("sshauth: service FAILED\n");
        return;
    }
    console_puts("sshauth: service accepted: ok\n");

    /* 2. password authentication against /ETC */
    n = ssh_auth_build_password(req, sizeof(req), "root", "ssh-connection", "root");
    if (!n || !sshauth_c2s(&c_tx, &s_rx, &c_seq, req, n, in, sizeof(in), &plen))
        goto transport_fail;
    r = ssh_auth_request(&srv, in, plen, rep, sizeof(rep));
    if (!r || !sshauth_s2c(&s_tx, &c_rx, &s_seq, rep, r, outb, sizeof(outb), &plen))
        goto transport_fail;
    if (plen < 1 || outb[0] != SSH_MSG_USERAUTH_SUCCESS) {
        console_puts("sshauth: password FAILED\n");
        return;
    }
    console_puts("sshauth: password accepted: ok\n");

    /* 3. a wrong password must be refused */
    n = ssh_auth_build_password(req, sizeof(req), "root", "ssh-connection", "nope");
    if (!n || !sshauth_c2s(&c_tx, &s_rx, &c_seq, req, n, in, sizeof(in), &plen))
        goto transport_fail;
    r = ssh_auth_request(&srv, in, plen, rep, sizeof(rep));
    if (!r || !sshauth_s2c(&s_tx, &c_rx, &s_seq, rep, r, outb, sizeof(outb), &plen))
        goto transport_fail;
    if (plen < 1 || outb[0] != SSH_MSG_USERAUTH_FAILURE) {
        console_puts("sshauth: wrong password NOT rejected\n");
        return;
    }
    console_puts("sshauth: wrong password rejected: ok\n");

    /* 4. key probe: authorised key, signature not sent yet */
    n = ssh_auth_pubkey_prefix(req, sizeof(req), "root", "ssh-connection", key, 0);
    if (!n || !sshauth_c2s(&c_tx, &s_rx, &c_seq, req, n, in, sizeof(in), &plen))
        goto transport_fail;
    r = ssh_auth_request(&srv, in, plen, rep, sizeof(rep));
    if (!r || !sshauth_s2c(&s_tx, &c_rx, &s_seq, rep, r, outb, sizeof(outb), &plen))
        goto transport_fail;
    if (plen < 1 || outb[0] != SSH_MSG_USERAUTH_PK_OK) {
        console_puts("sshauth: key probe FAILED\n");
        return;
    }
    console_puts("sshauth: key probe pk_ok: ok\n");

    /* 5. signed publickey request with the authorised key */
    n = ssh_auth_pubkey_prefix(prefix, sizeof(prefix), "root", "ssh-connection", key, 1);
    if (!n) { console_puts("sshauth: prefix error\n"); return; }
    m = ssh_auth_sig_input(sid, 32, prefix, n, smsg, sizeof(smsg));
    if (!m) { console_puts("sshauth: sign input error\n"); return; }
    ed25519_sign(seed, smsg, m, sig);
    m = ssh_auth_build_publickey(req, sizeof(req), prefix, n, sig);
    if (!m || !sshauth_c2s(&c_tx, &s_rx, &c_seq, req, m, in, sizeof(in), &plen))
        goto transport_fail;
    r = ssh_auth_request(&srv, in, plen, rep, sizeof(rep));
    if (!r || !sshauth_s2c(&s_tx, &c_rx, &s_seq, rep, r, outb, sizeof(outb), &plen))
        goto transport_fail;
    if (plen < 1 || outb[0] != SSH_MSG_USERAUTH_SUCCESS) {
        console_puts("sshauth: publickey FAILED\n");
        return;
    }
    console_puts("sshauth: publickey accepted: ok\n");

    /* 6. an unlisted key is refused even with a valid signature */
    n = ssh_auth_pubkey_prefix(prefix, sizeof(prefix), "root", "ssh-connection", other, 1);
    if (!n) { console_puts("sshauth: prefix error\n"); return; }
    m = ssh_auth_sig_input(sid, 32, prefix, n, smsg, sizeof(smsg));
    if (!m) { console_puts("sshauth: sign input error\n"); return; }
    ed25519_sign(oseed, smsg, m, sig);
    m = ssh_auth_build_publickey(req, sizeof(req), prefix, n, sig);
    if (!m || !sshauth_c2s(&c_tx, &s_rx, &c_seq, req, m, in, sizeof(in), &plen))
        goto transport_fail;
    r = ssh_auth_request(&srv, in, plen, rep, sizeof(rep));
    if (!r || !sshauth_s2c(&s_tx, &c_rx, &s_seq, rep, r, outb, sizeof(outb), &plen))
        goto transport_fail;
    if (plen < 1 || outb[0] != SSH_MSG_USERAUTH_FAILURE) {
        console_puts("sshauth: unknown key NOT rejected\n");
        return;
    }
    console_puts("sshauth: unknown key rejected: ok\n");

    /* 7. a signature from a different key is refused */
    n = ssh_auth_pubkey_prefix(prefix, sizeof(prefix), "root", "ssh-connection", key, 1);
    if (!n) { console_puts("sshauth: prefix error\n"); return; }
    m = ssh_auth_sig_input(sid, 32, prefix, n, smsg, sizeof(smsg));
    if (!m) { console_puts("sshauth: sign input error\n"); return; }
    ed25519_sign(oseed, smsg, m, sig);     /* wrong identity signed it */
    m = ssh_auth_build_publickey(req, sizeof(req), prefix, n, sig);
    if (!m || !sshauth_c2s(&c_tx, &s_rx, &c_seq, req, m, in, sizeof(in), &plen))
        goto transport_fail;
    r = ssh_auth_request(&srv, in, plen, rep, sizeof(rep));
    if (!r || !sshauth_s2c(&s_tx, &c_rx, &s_seq, rep, r, outb, sizeof(outb), &plen))
        goto transport_fail;
    if (plen < 1 || outb[0] != SSH_MSG_USERAUTH_FAILURE) {
        console_puts("sshauth: bad signature NOT rejected\n");
        return;
    }
    console_puts("sshauth: bad signature rejected: ok\n");

    console_puts("sshauth: all checks passed\n");
    return;

transport_fail:
    console_puts("sshauth: transport FAILED\n");
}

/* serve one real SSH session: listen, wait for a client, run kex and
 * userauth over TCP, execute one channel command, close */
static void cmd_sshd(const char *args) {
    const char *p = args;
    u32 port = 22;

    while (*p == ' ') p++;
    if (*p) {
        port = 0;
        while (*p >= '0' && *p <= '9') {
            port = port * 10 + (u32)(*p++ - '0');
            if (port > 65535) break;
        }
        if (port == 0 || port > 65535 || (*p && *p != ' ')) {
            console_puts("usage: sshd [port]\n");
            return;
        }
    }
    if (!fat32_mounted() && cmd_mount_fs() != 0) {
        console_puts("sshd: no filesystem (userauth needs /ETC)\n");
        return;
    }
    ssh_server_run((u16)port);
}

static void cmd_cat(const char *path) {
    const char *p = path; while (*p == ' ') p++;
    if (*p == 0) { console_puts("usage: cat <file>\n"); return; }
    char ap[FAT32_MAX_PATH]; shell_path(p, ap);
    static u8 buf[4096];
    int fd = open(ap, O_RDONLY);
    if (fd < 0) { console_printf("cat: cannot read %s\n", ap); return; }
    long n;
    while ((n = read(fd, buf, sizeof(buf))) > 0)
        for (long i = 0; i < n; i++) console_putc((char)buf[i]);
    close(fd);
    console_putc('\n');
}

/* ---- text tools and directory walks ------------------------------- *
 * grep/head/tail/wc stream a file through one shared chunk buffer, so
 * the four of them add no .bss of their own.  find/du/rm -r/cp -r
 * share one array of directory paths walked breadth first: a parent is
 * always visited before its children, which is what lets rm -r remove
 * the directories in reverse order and still end up empty.          */

static u8 tu_buf[2048];

static int tu_mount(void) {
    return (fat32_mounted() || cmd_mount_fs() == 0) ? 0 : -1;
}

/* first space separated word of `a` into `out`, returns the rest     */
static const char *tu_word(const char *a, char *out, u32 cap) {
    while (*a == ' ') a++;
    u32 k = 0;
    while (*a && *a != ' ' && k + 1 < cap) out[k++] = *a++;
    out[k] = 0;
    while (*a == ' ') a++;
    return a;
}

/* read exactly len bytes, or report the short read                  */
static int tu_readall(int fd, u8 *b, u32 len) {
    u32 got = 0;
    while (got < len) {
        long r = read(fd, b + got, len - got);
        if (r <= 0) break;
        got += (u32)r;
    }
    return got == len ? 0 : -1;
}

static u32 grep_hit(const char *line, u32 no, const char *pat, int numbered) {
    if (!strstr(line, pat)) return 0;
    if (numbered) console_printf("%u:%s\n", no, line);
    else { console_puts(line); console_putc('\n'); }
    return 1;
}

/* grep [-n] <pattern> <file>: the lines that contain the pattern    */
static void cmd_grep(const char *a) {
    int numbered = 0;
    while (*a == ' ') a++;
    if (a[0] == '-' && a[1] == 'n' && (a[2] == ' ' || a[2] == 0)) { numbered = 1; a += 2; }

    char pat[96], file[FAT32_MAX_NAME];
    a = tu_word(a, pat, sizeof pat);
    tu_word(a, file, sizeof file);
    if (!pat[0] || !file[0]) { console_puts("usage: grep [-n] <pattern> <file>\n"); return; }
    if (tu_mount() != 0) return;

    char ap[FAT32_MAX_PATH]; shell_path(file, ap);
    int fd = open(ap, O_RDONLY);
    if (fd < 0) { console_printf("grep: cannot read %s\n", ap); return; }

    /* a line longer than the buffer keeps its head and loses the
     * tail, it is never split into two - the count stays right     */
    char line[192];
    u32 ll = 0, no = 0, hits = 0;
    long n;
    while ((n = read(fd, tu_buf, sizeof tu_buf)) > 0) {
        for (long i = 0; i < n; i++) {
            char c = (char)tu_buf[i];
            if (c != '\n') { if (ll + 1 < sizeof line) line[ll++] = c; continue; }
            line[ll] = 0; ll = 0; no++;
            hits += grep_hit(line, no, pat, numbered);
        }
    }
    if (ll) { line[ll] = 0; no++; hits += grep_hit(line, no, pat, numbered); }
    close(fd);
    console_printf("grep: %u of %u line(s) matched\n", hits, no);
}

/* head <file> [n]: the first n lines, 10 by default                 */
static void cmd_head(const char *a) {
    char file[FAT32_MAX_NAME];
    a = tu_word(a, file, sizeof file);
    u32 want = 10;
    if (*a >= '0' && *a <= '9') {
        want = 0;
        while (*a >= '0' && *a <= '9') want = want * 10 + (u32)(*a++ - '0');
        if (!want) want = 1;
        if (want > 100000) want = 100000;
    }
    if (!file[0]) { console_puts("usage: head <file> [n]\n"); return; }
    if (tu_mount() != 0) return;

    char ap[FAT32_MAX_PATH]; shell_path(file, ap);
    int fd = open(ap, O_RDONLY);
    if (fd < 0) { console_printf("head: cannot read %s\n", ap); return; }

    u32 no = 0;
    char last = 0;
    long n;
    int stop = 0;
    while (!stop && (n = read(fd, tu_buf, sizeof tu_buf)) > 0) {
        for (long i = 0; i < n && !stop; i++) {
            char c = (char)tu_buf[i];
            console_putc(c);
            last = c;
            if (c == '\n' && ++no >= want) stop = 1;
        }
    }
    if (last != '\n') console_putc('\n');
    close(fd);
}

/* tail <file> [n]: the last n lines, 10 by default.
 * The window is the last 64 KB; when that holds fewer than n lines
 * the whole file is read instead, so the answer does not depend on
 * how large the file happens to be.                                */
static void cmd_tail(const char *a) {
    char file[FAT32_MAX_NAME];
    a = tu_word(a, file, sizeof file);
    u32 want = 10;
    if (*a >= '0' && *a <= '9') {
        want = 0;
        while (*a >= '0' && *a <= '9') want = want * 10 + (u32)(*a++ - '0');
        if (!want) want = 1;
        if (want > 100000) want = 100000;
    }
    if (!file[0]) { console_puts("usage: tail <file> [n]\n"); return; }
    if (tu_mount() != 0) return;

    char ap[FAT32_MAX_PATH]; shell_path(file, ap);
    int fd = open(ap, O_RDONLY);
    if (fd < 0) { console_printf("tail: cannot read %s\n", ap); return; }

    long size = lseek(fd, 0, SEEK_END);
    if (size <= 0) { close(fd); console_putc('\n'); return; }

    u32 win = (size > 65536) ? 65536u : (u32)size;
    u8 *b = (u8 *)malloc(win);
    if (!b) { close(fd); console_puts("tail: out of memory\n"); return; }

    int bad = (lseek(fd, size - (long)win, SEEK_SET) < 0) ||
              (tu_readall(fd, b, win) != 0);
    u32 nl = 0;
    if (!bad) for (u32 i = 0; i < win; i++) if (b[i] == '\n') nl++;

    if (!bad && nl <= want && win < (u32)size && size <= 262144) {
        /* the window was too small and the file fits in the heap  */
        free(b);
        win = (u32)size;
        b = (u8 *)malloc(win);
        bad = !b || lseek(fd, 0, SEEK_SET) < 0 || tu_readall(fd, b, win) != 0;
        nl = 0;
        if (!bad) for (u32 i = 0; i < win; i++) if (b[i] == '\n') nl++;
    }

    if (bad) { free(b); close(fd); console_puts("tail: read failed\n"); return; }

    u32 start = 0;
    if (nl > want) {
        u32 skip = nl - want;
        for (u32 i = 0; i < win; i++)
            if (b[i] == '\n' && --skip == 0) { start = i + 1; break; }
    } else if (win < (u32)size) {
        /* too big to read at once and still short of n lines: drop
         * the first, half drawn, line rather than print it broken  */
        for (u32 i = 0; i < win; i++) if (b[i] == '\n') { start = i + 1; break; }
    }
    for (u32 i = start; i < win; i++) console_putc((char)b[i]);
    if (b[win - 1] != '\n') console_putc('\n');
    free(b);
    close(fd);
}

/* wc <file>: lines, words and bytes                                */
static void cmd_wc(const char *a) {
    char file[FAT32_MAX_NAME];
    tu_word(a, file, sizeof file);
    if (!file[0]) { console_puts("usage: wc <file>\n"); return; }
    if (tu_mount() != 0) return;

    char ap[FAT32_MAX_PATH]; shell_path(file, ap);
    int fd = open(ap, O_RDONLY);
    if (fd < 0) { console_printf("wc: cannot read %s\n", ap); return; }

    u32 lines = 0, words = 0, bytes = 0;
    int inword = 0;
    long n;
    while ((n = read(fd, tu_buf, sizeof tu_buf)) > 0) {
        for (long i = 0; i < n; i++) {
            u8 c = tu_buf[i];
            bytes++;
            if (c == '\n') lines++;
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') inword = 0;
            else if (!inword) { inword = 1; words++; }
        }
    }
    close(fd);
    console_printf("%u lines  %u words  %u bytes  %s\n", lines, words, bytes, ap);
}

/* ---- directory walks --------------------------------------------- */

/* The walk lives on the heap rather than in .bss: 128 x 256 bytes
 * would eat the rest of the kernel's .bss budget (the image has to
 * stop before the VGA aperture), the heap has half a megabyte, and
 * two of these commands never run at the same time.                 */
#define XWALK_MAX 128
static char (*xwalk)[FAT32_MAX_PATH];
static u32 xwalk_n;

static int xwalk_get(void) {
    if (!xwalk)
        xwalk = (char (*)[FAT32_MAX_PATH])malloc((u64)XWALK_MAX * FAT32_MAX_PATH);
    return xwalk ? 0 : -1;
}

/* out = dir with a single slash and the name appended               */
static int xjoin(const char *dir, const char *name, char *out) {
    u32 i = 0;
    while (dir[i] && i + 1 < FAT32_MAX_PATH) { out[i] = dir[i]; i++; }
    if (i == 0 || out[i - 1] != '/') {
        if (i + 1 >= FAT32_MAX_PATH) return 0;
        out[i++] = '/';
    }
    u32 k = 0;
    while (name[k] && i + 1 < FAT32_MAX_PATH) out[i++] = name[k++];
    if (name[k]) return 0;                      /* did not fit      */
    out[i] = 0;
    return 1;
}

static char *xwalk_push(const char *dir, const char *name, int *full) {
    if (!xwalk || xwalk_n >= XWALK_MAX) { if (full) *full = 1; return 0; }
    char *q = xwalk[xwalk_n];
    if (!xjoin(dir, name, q)) { if (full) *full = 1; return 0; }
    xwalk_n++;
    return q;
}

/* the walk starts at this path, which becomes entry zero            */
static void xwalk_root(const char *path) {
    u32 k = 0;
    while (path[k] && k + 1 < FAT32_MAX_PATH) { xwalk[0][k] = path[k]; k++; }
    xwalk[0][k] = 0;
    xwalk_n = 1;
}

static int xentry(const VFS_DIRENT *e) {
    return e->name[0] && strcmp(e->name, ".") != 0 && strcmp(e->name, "..") != 0;
}

static char xup(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - ('a' - 'A')) : c;
}

/* case insensitive substring: the volume hands 8.3 names back in
 * upper case while the shell accepts a path in any case, so
 * `find a.txt` has to find A.TXT                                     */
static int xi_match(const char *hay, const char *needle) {
    if (!*needle) return 1;
    for (; *hay; hay++) {
        const char *a = hay, *b = needle;
        while (*a && *b && xup(*a) == xup(*b)) { a++; b++; }
        if (!*b) return 1;
    }
    return 0;
}

static void xprint(const char *dir, const char *name, int is_dir) {
    console_puts(dir);
    if (dir[0] && dir[strlen(dir) - 1] != '/') console_putc('/');
    console_puts(name);
    if (is_dir) console_putc('/');
    console_putc('\n');
}

typedef struct { const char *pat; const char *dir; u32 hits; int full; } xfind_t;

static void xfind_cb(const VFS_DIRENT *e, void *ctx) {
    xfind_t *f = (xfind_t *)ctx;
    if (!xentry(e)) return;
    if (xi_match(e->name, f->pat)) { xprint(f->dir, e->name, e->is_dir); f->hits++; }
    if (e->is_dir) (void)xwalk_push(f->dir, e->name, &f->full);
}

/* find <name> [dir]: the files and folders whose name contains name */
static void cmd_find(const char *a) {
    char pat[FAT32_MAX_NAME], dir[FAT32_MAX_PATH];
    a = tu_word(a, pat, sizeof pat);
    tu_word(a, dir, sizeof dir);
    if (!pat[0]) { console_puts("usage: find <name> [dir]\n"); return; }
    if (tu_mount() != 0) return;

    char root[FAT32_MAX_PATH];
    shell_path(dir[0] ? dir : "", root);
    if (xwalk_get() != 0) { console_puts("find: out of memory\n"); return; }
    xwalk_root(root);

    xfind_t f;
    f.pat = pat; f.dir = 0; f.hits = 0; f.full = 0;
    for (u32 i = 0; i < xwalk_n; i++) {
        f.dir = xwalk[i];
        (void)vfs_list(xwalk[i], xfind_cb, &f);
    }
    console_printf("find: %u hit(s)\n", f.hits);
    if (f.full) console_puts("find: walk queue full, some folders were skipped\n");
}

typedef struct { const char *dir; u64 bytes; u32 files; int full; } xdu_t;

static void xdu_cb(const VFS_DIRENT *e, void *ctx) {
    xdu_t *d = (xdu_t *)ctx;
    if (!xentry(e)) return;
    if (e->is_dir) (void)xwalk_push(d->dir, e->name, &d->full);
    else { d->bytes += e->size; d->files++; }
}

/* du [dir]: the bytes a directory tree holds                        */
static void cmd_du(const char *a) {
    char dir[FAT32_MAX_PATH];
    tu_word(a, dir, sizeof dir);
    if (tu_mount() != 0) return;

    char root[FAT32_MAX_PATH];
    shell_path(dir[0] ? dir : "", root);
    if (xwalk_get() != 0) { console_puts("du: out of memory\n"); return; }
    xwalk_root(root);

    xdu_t d;
    d.dir = 0; d.bytes = 0; d.files = 0; d.full = 0;
    for (u32 i = 0; i < xwalk_n; i++) {
        d.dir = xwalk[i];
        (void)vfs_list(xwalk[i], xdu_cb, &d);
    }
    console_printf("du %s: %llu byte(s) in %u file(s), %u KiB\n",
                   root, d.bytes, d.files, (u32)(d.bytes / 1024));
    if (d.full) console_puts("du: walk queue full, some folders were skipped\n");
}

/* df: what the volume holds and what is still free                  */
static void cmd_df(void) {
    if (tu_mount() != 0) return;
    u64 total = 0, freeb = 0;
    fat32_space(&total, &freeb);
    u64 used = (total > freeb) ? total - freeb : 0;
    u32 pct = total ? (u32)((used * 100) / total) : 0;
    console_printf("FAT32  %llu MiB total  %llu MiB used  %llu MiB free  (%u%% used)\n",
                   total >> 20, used >> 20, freeb >> 20, pct);
}

typedef struct { VFS_DIRENT *ents; u32 n, cap; } xfill_t;

static void xcount_cb(const VFS_DIRENT *e, void *ctx) {
    if (xentry(e)) (*(u32 *)ctx)++;
}

static void xfill_cb(const VFS_DIRENT *e, void *ctx) {
    xfill_t *f = (xfill_t *)ctx;
    if (!xentry(e)) return;
    if (f->n < f->cap) { f->ents[f->n] = *e; f->n++; }
}

/* Copy the entries of one directory into a heap block: dir_scan
 * keeps its sector buffer across callbacks, so removing a file while
 * its own directory is still being scanned would pull the rug from
 * under it.  Returns -1 when the directory cannot be read or the
 * block cannot be allocated; a directory with more than 512 entries
 * is reported through overflow.                                    */
static int xcollect(const char *dir, VFS_DIRENT **out_ents, u32 *out_n,
                    int *overflow) {
    u32 cnt = 0;
    *out_ents = 0;
    *out_n = 0;
    *overflow = 0;
    if (vfs_list(dir, xcount_cb, &cnt) != 0) return -1;
    if (cnt == 0) return 0;                       /* nothing to do  */
    u32 cap = cnt > 512 ? 512 : cnt;
    VFS_DIRENT *ents = (VFS_DIRENT *)malloc((u64)cap * sizeof(VFS_DIRENT));
    if (!ents) return -1;
    xfill_t f;
    f.ents = ents; f.n = 0; f.cap = cap;
    if (vfs_list(dir, xfill_cb, &f) != 0) { free(ents); return -1; }
    *out_ents = ents;
    *out_n = f.n;
    *overflow = (cnt > cap);
    return 0;
}

/* rm -r <dir>: delete a whole subtree.  Files go during the walk,
 * directories afterwards in reverse visit order - children are always
 * visited after their parent, so they are removed first.            */
static void rm_tree(const char *root) {
    VFS_DIRENT d;
    if (vfs_stat(root, &d) != 0) { console_printf("rm: not found %s\n", root); return; }
    if (!d.is_dir) { console_printf("rm %s: %s\n", root, vfs_remove(root) == 0 ? "ok" : "failed"); return; }

    if (xwalk_get() != 0) { console_puts("rm: out of memory\n"); return; }
    xwalk_root(root);

    u32 files = 0, failed = 0;
    int full = 0;
    for (u32 i = 0; i < xwalk_n; i++) {
        VFS_DIRENT *ents = 0;
        u32 n = 0;
        int ovf = 0;
        if (xcollect(xwalk[i], &ents, &n, &ovf) != 0) { failed++; continue; }
        if (ents) {
            for (u32 j = 0; j < n; j++) {
                char child[FAT32_MAX_PATH];
                if (!xjoin(xwalk[i], ents[j].name, child)) { failed++; continue; }
                if (ents[j].is_dir) {
                    if (!xwalk_push(xwalk[i], ents[j].name, &full)) failed++;
                } else if (vfs_remove(child) == 0) files++;
                else failed++;
            }
            free(ents);
        }
        if (ovf) {
            console_printf("rm: %s has more than 512 entries, stopped\n", xwalk[i]);
            failed++;
            break;
        }
    }

    u32 dirs = 0;
    for (u32 i = xwalk_n; i-- > 0; )
        if (vfs_rmdir(xwalk[i]) == 0) dirs++;
        else failed++;
    console_printf("rm -r %s: %u file(s), %u dir(s)%s\n",
                   root, files, dirs, failed ? ", some entries failed" : "");
}

/* dst = dstroot with the part of src that follows srcroot appended   */
static int cp_dst(const char *s, const char *srcroot, const char *dstroot, char *out) {
    u32 rl = (u32)strlen(srcroot);
    while (rl > 1 && srcroot[rl - 1] == '/') rl--;
    const char *rel = s;
    if (rl == 1 && srcroot[0] == '/') rel = (s[0] == '/') ? s + 1 : s;
    else if (strncmp(s, srcroot, rl) == 0 && (s[rl] == 0 || s[rl] == '/')) rel = s + rl;
    while (*rel == '/') rel++;

    u32 i = 0;
    while (dstroot[i] && i + 1 < FAT32_MAX_PATH) { out[i] = dstroot[i]; i++; }
    while (i > 0 && out[i - 1] == '/') i--;
    if (*rel) {
        if (i + 1 >= FAT32_MAX_PATH) return 0;
        out[i++] = '/';
        while (*rel && i + 1 < FAT32_MAX_PATH) out[i++] = *rel++;
        if (*rel) return 0;
    } else if (i == 0) out[i++] = '/';
    out[i] = 0;
    return 1;
}

/* cp -r <src> <dst>: copy a directory tree.  Only one path per level
 * is kept: the destination of any path is the destination root with
 * the source root swapped out.                                     */
static void cp_tree(const char *src, const char *dst) {
    if (xwalk_get() != 0) { console_puts("cp: out of memory\n"); return; }
    xwalk_root(src);
    (void)vfs_mkdir(dst);

    u32 files = 0, failed = 0;
    int full = 0;
    for (u32 i = 0; i < xwalk_n; i++) {
        char target[FAT32_MAX_PATH];
        if (!cp_dst(xwalk[i], src, dst, target)) { failed++; continue; }
        if (i > 0) (void)vfs_mkdir(target);      /* an empty dir too */

        VFS_DIRENT *ents = 0;
        u32 n = 0;
        int ovf = 0;
        if (xcollect(xwalk[i], &ents, &n, &ovf) != 0) { failed++; continue; }
        if (ents) {
            for (u32 j = 0; j < n; j++) {
                char spath[FAT32_MAX_PATH], dpath[FAT32_MAX_PATH];
                if (!xjoin(xwalk[i], ents[j].name, spath) ||
                    !cp_dst(spath, src, dst, dpath)) { failed++; continue; }
                if (ents[j].is_dir) {
                    if (!xwalk_push(xwalk[i], ents[j].name, &full)) failed++;
                } else if (vfs_cp(spath, dpath) == 0) files++;
                else failed++;
            }
            free(ents);
        }
        if (ovf) {
            console_printf("cp: %s has more than 512 entries, stopped\n", xwalk[i]);
            failed++;
            break;
        }
    }
    console_printf("cp -r %s %s: %u file(s), %u dir(s)%s\n",
                   src, dst, files, xwalk_n, failed ? ", some entries failed" : "");
}

/* which <cmd>: does the shell run it, or is it a program on disk     */
static void cmd_which(const char *a) {
    char name[FAT32_MAX_NAME];
    tu_word(a, name, sizeof name);
    if (!name[0]) { console_puts("usage: which <command>\n"); return; }

    for (u32 i = 0; i < sizeof(HELP_CMDS) / sizeof(HELP_CMDS[0]); i++)
        if (strcmp(HELP_CMDS[i].name, name) == 0) {
            console_printf("%s: shell builtin\n", name);
            return;
        }

    /* `run` resolves a bare name against /SYSX/BIN, so that is where
     * a command that is not a builtin has to be                    */
    char bin[FAT32_MAX_PATH] = "/SYSX/BIN/";
    u32 b = (u32)strlen(bin);
    for (u32 i = 0; name[i] && b + 6 < FAT32_MAX_PATH; i++) {
        char c = name[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - ('a' - 'A'));
        bin[b++] = c;
    }
    strcpy(bin + b, ".ELF");

    VFS_DIRENT d;
    if (vfs_stat(bin, &d) == 0 && !d.is_dir) console_printf("%s\n", bin);
    else console_printf("which: %s not found\n", name);
}

/* history: the lines typed at this console (the newest last)        */
static void cmd_history(void) {
    if (hist_count == 0) { console_puts("history: empty\n"); return; }
    for (int i = 0; i < hist_count; i++) console_printf("%d  %s\n", i + 1, history[i]);
}

static void cmd_stat(const char *path) {
    const char *p = path; while (*p == ' ') p++;
    char ap[FAT32_MAX_PATH]; shell_path(p, ap);
    VFS_DIRENT d;
    if (vfs_stat(ap, &d) != 0) { console_printf("stat: not found %s\n", ap); return; }
    console_printf("name=%s size=%u clus=%u %s\n", d.name, d.size, d.first_cluster, d.is_dir ? "DIR" : "FILE");
}

static void cmd_cd(const char *path) {
    const char *p = path; while (*p == ' ') p++;
    char ap[FAT32_MAX_PATH]; shell_path(p[0] ? p : "/", ap);
    VFS_DIRENT d;
    if (vfs_stat(ap, &d) != 0 || !d.is_dir) { console_printf("cd: not a directory %s\n", ap); return; }
    int i = 0; while (ap[i] && i < 255) { cwd[i] = ap[i]; i++; } cwd[i] = 0;
    if (cwd[0] == 0) { cwd[0] = '/'; cwd[1] = 0; }
}

static void cmd_pwd(void) { console_printf("%s\n", cwd); }

static void cmd_mkdir(const char *a) {
    const char *p = a; while (*p == ' ') p++; if (!*p) { console_puts("usage: mkdir <dir>\n"); return; }
    char ap[FAT32_MAX_PATH]; shell_path(p, ap);
    console_printf("mkdir %s: %s\n", ap, vfs_mkdir(ap) == 0 ? "ok" : "failed");
}

static void cmd_rmdir(const char *a) {
    const char *p = a; while (*p == ' ') p++; if (!*p) { console_puts("usage: rmdir <dir>\n"); return; }
    char ap[FAT32_MAX_PATH]; shell_path(p, ap);
    console_printf("rmdir %s: %s\n", ap, vfs_rmdir(ap) == 0 ? "ok" : "failed");
}

static void cmd_rm(const char *a) {
    const char *p = a; while (*p == ' ') p++;
    int rec = 0;
    if (p[0] == '-' && (p[1] == 'r' || p[1] == 'R') && (p[2] == ' ' || p[2] == 0)) {
        rec = 1; p += 2; while (*p == ' ') p++;
    }
    if (!*p) { console_puts(rec ? "usage: rm -r <dir>\n" : "usage: rm <file>\n"); return; }
    char ap[FAT32_MAX_PATH]; shell_path(p, ap);
    if (rec) { rm_tree(ap); return; }
    console_printf("rm %s: %s\n", ap, vfs_remove(ap) == 0 ? "ok" : "failed");
}

static void cmd_touch(const char *a) {
    const char *p = a; while (*p == ' ') p++; if (!*p) { console_puts("usage: touch <file>\n"); return; }
    char ap[FAT32_MAX_PATH]; shell_path(p, ap);
    console_printf("touch %s: %s\n", ap, vfs_touch(ap) == 0 ? "ok" : "failed");
}

static void cmd_mv(const char *a) {
    char s[FAT32_MAX_NAME], d[FAT32_MAX_NAME];
    if (two_args(a, s, d) != 0) { console_puts("usage: mv <src> <dst>\n"); return; }
    char asp[FAT32_MAX_PATH], adp[FAT32_MAX_PATH]; shell_path(s, asp); shell_path(d, adp);
    console_printf("mv %s %s: %s\n", asp, adp, vfs_move(asp, adp) == 0 ? "ok" : "failed");
}

static void cmd_cp(const char *a) {
    const char *p = a; while (*p == ' ') p++;
    int rec = 0;
    if (p[0] == '-' && (p[1] == 'r' || p[1] == 'R') && (p[2] == ' ' || p[2] == 0)) {
        rec = 1; p += 2; while (*p == ' ') p++;
    }
    char s[FAT32_MAX_NAME], d[FAT32_MAX_NAME];
    if (split_two(p, s, FAT32_MAX_NAME, d, FAT32_MAX_NAME) != 0) {
        console_puts(rec ? "usage: cp -r <srcdir> <dstdir>\n" : "usage: cp <src> <dst>\n");
        return;
    }
    char asp[FAT32_MAX_PATH], adp[FAT32_MAX_PATH]; shell_path(s, asp); shell_path(d, adp);
    if (rec) { cp_tree(asp, adp); return; }
    console_printf("cp %s %s: %s\n", asp, adp, vfs_cp(asp, adp) == 0 ? "ok" : "failed");
}

static void cmd_write(const char *a, int append) {
    const char *p = a; while (*p == ' ') p++;
    if (!*p) { console_puts(append ? "usage: append <file> <text>\n" : "usage: write <file> <text>\n"); return; }
    const char *sp = p; while (*sp && *sp != ' ') sp++;
    char name[FAT32_MAX_NAME]; int n = 0; while (p < sp && n < FAT32_MAX_NAME-1) name[n++] = *p++; name[n] = 0;
    const char *text = sp; while (*text == ' ') text++;
    char ap[FAT32_MAX_PATH]; shell_path(name, ap);
    int fd = open(ap, O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC));
    int rc = -1;
    if (fd >= 0) {
        long want = (long)strlen(text);
        rc = (write(fd, text, (unsigned long)want) == want) ? 0 : -1;
        close(fd);
    }
    console_printf("%s %s: %s\n", append ? "append" : "write", ap, rc == 0 ? "ok" : "failed");
}

/* The screen scrolls away and there is no serial monitor on this
 * machine, so the console log the kernel keeps in RAM is written to a
 * file: the medium is then carried over to another machine and read
 * there.  The boot log is flushed before the first prompt, 'logsave'
 * refreshes the file with whatever happened since.  Paths go straight
 * to FAT32 (it resolves directories itself), which keeps this out of
 * the shell's path machinery - the kernel image is at its size limit. */
static void cmd_logsave(const char *a) {
    const char *p = a; while (*p == ' ') p++;
    const char *ap = *p ? p : "/LOG.TXT";

    const char *buf = console_log_data();
    u32 n = console_log_size();
    if (!fat32_mounted() || !buf || !n) {
        console_puts("logsave: no FAT32 mounted or log empty\n");
        return;
    }
    if (fat32_write_file(ap, (const u8 *)buf, n) != 0) {
        console_puts("logsave: write failed\n");
        return;
    }
    console_printf("logsave: %u bytes -> %s\n", n, ap);
}

#define MAX_DYN_CMDS 32

typedef struct {
    char name[24];
    void (*fn)(int argc, char **argv);
} dyn_cmd_t;

static dyn_cmd_t dyn_cmds[MAX_DYN_CMDS];
static int dyn_cmd_count;

int shell_register_command(const char *name, void (*fn)(int argc, char **argv)) {
    if (!name || !fn || !name[0]) return -1;
    if (dyn_cmd_count >= MAX_DYN_CMDS) return -2;
    for (int i = 0; i < dyn_cmd_count; i++)
        if (strcmp(dyn_cmds[i].name, name) == 0) return 1;

    dyn_cmd_t *entry = &dyn_cmds[dyn_cmd_count++];
    int i = 0;
    while (name[i] && i < (int)sizeof(entry->name) - 1) { entry->name[i] = name[i]; i++; }
    entry->name[i] = 0;
    entry->fn = fn;
    return 0;
}

void shell_unregister_command(const char *name) {
    if (!name) return;
    for (int i = 0; i < dyn_cmd_count; i++) {
        if (strcmp(dyn_cmds[i].name, name) == 0) {
            for (int j = i; j < dyn_cmd_count - 1; j++) dyn_cmds[j] = dyn_cmds[j + 1];
            dyn_cmd_count--;
            return;
        }
    }
}

void shell_puts(const char *s) { if (s) console_puts(s); }

static int call_dynamic_command(const char *cmd, const char *args) {
    for (int i = 0; i < dyn_cmd_count; i++) {
        if (strcmp(cmd, dyn_cmds[i].name) != 0) continue;

        char buffer[128];
        int n = 0;
        for (const char *p = args ? args : ""; *p && n < (int)sizeof(buffer) - 1; p++) buffer[n++] = *p;
        buffer[n] = 0;

        char *argv[16];
        int argc = 1;
        argv[0] = (char *)cmd;
        char *p = buffer;
        while (*p && argc < 16) {
            while (*p == ' ' || *p == '\t') *p++ = 0;
            if (!*p) break;
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t') p++;
        }
        dyn_cmds[i].fn(argc, argv);
        return 1;
    }
    return 0;
}

static void execute_command(char *cmd) {
    while (*cmd == ' ') cmd++;
    if (*cmd == 0) return;

    char *args = cmd;
    while (*args && *args != ' ') args++;
    if (*args == ' ') { *args = 0; args++; }
    while (*args == ' ') args++;

    if (strcmp(cmd, "help") == 0)      { cmd_help(args); }
    else if (strcmp(cmd, "clear") == 0){ console_clear(); }
    else if (strcmp(cmd, "echo") == 0) { console_print_markup(args); console_putc('\n'); }
    else if (strcmp(cmd, "color") == 0){ cmd_color(args); }
    else if (strcmp(cmd, "screen") == 0) { cmd_screen(); }
    else if (strcmp(cmd, "font") == 0)  { cmd_font(args); }
    else if (strcmp(cmd, "grfx") == 0 || strcmp(cmd, "grafix") == 0) { cmd_grfx(); }
    else if (strcmp(cmd, "about") == 0) {
        console_print_markup("**Xeno** " XENO_VERSION "\n");
        console_print_markup("x86-64 OS: UEFI GOP -> Long Mode -> IDT -> PCI -> xHCI -> HID -> shell.\n");
        console_print_markup("Built with FASM and GCC, running on QEMU.\n");
    }
    else if (strcmp(cmd, "lspci") == 0)  { pci_scan(); }
    else if (strcmp(cmd, "xhci") == 0)   { xhci_dump(); }
    else if (strcmp(cmd, "acpi") == 0)   { acpi_dump(); }
    else if (strcmp(cmd, "battery") == 0) {
        acpi_battery();
        acpi_battery_dump();
    }
    else if (strcmp(cmd, "poweroff") == 0) {
        console_puts("powering off...\n");
        int rc = acpi_poweroff();
        console_printf("poweroff failed (%d)\n", rc);
    }
    else if (strcmp(cmd, "kbd") == 0) {
        console_printf("USB HID: %s", xhci_hid_ready() ? "ready" : "not found");
        if (xhci_hid_ready()) console_printf("  keys=%u", xhci_hid_key_count());
        console_puts("\n");
        console_printf("PS/2: %s", ps2_keyboard_present() ? "present" : "absent");
        if (ps2_keyboard_present()) console_printf("  keys=%u", ps2_key_count());
        console_puts("\n");
        console_print_markup("Priority: serial -> PS/2 -> USB HID\n");
        if (xhci_hid_ready()) {
            console_print_markup("Ring: 4096 TRB at 0x200000\n");
            console_print_markup("**Repeat:** 400 ms delay, 40 ms rate\n");
            console_print_markup("**Modifiers:** Shift, Ctrl (C/L), Caps Lock\n");
        }
    }
    else if (strcmp(cmd, "mt") == 0)   { cmd_mt(); }
    else if (strcmp(cmd, "msc") == 0) {
        if (msc_ready()) {
            console_print_markup("USB-MSC: ready\n");
            console_printf("  blocks=%u  block_size=%u\n", msc_block_count(), msc_block_size());
        } else {
            console_print_markup("USB-MSC: not ready\n");
        }
    }
    else if (strcmp(cmd, "nvme") == 0) { nvme_info(); }
    else if (strcmp(cmd, "disks") == 0) { blkdev_list(); }
    else if (strcmp(cmd, "mem") == 0) {
        console_print_markup("Identity map: first 4 GiB + XHCI MMIO\n");
        console_print_markup("Kernel base:  0x4000\n");
        console_print_markup("Page tables:  0x100000\n");
        console_print_markup("Task stacks:  0x110000\n");
        console_print_markup("HID ring:     0x200000\n");
        console_print_markup("Kernel .bss:  0x220000\n");

        u64 htotal, hfree, hlargest;
        heap_stats(&htotal, &hfree, &hlargest);
        console_printf("Heap:         0x%x + %llu B total, %llu B free, largest %llu B\n",
                       (unsigned)HEAP_ADDR, htotal, hfree, hlargest);

        void *probe = malloc(4096);
        u64 left_used;
        heap_stats(0, &left_used, 0);
        free(probe);
        u64 left_free;
        heap_stats(0, &left_free, 0);
        console_printf("Heap probe:   malloc(4096)=%p -> %llu B free, free() -> %llu B%s\n",
                       probe, left_used, left_free,
                       left_free == hfree ? " (restored)" : " (LEAK)");
    }
    else if (strcmp(cmd, "date") == 0) { cmd_date(); }
    else if (strcmp(cmd, "ps") == 0) { cmd_ps(); }
    else if (strcmp(cmd, "xdrv") == 0) { cmd_xdrv(args); }
    else if (strcmp(cmd, "xdrvlist") == 0) { cmd_xdrvlist(); }
    else if (strcmp(cmd, "ping") == 0) { cmd_ping(args); }
    else if (strcmp(cmd, "netinfo") == 0) { cmd_netinfo(); }
    else if (strcmp(cmd, "ip") == 0) { cmd_ip(args); }
    else if (strcmp(cmd, "dhcp") == 0) { cmd_dhcp(args); }
    else if (strcmp(cmd, "httpget") == 0) { cmd_httpget(args); }
    else if (strcmp(cmd, "httptext") == 0) { cmd_httptext(args); }
    else if (strcmp(cmd, "uptime") == 0) {
        console_printf("uptime: %u sec (%u ms, %u ticks)\n",
                       pit_uptime_sec(), (u32)pit_uptime_ms(), (u32)pit_ticks());
    }
    else if (strcmp(cmd, "sleep") == 0) {
        int ms = (int)strtol(args, 0, 10);
        if (ms > 0 && ms < 30000) {
            console_printf("sleep %d ms...\n", ms);
            pit_msleep((u32)ms);
            console_puts("done\n");
        } else {
            console_print_markup("usage: sleep <ms> (1..30000)\n");
        }
    }
    else if (strcmp(cmd, "mount") == 0) {
        const char *p = args; while (*p == ' ') p++;
        if (*p) blkdev_mount(p);
        else cmd_mount_fs();
    }
    else if (strcmp(cmd, "fsinfo") == 0) { if (!fat32_mounted()) cmd_mount_fs(); fat32_info(); }
    else if (strcmp(cmd, "vfs") == 0) {
        console_printf("MOUNT  FS  INFO\n");
        for (int i = 0; i < vfs_mount_count(); i++) {
            const char *mp = vfs_mount_path(i);
            const char *mn = vfs_mount_name(i);
            console_printf("%s  %s", mp, mn);
            if (mp && strcmp(mp, "/tmp") == 0)
                console_printf("  files=%u used=%u/%u", ramfs_file_count(),
                               ramfs_used_bytes(), ramfs_total_bytes());
            console_puts("\n");
        }
    }
    else if (strcmp(cmd, "ls") == 0)   { cmd_ls(args); }
    else if (strcmp(cmd, "tree") == 0) { cmd_tree(args); }
    else if (strcmp(cmd, "login") == 0) { cmd_login(args); }
    else if (strcmp(cmd, "logout") == 0) { auth_logout(); console_puts("logout\n"); }
    else if (strcmp(cmd, "whoami") == 0) { console_printf("%s\n", auth_username()); }
    else if (strcmp(cmd, "uname") == 0)  { console_puts("Xeno\n"); }
    else if (strcmp(cmd, "users") == 0) { cmd_users(); }
    else if (strcmp(cmd, "g0vadd") == 0) { cmd_g0vadd(args); }
    else if (strcmp(cmd, "cat") == 0)  { cmd_cat(args); }
    else if (strcmp(cmd, "grep") == 0) { cmd_grep(args); }
    else if (strcmp(cmd, "head") == 0) { cmd_head(args); }
    else if (strcmp(cmd, "tail") == 0) { cmd_tail(args); }
    else if (strcmp(cmd, "wc") == 0)   { cmd_wc(args); }
    else if (strcmp(cmd, "find") == 0) { cmd_find(args); }
    else if (strcmp(cmd, "du") == 0)   { cmd_du(args); }
    else if (strcmp(cmd, "df") == 0)   { cmd_df(); }
    else if (strcmp(cmd, "which") == 0){ cmd_which(args); }
    else if (strcmp(cmd, "history") == 0){ cmd_history(); }
    else if (strcmp(cmd, "md5") == 0)  { cmd_md5(args); }
    else if (strcmp(cmd, "aes") == 0)  { cmd_aes(args); }
    else if (strcmp(cmd, "sha256") == 0) { cmd_sha256(args); }
    else if (strcmp(cmd, "sha512") == 0) { cmd_sha512(args); }
    else if (strcmp(cmd, "hmac") == 0)   { cmd_hmac(args); }
    else if (strcmp(cmd, "dh") == 0)     { cmd_dh(args); }
    else if (strcmp(cmd, "ssh2") == 0)   { cmd_ssh2(args); }
    else if (strcmp(cmd, "sshauth") == 0){ cmd_sshauth(args); }
    else if (strcmp(cmd, "sshd") == 0)  { cmd_sshd(args); }
    else if (strcmp(cmd, "ssh") == 0)   { ssh_client_run(args); }
    else if (strcmp(cmd, "ed25519") == 0){ cmd_ed25519(args); }
    else if (strcmp(cmd, "rsa") == 0)    { cmd_rsa(args); }
    else if (strcmp(cmd, "stat") == 0) { cmd_stat(args); }
    else if (strcmp(cmd, "cd") == 0)    { cmd_cd(args); }
    else if (strcmp(cmd, "pwd") == 0)   { cmd_pwd(); }
    else if (strcmp(cmd, "mkdir") == 0) { cmd_mkdir(args); }
    else if (strcmp(cmd, "rmdir") == 0) { cmd_rmdir(args); }
    else if (strcmp(cmd, "rm") == 0)    { cmd_rm(args); }
    else if (strcmp(cmd, "touch") == 0) { cmd_touch(args); }
    else if (strcmp(cmd, "mv") == 0)    { cmd_mv(args); }
    else if (strcmp(cmd, "cp") == 0)    { cmd_cp(args); }
    else if (strcmp(cmd, "write") == 0) { cmd_write(args, 0); }
    else if (strcmp(cmd, "append") == 0){ cmd_write(args, 1); }
    else if (strcmp(cmd, "logsave") == 0){ cmd_logsave(args); }
    else if (strcmp(cmd, "invoker") == 0) {
        /* the package manager downloads, verifies and unpacks in the
         * kernel: ring 3 programs have no socket syscall yet          */
        if (!fat32_mounted() && cmd_mount_fs() != 0) return;
        invoker_run(args);
    }
    else if (strcmp(cmd, "zip") == 0) {
        char ap[FAT32_MAX_PATH];
        if (shell_arg_path(args, 0, ap) != 0) {
            console_puts("usage: zip <archive>\n");
            return;
        }
        if (!fat32_mounted() && cmd_mount_fs() != 0) return;
        zipcmd_list(ap);
    }
    else if (strcmp(cmd, "unzip") == 0) {
        char ap[FAT32_MAX_PATH], dp[FAT32_MAX_PATH];
        if (shell_arg_path(args, 0, ap) != 0) {
            console_puts("usage: unzip <archive> [dir]\n");
            return;
        }
        if (!fat32_mounted() && cmd_mount_fs() != 0) return;
        const char *destdir = 0;
        if (shell_arg_path(args, 1, dp) == 0) destdir = dp;
        zipcmd_extract(ap, destdir);
    }
    else if (strcmp(cmd, "run") == 0) {
        static char argcopy[256];
        int k = 0;
        for (const char *p = args; *p && k < (int)sizeof(argcopy) - 1; p++) argcopy[k++] = *p;
        argcopy[k] = 0;
        char *argv[16]; int argc = 0;
        char *q = argcopy;
        while (*q && argc < 15) {
            while (*q == ' ') *q++ = 0;
            if (!*q) break;
            char *tok = q;
            while (*q && *q != ' ') q++;
            if (*q) { *q = 0; q++; }
            argv[argc++] = tok;
        }
        if (argc == 0) { console_puts("usage: run <file> [args...]\n"); }
        else {
            if (!fat32_mounted()) { if (cmd_mount_fs() != 0) return; }
            static char ap[FAT32_MAX_PATH];
            const char *raw = argv[0];
            shell_path(argv[0], ap);
            argv[0] = ap;
            argv[argc] = NULL;
            FAT32_DIRENT d;
            if (fat32_stat(ap, &d) != 0 || d.is_dir) {
                /* a program from the program directory runs by bare
                 * name: "run xedit" finds /SYSX/BIN/XEDIT.ELF */
                int has_slash = 0;
                for (const char *p = raw; *p; p++) if (*p == '/') has_slash = 1;
                if (!has_slash) {
                    static char alt[FAT32_MAX_PATH];
                    int n = 0;
                    for (const char *p = "/SYSX/BIN/"; *p; p++) alt[n++] = *p;
                    for (const char *p = raw; *p && n < FAT32_MAX_PATH - 6; p++)
                        alt[n++] = *p;
                    /* append .ELF unless the user typed the suffix */
                    int suffixed = 0;
                    if (n >= 4) {
                        char a = alt[n-4], b = alt[n-3], c = alt[n-2], e = alt[n-1];
                        if ((a=='.'||a=='.') && (b=='e'||b=='E') &&
                            (c=='l'||c=='L') && (e=='f'||e=='F')) suffixed = 1;
                    }
                    if (!suffixed) { alt[n++]='.'; alt[n++]='E'; alt[n++]='L'; alt[n++]='F'; }
                    alt[n] = 0;
                    if (fat32_stat(alt, &d) == 0 && !d.is_dir) {
                        for (int i = 0; i <= n; i++) ap[i] = alt[i];
                    }
                }
            }
            if (fat32_stat(ap, &d) != 0 || d.is_dir) { console_printf("run: not found %s\n", ap); }
            else {
                int rc = elf_load_and_run_args(ap, argc, argv);
                console_printf("run: exited %d\n", rc);
            }
        }
    }
    else if (strcmp(cmd, "tcc") == 0) {
        static char argcopy[1024];
        static char abspaths[32][FAT32_MAX_PATH];
        int k = 0;
        for (const char *p = args; *p && k < (int)sizeof(argcopy) - 1; p++) argcopy[k++] = *p;
        argcopy[k] = 0;
        char *argv[32]; int argc = 1;
        argv[0] = (char *)"tcc";
        char *q = argcopy;
        while (*q && argc < 30) {
            while (*q == ' ') *q++ = 0;
            if (!*q) break;
            char *tok = q;
            while (*q && *q != ' ') q++;
            if (*q) { *q = 0; q++; }
            /* For -flag arguments, don't wrap in shell_path */
            if (tok[0] == '-') {
                argv[argc] = tok;
            } else {
                shell_path(tok, abspaths[argc - 1]);
                argv[argc] = abspaths[argc - 1];
            }
            argc++;
        }
        argv[argc] = NULL;
        int rc = elf_load_and_run_args("/SYSX/BIN/TCC.ELF", argc, argv);
        console_printf("tcc: exited %d\n", rc);
    }
    else if (strcmp(cmd, "fasm") == 0) {
        static char argcopy[256];
        static char abspaths[2][FAT32_MAX_PATH];
        int k = 0;
        for (const char *p = args; *p && k < (int)sizeof(argcopy) - 1; p++) argcopy[k++] = *p;
        argcopy[k] = 0;
        char *argv[4]; int argc = 1;
        argv[0] = (char *)"fasm";
        char *q = argcopy;
        while (*q && argc < 3) {
            while (*q == ' ') *q++ = 0;
            if (!*q) break;
            char *tok = q;
            while (*q && *q != ' ') q++;
            if (*q) { *q = 0; q++; }
            shell_path(tok, abspaths[argc - 1]);
            argv[argc] = abspaths[argc - 1];
            argc++;
        }
        if (argc < 3) { console_puts("usage: fasm <in> <out>\n"); }
        else {
            argv[3] = NULL;
            int rc = elf_load_and_run_args("/SYSX/BIN/FASM.ELF", argc, argv);
            console_printf("fasm: exited %d\n", rc);
        }
    }
    else if (strcmp(cmd, "xcp") == 0) {
        static char argcopy[256];
        int k = 0;
        for (const char *p = args; *p && k < (int)sizeof(argcopy) - 1; p++) argcopy[k++] = *p;
        argcopy[k] = 0;
        char *argv[8]; int argc = 1;
        argv[0] = (char *)"xcp";
        char *q = argcopy;
        while (*q && argc < 7) {
            while (*q == ' ') *q++ = 0;
            if (!*q) break;
            argv[argc++] = q;
            while (*q && *q != ' ') q++;
            if (*q) { *q = 0; q++; }
        }
        argv[argc] = NULL;
        int rc = elf_load_and_run_args("/SYSX/BIN/XCP.ELF", argc, argv);
        console_printf("xcp: exited %d\n", rc);
    }
    else if (strcmp(cmd, "xfw") == 0) {
        static char argcopy[256];
        static char abspaths[4][FAT32_MAX_PATH];
        int k = 0;
        for (const char *p = args; *p && k < (int)sizeof(argcopy) - 1; p++) argcopy[k++] = *p;
        argcopy[k] = 0;
        char *argv[8]; int argc = 1; int path_idx = 0;
        argv[0] = (char *)"xfw";
        char *q = argcopy;
        while (*q && argc < 7) {
            while (*q == ' ') *q++ = 0;
            if (!*q) break;
            char *tok = q;
            while (*q && *q != ' ') q++;
            if (*q) { *q = 0; q++; }
            if (tok[0] == '-' && (strcmp(tok, "-x") == 0 || strcmp(tok, "-i") == 0)) {
                argv[argc++] = tok;
            } else if (path_idx == 0) {
                if (!fat32_mounted() && cmd_mount_fs() != 0) return;
                shell_path(tok, abspaths[path_idx]);
                argv[argc++] = abspaths[path_idx++];
            } else {
                argv[argc++] = tok;
            }
        }
        argv[argc] = NULL;
        int rc = elf_load_and_run_args("/SYSX/BIN/XFW.ELF", argc, argv);
        console_printf("xfw: exited %d\n", rc);
    }
    else if (strcmp(cmd, "xedit") == 0) {
        static char argcopy[256];
        static char abspath[FAT32_MAX_PATH];
        int k = 0;
        for (const char *p = args; *p && k < (int)sizeof(argcopy) - 1; p++) argcopy[k++] = *p;
        argcopy[k] = 0;
        char *argv[3]; int argc = 1;
        argv[0] = (char *)"xedit";
        char *q = argcopy;
        while (*q == ' ') q++;
        if (*q) {
            char *tok = q;
            while (*q && *q != ' ') q++;
            if (*q) *q = 0;
            if (!fat32_mounted() && cmd_mount_fs() != 0) return;
            shell_path(tok, abspath);
            argv[argc++] = abspath;
        }
        argv[argc] = NULL;
        int rc = elf_load_and_run_args("/SYSX/BIN/XEDIT.ELF", argc, argv);
        console_printf("xedit: exited %d\n", rc);
    }
    else if (strcmp(cmd, "settings") == 0) {
        /* SETTINGS owns /SYSX/SETTINGS.INI: `settings get|set|del <k> [v]`,
         * no arguments prints the system info and every setting        */
        static char argcopy[256];
        int k = 0;
        for (const char *p = args; *p && k < (int)sizeof(argcopy) - 1; p++) argcopy[k++] = *p;
        argcopy[k] = 0;
        char *argv[8]; int argc = 1;
        argv[0] = (char *)"settings";
        char *q = argcopy;
        while (*q && argc < 7) {
            while (*q == ' ') *q++ = 0;
            if (!*q) break;
            argv[argc++] = q;
            while (*q && *q != ' ') q++;
            if (*q) { *q = 0; q++; }
        }
        argv[argc] = NULL;
        int rc = elf_load_and_run_args("/SYSX/BIN/SETTINGS.ELF", argc, argv);
        console_printf("settings: exited %d\n", rc);
    }
    else if (strcmp(cmd, "reboot") == 0) {
        console_print_markup("Rebooting...\n");
        outb(0x64, 0xFE);
        for (;;) hlt();
    }
    else if (call_dynamic_command(cmd, args)) { }
    else {
        console_print_markup("Unknown command: "); console_print_markup(cmd); console_putc('\n');
        console_print_markup("Type **help**.\n");
    }
}

/* Run one command line with no line editor and no prompt: the SSH server
 * feeds its session channel through here, and the characters it prints go
 * to whatever console sink is armed at the moment. The buffer belongs to
 * the caller because execute_command splits arguments in place. */
void shell_exec(char *cmd) { execute_command(cmd); }


void shell_run(void) {
    kprintf("Xeno shell ready\n");
    console_puts("\n");
    console_banner("Xeno shell  -  type help", 0x003355AAu);
    console_puts("\n");

    /* Flush the boot log to disk before anything else overwrites the
     * screen, so the medium can be pulled with the log already on it. */
    cmd_logsave("/LOG.TXT");

    prompt();

    for (;;) {
        int k = 0;
        int from_serial = 0;

        k = serial_poll();
        if (k) from_serial = 1;
        if (k == 0) k = ps2_poll();
        if (k == 0) k = xhci_hid_poll();
        if (k == 0) { net_poll(); ssh_server_poll(); hlt(); continue; }

        if (k == KEY_CTRL_C) {
            console_print_markup("^C\n");
            len = cursor = 0;
            prompt();
            continue;
        }
        if (k == KEY_CTRL_L) {
            console_clear();
            prompt();
            continue;
        }

        if (k == '\n') {
            console_putc('\n');
            line[len] = 0;
            add_history(line);
            execute_command(line);
            len = cursor = 0;
            prompt();
        }
        else if (k == '\b') {
            if (cursor > 0) {
                if (from_serial) { serial_putc_raw('\b'); serial_putc_raw(' '); serial_putc_raw('\b'); }
                for (int i = cursor; i < len; i++) line[i-1] = line[i];
                len--; cursor--;
                redraw_line();
            }
        }
        else if (k >= 0x20 && k < 0x7F) {
            if (len < 127) {
                if (from_serial) serial_putc_raw((char)k);
                for (int i = len; i > cursor; i--) line[i] = line[i-1];
                line[cursor] = (char)k;
                len++; cursor++;
                redraw_line();
            }
        }
        else if (k == KEY_LEFT)  { if (cursor > 0)   { cursor--; redraw_line(); } }
        else if (k == KEY_RIGHT) { if (cursor < len) { cursor++; redraw_line(); } }
        else if (k == KEY_HOME)  { cursor = 0;         redraw_line(); }
        else if (k == KEY_END)   { cursor = len;       redraw_line(); }
        else if (k == KEY_DEL) {
            if (cursor < len) {
                for (int i = cursor; i < len - 1; i++) line[i] = line[i+1];
                len--;
                redraw_line();
            }
        }
        else if (k == KEY_UP) {
            if (hist_index > 0) {
                hist_index--;
                len = 0;
                while (history[hist_index][len]) { line[len] = history[hist_index][len]; len++; }
                line[len] = 0;
                cursor = len;
                redraw_line();
            }
        }
        else if (k == KEY_DOWN) {
            if (hist_index < hist_count) {
                hist_index++;
                if (hist_index == hist_count) {
                    len = 0; line[0] = 0; cursor = 0;
                } else {
                    len = 0;
                    while (history[hist_index][len]) { line[len] = history[hist_index][len]; len++; }
                    line[len] = 0;
                    cursor = len;
                }
                redraw_line();
            }
        }
    }
}
