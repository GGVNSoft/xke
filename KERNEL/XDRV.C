#include "XDRV.H"
#include "STRING.H"
#include "PRINTF.H"
#include "SERIAL.H"
#include "IO.H"
#include "PIT.H"
#include "PCI.H"
#include "FAT32.H"
#include "SHELL.H"
#include "NET.H"
#include "STDLIB.H"

#define XDRV_SLOT_SIZE 8192
#define XDRV_FILE_BUFFER 0x120000
#define XDRV_IMAGE_BASE 0x124000
#define XDRV_IMAGE_STRIDE XDRV_SLOT_SIZE

typedef struct {
    char name[40];
    int loaded;
    xdrv_ctx_t ctx;
    u32 code_size;
    u32 data_size;
    u32 bss_size;
    u32 version_major;
    u32 version_minor;
} xdrv_loaded_t;

static xdrv_loaded_t loaded[XDRV_MAX_LOADED];
static int loaded_count;

static u32 xdrv_timer_ticks(void) { return (u32)pit_ticks(); }

static u32 mmio_read32(uptr addr) { return *(volatile u32 *)addr; }
static void mmio_write32(uptr addr, u32 value) { *(volatile u32 *)addr = value; }

static u8 pci_read_config_byte(u8 bus, u8 slot, u8 func, u8 off) {
    u32 value = pci_read32(bus, slot, func, off & 0xFCu);
    return (u8)(value >> ((off & 3u) * 8u));
}

static u16 pci_read_config_word(u8 bus, u8 slot, u8 func, u8 off) {
    u32 value = pci_read32(bus, slot, func, off & 0xFCu);
    return (u16)(value >> ((off & 2u) * 8u));
}

static u32 pci_read_config_dword(u8 bus, u8 slot, u8 func, u8 off) {
    return pci_read32(bus, slot, func, off & 0xFCu);
}

static void *xdrv_kmalloc(u32 size) { return malloc((u64)size); }
static void  xdrv_kfree(void *p)    { free(p); }

static void fill_ctx(xdrv_ctx_t *ctx) {
    memset(ctx, 0, sizeof(*ctx));
    ctx->abi_version = XDRV_ABI_VERSION;
    ctx->kprintf = kprintf;
    ctx->serial_print = serial_puts;
    ctx->kmalloc = xdrv_kmalloc;
    ctx->kfree = xdrv_kfree;
    ctx->outb = outb;
    ctx->inb = inb;
    ctx->outl = outl;
    ctx->inl = inl;
    ctx->mmio_read32 = mmio_read32;
    ctx->mmio_write32 = mmio_write32;
    ctx->pci_enable_memory_space = (void (*)(void *))pci_enable_memory_space;
    ctx->pci_enable_bus_master = (void (*)(void *))pci_enable_bus_master;
    ctx->pci_read_config_dword = pci_read_config_dword;
    ctx->pci_read_config_word = pci_read_config_word;
    ctx->pci_read_config_byte = pci_read_config_byte;
    ctx->net_register = (int (*)(void *))net_register;
    ctx->shell_register_command = shell_register_command;
    ctx->shell_puts = shell_puts;
    ctx->timer_ticks = xdrv_timer_ticks;
    ctx->delay_ms = pit_msleep;
}

static int check_name(const char *name) { return name && name[0]; }

