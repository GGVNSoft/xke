FASM    = fasm
CC      = gcc
EFI_CC  = x86_64-w64-mingw32-gcc
EFI_LD  = x86_64-w64-mingw32-ld
LD      = ld
OBJCOPY = objcopy
QEMU    = qemu-system-x86_64
PYTHON  = python3
OVMF    ?= /usr/share/edk2/x64/OVMF.4m.fd

OS_IMG  = XENO.IMG
BOOTX64 = BOOT/UEFI/BOOTX64.EFI

INCLUDES = -IINCLUDE \
           -IARCH/X64 \
           -IKERNEL \
           -IKERNEL/SECURITY \
           -IHAL/SERIAL -IHAL/VIDEO -IHAL/PIC -IHAL/PIT -IHAL/RTC \
           -IDRIVERS/PCI -IDRIVERS/HCI/XHCI -IDRIVERS/KBD -IDRIVERS/BLOCK -IFS \
           -IDRIVERS/NET -IKERNEL/NET -IKERNEL/CRYPTO -IUI -IFONT -ILIB

CFLAGS = -m64 -x c -ffreestanding -fno-builtin -fno-pic -fno-pie \
         -fno-stack-protector -mno-red-zone -mno-sse -mno-mmx \
         -fno-asynchronous-unwind-tables -fno-unwind-tables \
         -O2 -Wall -Wextra $(INCLUDES)

EFI_CFLAGS = -m64 -ffreestanding -fno-builtin -fno-stack-protector \
             -mno-red-zone -mno-sse -mno-mmx -fno-pic -fno-pie \
             -fno-asynchronous-unwind-tables -fno-unwind-tables \
             -fshort-wchar -O2 -Wall -Wextra

EFI_LDFLAGS = -nostdlib -subsystem 10 -e efi_main \
              --image-base=0 --section-alignment=0x1000 \
              --file-alignment=0x200

C_SRCS = \
    KERNEL/KERNEL.C \
    KERNEL/GUI.C \
    KERNEL/ELF.C \
    KERNEL/SCHED.C \
    KERNEL/NET/NET.C \
    KERNEL/NET/TCP.C \
    KERNEL/NET/HTTP.C \
    KERNEL/NET/HTML.C \
    KERNEL/NET/DNS.C \
    KERNEL/SECURITY/AUTH.C \
    KERNEL/CRYPTO/MD5.C \
    KERNEL/CRYPTO/AES.C \
    KERNEL/CRYPTO/SHA256.C \
    KERNEL/CRYPTO/HMAC.C \
    KERNEL/CRYPTO/DH.C \
    KERNEL/CRYPTO/SSHPKT.C \
    KERNEL/CRYPTO/SHA512.C \
    KERNEL/CRYPTO/ED25519.C \
    KERNEL/CRYPTO/RSA.C \
    KERNEL/CRYPTO/USRAUTH.C \
    KERNEL/CRYPTO/SSHSRV.C \
    KERNEL/CRYPTO/SSHCLI.C \
    DRIVERS/NET/E1000.C \
    DRIVERS/NET/RTL8139.C \
    DRIVERS/NET/RTL8125.C \
    KERNEL/XDRV.C \
    ARCH/X64/IDT.C \
    HAL/SERIAL/SERIAL.C \
    HAL/VIDEO/VIDEO.C \
    HAL/PIC/PIC.C \
    HAL/PIT/PIT.C \
    HAL/RTC/RTC.C \
    DRIVERS/KBD/PS2.C \
    DRIVERS/BLOCK/ATA.C \
    DRIVERS/BLOCK/USBMSC.C \
    DRIVERS/BLOCK/NVME.C \
    DRIVERS/BLOCK/BLKDEV.C \
    FS/FAT32.C \
    FS/VFS.C \
    FS/RAMFS.C \
    DRIVERS/PCI/PCI.C \
    DRIVERS/PCI/PCI_IDS.C \
    DRIVERS/HCI/XHCI/XHCI.C \
    DRIVERS/HCI/XHCI/XHCI_RING.C \
    DRIVERS/HCI/XHCI/XHCI_HID.C \
    UI/LOGGER.C \
    UI/CONSOLE.C \
    UI/ICONS.C \
    UI/GFX.C \
    UI/WM.C \
    UI/EXPLORER.C \
    UI/G0VLOGON.C \
    UI/SHELL.C \
    FONT/PSF.C \
    LIB/STRING.C \
    LIB/PRINTF.C \
    LIB/STDLIB.C \
    LIB/ASSERT.C \
    LIB/STDIO.C \
    LIB/UNISTD.C \
    LIB/BIGNUM.C \
    LIB/ZIP.C \
    KERNEL/INVOKER.C \
    BUILD/FONT_DATA.C

