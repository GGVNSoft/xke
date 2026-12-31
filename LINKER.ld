ENTRY(_start)

SECTIONS {
    . = 0x4000;
    .text : {
        KEEP(*(.text))
        *(.text*)
    }
.rodata : { *(.rodata*) }
    .data   : { *(.data*) }
    __image_end = .;

    /* The loaded image (KERNEL.BIN) lives in conventional memory below the
     * VGA aperture. .bss is not part of the file, so it goes above 1 MB,
     * between the HID ring (0x200000 + 64 KB) and the heap (0x300000).
     * _start zeroes it. */
    .bss 0x220000 (NOLOAD) : {
        __bss_start = .;
        *(.bss*) *(COMMON)
        __bss_end = .;
    }

    /DISCARD/ : { *(.note*) *(.comment) *(.eh_frame) }
}

ASSERT(__image_end <= 0xA0000, "kernel image reaches the VGA aperture at 0xA0000")
ASSERT(__bss_end <= 0x300000, "kernel .bss reaches the heap at 0x300000")