int xdrv_load(const char *path) {
    if (!path || !check_name(path)) return XDRV_ERR_GENERIC;
    if (loaded_count >= XDRV_MAX_LOADED) return XDRV_ERR_GENERIC;
    if (!fat32_mounted()) {
        kprintf("[xdrv] FAT32 not present\n");
        return XDRV_ERR_IO;
    }

    u8 header_buf[XDRV_HEADER_SIZE];
    u32 read_len = 0;
    if (fat32_read_file(path, header_buf, XDRV_HEADER_SIZE, &read_len) != 0 ||
        read_len < XDRV_HEADER_SIZE) {
        kprintf("[xdrv] read header failed: %s\n", path);
        return XDRV_ERR_IO;
    }

    xdrv_header_t header;
    memcpy(&header, header_buf, sizeof(header));

    if (header.magic != XDRV_MAGIC) {
        kprintf("[xdrv] bad magic: 0x%x\n", header.magic);
        return XDRV_ERR_GENERIC;
    }
    if (header.abi_version != XDRV_ABI_VERSION) {
        kprintf("[xdrv] ABI mismatch: driver=%u kernel=%u\n",
                (unsigned)header.abi_version, (unsigned)XDRV_ABI_VERSION);
        return XDRV_ERR_GENERIC;
    }
    if (header.arch != 2) {
        kprintf("[xdrv] not x86-64 (arch=%u)\n", (unsigned)header.arch);
        return XDRV_ERR_GENERIC;
    }
    if (header.entry_offset > XDRV_SLOT_SIZE - 1) return XDRV_ERR_GENERIC;

    u32 payload_size = header.code_size + header.data_size;
    if (payload_size == 0 || payload_size < header.code_size || payload_size < header.data_size)
        return XDRV_ERR_GENERIC;
    if (payload_size > XDRV_SLOT_SIZE || header.bss_size > XDRV_SLOT_SIZE - payload_size)
        return XDRV_ERR_NOMEM;
    if (header.entry_offset >= payload_size && header.entry_offset != 0) return XDRV_ERR_GENERIC;

    u32 file_size = XDRV_HEADER_SIZE + payload_size;
    if (file_size < payload_size || file_size > XDRV_SLOT_SIZE) return XDRV_ERR_NOMEM;

    u8 *file_buffer = (u8 *)(uptr)XDRV_FILE_BUFFER;
    read_len = 0;
    int read_rc = fat32_read_file(path, file_buffer, file_size, &read_len);
    if (read_rc != 0 || read_len < file_size) {
        kprintf("[xdrv] read file failed (%u < %u)\n", (unsigned)read_len, file_size);
        return XDRV_ERR_IO;
    }
    if (*(u32 *)file_buffer != XDRV_MAGIC) return XDRV_ERR_GENERIC;

    int id = loaded_count;
    u8 *image = (u8 *)(uptr)(XDRV_IMAGE_BASE + id * XDRV_IMAGE_STRIDE);
    memcpy(image, file_buffer + XDRV_HEADER_SIZE, payload_size);
    memset(image + payload_size, 0, header.bss_size);

    xdrv_ctx_t *ctx = &loaded[id].ctx;
    fill_ctx(ctx);

    kprintf("[xdrv] loading '%s' v%u.%u (%u code + %u data + %u bss)\n",
            header.name, (unsigned)header.version_major, (unsigned)header.version_minor,
            (unsigned)header.code_size, (unsigned)header.data_size, (unsigned)header.bss_size);
    kprintf("[xdrv] image @ 0x%x entry +%u\n", (unsigned)(uptr)image,
            (unsigned)header.entry_offset);

    xdrv_entry_t entry = (xdrv_entry_t)(image + header.entry_offset);
    int result = entry(ctx);
    kprintf("[xdrv] DriverEntry('%s') returned %d\n", header.name, result);

    memset(loaded[id].name, 0, sizeof(loaded[id].name));
    for (int i = 0; i < 39 && header.name[i]; i++) loaded[id].name[i] = header.name[i];
    loaded[id].code_size = header.code_size;
    loaded[id].data_size = header.data_size;
    loaded[id].bss_size = header.bss_size;
    loaded[id].version_major = header.version_major;
    loaded[id].version_minor = header.version_minor;
    loaded[id].loaded = (result == XDRV_OK) ? 1 : -1;
    loaded_count++;

    return (result == XDRV_OK) ? XDRV_OK : XDRV_ERR_GENERIC;
}

int xdrv_loaded_count(void) { return loaded_count; }

const char *xdrv_loaded_name(int i) {
    return (i >= 0 && i < loaded_count) ? loaded[i].name : "?";
}

int xdrv_loaded_status(int i) {
    return (i >= 0 && i < loaded_count) ? loaded[i].loaded : 0;
}

typedef struct {
    const char *dir;
    int ok;
    int failed;
} xdrv_autoload_ctx;

static void autoload_entry(const FAT32_DIRENT *entry, void *opaque) {
    xdrv_autoload_ctx *ctx = (xdrv_autoload_ctx *)opaque;
    if (!entry || entry->is_dir) return;

    const char *name = entry->name;
    int len = 0;
    while (name[len] && len < 200) len++;
    if (len < 4) return;
    char a = name[len - 3], b = name[len - 2], c = name[len - 1];
    if (!((a == 's' || a == 'S') && (b == 'y' || b == 'Y') && (c == 's' || c == 'S'))) return;

    char path[128];
    int k = 0;
    for (const char *p = ctx->dir; *p && k < 110; p++) path[k++] = *p;
    if (k > 0 && path[k - 1] != '/') path[k++] = '/';
    for (int j = 0; name[j] && k < 126; j++) path[k++] = name[j];
    path[k] = 0;

    if (xdrv_load(path) == XDRV_OK) ctx->ok++;
    else ctx->failed++;
}

int xdrv_autoload(const char *dir) {
    if (!dir || !dir[0]) dir = "/SYSX/DRIVERS";
    if (!fat32_mounted()) return -1;

    xdrv_autoload_ctx ctx = { dir, 0, 0 };
    fat32_list(dir, autoload_entry, &ctx);
    return ctx.ok;
}
