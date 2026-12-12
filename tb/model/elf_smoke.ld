/* Place model test code and signatures in separate DDR pages. */
ENTRY(_start)
MEMORY { DDR (rwx) : ORIGIN = 0x40000000, LENGTH = 256M }
SECTIONS {
  .text 0x40000000 : { *(.text*) } > DDR
  .signature 0x40001000 : { *(.signature*) } > DDR
}
