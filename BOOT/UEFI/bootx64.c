#include <stddef.h>
#include <stdint.h>

typedef uint8_t  UINT8;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef int32_t  INT32;
typedef uint64_t UINT64;
typedef uint64_t UINTN;
typedef int64_t  INTN;
typedef uint16_t CHAR16;
typedef uint8_t  BOOLEAN;
typedef void     VOID;
typedef void    *EFI_HANDLE;
typedef UINTN    EFI_STATUS;
typedef UINT64   EFI_PHYSICAL_ADDRESS;
typedef UINT32   EFI_TPL;

#define EFI_SUCCESS 0
#define EFI_BUFFER_TOO_SMALL (((EFI_STATUS)1 << 63) | 5)
#define EFI_LOAD_ERROR       (((EFI_STATUS)1 << 63) | 1)
#define EFI_ERROR(s) ((INTN)(s) < 0)

#define EFI_MEMORY_TYPE_LOADER_DATA 2
#define EFI_FILE_MODE_READ 1

#define KERNEL_ADDR 0x4000ULL
#define PAGE_TABLES 0x100000ULL
#define KERNEL_STACK 0x700000ULL
#define KERNEL_MAX_SIZE (256u * 1024u)

typedef struct {
    UINT32 Data1;
    UINT16 Data2;
    UINT16 Data3;
    UINT8  Data4[8];
} EFI_GUID;

typedef struct {
    UINT64 Signature;
    UINT32 Revision;
    UINT32 HeaderSize;
    UINT32 CRC32;
    UINT32 Reserved;
} EFI_TABLE_HEADER;

typedef struct {
    UINT32 Type;
    EFI_PHYSICAL_ADDRESS PhysicalStart;
    EFI_PHYSICAL_ADDRESS VirtualStart;
    UINT64 NumberOfPages;
    UINT64 Attribute;
} EFI_MEMORY_DESCRIPTOR;

typedef struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL;
struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL {
    VOID *Reset;
    EFI_STATUS (*OutputString)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, CHAR16 *String);
};

typedef struct EFI_BOOT_SERVICES {
    EFI_TABLE_HEADER Hdr;
    VOID *RaiseTPL;
    VOID *RestoreTPL;
    VOID *AllocatePages;
    VOID *FreePages;
    EFI_STATUS (*GetMemoryMap)(UINTN *MemoryMapSize, EFI_MEMORY_DESCRIPTOR *MemoryMap,
                               UINTN *MapKey, UINTN *DescriptorSize, UINT32 *DescriptorVersion);
    EFI_STATUS (*AllocatePool)(UINT32 PoolType, UINTN Size, VOID **Buffer);
    EFI_STATUS (*FreePool)(VOID *Buffer);
    VOID *CreateEvent;
    VOID *SetTimer;
    VOID *WaitForEvent;
    VOID *SignalEvent;
    VOID *CloseEvent;
    VOID *CheckEvent;
    VOID *InstallProtocolInterface;
    VOID *ReinstallProtocolInterface;
    VOID *UninstallProtocolInterface;
    EFI_STATUS (*HandleProtocol)(EFI_HANDLE Handle, EFI_GUID *Protocol, VOID **Interface);
    VOID *PCHandleProtocol;
    VOID *RegisterProtocolNotify;
    VOID *LocateHandle;
    VOID *LocateDevicePath;
    VOID *InstallConfigurationTable;
    VOID *LoadImage;
    VOID *StartImage;
    VOID *Exit;
    VOID *UnloadImage;
    EFI_STATUS (*ExitBootServices)(EFI_HANDLE ImageHandle, UINTN MapKey);
    VOID *GetNextMonotonicCount;
    VOID *Stall;
    EFI_STATUS (*SetWatchdogTimer)(UINTN Timeout, UINT64 WatchdogCode,
                                   UINTN DataSize, CHAR16 *WatchdogData);
    VOID *ConnectController;
    VOID *DisconnectController;
    VOID *OpenProtocol;
    VOID *CloseProtocol;
    VOID *OpenProtocolInformation;
    VOID *ProtocolsPerHandle;
    VOID *LocateHandleBuffer;
    EFI_STATUS (*LocateProtocol)(EFI_GUID *Protocol, VOID *Registration, VOID **Interface);
} EFI_BOOT_SERVICES;

