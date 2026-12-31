#pragma once
#include "TYPES.H"

/* GRFX ("graphics"): the Xenolith desktop. Blocks until the user leaves
 * (Start -> Exit, or Esc with no window open). Returns <0 if it cannot run. */
int grfx_run(void);
/* 1 if /SYSX/SETTINGS.INI contains "grfx = 1" (start desktop at boot) */
int grfx_autostart(void);
