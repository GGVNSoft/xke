ENTRY(_start)

SECTIONS {
    . = 0x4000;
    .text : {
        KEEP(*(.text))
        *(.text*)
    }
    .rodata : { *(.rodata*) }
    .data   : { *(.data*) }
    .bss    : { *(.bss*) *(COMMON) }

    /* .bss is stripped by objcopy -O binary; loader copies only .text+.data.
 * Framebuffer is used (VGA text 0xB8000 not needed), so virtual .bss may exceed 0xA0000. */
ASSERT(ADDR(.bss) + SIZEOF(.bss) <= 0xA0000,
       "kernel .bss reaches the VGA aperture at 0xA0000")
}
