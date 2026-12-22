/* SPDX-License-Identifier: Apache-2.0
 *
 * DP32G030 in the UV-K5 V1: 16 KB RAM, 60 KB flash below the boot loader. The upper 16 bytes of the
 * RAM stay free, as in the original firmware.
 */
ENTRY(Reset_Handler)

_estack = ORIGIN(RAM) + LENGTH(RAM);
/* What the stack gets at least; there is no heap. */
_min_stack = 0x500;

MEMORY
{
  FLASH (rx) : ORIGIN = 0x00000000, LENGTH = 60K
  RAM (xrw)  : ORIGIN = 0x20000000, LENGTH = 16K - 16
}

SECTIONS
{
  .text :
  {
    KEEP(*(.isr_vector))
    *(.text .text*)
    *(.rodata .rodata*)
    . = ALIGN(4);
  } >FLASH

  .ARM.exidx : { *(.ARM.exidx* .ARM.extab*) } >FLASH

  _sidata = LOADADDR(.data);
  .data :
  {
    . = ALIGN(4);
    _sdata = .;
    *(.data .data*)
    . = ALIGN(4);
    _edata = .;
  } >RAM AT>FLASH

  .bss (NOLOAD) :
  {
    . = ALIGN(4);
    _sbss = .;
    *(.bss .bss* COMMON)
    . = ALIGN(4);
    _ebss = .;
  } >RAM

  .stack (NOLOAD) :
  {
    . = ALIGN(8);
    . = . + _min_stack;
  } >RAM
}