typedef struct {
    EFI_TABLE_HEADER Hdr;
    CHAR16 *FirmwareVendor;
    UINT32 FirmwareRevision;
    EFI_HANDLE ConsoleInHandle;
    VOID *ConIn;
    EFI_HANDLE ConsoleOutHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut;
    EFI_HANDLE StandardErrorHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *StdErr;
    VOID *RuntimeServices;
    EFI_BOOT_SERVICES *BootServices;
    UINTN NumberOfTableEntries;
    VOID *ConfigurationTable;
} EFI_SYSTEM_TABLE;

typedef struct EFI_FILE_PROTOCOL EFI_FILE_PROTOCOL;
struct EFI_FILE_PROTOCOL {
    UINT64 Revision;
    EFI_STATUS (*Open)(EFI_FILE_PROTOCOL *This, EFI_FILE_PROTOCOL **NewHandle,
                       CHAR16 *FileName, UINT64 OpenMode, UINT64 Attributes);
    EFI_STATUS (*Close)(EFI_FILE_PROTOCOL *This);
    EFI_STATUS (*Delete)(EFI_FILE_PROTOCOL *This);
    EFI_STATUS (*Read)(EFI_FILE_PROTOCOL *This, UINTN *BufferSize, VOID *Buffer);
    EFI_STATUS (*Write)(EFI_FILE_PROTOCOL *This, UINTN *BufferSize, VOID *Buffer);
    EFI_STATUS (*GetPosition)(EFI_FILE_PROTOCOL *This, UINT64 *Position);
    EFI_STATUS (*SetPosition)(EFI_FILE_PROTOCOL *This, UINT64 Position);
};

typedef struct EFI_SIMPLE_FILE_SYSTEM_PROTOCOL {
    UINT64 Revision;
    EFI_STATUS (*OpenVolume)(struct EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *This,
                             EFI_FILE_PROTOCOL **Root);
} EFI_SIMPLE_FILE_SYSTEM_PROTOCOL;

typedef enum {
    PixelRedGreenBlueReserved8BitPerColor = 0,
    PixelBlueGreenRedReserved8BitPerColor = 1,
    PixelBitMask = 2,
    PixelBltOnly = 3,
    PixelFormatMax = 4
} EFI_GRAPHICS_PIXEL_FORMAT;

typedef struct {
    UINT32 RedMask;
    UINT32 GreenMask;
    UINT32 BlueMask;
    UINT32 ReservedMask;
} EFI_PIXEL_BITMASK;

typedef struct {
    UINT32 Version;
    UINT32 HorizontalResolution;
    UINT32 VerticalResolution;
    EFI_GRAPHICS_PIXEL_FORMAT PixelFormat;
    EFI_PIXEL_BITMASK PixelInformation;
    UINT32 PixelsPerScanLine;
} EFI_GRAPHICS_OUTPUT_MODE_INFORMATION;

typedef struct {
    UINT32 MaxMode;
    UINT32 Mode;
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Info;
    UINTN SizeOfInfo;
    EFI_PHYSICAL_ADDRESS FrameBufferBase;
    UINTN FrameBufferSize;
} EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE;

typedef struct EFI_GRAPHICS_OUTPUT_PROTOCOL {
    VOID *QueryMode;
    VOID *SetMode;
    VOID *Blt;
    EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE *Mode;
} EFI_GRAPHICS_OUTPUT_PROTOCOL;

typedef struct {
    UINT64 fb_addr;
    UINT32 width;
    UINT32 height;
    UINT32 pitch;
    UINT32 bpp;
} BOOT_INFO;

static EFI_GUID SimpleFileSystemGuid = {
    0x964e5b22, 0x6459, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}
};
static EFI_GUID GraphicsOutputGuid = {
    0x9042a9de, 0x23dc, 0x4a38, {0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a}
};

static EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut;
static UINT8 kernel_buffer[KERNEL_MAX_SIZE];

static BOOT_INFO boot_info;
static UINT64 gdt[4] __attribute__((aligned(8)));
static struct __attribute__((packed)) {
    UINT16 limit;
    UINT64 base;
} gdtr;

static EFI_BOOT_SERVICES *bs;

static void say(const CHAR16 *text) {
    if (ConOut && ConOut->OutputString) ConOut->OutputString(ConOut, (CHAR16 *)text);
}

