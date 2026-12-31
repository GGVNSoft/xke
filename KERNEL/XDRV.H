#pragma once

#ifdef XDRV_DRIVER_SIDE
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef signed int i32;
typedef unsigned long uptr;
#else
#include "TYPES.H"
typedef uintptr_t uptr;
#endif

#define XDRV_MAGIC 0x56524458u
#define XDRV_ABI_VERSION 3
#define XDRV_HEADER_SIZE 128
#define XDRV_MAX_LOADED 4

#define XDRV_OK 0
#define XDRV_ERR_GENERIC -1
#define XDRV_ERR_NOMEM -2
#define XDRV_ERR_IO -3

typedef struct {
    u32 magic;
    u8 version;
    u8 abi_version;
    u8 arch;
    u8 flags;
    u32 entry_offset;
    u32 load_addr;
    u32 code_size;
    u32 data_size;
    u32 bss_size;
    u32 total_size;
    u32 version_major;
    u32 version_minor;
    char name[40];
    u8 reserved[48];
} __attribute__((packed)) xdrv_header_t;

_Static_assert(sizeof(xdrv_header_t) == XDRV_HEADER_SIZE, "XDRV header size");

typedef struct xdrv_ctx {
    u32 abi_version;

    void (*kprintf)(const char *fmt, ...);
    void (*serial_print)(const char *s);

    void *(*kmalloc)(u32 size);
    void (*kfree)(void *p);

    void (*outb)(u16 port, u8 value);
    u8 (*inb)(u16 port);
    void (*outl)(u16 port, u32 value);
    u32 (*inl)(u16 port);

    u32 (*mmio_read32)(uptr addr);
    void (*mmio_write32)(uptr addr, u32 value);

    int (*pci_device_count)(void);
    void *(*pci_device_get)(int i);
    void (*pci_enable_memory_space)(void *dev);
    void (*pci_enable_bus_master)(void *dev);
    u32 (*pci_read_config_dword)(u8 bus, u8 slot, u8 func, u8 off);
    u16 (*pci_read_config_word)(u8 bus, u8 slot, u8 func, u8 off);
    u8 (*pci_read_config_byte)(u8 bus, u8 slot, u8 func, u8 off);

    int (*block_register)(void *dev);
    int (*net_register)(void *dev);
    int (*input_register_kbd)(void *handler);
    int (*input_register_mouse)(void *handler);
    int (*fs_register)(const char *type, void *ops);
    int (*rtc_register)(void (*read)(void *), int (*get_tz)(void), void (*set_tz)(int));
    int (*shell_register_command)(const char *name, void (*fn)(int argc, char **argv));
    void (*shell_puts)(const char *s);
    int (*irq_install)(int irq, void (*handler)(void *regs));
    u32 (*timer_ticks)(void);
    void (*delay_ms)(u32 ms);

    void *reserved[8];
} xdrv_ctx_t;

typedef int (*xdrv_entry_t)(xdrv_ctx_t *ctx);

int xdrv_load(const char *path);
int xdrv_autoload(const char *dir);
int xdrv_loaded_count(void);
const char *xdrv_loaded_name(int i);
int xdrv_loaded_status(int i);
