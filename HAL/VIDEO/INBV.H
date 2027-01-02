#pragma once
#include "TYPES.H"

/* Boot screen: the loader has drawn the logo, the kernel keeps its log off
 * the screen and runs the bar at the bottom from the timer interrupt. */
void inbv_start(u64 fb_addr, u32 width, u32 height, u32 pitch, u32 bpp);
void inbv_tick(void);      /* every PIT tick (1 kHz) */
void inbv_stop(void);      /* shows the console; safe to call twice */
void inbv_mark(u32 n);     /* nth yellow square, top left: the last one
                            * says where the kernel stopped before the
                            * console existed */