void *memset(void *dest, int value, size_t count) {
    UINT8 *d = (UINT8 *)dest;
    for (size_t i = 0; i < count; i++) d[i] = (UINT8)value;
    return dest;
}

void *memcpy(void *dest, const void *src, size_t count) {
    UINT8 *d = (UINT8 *)dest;
    const UINT8 *s = (const UINT8 *)src;
    for (size_t i = 0; i < count; i++) d[i] = s[i];
    return dest;
}

void *memmove(void *dest, const void *src, size_t count) {
    UINT8 *d = (UINT8 *)dest;
    const UINT8 *s = (const UINT8 *)src;
    if (d == s) return dest;
    if (d < s) {
        for (size_t i = 0; i < count; i++) d[i] = s[i];
    } else {
        for (size_t i = count; i != 0; i--) d[i - 1] = s[i - 1];
    }
    return dest;
}

int memcmp(const void *a, const void *b, size_t count) {
    const UINT8 *x = (const UINT8 *)a;
    const UINT8 *y = (const UINT8 *)b;
    for (size_t i = 0; i < count; i++) {
        if (x[i] != y[i]) return (int)x[i] - (int)y[i];
    }
    return 0;
}

static int read_kernel(EFI_HANDLE image_handle, EFI_SYSTEM_TABLE *system_table, UINTN *kernel_size) {
    (void)image_handle;
    (void)system_table;

    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *file_system = NULL;
    EFI_FILE_PROTOCOL *root = NULL;
    EFI_FILE_PROTOCOL *file = NULL;
    CHAR16 kernel_name[] = { '\\', 'K','E','R','N','E','L','.','B','I','N', 0 };

    if (EFI_ERROR(bs->LocateProtocol(&SimpleFileSystemGuid, NULL, (VOID **)&file_system)) || !file_system) {
        say(L"Xeno UEFI: no Simple File System\r\n");
        return -1;
    }
    if (EFI_ERROR(file_system->OpenVolume(file_system, &root)) || !root) {
        say(L"Xeno UEFI: cannot open boot volume\r\n");
        return -1;
    }
    if (EFI_ERROR(root->Open(root, &file, kernel_name, EFI_FILE_MODE_READ, 0)) || !file) {
        say(L"Xeno UEFI: KERNEL.BIN not found\r\n");
        root->Close(root);
        return -1;
    }

    UINTN size = KERNEL_MAX_SIZE;
    EFI_STATUS status = file->Read(file, &size, kernel_buffer);
    file->Close(file);
    root->Close(root);

    if (EFI_ERROR(status)) {
        say(L"Xeno UEFI: KERNEL.BIN read failed\r\n");
        return -1;
    }
    if (size == 0 || size > KERNEL_MAX_SIZE) {
        say(L"Xeno UEFI: KERNEL.BIN invalid size\r\n");
        return -1;
    }

    *kernel_size = size;
    return 0;
}

static int prepare_framebuffer(void) {
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
    if (EFI_ERROR(bs->LocateProtocol(&GraphicsOutputGuid, NULL, (VOID **)&gop)) || !gop) {
        say(L"Xeno UEFI: no Graphics Output Protocol\r\n");
        return -1;
    }
    if (!gop->Mode || !gop->Mode->Info || !gop->Mode->FrameBufferBase) {
        say(L"Xeno UEFI: no framebuffer\r\n");
        return -1;
    }

    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = gop->Mode->Info;
    if (info->PixelFormat != PixelBlueGreenRedReserved8BitPerColor &&
        info->PixelFormat != PixelRedGreenBlueReserved8BitPerColor) {
        say(L"Xeno UEFI: need 32-bit linear GOP mode\r\n");
        return -1;
    }
    if (!info->HorizontalResolution || !info->VerticalResolution ||
        info->PixelsPerScanLine < info->HorizontalResolution) {
        say(L"Xeno UEFI: invalid GOP mode\r\n");
        return -1;
    }

    UINT32 pitch = info->PixelsPerScanLine * 4u;
    if (gop->Mode->FrameBufferSize < (UINTN)pitch * info->VerticalResolution) {
        say(L"Xeno UEFI: framebuffer too small\r\n");
        return -1;
    }

    boot_info.fb_addr = gop->Mode->FrameBufferBase;
    boot_info.width = info->HorizontalResolution;
    boot_info.height = info->VerticalResolution;
    boot_info.pitch = pitch;
    boot_info.bpp = 32;
    return 0;
}


