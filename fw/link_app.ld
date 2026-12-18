/* link_app.ld - for four-core programs sent through the UART loader.
 *
 * One image in DDR3, loaded and started at 0x40000000 (_astart in crt0_app.S).
 */
OUTPUT_ARCH(riscv)
ENTRY(_astart)

MEMORY
{
    DDRAPP (rwx) : ORIGIN = 0x40000000, LENGTH = 4M
}

__app_stack_top       = 0x00004000; /* top of boot RAM; the loader is done with it */
__app_hart_stack_size = 1K;         /* per core */

SECTIONS
{
    .text :
    {
        _app_text_start = .;
        *(.init)
        *(.text*)
        . = ALIGN(4);
        _app_text_end = .;
    } > DDRAPP

    .rodata : { . = ALIGN(4); *(.rodata*) *(.srodata*) } > DDRAPP
    .data   : { . = ALIGN(4); *(.data*) *(.sdata*) } > DDRAPP

    /* Where cores 1 to 3 go when bthread_run starts them. */
    .app_boot_flags :
    {
        . = ALIGN(4);
        __boot_entry = .;
        LONG(0);
    } > DDRAPP

    .mnist_data : { . = ALIGN(4); *(.mnist_data) } > DDRAPP

    /* shared by the cores; in the image, so it starts as zeros */
    .ddr_shared :
    {
        . = ALIGN(4);
        _app_ddr_shared_start = .;
        *(.ddr_shared)
        . = ALIGN(4);
        _app_ddr_shared_end = .;
    } > DDRAPP

    _app_load_end = .;              /* end of the image that is sent */

    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        _app_bss_start = .;
        *(.bss*)
        *(.sbss*)
        *(COMMON)
        . = ALIGN(4);
        _app_bss_end = .;
    } > DDRAPP
}

ASSERT(__boot_entry >= ORIGIN(DDRAPP) && __boot_entry < _app_load_end,
       "the boot entry word is outside the loaded image")
ASSERT(_app_ddr_shared_end <= _app_load_end, "the shared data is outside the loaded image")
