#pragma once
#include "TYPES.H"

typedef enum {
    XENO_ICON_FOLDER = 0,
    XENO_ICON_FOLDER_OPEN,
    XENO_ICON_FILE,
    XENO_ICON_DOCUMENT,
    XENO_ICON_IMAGE,
    XENO_ICON_APP,
    XENO_ICON_DRIVER,
    XENO_ICON_DISK,
    XENO_ICON_TERMINAL,
    XENO_ICON_LOGON
} xeno_icon_t;

xeno_icon_t icon_for_name(const char *name, int is_dir);
void icon_draw(xeno_icon_t icon, int x, int y, u32 color);
void icon_draw_named(const char *name, int is_dir, int x, int y);
void icon_draw_all(int x, int y);