static UINT8 inbv_buf[1048768];

static UINT32 inbv_le16(const UINT8 *p) {
    return (UINT32)p[0] | ((UINT32)p[1] << 8);
}
static UINT32 inbv_le32(const UINT8 *p) {
    return (UINT32)p[0] | ((UINT32)p[1] << 8) | ((UINT32)p[2] << 16) |
           ((UINT32)p[3] << 24);
}

static UINT8 cmos_in(UINT8 reg) {
    UINT8 v;
    __asm__ volatile("outb %0, %1" : : "a"(reg), "Nd"((UINT16)0x70));
    __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"((UINT16)0x71));
    return v;
}

static UINTN inbv_month(void) {
    while (cmos_in(0x0A) & 0x80) { }
    UINT8 m = cmos_in(0x08);
    if (!(cmos_in(0x0B) & 0x04)) m = (UINT8)((m >> 4) * 10 + (m & 0x0F));
    return m;
}

static int inbv_read(EFI_FILE_PROTOCOL *root, CHAR16 *name, UINTN *size) {
    EFI_FILE_PROTOCOL *file = NULL;
    if (EFI_ERROR(root->Open(root, &file, name, EFI_FILE_MODE_READ, 0)) || !file)
        return -1;
    UINTN sz = sizeof(inbv_buf);
    EFI_STATUS st = file->Read(file, &sz, inbv_buf);
    file->Close(file);
    if (EFI_ERROR(st) || sz < 54) return -1;
    *size = sz;
    return 0;
}

static int inbv_geom(UINTN size, INT32 *sw, INT32 *sh, UINT32 *bpp, UINT32 *off,
                     UINT32 *stride, int *top_down) {
    const UINT8 *b = inbv_buf;
    if (size < 54 || b[0] != 'B' || b[1] != 'M') return -1;
    *off = inbv_le32(b + 10);
    *sw = (INT32)inbv_le32(b + 18);
    INT32 h = (INT32)inbv_le32(b + 22);
    *top_down = h < 0;
    *sh = h < 0 ? -h : h;
    *bpp = inbv_le16(b + 28);
    if ((*bpp != 24 && *bpp != 32) || *sw <= 0 || *sh <= 0) return -1;
    *stride = ((UINT32)*sw * *bpp + 31u) / 32u * 4u;
    if (*off + (UINT64)*stride * (UINT64)*sh > size) return -1;
    return 0;
}

static void inbv_blit(INT32 dx, INT32 dy, INT32 dw, INT32 dh, UINTN size) {
    INT32 sw, sh;
    UINT32 bpp, off, stride;
    int top;
    if (dw <= 0 || dh <= 0 || inbv_geom(size, &sw, &sh, &bpp, &off, &stride, &top))
        return;
    UINT32 fpx = boot_info.pitch / 4;
    UINT32 *fb = (UINT32 *)(UINTN)boot_info.fb_addr;
    UINT32 bytes = bpp / 8;
    for (INT32 y = 0; y < dh; y++) {
        INT32 fy = dy + y;
        if (fy < 0 || (UINT32)fy >= boot_info.height) continue;
        UINT32 sy = (UINT32)((UINT64)y * (UINT64)sh / (UINT64)dh);
        if (!top) sy = (UINT32)(sh - 1 - (INT32)sy);
        const UINT8 *row = inbv_buf + off + (UINT64)sy * stride;
        UINT32 *dst = fb + (UINT64)(UINT32)fy * fpx;
        for (INT32 x = 0; x < dw; x++) {
            INT32 fx = dx + x;
            if (fx < 0 || (UINT32)fx >= boot_info.width) continue;
            UINT32 sx = (UINT32)((UINT64)x * (UINT64)sw / (UINT64)dw);
            const UINT8 *p = row + (UINT64)sx * bytes;
            dst[fx] = (bpp == 32) ? (inbv_le32(p) & 0x00FFFFFFu)
                                  : (((UINT32)p[2] << 16) | ((UINT32)p[1] << 8) | p[0]);
        }
    }
}

static void inbv_fit(INT32 *w, INT32 *h, INT32 box_w, INT32 box_h) {
    if (*w > box_w) { *h = *h * box_w / *w; *w = box_w; }
    if (*h > box_h) { *w = *w * box_h / *h; *h = box_h; }
}

