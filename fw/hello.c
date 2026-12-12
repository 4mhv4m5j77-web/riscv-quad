// hello.c - each of the four cores says hello.
//
// The cores share one serial port, so they take turns: a core may print only while it holds the lock.
#include "bthread.h"
#include "uart.h"

#define SIM_EXIT (*(volatile unsigned int *)0xF0000108u)  // writing here ends a simulation; harmless on the board

static volatile unsigned int lock;

static void hello(int core)
{
    while (__sync_lock_test_and_set(&lock, 1))  // an atomic swap: amoswap.w
        ;
    uart_puts("hello from core ");
    uart_putc((char)('0' + core));
    uart_putc('\n');
    __sync_lock_release(&lock);
}

int main(void)
{
    bthread_run(hello);  // run hello() on all four cores and wait for them
    uart_puts("all four cores are done\n");
    SIM_EXIT = 0;
    for (;;)
        ;
}
