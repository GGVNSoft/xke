#pragma once

/* Linux x64-compatible syscall numbers */
#define SYS_READ    0
#define SYS_WRITE   1
#define SYS_OPEN    2
#define SYS_CLOSE   3
#define SYS_STAT    4
#define SYS_FSTAT   5
#define SYS_LSEEK   8
#define SYS_MMAP    9
#define SYS_MUNMAP  11
#define SYS_BRK     12
#define SYS_GETTIMEOFDAY 96
#define SYS_EXIT    0x3C

/* Xeno-specific syscalls (renamed to avoid Linux collisions) */
#define SYS_XENO_PUTC  100
#define SYS_XENO_PUTS  101
#define SYS_XENO_GUI   102
#define SYS_XENO_CON   103
#define SYS_XENO_HTTP  104   /* a1 = xeno_http_req_t *, -> body length */
#define SYS_XENO_KEY   105   /* a1 = timeout ms, -> byte or -1         */

#define GUI_EXPLORER 1
#define GUI_ICONS    2
#define GUI_G0VLOGON 3
#define GUI_WM       4
#define GUI_GRAFIX   5