static void show_splash(void) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs = NULL;
    EFI_FILE_PROTOCOL *root = NULL;
    UINTN size = 0;
    INT32 sw, sh;
    UINT32 bpp, off, stride;
    int top;

    UINT32 fpx = boot_info.pitch / 4;
    UINT32 *fb = (UINT32 *)(UINTN)boot_info.fb_addr;
    for (UINT32 y = 0; y < boot_info.height; y++)
        for (UINT32 x = 0; x < boot_info.width; x++)
            fb[(UINT64)y * fpx + x] = 0;

    if (EFI_ERROR(bs->LocateProtocol(&SimpleFileSystemGuid, NULL, (VOID **)&fs)) || !fs)
        return;
    if (EFI_ERROR(fs->OpenVolume(fs, &root)) || !root) return;

    CHAR16 normal[] = L"\\INBV\\LOGO.BMP";
    CHAR16 winter[] = L"\\INBV\\NYLOGO.BMP";
    UINTN month = inbv_month();
    CHAR16 *logo = (month == 12 || month == 1 || month == 2) ? winter : normal;

    INT32 logo_bottom = -1;
    INT32 sname_strip = 54;
    if (inbv_read(root, logo, &size) == 0 &&
        inbv_geom(size, &sw, &sh, &bpp, &off, &stride, &top) == 0) {
        INT32 dw = sw, dh = sh;
        INT32 box_h = (INT32)boot_info.height - sname_strip;
        if (box_h < 32) box_h = (INT32)boot_info.height;
        inbv_fit(&dw, &dh, (INT32)boot_info.width, box_h);
        INT32 dx = ((INT32)boot_info.width - dw) / 2;
        INT32 dy = (box_h - dh) / 2;
        inbv_blit(dx, dy, dw, dh, size);
        logo_bottom = dy + dh;
    }

    CHAR16 sname_path[] = L"\\INBV\\SNAME.BMP";
    if (inbv_read(root, sname_path, &size) == 0 &&
        inbv_geom(size, &sw, &sh, &bpp, &off, &stride, &top) == 0) {
        INT32 dw = sw, dh = sh;
        inbv_fit(&dw, &dh, (INT32)boot_info.width, (INT32)boot_info.height);
        INT32 dx = ((INT32)boot_info.width - dw) / 2;
        INT32 dy = (logo_bottom >= 0) ? logo_bottom + 6
                                      : ((INT32)boot_info.height - dh) / 2 + 60;
        inbv_blit(dx, dy, dw, dh, size);
    }

    root->Close(root);
}

static int low_mem_in_use(const EFI_MEMORY_DESCRIPTOR *map, UINTN map_size,
                          UINTN desc_size) {
    if (!map || desc_size < sizeof(EFI_MEMORY_DESCRIPTOR)) return 0;
    for (UINTN off = 0; off + sizeof(EFI_MEMORY_DESCRIPTOR) <= map_size;
         off += desc_size) {
        const EFI_MEMORY_DESCRIPTOR *d =
            (const EFI_MEMORY_DESCRIPTOR *)((const UINT8 *)map + off);
        UINT64 start = d->PhysicalStart;
        UINT64 end = start + (d->NumberOfPages << 12);
        if (start < 0x10000 && end > 0x1000 && d->Type != 7 )
            return 1;
    }
    return 0;
}

static int exit_boot_services(EFI_HANDLE image_handle) {
    UINTN map_size = 0;
    UINTN map_key = 0;
    UINTN descriptor_size = 0;
    UINT32 descriptor_version = 0;
    EFI_MEMORY_DESCRIPTOR *map = NULL;

    for (int attempt = 0; attempt < 8; attempt++) {
        UINTN wanted = map_size + 2 * descriptor_size + 4096;
        if (wanted < map_size) return -1;

        if (map) {
            bs->FreePool(map);
            map = NULL;
        }
        map_size = wanted;
        if (EFI_ERROR(bs->AllocatePool(EFI_MEMORY_TYPE_LOADER_DATA, map_size, (VOID **)&map))) return -1;

        UINTN query_size = map_size;
        EFI_STATUS status = bs->GetMemoryMap(&query_size, map, &map_key, &descriptor_size, &descriptor_version);
        if (status == EFI_BUFFER_TOO_SMALL) {
            map_size = query_size;
            continue;
        }
        if (EFI_ERROR(status)) return -1;
        map_size = query_size;

        if (low_mem_in_use(map, map_size, descriptor_size)) {
            say(L"Xeno UEFI: firmware uses 0x1000-0xFFFF, kernel not loaded\r\n");
            return -1;
        }

        if (!EFI_ERROR(bs->ExitBootServices(image_handle, map_key))) return 0;
    }
    return -1;
}

