OUTPUT_ARCH(riscv)
ENTRY(_start)

/* Put boot RAM and DDR in separate ELF segments to avoid a 1 GiB gap in the file. */
MEMORY
{
  BOOT (rwx) : ORIGIN = 0x00000000, LENGTH = 16K
  DDR  (rwx) : ORIGIN = 0x40000000, LENGTH = 256K
}

PHDRS
{
  boot_text PT_LOAD FLAGS(5);
  boot_data PT_LOAD FLAGS(6);
  ddr_text  PT_LOAD FLAGS(5);
  ddr_data  PT_LOAD FLAGS(6);
}

SECTIONS
{
  . = ORIGIN(BOOT);
  .boot.text : { *(.text.start) *(.boot.text*) *(.boot.trap*) } > BOOT :boot_text
  . = ALIGN(16);
  .boot.rodata : { *(.boot.rodata*) } > BOOT :boot_text
  . = ALIGN(16);
  .boot.data : { *(.boot.data*) *(.boot.bss*) } > BOOT :boot_data

  . = ORIGIN(DDR);
  .text : { *(.text.ddr*) *(.text*) } > DDR :ddr_text
  . = ALIGN(16);
  .rodata : { *(.rodata.ddr*) *(.rodata*) } > DDR :ddr_text
  . = ALIGN(16);
  .data : { *(.data.ddr*) *(.data*) } > DDR :ddr_data
  . = ALIGN(16);
  .bss (NOLOAD) : { *(.bss.ddr*) *(.bss*) *(COMMON) } > DDR :ddr_data

  /DISCARD/ : { *(.riscv.attributes) *(.comment) }
}
