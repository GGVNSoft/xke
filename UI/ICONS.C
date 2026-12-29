#include "ICONS.H"
#include "VIDEO.H"
#include "STRING.H"

static u32 shade(u32 color, int amount) {
    int r = (int)((color >> 16) & 0xFF) + amount;
    int g = (int)((color >> 8) & 0xFF) + amount;
    int b = (int)(color & 0xFF) + amount;
    if (r < 0) r = 0;
    if (r > 255) r = 255;
    if (g < 0) g = 0;
    if (g > 255) g = 255;
    if (b < 0) b = 0;
    if (b > 255) b = 255;
    return ((u32)r << 16) | ((u32)g << 8) | (u32)b;
}

static void pixel(int x, int y, u32 color) { video_put_pixel((u32)x, (u32)y, color); }

static void fill_rect(int x, int y, int w, int h, u32 color) {
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x; xx < x + w; xx++)
            if (xx >= 0 && yy >= 0) pixel(xx, yy, color);
}

static void outline_rect(int x, int y, int w, int h, u32 color) {
    fill_rect(x, y, w, 1, color); fill_rect(x, y + h - 1, w, 1, color);
    fill_rect(x, y, 1, h, color); fill_rect(x + w - 1, y, 1, h, color);
}

static int ends_with_ci(const char *name, const char *suffix) {
    int n = (int)strlen(name), s = (int)strlen(suffix);
    if (s > n) return 0;
    for (int i = 0; i < s; i++) {
        char a = name[n - s + i], b = suffix[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return 0;
    }
    return 1;
}

xeno_icon_t icon_for_name(const char *name, int is_dir) {
    if (is_dir) return XENO_ICON_FOLDER;
    if (!name) return XENO_ICON_FILE;
    if (ends_with_ci(name, ".sys") || ends_with_ci(name, ".xdrv")) return XENO_ICON_DRIVER;
    if (ends_with_ci(name, ".exe") || ends_with_ci(name, ".elf") || ends_with_ci(name, ".app")) return XENO_ICON_APP;
    if (ends_with_ci(name, ".bmp") || ends_with_ci(name, ".png") || ends_with_ci(name, ".jpg") ||
        ends_with_ci(name, ".jpeg") || ends_with_ci(name, ".gif")) return XENO_ICON_IMAGE;
    if (ends_with_ci(name, ".txt") || ends_with_ci(name, ".md") || ends_with_ci(name, ".doc") ||
        ends_with_ci(name, ".log") || ends_with_ci(name, ".c") || ends_with_ci(name, ".h")) return XENO_ICON_DOCUMENT;
    return XENO_ICON_FILE;
}

void icon_draw(xeno_icon_t icon, int x, int y, u32 color) {
    u32 dark = shade(color, -45), light = shade(color, 45), paper = 0xF8F4E8, ink = 0x30343A;
    if (!color) { dark = 0x50545A; light = 0xA0A4AA; }

    switch (icon) {
        case XENO_ICON_FOLDER:
        case XENO_ICON_FOLDER_OPEN:
            fill_rect(x + 1, y + 5, 14, 9, color ? color : 0xD4A43C);
            fill_rect(x + 1, y + 3, 6, 3, light);
            fill_rect(x + 1, y + 6, 14, 1, dark);
            if (icon == XENO_ICON_FOLDER_OPEN) fill_rect(x + 3, y + 8, 10, 5, shade(color ? color : 0xD4A43C, -20));
            outline_rect(x + 1, y + 4, 14, 10, dark);
            break;
        case XENO_ICON_DOCUMENT:
            fill_rect(x + 3, y + 1, 10, 14, paper); outline_rect(x + 3, y + 1, 10, 14, ink);
            fill_rect(x + 11, y + 1, 2, 3, light); fill_rect(x + 5, y + 6, 6, 1, ink);
            fill_rect(x + 5, y + 9, 6, 1, ink); fill_rect(x + 5, y + 12, 4, 1, ink);
            break;
        case XENO_ICON_IMAGE:
            fill_rect(x + 2, y + 3, 12, 10, 0xBFE3F2); outline_rect(x + 2, y + 3, 12, 10, ink);
            fill_rect(x + 10, y + 5, 2, 2, 0xFFD166);
            for (int i = 0; i < 5; i++) fill_rect(x + 3 + i, y + 11 - i / 2, 1, i / 2 + 1, 0x4F7942);
            break;
        case XENO_ICON_APP:
            fill_rect(x + 2, y + 3, 12, 10, 0xE8EDF3); outline_rect(x + 2, y + 3, 12, 10, ink);
            fill_rect(x + 3, y + 4, 10, 3, color ? color : 0x3A6EA5); fill_rect(x + 4, y + 9, 8, 3, 0xFFFFFF);
            break;
        case XENO_ICON_DRIVER:
            fill_rect(x + 4, y + 4, 8, 8, light); outline_rect(x + 4, y + 4, 8, 8, ink);
            fill_rect(x + 1, y + 6, 3, 1, ink); fill_rect(x + 1, y + 9, 3, 1, ink);
            fill_rect(x + 12, y + 6, 3, 1, ink); fill_rect(x + 12, y + 9, 3, 1, ink);
            fill_rect(x + 6, y + 1, 1, 3, ink); fill_rect(x + 9, y + 1, 1, 3, ink);
            fill_rect(x + 6, y + 12, 1, 3, ink); fill_rect(x + 9, y + 12, 1, 3, ink);
            break;
        case XENO_ICON_DISK:
            fill_rect(x + 2, y + 4, 12, 9, 0x75808B); outline_rect(x + 2, y + 4, 12, 9, ink);
            fill_rect(x + 4, y + 6, 8, 3, 0xD9DEE3); fill_rect(x + 5, y + 11, 5, 1, ink);
            break;
        case XENO_ICON_TERMINAL:
            fill_rect(x + 1, y + 3, 14, 10, ink); outline_rect(x + 1, y + 3, 14, 10, light);
            fill_rect(x + 3, y + 6, 1, 1, light); fill_rect(x + 4, y + 7, 1, 1, light); fill_rect(x + 3, y + 8, 1, 1, light);
            fill_rect(x + 6, y + 9, 4, 1, light);
            break;
        case XENO_ICON_LOGON:
            fill_rect(x + 4, y + 1, 8, 7, paper); fill_rect(x + 5, y + 8, 6, 3, paper);
            fill_rect(x + 3, y + 12, 10, 3, color ? color : 0x3A6EA5); outline_rect(x + 4, y + 1, 8, 7, ink);
            break;
        case XENO_ICON_FILE:
        default:
            fill_rect(x + 3, y + 1, 10, 14, paper); outline_rect(x + 3, y + 1, 10, 14, ink);
            fill_rect(x + 11, y + 1, 2, 3, light);
            break;
    }
}

void icon_draw_named(const char *name, int is_dir, int x, int y) {
    icon_draw(icon_for_name(name, is_dir), x, y, is_dir ? 0xD4A43C : 0x6E7884);
}

void icon_draw_all(int x, int y) {
    xeno_icon_t icons[] = {
        XENO_ICON_FOLDER, XENO_ICON_FOLDER_OPEN, XENO_ICON_FILE, XENO_ICON_DOCUMENT,
        XENO_ICON_IMAGE, XENO_ICON_APP, XENO_ICON_DRIVER, XENO_ICON_DISK,
        XENO_ICON_TERMINAL, XENO_ICON_LOGON
    };
    for (int i = 0; i < 10; i++) icon_draw(icons[i], x + (i % 5) * 24, y + (i / 5) * 24, 0x3A6EA5);
}
