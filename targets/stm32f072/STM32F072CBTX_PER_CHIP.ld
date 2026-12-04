ENTRY(Reset_Handler)

_estack = ORIGIN(RAM) + LENGTH(RAM);

_Min_Heap_Size = 0x200;
_Min_Stack_Size = 0x600;

MEMORY
{
  RAM   (xrw) : ORIGIN = 0x200000C0, LENGTH = 0x3E40
  GUARD (rx)  : ORIGIN = 0x08000000, LENGTH = 2K
  FLASH (rx)  : ORIGIN = 0x08000800, LENGTH = 0x57F0
  STAMP (r)   : ORIGIN = 0x08005FF0, LENGTH = 16
}

SECTIONS
{
  .entry_guard :
  {
    KEEP(*(.entry_guard.vectors))
    KEEP(*(.entry_guard.info))
    KEEP(*(.entry_guard.code))
  } > GUARD
  ASSERT(SIZEOF(.entry_guard) <= 0x7B8, "ROM fallback overlaps guard profile")
  .guard_profile 0x080007B8 : { KEEP(*(.guard_profile)) } > GUARD
  ASSERT(SIZEOF(.guard_profile) == 8, "missing guard profile")

  .board_record 0x080007C0 : { KEEP(*(.board_record)) } > GUARD
  ASSERT(SIZEOF(.board_record) == 64, "expected the board record in the guard page")

  .guard_trailer : { KEEP(*(.guard_trailer)) } > STAMP
  ASSERT(SIZEOF(.guard_trailer) == 16, "missing complete guard trailer")

  .isr_vector : { KEEP(*(.isr_vector)) } > FLASH
  ASSERT(SIZEOF(.isr_vector) == 0xC0, "expected 48 bootloader vectors")

  .text :
  {
    . = ALIGN(4);
    *(.text)
    *(.text*)
    *(.glue_7)
    *(.glue_7t)
    *(.eh_frame)
    KEEP(*(.init))
    KEEP(*(.fini))
    . = ALIGN(4);
    _etext = .;
  } >FLASH

  .rodata :
  {
    . = ALIGN(4);
    *(.rodata)
    *(.rodata*)
    . = ALIGN(4);
  } >FLASH

  .ARM.extab (READONLY) :
  {
    . = ALIGN(4);
    *(.ARM.extab* .gnu.linkonce.armextab.*)
    . = ALIGN(4);
  } >FLASH

  .ARM (READONLY) :
  {
    . = ALIGN(4);
    __exidx_start = .;
    *(.ARM.exidx*)
    __exidx_end = .;
    . = ALIGN(4);
  } >FLASH

  _sidata = LOADADDR(.data);

  .data :
  {
    . = ALIGN(4);
    _sdata = .;
    *(.data)
    *(.data*)
    *(.RamFunc)
    *(.RamFunc*)
    . = ALIGN(4);
    _edata = .;
  } >RAM AT> FLASH

  . = ALIGN(4);
  .bss :
  {
    _sbss = .;
    __bss_start__ = _sbss;
    *(.bss)
    *(.bss*)
    *(COMMON)
    . = ALIGN(4);
    _ebss = .;
    __bss_end__ = _ebss;
  } >RAM

  __guard_body_end = LOADADDR(.data) + SIZEOF(.data);
  __guard_trailer_start = ORIGIN(STAMP);
  ASSERT(__guard_body_end <= __guard_trailer_start, "F072 body overlaps the guard trailer")

  ._user_heap_stack :
  {
    . = ALIGN(8);
    PROVIDE(end = .);
    PROVIDE(_end = .);
    . = . + _Min_Heap_Size;
    . = . + _Min_Stack_Size;
    . = ALIGN(8);
  } >RAM

  /DISCARD/ :
  {
    libc.a(*)
    libm.a(*)
    libgcc.a(*)
  }

  .ARM.attributes 0 : { *(.ARM.attributes) }
}
