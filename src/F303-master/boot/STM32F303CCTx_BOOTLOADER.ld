/* Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com> */
/* Linker script for URTC bootloader - STM32F303CCT6
 * Flash region: 0x08000000, 28KB of code. The last 4KB of the 32KB slot in
 * front of MAIN_APP_ADDR=0x08008000 / BACKUP_APP_ADDR=0x08024000 (see
 * bootloader_common.h) hold the boot metadata: the page at METADATA_ADDR=0x08007800
 * and the second page of the alternating pair (URTC_BL_META_AB) at
 * URTC_MASTER_METADATA_B_ADDR=0x08007000, so the code must stop before them.
 * RAM: 40KB main SRAM at 0x20000000 (the STM32F303CC's other 8KB, CCM
 * RAM, lives at the unrelated 0x10000000 alias and isn't used here).
 */

MEMORY
{
  FLASH (rx)      : ORIGIN = 0x08000000, LENGTH = 28K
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

  /* The trust table: the public keys that may sign an application, at a fixed offset (0x200) of the binary so that a tool reads it without disassembling
   * anything (tools/image_trust.py check). It follows the vector table, which ends well below this offset; the linker stops if it ever does not. */
  .trust_keys :
  {
    . = ORIGIN(FLASH) + 0x200;
    KEEP(*(.trust_keys))
  } >FLASH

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
    KEEP(*(.urtc_layout)) /* the marker of the two-page metadata (URTC_BL_META_AB): the release build looks for it in the image */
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
