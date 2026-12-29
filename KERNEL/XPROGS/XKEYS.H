#pragma once
/* Shared console/keyboard helpers for the Xeno userspace programs
 * (XEDIT, XFW, ...).  Included as "../XKEYS.H" from the program dirs.
 *
 * Output: fd 1 goes through console_putc (screen + serial + log).
 * Input:  fd 0 is the local console; the kernel queues the ANSI escape
 *         sequence for every special key, so a program may read one
 *         byte at a time and still receive whole sequences.
 * Screen: syscall 103 (SYS_XENO_CON) drives cursor/clear/colour,
 *         there is no ANSI parser in the console itself. */
#include <stdio.h>
#include <unistd.h>
#include <syscall.h>

#define XCON_CLEAR   0   /* clear the screen                        */
#define XCON_CURSOR  1   /* a1 = column, a2 = row (cells)           */
#define XCON_SIZE    2   /* -> rows << 16 | cols                    */
#define XCON_FG      3   /* a1 = 0x00RRGGBB                         */
#define XCON_BG      4   /* a1 = 0x00RRGGBB                         */
#define XCON_POS     5   /* -> row << 16 | col                      */

#define XCON_FG_DEFAULT 0x00FFFFFFu
#define XCON_BG_DEFAULT 0x00101010u

/* key codes above the byte range */
enum {
    XK_UP = 1000, XK_DOWN, XK_LEFT, XK_RIGHT, XK_HOME, XK_END,
    XK_DEL, XK_PGUP, XK_PGDN, XK_ESC
};

static inline long xcon(long op, long a, long b) {
    return _syscall3(103, op, a, b);
}

/* set both colours at once: xcolor(fg, bg) */
static inline void xcolor(unsigned fg, unsigned bg) {
    _syscall3(103, XCON_FG, (long)fg, 0);
    _syscall3(103, XCON_BG, (long)bg, 0);
}

/* read one key: plain bytes come as-is, escape sequences are decoded
 * back into XK_* codes (the kernel queued them atomically) */
static inline int xgetkey(void) {
    unsigned char c;
    if (read(0, &c, 1) != 1) return -1;
    if (c != 0x1b) return (int)c;
    if (read(0, &c, 1) != 1) return XK_ESC;
    if (c != '[') return XK_ESC;
    if (read(0, &c, 1) != 1) return XK_ESC;
    switch (c) {
    case 'A': return XK_UP;
    case 'B': return XK_DOWN;
    case 'C': return XK_RIGHT;
    case 'D': return XK_LEFT;
    case 'H': return XK_HOME;
    case 'F': return XK_END;
    case '5': if (read(0, &c, 1) == 1 && c == '~') return XK_PGUP;
              return XK_ESC;
    case '6': if (read(0, &c, 1) == 1 && c == '~') return XK_PGDN;
              return XK_ESC;
    case '3': if (read(0, &c, 1) == 1 && c == '~') return XK_DEL;
              return XK_ESC;
    default:  return XK_ESC;
    }
}

/* pad a row to the safe width: the console wraps after the last
 * column, which would scroll the bottom row, so col < cols - 1 */
static inline void xpad(int col, int cols) {
    while (col < cols - 1) { putchar(' '); col++; }
}
