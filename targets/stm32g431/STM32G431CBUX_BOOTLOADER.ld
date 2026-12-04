ENTRY(Reset_Handler)

_estack = ORIGIN(RAM) + LENGTH(RAM);

_Min_Heap_Size = 0x200;
_Min_Stack_Size = 0x600;

MEMORY
{
  RAM   (xrw) : ORIGIN = 0x20000000, LENGTH = 0x7F00
  FLASH (rx)  : ORIGIN = 0x08000000, LENGTH = 24K
}

SECTIONS
{
  .isr_vector :
  {
    . = ALIGN(4);
    KEEP(*(.isr_vector))
    . = ALIGN(4);
  } >FLASH

  /* Vector table, guard record, guard, reset code and NMI handler: everything
   * that has to work when only the first flash page has been written. See
   * boot_guard_stm32g431.c. */
  .guard :
  {
    . = ALIGN(4);
    KEEP(*(.guard_info))
    KEEP(*(.guard))
    KEEP(*(.guard.*))
    . = ALIGN(4);
    _guard_end = .;
  } >FLASH

  ASSERT(SIZEOF(.isr_vector) == 0x1D8, "guard record is expected right behind the vector table")
  ASSERT(_guard_end <= ORIGIN(FLASH) + 0x800, "boot guard does not fit into the first flash page")

  .board_record ALIGN(8) : { KEEP(*(.board_record)) } > FLASH
  ASSERT(ADDR(.board_record) + SIZEOF(.board_record) <= ORIGIN(FLASH) + 0x800, "board record outside guard page")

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
