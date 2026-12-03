ENTRY(_start)
MEMORY
{
    FLASH (rx) : ORIGIN = 0x00006000, LENGTH = 32K
    RAM (rwx) : ORIGIN = 0x20000000, LENGTH = 0x4F00
    REQUEST (rw) : ORIGIN = 0x20004F00, LENGTH = 0x100
}
SECTIONS
{
    .init : { KEEP(*(.init)) . = ALIGN(4); } > FLASH
    .vector : { KEEP(*(.vector)) . = ALIGN(64); } > FLASH
    .text :
    {
        *(EXCLUDE_FILE (*ch32v20x_flash.c.*) .text*)
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > FLASH
    .data :
    {
        _data_vma = .;
        __global_pointer$ = . + 0x800;
        *(.data .data.* .sdata .sdata.* .srodata .srodata.*)
        . = ALIGN(4);
        __ram_flash_start = .;
        *(.ramtext .ramtext.*)
        *ch32v20x_flash.c.*(.text .text.*)
        . = ALIGN(4);
        __ram_flash_end = .;
        _edata = .;
    } > RAM AT> FLASH
    _data_lma = LOADADDR(.data);
    __updater_load_end = LOADADDR(.data) + SIZEOF(.data);
    __updater_image_size = __updater_load_end - ORIGIN(FLASH);
    .bss (NOLOAD) : { _sbss = .; *(.bss .bss.* .sbss .sbss.* COMMON) . = ALIGN(4); _ebss = .; } > RAM
    .stack ORIGIN(RAM) + LENGTH(RAM) - 4096 (NOLOAD) : { _susrstack = .; . += 4096; _eusrstack = .; } > RAM
    .boot_request (NOLOAD) : { __boot_request = .; . += 0x100; } > REQUEST
    /DISCARD/ : { *(.comment) *(.eh_frame*) }
    ASSERT(_start == 0x6000, "updater must use the SDK app alias")
    ASSERT(ADDR(.vector) == 0x6004, "SDK app vector offset changed")
    ASSERT(__updater_load_end <= 0xE000, "updater exceeds 32 KiB app slot")
    ASSERT(_ebss <= _susrstack, "updater RAM overlaps stack")
}