static UINT32 io_in32(UINT16 port) {
    UINT32 value;
    __asm__ volatile("inl %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void io_out32(UINT16 port, UINT32 value) {
    __asm__ volatile("outl %0, %1" : : "a"(value), "Nd"(port));
}

static UINT32 pci_read32(UINT8 bus, UINT8 slot, UINT8 func, UINT8 reg) {
    UINT32 address = 0x80000000u | ((UINT32)bus << 16) | ((UINT32)slot << 11) |
                     ((UINT32)func << 8) | (reg & 0xFCu);
    io_out32(0xCF8, address);
    return io_in32(0xCFC);
}

static UINT64 find_xhci_bar(void) {
    for (UINT16 bus = 0; bus < 256; bus++) {
        for (UINT8 slot = 0; slot < 32; slot++) {
            if ((pci_read32((UINT8)bus, slot, 0, 0) & 0xFFFFu) == 0xFFFFu) continue;
            for (UINT8 func = 0; func < 8; func++) {
                if (func != 0 && (pci_read32((UINT8)bus, slot, func, 0) & 0xFFFFu) == 0xFFFFu) continue;
                UINT32 class_reg = pci_read32((UINT8)bus, slot, func, 0x08);
                UINT8 class_code = (UINT8)(class_reg >> 24);
                UINT8 subclass = (UINT8)(class_reg >> 16);
                UINT8 prog_if = (UINT8)(class_reg >> 8);
                if (class_code != 0x0C || subclass != 0x03 || prog_if != 0x30) continue;

                UINT32 bar0 = pci_read32((UINT8)bus, slot, func, 0x10);
                if (bar0 & 1u) return 0;
                UINT64 base = (UINT64)(bar0 & ~0xFu);
                if (((bar0 >> 1) & 3u) == 2u)
                    base |= (UINT64)pci_read32((UINT8)bus, slot, func, 0x14) << 32;
                return base;
            }
        }
    }
    return 0;
}

static void map_mmio_1gb(UINT64 physical, UINT64 pd_page, UINT64 pdpt_page,
                         UINT64 *pml4) {
    UINT64 pml4_index = physical >> 39;
    if (pml4_index == 0 || pml4_index >= 512) return;
    UINT64 pdpt_index = (physical >> 30) & 511u;

    UINT64 *pdpt;
    if (pml4[pml4_index]) {
        pdpt = (UINT64 *)(pml4[pml4_index] & ~0xFFFULL);
    } else {
        pdpt = (UINT64 *)pdpt_page;
        memset(pdpt, 0, 0x1000);
        pml4[pml4_index] = pdpt_page | 3;
    }

    UINT64 region_base = physical & ~0x3FFFFFFFULL;
    UINT64 *pd = (UINT64 *)pd_page;
    memset(pd, 0, 0x1000);
    for (int entry = 0; entry < 512; entry++)
        pd[entry] = region_base + (UINT64)entry * 0x200000ULL + 0x83;
    pdpt[pdpt_index] = pd_page | 3;
}

static void install_page_tables(void) {
    UINT64 *pml4 = (UINT64 *)PAGE_TABLES;
    UINT64 *pdpt = (UINT64 *)(PAGE_TABLES + 0x1000);

    memset((void *)PAGE_TABLES, 0, 0x6000);
    memset((void *)(PAGE_TABLES + 0x6000), 0, 0xA000);

    /* U/S=1 all the way down: ring3 owns this map for its code, stack
     * and heap, and the user bit must be set at every level or the
     * processor forces supervisor access.  MMIO maps below stay
     * supervisor - user mode reaches hardware through syscalls. */
    pml4[0] = (PAGE_TABLES + 0x1007);
    pdpt[0] = (PAGE_TABLES + 0x2007);
    pdpt[1] = (PAGE_TABLES + 0x3007);
    pdpt[2] = (PAGE_TABLES + 0x4007);
    pdpt[3] = (PAGE_TABLES + 0x5007);

    for (int table = 0; table < 4; table++) {
        UINT64 *pd = (UINT64 *)(PAGE_TABLES + 0x2000 + (UINT64)table * 0x1000);
        UINT64 base = (UINT64)table * 0x40000000ULL;
        for (int entry = 0; entry < 512; entry++)
            pd[entry] = base + (UINT64)entry * 0x200000ULL + 0x87;
    }

    UINT64 xhci_bar = find_xhci_bar();
    if (xhci_bar >= 0x100000000ULL)
        map_mmio_1gb(xhci_bar, PAGE_TABLES + 0xB000,
                     PAGE_TABLES + 0xA000, pml4);

    if (boot_info.fb_addr >= 0x100000000ULL) {
        UINT64 base = boot_info.fb_addr;
        UINT64 end = base + (UINT64)boot_info.pitch * boot_info.height;
        for (int slot = 0; base < end && slot < 4; slot++) {
            map_mmio_1gb(base, PAGE_TABLES + 0xC000 + (UINT64)slot * 0x1000,
                         PAGE_TABLES + 0xA000, pml4);
            base = (base & ~0x3FFFFFFFULL) + 0x40000000ULL;
        }
    }

    UINT64 cr4;
    __asm__ volatile("movq %%cr4, %0" : "=r"(cr4));
    cr4 |= 0x20;
    __asm__ volatile("movq %0, %%cr4" : : "r"(cr4) : "memory");
    __asm__ volatile("movq %0, %%cr3" : : "r"(PAGE_TABLES) : "memory");
}

static void load_gdt(void) {
    memset(gdt, 0, sizeof(gdt));
    gdt[2] = 0x00AF9A000000FFFFULL;
    gdt[3] = 0x00CF92000000FFFFULL;

    gdtr.limit = (UINT16)(sizeof(gdt) - 1);
    gdtr.base = (UINT64)gdt;

    __asm__ volatile(
        "lgdt %0\n\t"
        "pushq $0x10\n\t"
        "leaq 1f(%%rip), %%rax\n\t"
        "pushq %%rax\n\t"
        "lretq\n\t"
        "1:\n\t"
        "movw $0x18, %%ax\n\t"
        "movw %%ax, %%ds\n\t"
        "movw %%ax, %%es\n\t"
        "movw %%ax, %%ss\n\t"
        "movw %%ax, %%fs\n\t"
        "movw %%ax, %%gs\n\t"
        :
        : "m"(gdtr)
        : "rax", "memory");
}

__attribute__((used))
EFI_STATUS efi_main(EFI_HANDLE image_handle, EFI_SYSTEM_TABLE *system_table) {
    if (!system_table || !system_table->BootServices) return EFI_LOAD_ERROR;
    ConOut = system_table->ConOut;
    bs = system_table->BootServices;

    say(L"Xeno UEFI x64\r\n");
    if (bs->SetWatchdogTimer) bs->SetWatchdogTimer(0, 0, 0, NULL);

    UINTN kernel_size = 0;
    if (read_kernel(image_handle, system_table, &kernel_size) != 0) return EFI_LOAD_ERROR;
    if (kernel_size > PAGE_TABLES - KERNEL_ADDR) return EFI_LOAD_ERROR;
    if (prepare_framebuffer() != 0) {
        say(L"Xeno UEFI: no GOP, TTY mode\r\n");
    }

    say(L"Xeno UEFI: starting kernel\r\n");

    show_splash();

    if (exit_boot_services(image_handle) != 0) return EFI_LOAD_ERROR;

    __asm__ volatile("cli");

    memcpy((void *)KERNEL_ADDR, kernel_buffer, kernel_size);
    memset((void *)(KERNEL_ADDR + kernel_size), 0,
           (size_t)(PAGE_TABLES - KERNEL_ADDR - kernel_size));

    install_page_tables();
    load_gdt();

    __asm__ volatile(
        "movq %[stack], %%rsp\n\t"
        "andq $-16, %%rsp\n\t"
        "movq %[info], %%rdi\n\t"
        "callq *%[entry]\n\t"
        :
        : [stack] "r"(KERNEL_STACK),
          [info]  "r"(&boot_info),
          [entry] "r"(KERNEL_ADDR)
        : "rdi", "memory");

    for (;;) __asm__ volatile("cli; hlt");
}
