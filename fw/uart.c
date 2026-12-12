// uart.c - UART output. There are no interrupts: it waits until the UART has room.
#include <stdarg.h>
#include "uart.h"

#define UART_BASE 0xF0000000u
#define UART_TX   (*(volatile unsigned int *)(UART_BASE + 0x0))
#define UART_STAT (*(volatile unsigned int *)(UART_BASE + 0x4))
#define STAT_TX_FULL  (1u << 0)  /* transmit FIFO full */
#define STAT_RX_EMPTY (1u << 1)  /* nothing received */

void uart_putc(char c)
{
    while (UART_STAT & STAT_TX_FULL)
        ;
    UART_TX = (unsigned int)(unsigned char)c;
}

void uart_puts(const char *s)
{
    while (*s)
        uart_putc(*s++);
}

void uart_puthex32(unsigned int v)
{
    static const char digits[] = "0123456789abcdef";
    for (int i = 28; i >= 0; i -= 4)
        uart_putc(digits[(v >> i) & 0xF]);
}

static void put_dec(unsigned int v)
{
    char buf[10];
    int n = 0;
    if (v == 0) {
        uart_putc('0');
        return;
    }
    while (v) {
        buf[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n)
        uart_putc(buf[--n]);
}

void uart_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            uart_putc(*fmt);
            continue;
        }
        fmt++;
        switch (*fmt) {
        case 's': {
            const char *s = va_arg(ap, const char *);
            uart_puts(s ? s : "(null)");
            break;
        }
        case 'x':
            uart_puthex32(va_arg(ap, unsigned int));
            break;
        case 'd': {
            int d = va_arg(ap, int);
            if (d < 0) {
                uart_putc('-');
                put_dec(-(unsigned int)d);  /* unsigned, so INT_MIN works */
            } else {
                put_dec((unsigned int)d);
            }
            break;
        }
        case 'c':
            uart_putc((char)va_arg(ap, int));
            break;
        case '%':
            uart_putc('%');
            break;
        case '\0':              /* a lone % at the end */
            va_end(ap);
            return;
        default:                /* not one of ours: print it as it is */
            uart_putc('%');
            uart_putc(*fmt);
            break;
        }
    }
    va_end(ap);
}
