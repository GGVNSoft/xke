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
#define EFI_FILE_MODE_READ   0x0000000000000001ULL
#define EFI_FILE_MODE_WRITE  0x0000000000000002ULL
#define EFI_FILE_MODE_CREATE 0x8000000000000000ULL
#define EFI_FILE_DIRECTORY   0x10ULL
#define EFI_NOT_FOUND (((EFI_STATUS)1 << 63) | 14)

#define KERNEL_ADDR 0x4000ULL
#define PAGE_TABLES 0x100000ULL
#define KERNEL_STACK 0x700000ULL
#define KERNEL_MAX_SIZE (0xA0000u - 0x4000u)   /* up to the VGA aperture: 624 KB */

#include "BOOT_DATA.h"      /* generated: pristine kernel, font, boot bar */
_Static_assert(KERNEL_IMG_SIZE <= KERNEL_MAX_SIZE, "kernel too large");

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
    EFI_STATUS (*Stall)(UINTN Microseconds);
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
    VOID *GetInfo;
    VOID *SetInfo;
    EFI_STATUS (*Flush)(EFI_FILE_PROTOCOL *This);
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
    UINT64 rsdp;           /* ACPI root pointer, 0 if the firmware gave none */
} BOOT_INFO;

typedef struct {
    EFI_GUID VendorGuid;
    VOID *VendorTable;
} EFI_CONFIGURATION_TABLE;

typedef struct {
    UINT32 Revision;
    EFI_HANDLE ParentHandle;
    VOID *SystemTable;
    EFI_HANDLE DeviceHandle;
    UINT64 ImageBase;      /* where firmware loaded this very file   */
    UINTN ImageSize;
    UINT32 ImageCodeType;
    UINT32 ImageDataType;
} EFI_LOADED_IMAGE_PROTOCOL;

static EFI_GUID LoadedImageGuid = {
    0x5b1b31a1, 0x9562, 0x11d2, {0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}
};
static EFI_GUID SimpleFileSystemGuid = {
    0x964e5b22, 0x6459, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}
};
static EFI_GUID GraphicsOutputGuid = {
    0x9042a9de, 0x23dc, 0x4a38, {0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a}
};

static EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut;
static EFI_FILE_PROTOCOL *volume;      /* boot volume, opened early for INI read */
static UINT64 image_base;              /* this loader, wherever it sits        */
static UINTN image_size;

typedef EFI_STATUS (*GOP_QUERY)(EFI_GRAPHICS_OUTPUT_PROTOCOL *, UINT32, UINTN *,
                                EFI_GRAPHICS_OUTPUT_MODE_INFORMATION **);
typedef EFI_STATUS (*GOP_SET)(EFI_GRAPHICS_OUTPUT_PROTOCOL *, UINT32);

/* one byte more than the limit, to notice an oversized file */
static UINT8 kernel_buffer[KERNEL_MAX_SIZE + 1];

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

/* ---- resolution helpers ---------------------------------------------- *
 * SetMode only works before ExitBootServices, so the mode is chosen here
 * in the loader.  Resolution comes from /SYSX/SETTINGS.INI ("dpl_w" and
 * "dpl_h").  If those keys are absent the loader picks the biggest mode
 * the firmware offers; the kernel later writes back whatever the hardware
 * actually produced. */

static INT32 gop_find_mode(EFI_GRAPHICS_OUTPUT_PROTOCOL *gop, GOP_QUERY qm,
                           UINT32 want_w, UINT32 want_h) {
    INT32 found = -1;
    for (UINT32 m = 0; m < gop->Mode->MaxMode; m++) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = NULL;
        UINTN size = 0;
        if (EFI_ERROR(qm(gop, m, &size, &info)) || !info) continue;
        if (info->HorizontalResolution == want_w &&
            info->VerticalResolution == want_h &&
            (info->PixelFormat == PixelBlueGreenRedReserved8BitPerColor ||
             info->PixelFormat == PixelRedGreenBlueReserved8BitPerColor))
            found = (INT32)m;
        if (bs->FreePool) bs->FreePool(info);
        if (found >= 0) break;
    }
    return found;
}

static INT32 gop_find_max(EFI_GRAPHICS_OUTPUT_PROTOCOL *gop, GOP_QUERY qm) {
    INT32 best = -1;
    UINT64 best_area = 0;
    for (UINT32 m = 0; m < gop->Mode->MaxMode; m++) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = NULL;
        UINTN size = 0;
        if (EFI_ERROR(qm(gop, m, &size, &info)) || !info) continue;
        if (info->PixelFormat == PixelBlueGreenRedReserved8BitPerColor ||
            info->PixelFormat == PixelRedGreenBlueReserved8BitPerColor) {
            UINT64 area = (UINT64)info->HorizontalResolution * info->VerticalResolution;
            if (area > best_area) { best_area = area; best = (INT32)m; }
        }
        if (bs->FreePool) bs->FreePool(info);
    }
    return best;
}

/* read "key = int" from an INI on the boot volume; 0 on success */
static int ini_get_int(CHAR16 *path, const char *key, UINT32 *out) {
    if (!volume) return -1;
    EFI_FILE_PROTOCOL *file = NULL;
    if (EFI_ERROR(volume->Open(volume, &file, path, EFI_FILE_MODE_READ, 0)) || !file)
        return -1;

    static UINT8 buf[4096];
    UINTN sz = sizeof(buf) - 1;
    EFI_STATUS st = file->Read(file, &sz, buf);
    file->Close(file);
    if (EFI_ERROR(st)) return -1;
    buf[sz] = 0;

    size_t klen = 0;
    while (key[klen]) klen++;

    UINTN i = 0;
    while (i < sz) {
        UINTN ls = i;
        while (i < sz && buf[i] != '\n') i++;
        UINTN le = i;
        if (i < sz) i++;

        UINTN q = ls;
        while (q < le && (buf[q] == ' ' || buf[q] == '\t')) q++;
        if (q >= le || buf[q] == '#' || buf[q] == ';') continue;

        size_t j = 0;
        for (; j < klen && q + j < le; j++)
            if (buf[q + j] != (UINT8)key[j]) break;
        if (j != klen) continue;

        UINTN v = q + klen;
        while (v < le && (buf[v] == ' ' || buf[v] == '\t')) v++;
        if (v >= le || buf[v] != '=') continue;
        v++;
        while (v < le && (buf[v] == ' ' || buf[v] == '\t')) v++;

        UINT32 val = 0;
        int any = 0;
        while (v < le && buf[v] >= '0' && buf[v] <= '9') {
            val = val * 10 + (buf[v] - '0');
            any = 1;
            v++;
        }
        if (any) { *out = val; return 0; }
    }
    return -1;
}


