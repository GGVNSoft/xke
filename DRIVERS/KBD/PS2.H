#pragma once
#include "TYPES.H"
void ps2_init(void);
int  ps2_poll(void);
int  ps2_keyboard_present(void);
u32  ps2_key_count(void);

int  ps2_mouse_init(void);
int  ps2_mouse_poll(int *dx, int *dy, int *buttons);
void ps2_mouse_position(int *x, int *y);
void ps2_mouse_set_position(int x, int y);
