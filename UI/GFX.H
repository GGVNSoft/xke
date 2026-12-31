#pragma once
#include "TYPES.H"

int  gfx_bmp_draw(const char *path, int x, int y, int w, int h);
int  gfx_qoi_draw(const char *path, int x, int y, int w, int h);
int  gfx_qoi_decode(const char *path, u8 *out, u32 max, u32 *w, u32 *h);
int  gfx_ico_draw(const char *path, int x, int y, int w, int h);
int  gfx_raw_load(const char *path, u8 *out, u32 max, u32 *w, u32 *h);
void gfx_raw_draw(const u8 *rgba, u32 w, u32 h, int x, int y);
void gfx_raw_draw_scaled(const u8 *rgba, u32 w, u32 h, int x, int y, int dw, int dh);
