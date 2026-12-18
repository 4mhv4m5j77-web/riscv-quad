/* link.ld - for programs that live entirely in boot RAM, such as the UART loader.
 *
 * Boot RAM is 16 KiB at address 0, filled when the FPGA is programmed. Its top 4 KiB holds the
 * stacks, 1 KiB per core: core 0 at 0x3c00-0x3fff, down to core 3 at 0x3000-0x33ff.
 */
OUTPUT_ARCH(riscv)
ENTRY(_start)

MEMORY
{
    BOOTRAM (rwx) : ORIGIN = 0x00000000, LENGTH = 16K
    DDR3    (rwx) : ORIGIN = 0x40000000, LENGTH = 256M
}

__num_harts       = 4;
__hart_stack_size = 1K;

SECTIONS
{
    .text :
    {
        KEEP(*(.init))
        *(.text*)
    } > BOOTRAM

    .rodata :
    {
        . = ALIGN(4);
        *(.rodata*)
        *(.srodata*)
    } > BOOTRAM

    .data :
    {
        . = ALIGN(4);
        *(.data*)
        *(.sdata*)
    } > BOOTRAM

    /* Where cores 1 to 3 go when core 0 starts them, and the loader's measure of the load time
     * (cycles from the accepted header to the verified program, 64 bits). */
    .boot_flags :
    {
        . = ALIGN(4);
        __boot_entry = .;
        LONG(0);
        __boot_loadcyc_lo = .;
        LONG(0);
        __boot_loadcyc_hi = .;
        LONG(0);
    } > BOOTRAM

    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        _bss_start = .;
        *(.bss*)
        *(.sbss*)
        *(COMMON)
        . = ALIGN(4);
        _bss_end = .;
    } > BOOTRAM

    _end = .;
}

PROVIDE(_stack_top = ORIGIN(BOOTRAM) + LENGTH(BOOTRAM));
__stack_bottom = _stack_top - __num_harts * __hart_stack_size;
ASSERT(_end <= __stack_bottom, "boot RAM overflow: image + .bss run into the per-hart stacks")