static void say_u32(UINT32 v);
static void list_modes(EFI_GRAPHICS_OUTPUT_PROTOCOL *gop, GOP_QUERY qm);
static INT32 gop_find_mode(EFI_GRAPHICS_OUTPUT_PROTOCOL *gop, GOP_QUERY qm,
                           UINT32 want_w, UINT32 want_h);
static INT32 gop_find_max(EFI_GRAPHICS_OUTPUT_PROTOCOL *gop, GOP_QUERY qm);
static INT32 gop_find_preferred(EFI_GRAPHICS_OUTPUT_PROTOCOL *gop, GOP_QUERY qm);
static int ini_get_int(CHAR16 *path, const char *key, UINT32 *out);


/* ---- helper implementations (full bodies) ----------------------------- */
static void say_u32(UINT32 v) {
    CHAR16 buf[16];
    int n = 0;
    if (v == 0) buf[n++] = (CHAR16)'0';
    else {
        CHAR16 tmp[16]; int tn = 0;
        while (v) { tmp[tn++] = (CHAR16)('0' + (v % 10)); v /= 10; }
        while (tn > 0) buf[n++] = tmp[--tn];
    }
    buf[n] = 0;
    say(buf);
}

static void list_modes(EFI_GRAPHICS_OUTPUT_PROTOCOL *gop, GOP_QUERY qm) {
    for (UINT32 m = 0; m < gop->Mode->MaxMode; m++) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = NULL;
        UINTN size = 0;
        if (EFI_ERROR(qm(gop, m, &size, &info)) || !info) continue;
        if (info->PixelFormat == PixelBlueGreenRedReserved8BitPerColor ||
            info->PixelFormat == PixelRedGreenBlueReserved8BitPerColor) {
            say(L"  "); say_u32(m); say(L": ");
            say_u32(info->HorizontalResolution); say(L"x");
            say_u32(info->VerticalResolution);
            if ((UINT32)m == gop->Mode->Mode) say(L" (current)");
            say(L"\r\n");
        }
        if (bs->FreePool) bs->FreePool(info);
    }
}



static INT32 gop_find_preferred(EFI_GRAPHICS_OUTPUT_PROTOCOL *gop, GOP_QUERY qm) {
    static const UINT32 prefs[][2] = {
        {1920, 1080}, {1920, 1200}, {1680, 1050}, {1600, 1200},
        {1600, 900},  {1440, 900},  {1280, 1024}, {1280, 800},
        {1024, 768},
    };
    for (UINTN i = 0; i < sizeof(prefs) / sizeof(prefs[0]); i++) {
        INT32 m = gop_find_mode(gop, qm, prefs[i][0], prefs[i][1]);
        if (m >= 0) return m;
    }
    return gop_find_max(gop, qm);
}

