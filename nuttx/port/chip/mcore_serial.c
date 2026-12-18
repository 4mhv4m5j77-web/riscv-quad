/****************************************************************************
 * nuttx/port/chip/mcore_serial.c
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * The lower half of NuttX's serial driver for this chip's one UART.  Echo,
 * line editing, Ctrl-C and poll() are in the upper half,
 * drivers/serial/serial.c.
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

#include <nuttx/arch.h>
#include <nuttx/fs/fs.h>
#include <nuttx/irq.h>
#include <nuttx/serial/serial.h>
#include <nuttx/serial/tioctl.h>
#include <nuttx/wqueue.h>

#include "chip.h"
#include "hardware/mcore_uart.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

/* The UART's speed is fixed when the FPGA image is built */

#if CONFIG_UART0_BAUD != 115200
#  error "The UART runs at 115200 baud and cannot be set to another rate"
#endif

/****************************************************************************
 * Private Types
 ****************************************************************************/

struct mcore_uart_s
{
  struct work_s work;  /* Takes the received bytes */
  uint32_t ie;         /* What is in the UART's IE register */
  bool rxon;           /* The upper half wants received bytes */
  bool ctrlc;          /* The byte taken last was a Ctrl-C */
};

/****************************************************************************
 * Private Function Prototypes
 ****************************************************************************/

static int  mcore_setup(struct uart_dev_s *dev);
static void mcore_shutdown(struct uart_dev_s *dev);
static int  mcore_attach(struct uart_dev_s *dev);
static void mcore_detach(struct uart_dev_s *dev);
static int  mcore_ioctl(struct file *filep, int cmd, unsigned long arg);
static uint8_t mcore_getbyte(struct uart_dev_s *dev);
static int  mcore_receive(struct uart_dev_s *dev, unsigned int *status);
static ssize_t mcore_recvbuf(struct uart_dev_s *dev, void *buf, size_t len);
static void mcore_rxint(struct uart_dev_s *dev, bool enable);
static bool mcore_rxavailable(struct uart_dev_s *dev);
static void mcore_send(struct uart_dev_s *dev, int ch);
static void mcore_txint(struct uart_dev_s *dev, bool enable);
static bool mcore_txready(struct uart_dev_s *dev);
static bool mcore_txempty(struct uart_dev_s *dev);

/****************************************************************************
 * Private Data
 ****************************************************************************/

static const struct uart_ops_s g_uart_ops =
{
  .setup       = mcore_setup,
  .shutdown    = mcore_shutdown,
  .attach      = mcore_attach,
  .detach      = mcore_detach,
  .ioctl       = mcore_ioctl,
  .receive     = mcore_receive,
  .recvbuf     = mcore_recvbuf,
  .rxint       = mcore_rxint,
  .rxavailable = mcore_rxavailable,
  .send        = mcore_send,
  .txint       = mcore_txint,
  .txready     = mcore_txready,
  .txempty     = mcore_txempty,
};

static char g_uart0rxbuffer[CONFIG_UART0_RXBUFSIZE];
static char g_uart0txbuffer[CONFIG_UART0_TXBUFSIZE];

static struct mcore_uart_s g_uart0priv;

static struct uart_dev_s g_uart0port =
{
  .isconsole = true,
  .recv      =
    {
      .size   = CONFIG_UART0_RXBUFSIZE,
      .buffer = g_uart0rxbuffer,
    },
  .xmit      =
    {
      .size   = CONFIG_UART0_TXBUFSIZE,
      .buffer = g_uart0txbuffer,
    },
  .ops       = &g_uart_ops,
  .priv      = &g_uart0priv,
};

/****************************************************************************
 * Private Functions
 ****************************************************************************/

/****************************************************************************
 * Name: mcore_setint
 *
 * Description:
 *   Turn some of the UART's interrupts on or off.  Any core may do this, so
 *   it takes the lock that they share.
 *
 ****************************************************************************/

static void mcore_setint(struct uart_dev_s *dev, uint32_t bits, bool enable)
{
  struct mcore_uart_s *priv = dev->priv;
  irqstate_t flags = enter_critical_section();

  if (enable)
    {
      priv->ie |= bits;
    }
  else
    {
      priv->ie &= ~bits;
    }

  putreg32(priv->ie, MCORE_UART0_IE);
  leave_critical_section(flags);
}

