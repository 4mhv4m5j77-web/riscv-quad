/* Place the entry point above a lower read-only load segment. */
ENTRY(_entry)
PHDRS {
  lower PT_LOAD FLAGS(4);
  text PT_LOAD FLAGS(5);
  data PT_LOAD FLAGS(6);
}
MEMORY { DDR (rwx) : ORIGIN = 0x40000000, LENGTH = 256M }
SECTIONS {
  .lower 0x40000000 : { *(.lower*) } > DDR :lower
  .text 0x40001000 : { *(.text.entry*) *(.text*) } > DDR :text
  .signature 0x40002000 : { *(.signature*) } > DDR :data
}