ASM_SRCS = ARCH/X64/ISR.ASM

C_OBJS   = $(C_SRCS:.C=.O)
ASM_OBJS = $(ASM_SRCS:.ASM=.O)
OBJS     = $(ASM_OBJS) $(C_OBJS)

all: $(OS_IMG)

$(BOOTX64): BOOT/UEFI/bootx64.c
	$(EFI_CC) $(EFI_CFLAGS) -c -o BOOT/UEFI/bootx64.O $<
	$(EFI_LD) $(EFI_LDFLAGS) -o $@ BOOT/UEFI/bootx64.O

BUILD/FONT_DATA.C: FONT/FONT.PSF
	@mkdir -p BUILD
	xxd -i -n psf_font_data $< > $@

%.O: %.ASM
	$(FASM) $< $@

%.O: %.C
	$(CC) $(CFLAGS) -c $< -o $@

# The image has to stay under 256 KB and these objects are where -O2
# spends the most bytes: turning them down to -Os gives back about
# 20 KB, which is what leaves room for the rest of the release.
LIB/ZIP.O: CFLAGS += -Os
KERNEL/INVOKER.O: CFLAGS += -Os
UI/SHELL.O: CFLAGS += -Os
FS/FAT32.O: CFLAGS += -Os

KERNEL/KERNEL.ELF: $(OBJS) LINKER.ld
	$(LD) -m elf_x86_64 -T LINKER.ld --no-warn-rwx-segments -o $@ $(OBJS)

KERNEL/KERNEL.BIN: KERNEL/KERNEL.ELF
	$(OBJCOPY) -O binary $< $@
	@test $$(stat -c%s $@) -le 262144 || { echo "KERNEL.BIN > 256 KB"; exit 1; }

