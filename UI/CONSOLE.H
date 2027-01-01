#pragma once
#include "TYPES.H"

int  console_init(u64 fb_addr, u32 w, u32 h, u32 pitch, u32 bpp,
                  const u8 *font_data, u32 font_len);
void console_clear(void);
void console_putc(char c);
void console_puts(const char *s);
void console_printf(const char *fmt, ...);
void console_print_markup(const char *s);

/* forward every printed character to a sink (e.g. an SSH session) in
 * addition to the local VGA/serial console; NULL disables it */
void console_set_sink(void (*fn)(char c));

/* keystroke input for userspace programs (their fd 0): blocks until a
 * key arrives, special keys arrive as ANSI escape sequences */
int  console_getc(void);
/* key code from whatever currently owns the keyboard, 0 if none */
int  console_poll_key(void);
void console_set_input_hook(void (*hook)(void));
void console_push_key(int k);
/* pop up to n queued input bytes, blocking for the first one */
int  console_read(char *buf, int n);
/* screen control for full-screen programs (SYS_XENO_CON suboperations):
 * 0 clear, 1 cursor(col,row), 2 size -> rows<<16|cols, 3 fg, 4 bg,
 * 5 position -> row<<16|col */
long console_xeno(long op, long a, long b);

/* RAM copy of everything printed, for 'logsave' */
void        console_log_char(char c);
const char *console_log_data(void);
u32         console_log_size(void);

void console_set_fg(u32 color);
void console_set_bg(u32 color);
u32  console_get_fg(void);
u32  console_get_bg(void);
u32  console_get_x(void);
u32  console_get_y(void);
void console_set_cursor(u32 x, u32 y);

void console_rule(u32 color);
void console_banner(const char *title, u32 color);
/* runtime font switching: 0=ok, -1=unknown name, -2=PSF load failed */
int  console_set_font(const char *name);
int  console_font_list(void);
/* parse /SYSX/SETTINGS.INI for "font = <name>" and apply. Returns
 * 1=applied, 0=key/file absent (keep default), -1=failed */
int  console_reload_font_from_ini(const char *path);
/* ensure dpl_w / dpl_h in INI match actual screen size (create if absent) */
int  console_sync_screen_to_ini(const char *path, u32 w, u32 h);

