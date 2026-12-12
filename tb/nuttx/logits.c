#include <stdio.h>
#include "mnist_infer.h"
#include "mnist_data.h"

int main(void)
{
    struct mnist_model_s model = {g_mnist_w1, g_mnist_bias1, g_mnist_w2,
                                  g_mnist_bias2, MNIST_SCALE, MNIST_SHIFT};
    for (int sparse = 0; sparse <= 1; sparse++)
        for (int i = 0; i < MNIST_IMAGES; i++) {
            int32_t scores[MNIST_OUT];
            const uint8_t *pixels = &g_mnist_images[i * MNIST_IN];
            unsigned digit = (sparse ? mnist_sparse : mnist_dense)(&model, pixels, scores);
            printf("%u", digit);
            for (int j = 0; j < MNIST_OUT; j++) printf(" %d", (int)scores[j]);
            putchar('\n');
        }
}
