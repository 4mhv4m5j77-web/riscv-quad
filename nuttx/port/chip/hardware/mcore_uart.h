/****************************************************************************
 * nuttx/port/chip/hardware/mcore_uart.h
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 ****************************************************************************/

#ifndef __MCORE_CHIP_HARDWARE_MCORE_UART_H
#define __MCORE_CHIP_HARDWARE_MCORE_UART_H

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include "hardware/mcore_memorymap.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

/* Registers */

#define MCORE_UART0_DATA      (MCORE_UART0_BASE + 0x0000)
#define MCORE_UART0_STAT      (MCORE_UART0_BASE + 0x0004)
#define MCORE_UART0_IE        (MCORE_UART0_BASE + 0x0008)
#define MCORE_UART0_IP        (MCORE_UART0_BASE + 0x000c)

/* DATA: a write sends a byte, a read takes the oldest received byte.  The
 * hardware drops a write while TXFULL is set and returns zero for a read
 * while RXEMPTY is set, so look at STAT first.
 */

/* STAT: read only */

#define UART_STAT_TXFULL      (1 << 0)  /* 16-byte transmit FIFO is full */
#define UART_STAT_RXEMPTY     (1 << 1)  /* Receive FIFO is empty */
#define UART_STAT_TXIDLE      (1 << 2)  /* Everything has left the pin */
#define UART_STAT_RXOVF       (1 << 3)  /* A byte was lost; until reset */

/* IE: which of the two conditions interrupt.  IP: which hold now, read only */

#define UART_INT_RX           (1 << 0)  /* A received byte is waiting */
#define UART_INT_TX           (1 << 1)  /* The transmit FIFO is empty */

#endif /* __MCORE_CHIP_HARDWARE_MCORE_UART_H */