/* ---- end helper implementations -------------------------------------- */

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
    say(L"Xeno UEFI: MaxMode="); say_u32(gop->Mode->MaxMode);
    say(L" cur idx="); say_u32(gop->Mode->Mode);
    say(L"\r\n");
    {
        GOP_QUERY qm0 = (GOP_QUERY)gop->QueryMode;
        if (qm0) list_modes(gop, qm0);
        else say(L"Xeno UEFI: QueryMode unavailable\r\n");
    }

    /* Pick a mode: exact match from INI dpl_w/dpl_h if present, else the
     * preferred list (1920x1080 down to 1024x768), falling back to max. */
    {
        UINT32 want_w = 0, want_h = 0;
        int have_w = (ini_get_int(L"\\SYSX\\SETTINGS.INI", "dpl_w", &want_w) == 0);
        int have_h = (ini_get_int(L"\\SYSX\\SETTINGS.INI", "dpl_h", &want_h) == 0);
        int have_ini = (have_w && have_h);
        say(L"Xeno UEFI: ini dpl_w="); say(have_w ? L"1" : L"0");
        say(L"("); say_u32(want_w); say(L") dpl_h=");
        say(have_h ? L"1" : L"0");
        say(L"("); say_u32(want_h); say(L")\r\n");
        GOP_QUERY qm = (GOP_QUERY)gop->QueryMode;
        GOP_SET   sm = (GOP_SET)gop->SetMode;
        if (qm && sm) {
            INT32 target = -1;
            if (have_ini && want_w && want_h)
                target = gop_find_mode(gop, qm, want_w, want_h);
            else
                target = gop_find_preferred(gop, qm);
            say(L"Xeno UEFI: target="); say_u32((UINT32)target);
            say(L" cur="); say_u32(gop->Mode->Mode); say(L"\r\n");
            if (target >= 0 && (UINT32)target != gop->Mode->Mode) {
                if (EFI_ERROR(sm(gop, (UINT32)target)))
                    say(L"Xeno UEFI: SetMode failed, keeping current\r\n");
            } else if (target < 0 && have_ini) {
                say(L"Xeno UEFI: requested resolution not available\r\n");
            }
        }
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


static UINT8 inbv_buf[1600 * 1024];          /* 640x800x24 is 1.5 MB */

static UINT32 inbv_le16(const UINT8 *p) {
    return (UINT32)p[0] | ((UINT32)p[1] << 8);
}
static UINT32 inbv_le32(const UINT8 *p) {
    return (UINT32)p[0] | ((UINT32)p[1] << 8) | ((UINT32)p[2] << 16) |
           ((UINT32)p[3] << 24);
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

/* ---- boot screen and kernel recovery ---------------------------------- */

/* volume declared earlier near ConOut */
static INT32 logo_text_y;               /* first free row under the logo  */

/* the bar at the bottom, the same picture and speed as in the kernel */
static void draw_bar(void) {
    static UINT32 phase;
    if (!boot_info.fb_addr || boot_info.height <= LINE_H + 16) return;
    UINT32 *fb = (UINT32 *)(UINTN)boot_info.fb_addr;
    for (UINT32 y = 0; y < LINE_H; y++)
        for (UINT32 x = 0; x < boot_info.width; x++)
            fb[(UINT64)(boot_info.height - LINE_H - 16 + y) * (boot_info.pitch / 4) + x] =
                inbv_line[y * LINE_W + (x * LINE_W / boot_info.width + LINE_W - phase) % LINE_W];
    phase = (phase + 5) % LINE_W;
}

/* every wait keeps the bar moving */
static void stall_ms(UINTN ms) {
    if (!bs->Stall) return;
    for (UINTN t = 0; t < ms; t += 16) {
        draw_bar();
        bs->Stall(16000);
    }
}

static void fill(INT32 y0, INT32 h, UINT32 color) {
    UINT32 *fb = (UINT32 *)(UINTN)boot_info.fb_addr;
    for (INT32 y = y0; y < y0 + h; y++) {
        if (y < 0 || (UINT32)y >= boot_info.height) continue;
        for (UINT32 x = 0; x < boot_info.width; x++)
            fb[(UINT64)(UINT32)y * (boot_info.pitch / 4) + x] = color;
    }
}

/* Where firmware loaded this very file.  The loader keeps running from
 * its own image after the page tables are replaced below, so an image
 * the identity map does not reach has to be mapped explicitly. */
static void capture_image(EFI_HANDLE image_handle) {
    EFI_LOADED_IMAGE_PROTOCOL *img = NULL;
    if (EFI_ERROR(bs->HandleProtocol(image_handle, &LoadedImageGuid,
                                     (VOID **)&img)) || !img)
        return;
    image_base = img->ImageBase;
    image_size = img->ImageSize;
}

static int open_volume(EFI_HANDLE image_handle) {
    EFI_LOADED_IMAGE_PROTOCOL *image = NULL;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs = NULL;
    /* never "the first filesystem": recovery writes to this volume */
    if (EFI_ERROR(bs->HandleProtocol(image_handle, &LoadedImageGuid, (VOID **)&image)) || !image)
        return -1;
    if (EFI_ERROR(bs->HandleProtocol(image->DeviceHandle, &SimpleFileSystemGuid, (VOID **)&fs)) || !fs)
        return -1;
    if (EFI_ERROR(fs->OpenVolume(fs, &volume)) || !volume) return -1;
    return 0;
}

static void draw_logo(void) {
    CHAR16 big[] = L"\\INBV\\xenolith_640x800.bmp";
    CHAR16 small[] = L"\\INBV\\xenolith_160x200.bmp";
    INT32 want_big = boot_info.width >= 640 && boot_info.height >= 900;
    INT32 dw = want_big ? 640 : 160, dh = want_big ? 800 : 200;
    INT32 dx = ((INT32)boot_info.width - dw) / 2;
    INT32 dy = ((INT32)boot_info.height - dh) / 2 - (want_big ? 0 : 40);
    UINTN size = 0;

    if (!boot_info.fb_addr) return;
    fill(0, (INT32)boot_info.height, 0);
    if (volume && inbv_read(volume, want_big ? big : small, &size) == 0)
        inbv_blit(dx, dy, dw, dh, size);
    /* the pictures have an empty lower quarter: text goes there */
    logo_text_y = dy + dh * 3 / 4 + 12;

    draw_bar();
}

/* centred line of ASCII text; row counts from the first one under the logo */
static void text(INT32 row, const char *s, UINT32 color) {
    INT32 scale = boot_info.width >= 1024 ? 2 : 1;
    INT32 line_h = GLYPH_H * scale + 8;
    INT32 len = 0;
    while (s[len]) len++;

    if (!boot_info.fb_addr) {               /* no graphics: firmware console */
        CHAR16 wide[96];
        INT32 i = 0;
        for (; i < len && i < 93; i++) wide[i] = (CHAR16)s[i];
        wide[i++] = '\r'; wide[i++] = '\n'; wide[i] = 0;
        say(wide);
        return;
    }
    INT32 y = logo_text_y + row * line_h;
    INT32 x = ((INT32)boot_info.width - len * 8 * scale) / 2;
    UINT32 *fb = (UINT32 *)(UINTN)boot_info.fb_addr;
    fill(y, GLYPH_H * scale, 0);
    for (INT32 i = 0; i < len; i++) {
        UINT8 c = (UINT8)s[i];
        if (c < 32 || c > 126) c = '?';
        const UINT8 *g = boot_glyphs + (c - 32) * GLYPH_H;
        for (INT32 py = 0; py < GLYPH_H * scale; py++)
            for (INT32 px = 0; px < 8 * scale; px++) {
                INT32 fx = x + i * 8 * scale + px, fy = y + py;
                if (fx < 0 || (UINT32)fx >= boot_info.width ||
                    fy < 0 || (UINT32)fy >= boot_info.height) continue;
                if (g[py / scale] & (0x80 >> (px / scale)))
                    fb[(UINT64)(UINT32)fy * (boot_info.pitch / 4) + fx] = color;
            }
    }
}

/* One yellow square per loader stage, top right: the kernel draws its
 * own marks on the top left, so a photo separates the two halves of the
 * boot.  The bar only moves while a wait runs, so on a machine that
 * stops the squares are the only trace of the last live stage. */
static void mark(UINT32 n) {
    if (!boot_info.fb_addr || n == 0 || n > 32) return;
    UINT32 *fb = (UINT32 *)(UINTN)boot_info.fb_addr;
    UINT32 side = boot_info.height < boot_info.width ? boot_info.height
                                                     : boot_info.width;
    UINT32 s = side / 40;
    if (s < 4) s = 4;
    if (s > 24) s = 24;
    UINT32 x = boot_info.width - 8 - n * (s + 6);
    UINT32 y = 8;
    if ((INT32)x < 0 || x + s >= boot_info.width || y + s >= boot_info.height)
        return;
    for (UINT32 yy = 0; yy < s; yy++)
        for (UINT32 xx = 0; xx < s; xx++)
            fb[(UINT64)(y + yy) * (boot_info.pitch / 4) + x + xx] =
                0x00FFFF00u;
}

/* The boot stops here for good: the code stays on screen and the bar
 * keeps moving, so it is clear the machine is alive and waiting for the
 * code to be read.  Without a graphics mode the lines go to the firmware
 * console instead, once.  The optional detail line names the exact
 * memory range that stopped the boot. */
static void die(const char *code, const char *msg, const char *detail) {
    text(0, code, 0x00FF5555);
    text(1, msg, 0x00FFFFFF);
    if (detail) text(2, detail, 0x00AAAAAA);
    for (;;) stall_ms(1000);
}

static char *put_str(char *d, const char *s) { while (*s) *d++ = *s++; *d = 0; return d; }

static char *put_hex(char *d, UINT64 v) {
    char t[16];
    int n = 0;
    do {
        int x = (int)(v & 15);
        t[n++] = (char)(x < 10 ? '0' + x : 'a' + x - 10);
        v >>= 4;
    } while (v);
    *d++ = '0'; *d++ = 'x';
    while (n) *d++ = t[--n];
    *d = 0;
    return d;
}

static char *put_num(char *d, UINTN v) {
    char t[24];
    int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) *d++ = t[--n];
    *d = 0;
    return d;
}

/* The kernel lives under /SYSX/XENO64 now.  An image built before the
 * move still carries \KERNEL.BIN at the root, so that path is kept as a
 * read fallback: it boots, but a repair always writes the current name. */
static CHAR16 kernel_name[] = L"\\SYSX\\XENO64\\XKERNEL.BIN";
static CHAR16 kernel_legacy[] = L"\\KERNEL.BIN";
static int kernel_in_legacy;             /* set when only the root copy exists */

enum { KERNEL_OK, KERNEL_DELETED, KERNEL_DAMAGED };

/* the loader has no mkdir of its own; a repair must not fail just
 * because the directory a kernel belongs to is missing */
static void ensure_dir(CHAR16 *path) {
    EFI_FILE_PROTOCOL *f = NULL;
    if (!volume) return;
    if (!EFI_ERROR(volume->Open(volume, &f, path, EFI_FILE_MODE_READ, 0)) && f) {
        f->Close(f);
        return;
    }
    f = NULL;
    if (!EFI_ERROR(volume->Open(volume, &f, path,
                                EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE |
                                EFI_FILE_MODE_CREATE,
                                EFI_FILE_DIRECTORY)) && f)
        f->Close(f);
}

/* reads the kernel into kernel_buffer and compares it with the built-in
 * copy; *on_disk = bytes read, *bad = bytes that differ or are missing */
static int check_kernel(UINTN *on_disk, UINTN *bad) {
    EFI_FILE_PROTOCOL *file = NULL;
    *on_disk = 0;
    *bad = KERNEL_IMG_SIZE;
    kernel_in_legacy = 0;
    if (!volume) return KERNEL_DELETED;
    EFI_STATUS st = volume->Open(volume, &file, kernel_name, EFI_FILE_MODE_READ, 0);
    if (st == EFI_NOT_FOUND) {
        /* pre-rename image: read the root copy, then migrate it */
        st = volume->Open(volume, &file, kernel_legacy, EFI_FILE_MODE_READ, 0);
        if (st == EFI_NOT_FOUND) return KERNEL_DELETED;
        if (!EFI_ERROR(st) && file) kernel_in_legacy = 1;
    }
    if (EFI_ERROR(st) || !file) return KERNEL_DAMAGED;
    UINTN size = sizeof(kernel_buffer);
    st = file->Read(file, &size, kernel_buffer);
    file->Close(file);
    if (EFI_ERROR(st)) return KERNEL_DAMAGED;
    *on_disk = size;
    UINTN n = 0;
    for (UINTN i = 0; i < KERNEL_IMG_SIZE; i++)
        if (i >= size || kernel_buffer[i] != kernel_img[i]) n++;
    if (size > KERNEL_IMG_SIZE) n += size - KERNEL_IMG_SIZE;
    *bad = n;
    return n ? KERNEL_DAMAGED : KERNEL_OK;
}

static void progress(UINTN done) {
    char line[32], *p = put_num(line, done * 100 / KERNEL_IMG_SIZE);
    put_str(p, "%");
    text(3, line, 0x00FFFFFF);
}

/* rewrites only what differs; with fresh != 0 the file is made anew */
static int write_kernel(UINTN on_disk, int fresh) {
    EFI_FILE_PROTOCOL *file = NULL;
    UINT64 mode = EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE;
    if (!volume) return -1;
    ensure_dir(L"\\SYSX");
    ensure_dir(L"\\SYSX\\XENO64");
    if (fresh) {
        if (!EFI_ERROR(volume->Open(volume, &file, kernel_name, mode, 0)) && file)
            file->Delete(file);             /* Delete also closes */
        file = NULL;
        on_disk = 0;
    }
    if (EFI_ERROR(volume->Open(volume, &file, kernel_name,
                               mode | EFI_FILE_MODE_CREATE, 0)) || !file)
        return -1;

    int rc = 0;
    for (UINTN off = 0; off < KERNEL_IMG_SIZE && !rc; off += 4096) {
        UINTN n = KERNEL_IMG_SIZE - off < 4096 ? KERNEL_IMG_SIZE - off : 4096;
        UINTN first = n, last = 0;
        for (UINTN i = 0; i < n; i++)
            if (off + i >= on_disk || kernel_buffer[off + i] != kernel_img[off + i]) {
                if (first == n) first = i;
                last = i + 1;
            }
        if (first < n) {
            UINTN len = last - first;
            if (EFI_ERROR(file->SetPosition(file, off + first)) ||
                EFI_ERROR(file->Write(file, &len, (VOID *)(kernel_img + off + first))) ||
                len != last - first)
                rc = -1;
        }
        progress(off + n);
        stall_ms(20);                       /* slow enough to be read */
    }
    if (!rc && file->Flush && EFI_ERROR(file->Flush(file))) rc = -1;
    file->Close(file);
    return rc;
}

/* drops the pre-rename copy at the root once the current path holds a
 * verified image, so only one kernel file is left on the volume */
static void drop_legacy(void) {
    EFI_FILE_PROTOCOL *f = NULL;
    if (!volume) return;
    if (!EFI_ERROR(volume->Open(volume, &f, kernel_legacy,
                                EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0)) && f)
        f->Delete(f);                      /* Delete also closes */
}

/* leaves a good kernel image in kernel_buffer, repairing the disk if needed */
static void load_kernel(void) {
    UINTN on_disk, bad;
    int state = check_kernel(&on_disk, &bad);
    if (state == KERNEL_OK) {
        if (kernel_in_legacy) {
            /* the image moved to /SYSX/XENO64: copy the verified root
             * file over, then let go of the old one */
            text(0, "Moving the kernel to /SYSX/XENO64", 0x00FFFFFF);
            ensure_dir(L"\\SYSX");
            ensure_dir(L"\\SYSX\\XENO64");
            /* fresh: the root copy matches the built-in image, so a
             * differential write would have nothing to copy */
            if (write_kernel(0, 1) == 0) drop_legacy();
            check_kernel(&on_disk, &bad);
        }
        return;
    }

    text(0, "The Kernel was damaged or deleted", 0x00FF5555);
    stall_ms(1500);
    text(1, "Preparation for restoration", 0x00FFFFFF);
    stall_ms(1500);

    char line[80], *p;
    if (state == KERNEL_DELETED) {
        put_str(line, "XKERNEL.BIN is deleted - installing it");
    } else {
        p = put_str(line, "XKERNEL.BIN is damaged (");
        p = put_num(p, bad);
        put_str(p, " bytes) - repairing");
    }
    text(2, line, 0x00AAAAAA);
    progress(0);

    /* a longer or unreadable file cannot be patched in place */
    int fresh = state == KERNEL_DAMAGED && (on_disk == 0 || on_disk > KERNEL_IMG_SIZE);
    int ok = write_kernel(on_disk, fresh) == 0 &&
             check_kernel(&on_disk, &bad) == KERNEL_OK;
    if (!ok) {                              /* second try, from scratch */
        check_kernel(&on_disk, &bad);
        ok = write_kernel(on_disk, 1) == 0 &&
             check_kernel(&on_disk, &bad) == KERNEL_OK;
    }
    if (ok) {
        drop_legacy();                      /* the repair wrote the new path */
        text(2, "Kernel restored", 0x0055FF55);
        stall_ms(1500);
    } else {
        text(2, "Disk write failed - starting the built-in copy", 0x00FFAA00);
        stall_ms(4000);
    }
    memcpy(kernel_buffer, kernel_img, KERNEL_IMG_SIZE);
    draw_logo();
}

/* Regions this boot writes after ExitBootServices: the kernel image, the
 * page tables, the XDRV/ELF area, the kernel's own .bss with the heap and
 * the early stack.  A firmware descriptor of a type that must survive the
 * boot (runtime services, ACPI, MMIO - and reserved memory at 1 MB and
 * above) touching them means the kernel would land on top of firmware
 * data.  Boot services code and data are deliberately absent from that
 * list: the spec frees them together with the boot services, and real
 * firmware loves to place them low - refusing those was what sent
 * machines straight back to the boot order.  The EBDA at the top of the
 * first megabyte is plain RAM by definition and the kernel image reaches
 * it, so it is reclaimed rather than refused. */
/* The first conflict found by the check below, for the E2 detail line. */
static const char *bad_region;            /* which kernel region        */
static UINT64 bad_lo, bad_hi;             /* the firmware range         */
static UINT32 bad_type;                   /* its memory type            */
static int bad_image;                     /* 1: the loader's own image  */

static int firmware_in(const EFI_MEMORY_DESCRIPTOR *map, UINTN map_size,
                       UINTN desc_size, UINT64 lo, UINT64 hi) {
    if (!map || desc_size < sizeof(EFI_MEMORY_DESCRIPTOR) || lo >= hi) return 0;
    for (UINTN off = 0; off + sizeof(EFI_MEMORY_DESCRIPTOR) <= map_size;
         off += desc_size) {
        const EFI_MEMORY_DESCRIPTOR *d =
            (const EFI_MEMORY_DESCRIPTOR *)((const UINT8 *)map + off);
        UINT64 start = d->PhysicalStart;
        UINT64 end = start + (d->NumberOfPages << 12);
        if (start >= hi || end <= lo) continue;
        if (start >= 0x9FC00 && end <= 0xA0000) continue;   /* the EBDA */
        int danger;
        switch (d->Type) {
        case 0:
            /* Reserved RAM below the VGA aperture is the EBDA and other
             * BIOS leftovers: nobody reads it after ExitBootServices and
             * the kernel image has nowhere else to live below 1 MB, so
             * it is reclaimed instead of refused.  Reserved at 1 MB and
             * up still stops the boot - real structures can sit there. */
            danger = end > 0xA0000;
            break;
        case 5:  case 6:  case 8:  case 9:
        case 10: case 11: case 12: case 13:
            danger = 1;
            break;
        default:
            danger = 0;
            break;
        }
        if (danger) {
            bad_lo = start;
            bad_hi = end;
            bad_type = d->Type;
            bad_image = 0;
            return 1;
        }
    }
    return 0;
}

/* The loader's own image overlapping a region written after the page
 * tables change would destroy the code that is still running. */
static int image_hits(UINT64 lo, UINT64 hi) {
    if (image_size == 0 || image_base >= hi || image_base + image_size <= lo)
        return 0;
    bad_lo = image_base;
    bad_hi = image_base + image_size;
    bad_image = 1;
    return 1;
}

static int low_mem_in_use(const EFI_MEMORY_DESCRIPTOR *map, UINTN map_size,
                          UINTN desc_size) {
    static const struct { UINT64 lo, hi; const char *name; } writes[] = {
        {0x4000,     0xA0000,   "img"},    /* kernel image            */
        {0x100000,   0x110000,  "pt"},     /* page tables             */
        {0x144000,   0x1C0000,  "xdrv"},   /* XDRV image, ELF stack   */
        {0x200000,   0x380000,  "bss"},    /* HID ring, .bss, heap    */
        {0x6E0000,   0x700000,  "stk"},    /* early kernel stack      */
    };
    for (UINTN i = 0; i < sizeof writes / sizeof writes[0]; i++) {
        bad_region = writes[i].name;
        if (firmware_in(map, map_size, desc_size, writes[i].lo, writes[i].hi))
            return 1;
        if (image_hits(writes[i].lo, writes[i].hi)) return 1;
    }
    return 0;
}

/* A fixed buffer for the memory map.  The previous pool churn -
 * FreePool, AllocatePool, GetMemoryMap on every attempt - called three
 * boot services around ExitBootServices, and after a failed attempt
 * (a stale map key is routine on real firmware) the spec only promises
 * GetMemoryMap and ExitBootServices to still work: some firmware has
 * already half-torn the services down and dies on FreePool.  With a
 * static buffer each retry is down to those two calls. */
static UINT8 map_buffer[128 * 1024];

/* ---- the call into ExitBootServices ---------------------------------
 * The teardown inside firmware runs deeper than anything the loader
 * itself does, and firmware may hand the image a small stack, so the
 * call gets its own 64 KB.  Interrupts go off first: with the timer
 * stopped nothing can fire between GetMemoryMap and the call, so the
 * key cannot go stale, and the teardown runs without the firmware
 * timer - the state GRUB and the Linux EFI stub reach ExitBootServices
 * in.  An IDT of our own is loaded for the call as well, every vector
 * pointing at one stub that reports the faulting vector on screen: a
 * fault inside firmware code then shows its number instead of triple
 * faulting back into the firmware boot order.  Hardware interrupts
 * cannot reach the new IDT because the cli comes first. */
static UINT8 ebs_stack[64 * 1024] __attribute__((used));

static EFI_STATUS call_ebs(EFI_STATUS (*fn)(EFI_HANDLE, UINTN),
                           EFI_HANDLE handle, UINTN key) {
    EFI_STATUS ret;
    UINT64 old_rsp;
    /* handle and key are pinned to rcx/rdx - the MS x64 argument
     * registers - and nothing before the call touches them, so they
     * are still in place after the stack switch.  The frame itself
     * stays on the old stack and is never addressed after the switch,
     * which is why nothing here reads frame memory. */
    __asm__ volatile(
        "movq %%rsp, %[old]\n\t"
        "leaq ebs_stack + 65536(%%rip), %%rsp\n\t"
        "andq $-16, %%rsp\n\t"
        "subq $32, %%rsp\n\t"          /* MS x64 shadow space */
        "callq *%[f]\n\t"
        "movq %[old], %%rsp\n\t"
        : [old] "=&r"(old_rsp), "=a"(ret)
        : [h] "c"(handle), [k] "d"(key), [f] "r"(fn)
        : "memory", "cc", "r8", "r9", "r10", "r11");
    return ret;
}

/* 256 ten-byte stubs: push the vector, jump to the common handler.
 * Every CPU exception lives below 32, so any vector >= 32 arriving
 * here is a hardware interrupt no matter which base the firmware gave
 * the PIC: 0x20 in QEMU, 0x68 on the laptop.  Such a tick is normal -
 * the firmware restores the flags it saved on entry inside its own
 * calls - and must be acknowledged and returned from, not treated as
 * a crash. */
__asm__(
    ".text\n"
    ".align 16\n"
    "xeno_idt_stubs:\n"
    ".set xeno_vec, 0\n"
    ".rept 32\n"                      /* 0-31: CPU exceptions */
    ".byte 0x68\n"
    ".long xeno_vec\n"
    "jmp xeno_idt_fault\n"
    ".set xeno_vec, xeno_vec + 1\n"
    ".endr\n"
    ".rept 224\n"                     /* 32-255: hardware IRQs */
    ".byte 0x68\n"
    ".long xeno_vec\n"
    "jmp xeno_idt_irq\n"
    ".set xeno_vec, xeno_vec + 1\n"
    ".endr\n"
    ".align 16\n"
    "xeno_idt_fault:\n"
    "movq (%rsp), %rcx\n\t"           /* the vector the stub pushed */
    "andq $-16, %rsp\n\t"
    "subq $32, %rsp\n\t"
    "call xeno_fault_c\n\t"
    "1: cli\n\thlt\n\tjmp 1b\n"
    ".align 16\n"
    "xeno_idt_irq:\n"                 /* rax/rcx/rdx are volatile in
                                       * both ABIs, so the interrupted
                                       * firmware code cannot be relying
                                       * on them across the tick        */
    "movq (%rsp), %rcx\n\t"           /* the vector the stub pushed */
    "cmpl $40, %ecx\n\t"              /* 40-47 came from the slave PIC */
    "jb 1f\n\t"
    "movw $0xA0, %dx\n\t"
    "movb $0x20, %al\n\t"
    "outb %al, %dx\n\t"
    "1: movw $0x20, %dx\n\t"
    "movb $0x20, %al\n\t"
    "outb %al, %dx\n\t"
    "addq $8, %rsp\n\t"               /* drop the pushed vector */
    "iretq\n");

extern void xeno_idt_stubs(void);

void xeno_fault_c(unsigned long vec) {
    char buf[48];
    char *p = buf;
    const char *s = "boot fault, vector ";
    char t[8];
    int n = 0;
    while (*s) *p++ = *s++;
    do {
        t[n++] = (char)('0' + (int)(vec % 10));
        vec /= 10;
    } while (vec);
    while (n) *p++ = t[--n];
    *p = 0;
    text(4, buf, 0x00FF5555);
    for (;;) __asm__ volatile("cli; hlt");
}

static void install_fault_idt(void) {
    static UINT64 idt[512] __attribute__((aligned(16)));
    static struct {
        UINT16 limit;
        UINT64 base;
    } __attribute__((packed)) idtr;
    UINT16 cs;
    UINT64 stubs = (UINT64)(UINTN)xeno_idt_stubs;

    __asm__ volatile("movw %%cs, %0" : "=r"(cs));
    for (int i = 0; i < 256; i++) {
        UINT64 off = stubs + (UINT64)i * 10;
        /* Gate layout: offset15:0 | selector | IST=0 | type=0x8E |
         * offset31:16 in bits 48-63, offset63:32 in the second qword.
         * The offset31:16 field belongs in bits 48-63 - putting it in
         * 32-47 overwrites IST with garbage and truncates the handler
         * to its low 16 bits, which makes every fault after this point
         * triple fault instead of reaching the reporter. */
        idt[i * 2]     = (off & 0xFFFF) | ((UINT64)cs << 16) |
                         (0x8EULL << 40) | ((off & 0xFFFF0000ULL) << 32);
        idt[i * 2 + 1] = off >> 32;
    }
    idtr.limit = (UINT16)(sizeof(idt) - 1);
    idtr.base = (UINT64)(UINTN)idt;
    __asm__ volatile("lidt %0" : : "m"(idtr));
}

static int exit_boot_services(EFI_HANDLE image_handle) {
    UINTN map_size = sizeof(map_buffer);
    UINTN map_key = 0;
    UINTN descriptor_size = 0;
    UINT32 descriptor_version = 0;

    __asm__ volatile("cli");            /* stops the timer for now, but
                                         * firmware restores the flags it
                                         * saved on entry inside its own
                                         * calls, so IRQ stubs above stay
                                         * armed for that window        */
    install_fault_idt();
    mark(4);                            /* the memory map is being taken */
    text(3, "reading the memory map", 0x00AAAAAA);
    for (int attempt = 0; attempt < 8; attempt++) {
        UINTN query_size = sizeof(map_buffer);
        EFI_MEMORY_DESCRIPTOR *map = (EFI_MEMORY_DESCRIPTOR *)map_buffer;
        EFI_STATUS status = bs->GetMemoryMap(&query_size, map, &map_key,
                                             &descriptor_size,
                                             &descriptor_version);
        if (EFI_ERROR(status)) return -1;   /* fixed buffer: E1 on overflow */
        /* The call above runs firmware code that restores the flags it
         * saved on entry, so the timer may be ticking again by now.
         * Stop it at once: from here to ExitBootServices only our own
         * code runs, and the map key must not go stale.  The IRQ stubs
         * above stay armed for the few instructions and for whatever
         * the firmware does inside ExitBootServices itself. */
        __asm__ volatile("cli");
        map_size = query_size;
        mark(5);
        text(3, "map read, checking firmware memory", 0x00AAAAAA);

        if (low_mem_in_use(map, map_size, descriptor_size)) {
            say(L"Xeno UEFI: firmware memory inside the kernel area\r\n");
            return -2;
        }

        mark(6);
        text(3, "calling ExitBootServices", 0x00AAAAAA);
        status = call_ebs(bs->ExitBootServices, image_handle, map_key);
        mark(7);                        /* EBS returned; 6 without 7 means
                                         * it died inside the call        */
        text(3, "ExitBootServices returned", 0x00AAAAAA);
        if (!EFI_ERROR(status)) return 0;
        /* stale key: the services stay alive on failure, so only the
         * map is taken again on the next attempt */
    }
    return -3;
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

    /* Firmware may have loaded this file above 4 GB, outside the identity
     * map the tables above build.  The next instruction fetch after
     * mov cr3 would then fault and reset the machine, so the image gets
     * its own 2 MB pages.  The scratch pages 0x6000-0x8000 inside the
     * page-table block are unused: 0xA000 and up belong to the MMIO maps. */
    {
        UINT64 lo = image_base & ~0x1FFFFFULL;
        UINT64 hi = (image_base + image_size + 0x1FFFFFULL) & ~0x1FFFFFULL;
        UINT64 first = lo & ~0x3FFFFFFFULL;      /* the 1 GB the image starts in */
        for (UINT64 gb = first; image_size && gb < hi; gb += 0x40000000ULL) {
            UINT64 pi = gb >> 39;
            UINT64 qi = (gb >> 30) & 511u;
            if (pi == 0 || pi >= 512) continue;

            UINT64 *pdpt;
            if (pml4[pi]) {
                pdpt = (UINT64 *)(pml4[pi] & ~0xFFFULL);
            } else {
                pdpt = (UINT64 *)(PAGE_TABLES + 0x6000);
                memset(pdpt, 0, 0x1000);
                pml4[pi] = (PAGE_TABLES + 0x6000) | 3;
            }
            if (pdpt[qi]) continue;      /* fb/xhci mapped this GB already */

            UINT64 pd_page =
                PAGE_TABLES + 0x7000 + ((gb - first) >> 30) * 0x1000;
            UINT64 *pd = (UINT64 *)pd_page;
            memset(pd, 0, 0x1000);
            for (int e = 0; e < 512; e++)
                pd[e] = gb + (UINT64)e * 0x200000ULL + 0x83;
            pdpt[qi] = pd_page | 3;
        }
    }

    /* Firmware may leave SMEP, SMAP, PGE, PCID or LA57 set in CR4.  Our
     * tables map the first 4 GB as user pages - ring 3 owns this map -
     * so SMAP would trap every kernel write and SMEP the very next
     * instruction fetch after the switch, both before the first stage
     * square can be drawn: a silent reboot loop.  PGE and PCID would
     * keep firmware's global TLB entries alive across mov cr3, LA57
     * would walk the 4-level root as a 5-level one.  None of them are
     * needed once the boot services are gone.  QEMU firmware clears all
     * of these, which is why the bug only showed up on real hardware. */
    UINT64 cr4;
    __asm__ volatile("movq %%cr4, %0" : "=r"(cr4));
    cr4 &= ~((1ULL << 7) | (1ULL << 12) | (1ULL << 17) |
             (1ULL << 20) | (1ULL << 21));
    cr4 |= 0x20;                          /* PSE: 2 MB pages */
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

/* ---- ACPI root pointer ---------------------------------------------
 * The kernel needs RSDP before it can touch any ACPI table.  UEFI
 * publishes it in the configuration table; the legacy scan covers
 * firmware that does not.  Runs while boot services are still up. */
static int bytes_eq(const void *a, const void *b, UINTN n) {
    const UINT8 *x = (const UINT8 *)a, *y = (const UINT8 *)b;
    for (UINTN i = 0; i < n; i++) if (x[i] != y[i]) return 0;
    return 1;
}

static int rsdp_valid(const UINT8 *p) {
    if (!p || !bytes_eq(p, "RSD PTR ", 8)) return 0;
    UINT8 sum = 0;
    int len = p[15] >= 2 ? 36 : 20;      /* rev 2+ carries 16 extra bytes */
    for (int i = 0; i < len; i++) sum += p[i];
    return sum == 0;
}

static UINT64 find_rsdp(EFI_SYSTEM_TABLE *st) {
    static const EFI_GUID acpi20 = {0x8868e871u, 0xe4f1u, 0x11d3u,
                                    {0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81}};
    static const EFI_GUID acpi10 = {0xeb9d2d30u, 0x2d88u, 0x11d3u,
                                    {0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d}};
    EFI_CONFIGURATION_TABLE *ct = (EFI_CONFIGURATION_TABLE *)st->ConfigurationTable;

    if (ct) {
        for (UINTN i = 0; i < st->NumberOfTableEntries; i++) {
            if (!bytes_eq(&ct[i].VendorGuid, &acpi20, 16) &&
                !bytes_eq(&ct[i].VendorGuid, &acpi10, 16)) continue;
            if (rsdp_valid((const UINT8 *)ct[i].VendorTable))
                return (UINT64)(UINTN)ct[i].VendorTable;
        }
    }
    for (UINT64 a = 0xE0000; a < 0x100000; a += 16)   /* legacy BIOS areas */
        if (rsdp_valid((const UINT8 *)a)) return a;
    for (UINT64 a = 0x200000; a < 0x400000; a += 16)
        if (rsdp_valid((const UINT8 *)a)) return a;
    return 0;
}

__attribute__((used))
EFI_STATUS efi_main(EFI_HANDLE image_handle, EFI_SYSTEM_TABLE *system_table) {
    if (!system_table || !system_table->BootServices) return EFI_LOAD_ERROR;
    ConOut = system_table->ConOut;
    bs = system_table->BootServices;

    say(L"Xeno UEFI x64 (gop-res v3)\r\n");
    if (bs->SetWatchdogTimer) bs->SetWatchdogTimer(0, 0, 0, NULL);
    capture_image(image_handle);

    if (open_volume(image_handle) != 0)
        say(L"Xeno UEFI: cannot open the boot volume\r\n");
    if (prepare_framebuffer() != 0) {
        say(L"Xeno UEFI: no GOP, TTY mode\r\n");
    }

    draw_logo();
    mark(1);
    load_kernel();
    mark(2);
    UINTN kernel_size = KERNEL_IMG_SIZE;     /* verified equal to the disk */

    boot_info.rsdp = find_rsdp(system_table);   /* ACPI root pointer */
    mark(3);

    int ebs = exit_boot_services(image_handle);
    if (ebs == -2) {
        char detail[72], *p;
        if (bad_image) {
            p = put_str(detail, "loader image ");
            p = put_hex(p, bad_lo);
            *p++ = '-';
            p = put_hex(p, bad_hi);
            p = put_str(p, " overlaps ");
        } else {
            p = put_str(detail, "type ");
            p = put_num(p, bad_type);
            *p++ = ' ';
            p = put_hex(p, bad_lo);
            *p++ = '-';
            p = put_hex(p, bad_hi);
            p = put_str(p, " vs ");
        }
        put_str(p, bad_region ? bad_region : "?");
        die("E2", "firmware memory inside the kernel area", detail);
    }
    if (ebs == -3) die("E3", "ExitBootServices rejects the map key", 0);
    if (ebs != 0)  die("E1", "cannot read the memory map", 0);

    __asm__ volatile("cli");

    memcpy((void *)KERNEL_ADDR, kernel_buffer, kernel_size);
    /* Stop below the VGA aperture: 0xA0000-0xFFFFF is the ROM window and
     * the BIOS area where real firmware keeps the RSDP the kernel is
     * about to read - writing there is pointless and destructive. */
    {
        UINT64 wipe_end = PAGE_TABLES < 0xA0000ULL ? PAGE_TABLES : 0xA0000ULL;
        if (wipe_end > KERNEL_ADDR + kernel_size)
            memset((void *)(KERNEL_ADDR + kernel_size), 0,
                   (size_t)(wipe_end - KERNEL_ADDR - kernel_size));
    }

    text(3, "switching page tables", 0x00AAAAAA);
    install_page_tables();
    load_gdt();
    mark(8);                            /* proves image and framebuffer
                                         * survived the CR3 switch       */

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
