/* link_sim.ld - for programs run straight from reset in simulation.
 *
 * Like link.ld, but a program's large data (.mnist_data) and the data its cores share
 * (.ddr_shared) go to DDR3. The simulator copies them there from the ELF file.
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

    _end = .;       /* before the DDR3 sections, so that it is an address in boot RAM */

    .mnist_data :
    {
        . = ALIGN(4);
        *(.mnist_data)
    } > DDR3

    /* Loaded with the rest of the image, so it starts as zeros. Aligned to 64 bytes, which is
     * one cache line in each of the four D-cache banks. */
    .ddr_shared :
    {
        . = ALIGN(64);
        *(.ddr_shared)
    } > DDR3
}

PROVIDE(_stack_top = ORIGIN(BOOTRAM) + LENGTH(BOOTRAM));
__stack_bottom = _stack_top - __num_harts * __hart_stack_size;
ASSERT(_end <= __stack_bottom, "boot RAM overflow: image + .bss run into the per-hart stacks")
