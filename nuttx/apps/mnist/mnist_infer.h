/****************************************************************************
 * nuttx/apps/mnist/mnist_infer.h
 *
 * SPDX-License-Identifier: MIT
 *
 ****************************************************************************/

#ifndef __MNIST_MNIST_INFER_H
#define __MNIST_MNIST_INFER_H

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <stdint.h>

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#define MNIST_IN   784  /* 28 x 28 pixels */
#define MNIST_HID  64   /* Hidden units */
#define MNIST_OUT  10   /* Digits */

/****************************************************************************
 * Public Types
 ****************************************************************************/

/* A trained network: 784 inputs, 64 hidden units, 10 outputs, 8-bit weights.
 * The arithmetic is that of fw/mnist_st.c.
 */

struct mnist_model_s
{
  const int8_t *w1;       /* Input to hidden, see mnist_infer.c */
  const int32_t *bias1;
  const int8_t *w2;       /* Hidden to output: w2[unit * MNIST_OUT + digit] */
  const int32_t *bias2;
  uint32_t scale;         /* Hidden sums are multiplied by scale ... */
  unsigned int shift;     /* ... and shifted right by this, rounded */
};

/****************************************************************************
 * Public Function Prototypes
 ****************************************************************************/

/* Classify one image.  Fills in the ten output values and returns the digit
 * with the largest.  The two functions give the same answer; mnist_sparse()
 * skips pixels that are zero, which most are.
 */

unsigned int mnist_dense(const struct mnist_model_s *model,
                         const uint8_t *image, int32_t *output);
unsigned int mnist_sparse(const struct mnist_model_s *model,
                          const uint8_t *image, int32_t *output);

#endif /* __MNIST_MNIST_INFER_H */
