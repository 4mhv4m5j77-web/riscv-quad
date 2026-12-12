// uart.h - UART output.
#ifndef FW_UART_H
#define FW_UART_H

void uart_putc(char c);
void uart_puts(const char *s);
void uart_puthex32(unsigned int v);
// Knows only %s, %d, %c, %% and %x (always 8 digits); no widths or other modifiers.
void uart_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif
