#pragma once
#include "TYPES.H"

typedef struct {
    const char *name;
    const u8   *data;
    u32         len;
} FONT_ENTRY;

extern const FONT_ENTRY g_font_table[];
extern const int        g_font_count;

const FONT_ENTRY *font_reg_find(const char *name);
const FONT_ENTRY *font_reg_at(int i);