/****************************************************************************
 * Name: mcore_rxwork
 *
 * Description:
 *   Take the received bytes, in NuttX's high-priority worker thread.  Not in
 *   the interrupt, because one of them may be a Ctrl-C: to stop a program
 *   that is running on another core, NuttX waits for that core, and waiting
 *   is not possible there.
 *
 ****************************************************************************/

static void mcore_rxwork(void *arg)
{
  struct uart_dev_s *dev = arg;
  struct mcore_uart_s *priv = dev->priv;
  irqstate_t flags = enter_critical_section();

  priv->ctrlc = false;
  uart_recvchars(dev);

  mcore_setint(dev, UART_INT_RX, priv->rxon);
  leave_critical_section(flags);
}

/****************************************************************************
 * Name: mcore_interrupt
 *
 * Description:
 *   The UART's interrupt, on core 0.  It lasts as long as a byte is waiting
 *   or, while there is something to send, the transmit FIFO is empty.
 *
 ****************************************************************************/

static int mcore_interrupt(int irq, void *context, void *arg)
{
  struct uart_dev_s *dev = arg;
  struct mcore_uart_s *priv = dev->priv;
  irqstate_t flags = enter_critical_section();
  uint32_t pending = getreg32(MCORE_UART0_IP) & priv->ie;

  if ((pending & UART_INT_RX) != 0)
    {
      mcore_setint(dev, UART_INT_RX, false);
      work_queue(HPWORK, &priv->work, mcore_rxwork, dev, 0);
    }

  if ((pending & UART_INT_TX) != 0)
    {
      uart_xmitchars(dev);
    }

  leave_critical_section(flags);
  return OK;
}

/****************************************************************************
 * Name: mcore_setup and mcore_shutdown
 *
 * Description:
 *   The UART needs no set-up and cannot be turned off.
 *
 ****************************************************************************/

static int mcore_setup(struct uart_dev_s *dev)
{
  return OK;
}

static void mcore_shutdown(struct uart_dev_s *dev)
{
}

/****************************************************************************
 * Name: mcore_attach and mcore_detach
 *
 * Description:
 *   riscv_serialinit() attaches the interrupt, because that runs on core 0.
 *
 ****************************************************************************/

static int mcore_attach(struct uart_dev_s *dev)
{
  return OK;
}

static void mcore_detach(struct uart_dev_s *dev)
{
  mcore_setint(dev, UART_INT_RX | UART_INT_TX, false);
}

/****************************************************************************
 * Name: mcore_ioctl
 *
 * Description:
 *   -ENOTTY has the upper half handle the call.  It does that for all but
 *   one: a shell telling it which program Ctrl-C is to stop.  The upper half
 *   refuses that while there is one already, and so in a shell started from
 *   a shell, Ctrl-C would stop that shell and not the program in it.  Here
 *   the latest one counts.
 *
 ****************************************************************************/

static int mcore_ioctl(struct file *filep, int cmd, unsigned long arg)
{
  struct uart_dev_s *dev = filep->f_inode->i_private;

  if (cmd == TIOCSCTTY && (pid_t)arg >= 0)
    {
      dev->pid = (pid_t)arg;
      return OK;
    }

  return -ENOTTY;
}

/****************************************************************************
 * Name: mcore_getbyte
 *
 * Description:
 *   Take one byte.  The upper half looks for Ctrl-C in each piece that it is
 *   given and forgets one that it finds when it is given another piece.  So
 *   a Ctrl-C is the last byte it gets from one call of mcore_rxwork().
 *
 ****************************************************************************/

static uint8_t mcore_getbyte(struct uart_dev_s *dev)
{
  struct mcore_uart_s *priv = dev->priv;
  uint8_t ch = getreg32(MCORE_UART0_DATA) & 0xff;

  priv->ctrlc = ch == CONFIG_TTY_SIGINT_CHAR;
  return ch;
}

/****************************************************************************
 * Name: mcore_receive
 *
 * Description:
 *   Take one byte.  The UART reports no errors with it.
 *
 ****************************************************************************/

