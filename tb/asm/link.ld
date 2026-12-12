/* Flat boot-RAM image for the core responder. */
OUTPUT_ARCH(riscv)
ENTRY(_start)

MEMORY
{
  BOOT (rwx) : ORIGIN = 0x00000000, LENGTH = 16K
}

PHDRS
{
  text PT_LOAD FLAGS(5);
  data PT_LOAD FLAGS(6);
}

SECTIONS
{
  . = 0x00000000;
  .text : { *(.text.start) *(.text*) } > BOOT :text
  . = ALIGN(16);
  .rodata : { *(.rodata*) } > BOOT :text
  . = ALIGN(16);
  .data : { *(.data*) } > BOOT :data
  . = ALIGN(16);
  .bss : { *(.bss*) *(COMMON) } > BOOT :data
  .boot_top 0x00003ffc : { KEEP(*(.boot_top)) } > BOOT :text
  /DISCARD/ : { *(.riscv.attributes) *(.comment) }
}
