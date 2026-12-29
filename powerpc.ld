/*
 * powerpc.library as six hunks, in the order libinit.c expects: it follows the
 * segment list from the 68k code to setupppc, kernel and functions, and copies
 * these three to the card. A section keeps a hunk of its own by its name.
 */
OUTPUT_FORMAT("amiga")
OUTPUT_ARCH(powerpc)
SECTIONS
{
  . = 0x0;
  .text :
  {
    *(.text)
    *(.text.*)
    *(.rodata*)
    . = ALIGN(4);
  }
  setupppc :
  {
    *(setupppc)
    . = ALIGN(4);
  }
  kernel :
  {
    *(kernel)
    . = ALIGN(4);
  }
  functions :
  {
    *(functions)
    . = ALIGN(4);
  }
  .data :
  {
    *(.data)
    *(.data.*)
    . = ALIGN(4);
  }
  .bss :
  {
    *(.bss)
    *(.bss.*)
    *(COMMON)
    . = ALIGN(4);
  }
  /DISCARD/ :
  {
    *(.comment)
    *(.gnu.attributes)
    *(.note*)
  }
}