static int mcore_receive(struct uart_dev_s *dev, unsigned int *status)
{
  *status = 0;
  return mcore_getbyte(dev);
}

/****************************************************************************
 * Name: mcore_recvbuf
 *
 * Description:
 *   Take what is waiting, up to 'len' bytes.
 *
 ****************************************************************************/

static ssize_t mcore_recvbuf(struct uart_dev_s *dev, void *buf, size_t len)
{
  char *dest = buf;
  size_t n;

  for (n = 0; n < len && mcore_rxavailable(dev); n++)
    {
      dest[n] = mcore_getbyte(dev);
    }

  return n;
}

/****************************************************************************
 * Name: mcore_rxint
 ****************************************************************************/

static void mcore_rxint(struct uart_dev_s *dev, bool enable)
{
  struct mcore_uart_s *priv = dev->priv;

  priv->rxon = enable;
  mcore_setint(dev, UART_INT_RX, enable);
}

/****************************************************************************
 * Name: mcore_rxavailable
 *
 * Description:
 *   Is a byte waiting?  After a Ctrl-C, "no" until mcore_rxwork() is called
 *   again.
 *
 ****************************************************************************/

static bool mcore_rxavailable(struct uart_dev_s *dev)
{
  struct mcore_uart_s *priv = dev->priv;

  return !priv->ctrlc &&
         (getreg32(MCORE_UART0_STAT) & UART_STAT_RXEMPTY) == 0;
}

/****************************************************************************
 * Name: mcore_send
 ****************************************************************************/

static void mcore_send(struct uart_dev_s *dev, int ch)
{
  putreg32(ch & 0xff, MCORE_UART0_DATA);
}

/****************************************************************************
 * Name: mcore_txint
 ****************************************************************************/

static void mcore_txint(struct uart_dev_s *dev, bool enable)
{
  mcore_setint(dev, UART_INT_TX, enable);
}

/****************************************************************************
 * Name: mcore_txready
 ****************************************************************************/

static bool mcore_txready(struct uart_dev_s *dev)
{
  return (getreg32(MCORE_UART0_STAT) & UART_STAT_TXFULL) == 0;
}

/****************************************************************************
 * Name: mcore_txempty
 ****************************************************************************/

static bool mcore_txempty(struct uart_dev_s *dev)
{
  return (getreg32(MCORE_UART0_STAT) & UART_STAT_TXIDLE) != 0;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: riscv_earlyserialinit
 *
 * Description:
 *   The UART works from reset, so there is nothing to do.
 *
 ****************************************************************************/

void riscv_earlyserialinit(void)
{
}

/****************************************************************************
 * Name: riscv_serialinit
 *
 * Description:
 *   Register the UART with NuttX.  The interrupt reaches all four cores;
 *   this runs on core 0 only, and so only that takes it.
 *
 ****************************************************************************/

void riscv_serialinit(void)
{
  /* A chip built without the UART interrupt does not keep what is written
   * to IE, and nothing typed would ever arrive: stop here instead.
   */

  putreg32(UART_INT_RX, MCORE_UART0_IE);
  if (getreg32(MCORE_UART0_IE) != UART_INT_RX)
    {
      PANIC();
    }

  putreg32(0, MCORE_UART0_IE);

  irq_attach(RISCV_IRQ_MEXT, mcore_interrupt, &g_uart0port);
  up_enable_irq(RISCV_IRQ_MEXT);

  uart_register("/dev/console", &g_uart0port);
  uart_register("/dev/ttyS0", &g_uart0port);
}

/****************************************************************************
 * Name: up_putc
 *
 * Description:
 *   Write one byte to the UART and wait for room first: for messages before
 *   the driver runs and after a crash.
 *
 ****************************************************************************/

void up_putc(int ch)
{
  bool sent = false;

  while (!sent)
    {
      /* Nothing may come between the test and the write, or the hardware
       * could drop the byte.
       */

      irqstate_t flags = enter_critical_section();

      if ((getreg32(MCORE_UART0_STAT) & UART_STAT_TXFULL) == 0)
        {
          putreg32(ch & 0xff, MCORE_UART0_DATA);
          sent = true;
        }

      leave_critical_section(flags);
    }
}