FASM_SRC  = KERNEL/XPROGS/FASM/source/xeno64/fasm.asm
FASM_INCS = $(wildcard KERNEL/XPROGS/FASM/source/*.inc) \
            $(wildcard KERNEL/XPROGS/FASM/source/xeno64/*.inc)
FASM_ELF  = build/FASM.ELF

$(FASM_ELF): $(FASM_SRC) $(FASM_INCS)
	@mkdir -p build
	fasm $< $@

TCC_ELF     = KERNEL/XPROGS/TCC/build/TCC.ELF
TCC_LIBTCC1 = KERNEL/XPROGS/TCC/lib/build/LIBTCC1.A
TCC_SELFHOST = KERNEL/XPROGS/TCC/selfhost

$(TCC_ELF) $(TCC_LIBTCC1): $(wildcard KERNEL/XPROGS/TCC/src/*.c) \
                           $(wildcard KERNEL/XPROGS/TCC/lib/*.c) \
                           $(USERLIB) $(USERCRT1)
	$(MAKE) -C KERNEL/XPROGS/TCC

USERLIB   = USERLAND/LIBC/build/libc.a
USERCRT1  = USERLAND/LIBC/build/crt1.o
USERLIBC_INCS = $(wildcard USERLAND/LIBC/include/*.h) \
                $(wildcard USERLAND/LIBC/include/sys/*.h)

$(USERLIB) $(USERCRT1): $(wildcard USERLAND/LIBC/src/*)
	$(MAKE) -C USERLAND/LIBC

XEDIT_SRC = KERNEL/XPROGS/XEDIT/xedit.c
XEDIT_ELF = build/XEDIT.ELF

XEDIT_CFLAGS = -m64 -x c -ffreestanding -fno-builtin -fno-pic -fno-pie \
               -fno-stack-protector -mno-red-zone -mno-mmx \
               -fno-asynchronous-unwind-tables -fno-unwind-tables \
               -O2 -Wall -Wextra -IUSERLAND/LIBC/include

$(XEDIT_ELF): $(XEDIT_SRC) KERNEL/XPROGS/XKEYS.H $(USERLIB) $(USERCRT1)
	@mkdir -p build
	$(CC) $(XEDIT_CFLAGS) -c $< -o build/xedit.o
	$(LD) -m elf_x86_64 -nostdlib -static -Ttext=0x400000 \
	      -e _start -o $@ $(USERCRT1) build/xedit.o $(USERLIB)

XFW_SRC = KERNEL/XPROGS/XFW/xfw.c
XFW_ELF = build/XFW.ELF

$(XFW_ELF): $(XFW_SRC) KERNEL/XPROGS/XKEYS.H $(USERLIB) $(USERCRT1)
	@mkdir -p build
	$(CC) $(XEDIT_CFLAGS) -c $< -o build/xfw.o
	$(LD) -m elf_x86_64 -nostdlib -static -Ttext=0x400000 \
	      -e _start -o $@ $(USERCRT1) build/xfw.o $(USERLIB)

XCP_SRC = KERNEL/XPROGS/XCP/xcp.c
XCP_ELF = build/XCP.ELF

$(XCP_ELF): $(XCP_SRC) KERNEL/XPROGS/XKEYS.H $(USERLIB) $(USERCRT1)
	@mkdir -p build
	$(CC) $(XEDIT_CFLAGS) -c $< -o build/xcp.o
	$(LD) -m elf_x86_64 -nostdlib -static -Ttext=0x400000 \
	      -e _start -o $@ $(USERCRT1) build/xcp.o $(USERLIB)

SETTINGS_SRC = KERNEL/XPROGS/SETTINGS/settings.c
SETTINGS_ELF = build/SETTINGS.ELF

$(SETTINGS_ELF): $(SETTINGS_SRC) KERNEL/XPROGS/XKEYS.H $(USERLIB) $(USERCRT1)
	@mkdir -p build
	$(CC) $(XEDIT_CFLAGS) -c $< -o build/settings.o
	$(LD) -m elf_x86_64 -nostdlib -static -Ttext=0x400000 \
	      -e _start -o $@ $(USERCRT1) build/settings.o $(USERLIB)

$(OS_IMG): $(BOOTX64) KERNEL/KERNEL.BIN TOOLS/MKFAT32.PY $(FASM_ELF) $(FASM_INCS) $(USERLIB) $(USERCRT1) $(TCC_ELF) $(TCC_LIBTCC1) $(wildcard $(TCC_SELFHOST)/*) $(XEDIT_ELF) $(XFW_ELF) $(XCP_ELF) $(SETTINGS_ELF)
	$(PYTHON) TOOLS/MKFAT32.PY \
	    --efi $(BOOTX64) \
	    --kernel KERNEL/KERNEL.BIN \
	    --fasm-elf $(FASM_ELF) \
	    --fasm-src KERNEL/XPROGS/FASM/source \
	    --userlib $(USERLIB) \
	    --usercrt1 $(USERCRT1) \
	    --userlib-includes $(USERLIBC_INCS) \
	    --tcc-elf $(TCC_ELF) \
	    --tcc-libtcc1 $(TCC_LIBTCC1) \
	    --tcc-selfhost $(TCC_SELFHOST) \
    --xedit-elf $(XEDIT_ELF) \
    --xfw-elf $(XFW_ELF) \
    --xcp-elf $(XCP_ELF) \
    --settings-elf $(SETTINGS_ELF) \
	    --label XENO \
	    -o $@

samples/HELLO.ELF: samples/HELLO.C
	$(CC) -m64 -x c -nostdlib -nostartfiles -static -fno-pic -ffreestanding \
	      -fno-stack-protector -mno-red-zone -mno-sse -mno-mmx \
	      -Ttext=0x400000 -Wl,-e,_start -o $@ $<

run: $(OS_IMG)
	$(QEMU) -bios $(OVMF) -drive format=raw,file=$(OS_IMG),if=ide \
	    -m 256M -vga std -device qemu-xhci -device usb-kbd -device usb-mouse \
	    -boot order=c -serial stdio

test: $(OS_IMG)
	@OVMF=$(OVMF) $(PYTHON) TOOLS/SMOKE.PY

clean:
	rm -f $(BOOTX64) KERNEL/*.ELF KERNEL/*.BIN \
	      BUILD/FONT_DATA.C samples/HELLO.ELF $(OS_IMG) serial.log
	@find . -name '*.O' -delete

.PHONY: all run clean test
.PHONY: build/FASM.ELF
