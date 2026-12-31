#include "EXPLORER.H"
#include "CONSOLE.H"
#include "ICONS.H"
#include "FAT32.H"
#include "STRING.H"
#include "STDIO.H"
#include "VIDEO.H"

#define EXPLORER_MAX_ICONS 24

typedef struct {
    int count;
    int render_icons;
    int x;
    int y;
} explorer_ctx;

static void explorer_entry(const FAT32_DIRENT *entry, void *opaque) {
    explorer_ctx *ctx = (explorer_ctx *)opaque;
    if (!entry || !entry->name[0]) return;

    const char *type = entry->is_dir ? "[DIR] " : "      ";
    if (ctx->render_icons && ctx->count < EXPLORER_MAX_ICONS) {
        int col = ctx->count % 4;
        int row = ctx->count / 4;
        icon_draw_named(entry->name, entry->is_dir,
                        ctx->x + col * 22, ctx->y + row * 24);
    }

    if (entry->is_dir) {
        console_printf("%s%-24s\n", type, entry->name);
    } else {
        char size[16];
        snprintf(size, sizeof(size), "%u", (unsigned)entry->size);
        console_printf("%s%-24s %8s b\n", type, entry->name, size);
    }
    ctx->count++;
}

int explorer_run(const char *path) {
    if (!path || !path[0]) path = "/";
    console_clear();
    console_printf("Xeno Explorer - %s\n", path);
    console_printf("Folders and files on FAT32\n\n");

    explorer_ctx ctx = { 0, 1, (int)video_get_width() - 100, 48 };
    int result = fat32_list(path, explorer_entry, &ctx);
    if (result != 0) { console_printf("explorer: cannot list %s\n", path); return result; }

    console_printf("\nTotal: %d entries\n", ctx.count);
    console_printf("Commands: cd <dir>  cat <file>  mkdir <dir>  append <file> <text>\n");
    return 0;
}

#define TREE_QUEUE_SIZE 32
#define TREE_PATH_MAX  128

typedef struct {
    char path[TREE_PATH_MAX];
    int depth;
    int count;
} tree_ctx;

static tree_ctx tree_queue[TREE_QUEUE_SIZE];
static int tree_head, tree_tail;
static int tree_max_depth;

static int path_join(const char *a, const char *b, char *out) {
    int k = 0;
    for (const char *p = a; *p && k < TREE_PATH_MAX - 2; p++) out[k++] = *p;
    if (k > 0 && out[k - 1] != '/') out[k++] = '/';
    for (const char *p = b; *p && k < TREE_PATH_MAX - 2; p++) out[k++] = *p;
    out[k] = 0;
    return 0;
}

static void tree_entry(const FAT32_DIRENT *entry, void *opaque) {
    tree_ctx *ctx = (tree_ctx *)opaque;
    if (!entry || !entry->name[0]) return;
    if (strcmp(entry->name, ".") == 0 || strcmp(entry->name, "..") == 0) return;

    for (int i = 0; i < ctx->depth; i++) console_puts("  ");
    if (entry->is_dir) {
        console_printf("[DIR] %s\n", entry->name);
        if (ctx->depth + 1 < tree_max_depth && tree_tail < TREE_QUEUE_SIZE) {
            tree_ctx *child = &tree_queue[tree_tail++];
            memset(child, 0, sizeof(*child));
            child->depth = ctx->depth + 1;
            path_join(ctx->path, entry->name, child->path);
        }
    } else console_printf("      %s\n", entry->name);
    ctx->count++;
}

int explorer_tree(const char *path, int max_depth) {
    if (!path || !path[0]) path = "/";
    if (max_depth < 1) max_depth = 1;
    if (max_depth > 4) max_depth = 4;

    tree_max_depth = max_depth;
    tree_head = 0;
    tree_tail = 0;
    tree_ctx *root = &tree_queue[tree_tail++];
    memset(root, 0, sizeof(*root));
    int k = 0;
    while (path[k] && k < TREE_PATH_MAX - 1) { root->path[k] = path[k]; k++; }
    root->path[k] = 0;

    console_printf("Tree %s\n", path);
    int total = 0;
    while (tree_head < tree_tail) {
        tree_ctx *cur = &tree_queue[tree_head++];
        if (fat32_list(cur->path, tree_entry, cur) == 0)
            total += cur->count;
    }
    console_printf("Total: %d entries\n", total);
    return 0;
}

void explorer_icons(void) {
    console_clear();
    console_printf("Xeno icon set\n\n\n");
    icon_draw_all(16, 48);
    console_printf("\n\nfolder file document image app driver disk terminal logon\n");
    console_printf("Icons are drawn directly into the Xeno framebuffer.\n");
}
