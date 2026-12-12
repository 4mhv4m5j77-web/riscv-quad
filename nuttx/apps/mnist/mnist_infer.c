/****************************************************************************
 * nuttx/apps/mnist/mnist_infer.c
 *
 * SPDX-License-Identifier: MIT
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "mnist_infer.h"

/****************************************************************************
 * Private Functions
 ****************************************************************************/

/****************************************************************************
 * Name: mnist_infer
 *
 * Description:
 *   The network.  The hidden units are computed eight at a time, with their
 *   eight sums in registers, so the weights w1 are stored in that order:
 *   w1[block][pixel][unit within the block].
 *
 ****************************************************************************/

static inline unsigned int mnist_infer(const struct mnist_model_s *model,
                                       const uint8_t *image,
                                       int32_t *output, bool skip_zero)
{
  int32_t hidden[MNIST_HID];
  const int8_t *w = model->w1;
  unsigned int best = 0;
  unsigned int i;
  unsigned int j;

  for (j = 0; j < MNIST_HID; j += 8)
    {
      int32_t sum0 = 0;
      int32_t sum1 = 0;
      int32_t sum2 = 0;
      int32_t sum3 = 0;
      int32_t sum4 = 0;
      int32_t sum5 = 0;
      int32_t sum6 = 0;
      int32_t sum7 = 0;

      for (i = 0; i < MNIST_IN; i++, w += 8)
        {
          int32_t pixel = image[i];

          if (skip_zero && pixel == 0)
            {
              continue;
            }

          sum0 += w[0] * pixel;
          sum1 += w[1] * pixel;
          sum2 += w[2] * pixel;
          sum3 += w[3] * pixel;
          sum4 += w[4] * pixel;
          sum5 += w[5] * pixel;
          sum6 += w[6] * pixel;
          sum7 += w[7] * pixel;
        }

      hidden[j]     = sum0;
      hidden[j + 1] = sum1;
      hidden[j + 2] = sum2;
      hidden[j + 3] = sum3;
      hidden[j + 4] = sum4;
      hidden[j + 5] = sum5;
      hidden[j + 6] = sum6;
      hidden[j + 7] = sum7;
    }

  for (i = 0; i < MNIST_OUT; i++)
    {
      output[i] = model->bias2[i];
    }

  for (j = 0; j < MNIST_HID; j++)
    {
      const int8_t *w2 = &model->w2[j * MNIST_OUT];
      int32_t unit = hidden[j] + model->bias1[j];
      uint64_t scaled;

      /* Negative sums become zero, the others are scaled to 0..255.  A unit
       * that is zero adds nothing to any output.
       */

      if (unit <= 0)
        {
          continue;
        }

      scaled = (uint64_t)unit * model->scale + (1ull << (model->shift - 1));
      scaled >>= model->shift;
      unit = scaled > 255 ? 255 : scaled;

      for (i = 0; i < MNIST_OUT; i++)
        {
          output[i] += unit * w2[i];
        }
    }

  for (i = 1; i < MNIST_OUT; i++)
    {
      if (output[i] > output[best])
        {
          best = i;
        }
    }

  return best;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: mnist_dense
 ****************************************************************************/

unsigned int mnist_dense(const struct mnist_model_s *model,
                         const uint8_t *image, int32_t *output)
{
  return mnist_infer(model, image, output, false);
}

/****************************************************************************
 * Name: mnist_sparse
 ****************************************************************************/

unsigned int mnist_sparse(const struct mnist_model_s *model,
                          const uint8_t *image, int32_t *output)
{
  return mnist_infer(model, image, output, true);
}
