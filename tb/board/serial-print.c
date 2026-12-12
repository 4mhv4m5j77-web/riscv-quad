// Give the reset test a quiet interval between two bursts of serial output.
#include "cycles.h"
#include "uart.h"

int main(void)
{
    uart_puts("running\n");
    unsigned start = rdcycle();
    while (rdcycle() - start < 300000) {}
    for (int i = 0; i < 80; ++i)
        uart_puts("0123456789abcdef");
    uart_puts("\ndone\n");
    return 0;
}
