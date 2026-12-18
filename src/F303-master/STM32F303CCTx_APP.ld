/* Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com> */
/* Linker script for URTC main application - STM32F303CCT6
 * Flash region: 0x08008000, 112KB (main application slot, right after
 * the 32KB bootloader - see bootloader_common.h's own MAIN_APP_ADDR=
 * 0x08008000 and BACKUP_APP_ADDR=0x08024000, and APP_MAX_SIZE in
 * URTC Flasher's own flasher_config.py (github.com/JuanenRac/URTC-FLASHER),
 * all of which assume exactly this layout).
 * RAM: 40KB main SRAM at 0x20000000 (the STM32F303CC's other 8KB, CCM
 * RAM, lives at the unrelated 0x10000000 alias and isn't used here).
 */

MEMORY
{
  FLASH (rx)      : ORIGIN = 0x08008000, LENGTH = 112K
  RAM (xrw)       : ORIGIN = 0x20000000, LENGTH = 40K
}

_estack = ORIGIN(RAM) + LENGTH(RAM);
_Min_Heap_Size = 0x200;
_Min_Stack_Size = 0x400;

ENTRY(Reset_Handler)

SECTIONS
{
  .isr_vector :
  {
    . = ALIGN(4);
    KEEP(*(.isr_vector))
    . = ALIGN(4);
  } >FLASH

  /* The header of the image (docs/IMAGE_HEADER.md of URTC-COMMON): 32 bytes at the fixed offset 0x200 of the image, after the vector table. The firmware emits the
   * slot (the image slot source file); tools/seal_image.py fills in its length and CRC-32 after the link. Nothing else moves: the vector table is still at the start
   * of the image and the image is no longer than before (the gap up to 0x200 is zeros in the .bin). */
  .urtc_image_header ORIGIN(FLASH) + 0x200 :
  {
    KEEP(*(.urtc_image_header))
  } >FLASH
  ASSERT(SIZEOF(.isr_vector) <= 0x200, "the vector table does not end before the image header at offset 0x200")
  ASSERT(SIZEOF(.urtc_image_header) == 32, "the image header slot is missing or is not 32 bytes")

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

  .ARM.extab : { *(.ARM.extab* .gnu.linkonce.armextab.*) } >FLASH
  .ARM : { __exidx_start = .; *(.ARM.exidx*) __exidx_end = .; } >FLASH

  .preinit_array :
  {
    PROVIDE_HIDDEN (__preinit_array_start = .);
    KEEP (*(.preinit_array*))
    PROVIDE_HIDDEN (__preinit_array_end = .);
  } >FLASH
  .init_array :
  {
    PROVIDE_HIDDEN (__init_array_start = .);
    KEEP (*(SORT(.init_array.*)))
    KEEP (*(.init_array*))
    PROVIDE_HIDDEN (__init_array_end = .);
  } >FLASH
  .fini_array :
  {
    PROVIDE_HIDDEN (__fini_array_start = .);
    KEEP (*(SORT(.fini_array.*)))
    KEEP (*(.fini_array*))
    PROVIDE_HIDDEN (__fini_array_end = .);
  } >FLASH

  _sidata = LOADADDR(.data);

  .data :
  {
    . = ALIGN(4);
    _sdata = .;
    *(.data)
    *(.data*)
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

  /* Crash capture (URTC_CRASH_DUMP=1): the one variable placed here is not cleared at start-up, so the registers a HardFault leaves can be read after the
   * reset that follows it. With the switch off nothing is placed here, the section is empty and the layout is the one it always was. */
  .noinit (NOLOAD) :
  {
    . = ALIGN(4);
    *(.noinit)
    *(.noinit*)
    . = ALIGN(4);
  } >RAM

  ._user_heap_stack :
  {
    . = ALIGN(8);
    PROVIDE ( end = . );
    PROVIDE ( _end = . );
    . = . + _Min_Heap_Size;
    . = . + _Min_Stack_Size;
    . = ALIGN(8);
  } >RAM

  /DISCARD/ :
  {
    libc.a ( * )
    libm.a ( * )
    libgcc.a ( * )
  }

  .ARM.attributes 0 : { *(.ARM.attributes) }
}
