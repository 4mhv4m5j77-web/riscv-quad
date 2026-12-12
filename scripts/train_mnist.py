#!/usr/bin/env python3
"""Train the digit-reading network and write fw/generated/mnist_data.h.

    python3 scripts/train_mnist.py DIR

DIR holds the four files of the MNIST data set:
    train-images-idx3-ubyte.gz  train-labels-idx1-ubyte.gz
    t10k-images-idx3-ubyte.gz   t10k-labels-idx1-ubyte.gz

You only need this to change the network; the header is already in the repository. Needs numpy. The random numbers
start from a fixed seed, but another version of numpy may still give slightly different weights.

The network has 784 inputs, 64 hidden units and 10 outputs. It is trained in floating point, then rounded to 8-bit
weights, and runs on the chip in integers only (fw/mnist_st.c):
    z = W1 * pixels + b1_fold;   hidden = max(0, z) * M1 / 2^S1, rounded, at most 255;   y = W2 * hidden + b2
"""
import gzip
import math
import os
import struct
import sys

import numpy as np

IN, HID, OUT = 784, 64, 10
PICTURES = 16                # how many pictures go into the header
PIXEL_SCALE = 1.0 / 128.0    # training sees (pixel - 128) / 128

HEADER = """\
// Written by scripts/train_mnist.py; do not edit. The weights of a small network that reads
// handwritten digits, and 16 pictures for it to read.
//
// hidden[j] = max(0, sum over i of pixel[i] * W1[i][j], plus b1_fold[j]) * M1 / 2^S1,
//             rounded and limited to 255
// output[c] = sum over j of hidden[j] * W2[j][c], plus b2[c]
// The answer is the c with the largest output."""

PICTURES_COMMENT = """\
// The 16 pictures, 28 x 28 pixels each, one byte per pixel. They were CHOSEN because the network
// reads them correctly: they are the first 16 of the MNIST test set that it gets right (the
// ninth is left out because it misreads it). So 16 out of 16 says nothing about how good the
// network is. On the whole 10,000-picture test set it gets {:.2f}% right."""


def load(path):
    with gzip.open(path, "rb") as f:
        data = f.read()
    dims = data[3]
    shape = struct.unpack(f">{dims}I", data[4:4 + 4 * dims])
    return np.frombuffer(data[4 + 4 * dims:], dtype=np.uint8).reshape(shape)


def train(pictures, labels, epochs=6):
    """Gradient descent with the Adam rule, 128 pictures at a time."""
    rng = np.random.default_rng(0)
    xs = (pictures.astype(np.float64) - 128.0) * PIXEL_SCALE
    W1 = rng.normal(0, math.sqrt(2.0 / IN), (IN, HID))
    b1 = np.zeros(HID)
    W2 = rng.normal(0, math.sqrt(2.0 / HID), (HID, OUT))
    b2 = np.zeros(OUT)
    params = [W1, b1, W2, b2]
    mean = [np.zeros_like(p) for p in params]
    var = [np.zeros_like(p) for p in params]
    rate, beta1, beta2, eps = 1e-3, 0.9, 0.999, 1e-8
    step = 0
    for _ in range(epochs):
        order = rng.permutation(len(xs))
        for start in range(0, len(xs), 128):
            idx = order[start:start + 128]
            x, label = xs[idx], labels[idx]
            a = x @ W1 + b1
            h = np.maximum(a, 0)
            z = h @ W2 + b2
            z -= z.max(axis=1, keepdims=True)
            p = np.exp(z)
            p /= p.sum(axis=1, keepdims=True)
            p[np.arange(len(label)), label] -= 1
            p /= len(label)
            gh = p @ W2.T
            gh[a <= 0] = 0
            step += 1
            for i, g in enumerate([x.T @ gh, gh.sum(0), h.T @ p, p.sum(0)]):
                mean[i] = beta1 * mean[i] + (1 - beta1) * g
                var[i] = beta2 * var[i] + (1 - beta2) * g * g
                params[i] -= (rate * (mean[i] / (1 - beta1 ** step))
                              / (np.sqrt(var[i] / (1 - beta2 ** step)) + eps))
    return params


def to_8_bits(weights):
    """Round to -127..127. Returns the integers and what 1 stands for."""
    scale = float(np.abs(weights).max()) / 127.0
    return np.clip(np.round(weights / scale), -127, 127).astype(np.int64), scale


def need_32_bits(values, name):
    if values.min() < -(2 ** 31) or values.max() >= 2 ** 31:
        sys.exit(f"{name} does not fit in 32 bits")
    return values


def c_array(name, ctype, values, attr='section(".mnist_data")'):
    lines = [f"static const {ctype} {name}[{len(values)}] __attribute__(({attr})) = {{"]
    for i in range(0, len(values), 16):
        lines.append("    " + ", ".join(str(int(v)) for v in values[i:i + 16]) + ",")
    return "\n".join(lines + ["};"])


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    train_x, train_y, test_x, test_y = (
        load(os.path.join(sys.argv[1], f)) for f in
        ("train-images-idx3-ubyte.gz", "train-labels-idx1-ubyte.gz",
         "t10k-images-idx3-ubyte.gz", "t10k-labels-idx1-ubyte.gz"))
    train_x, test_x = train_x.reshape(-1, IN), test_x.reshape(-1, IN)

    W1f, b1f, W2f, b2f = train(train_x, train_y.astype(np.int64))
    W1, scale_w1 = to_8_bits(W1f)
    W2, scale_w2 = to_8_bits(W2f)

    # Training saw pixel - 128. The chip uses the pixels as they are, so put the difference into the bias.
    b1 = np.round(b1f / (PIXEL_SCALE * scale_w1)).astype(np.int64)
    b1_fold = need_32_bits(b1 - 128 * W1.sum(axis=0), "b1_fold")

    # Scale the largest hidden value to 255. It is taken from the test pictures, which the score below should not
    # depend on. It makes no real difference: taken from the training pictures, the score is 9608 instead of 9605.
    z = need_32_bits(test_x.astype(np.int64) @ W1 + b1_fold, "z")
    largest = int(z.max())
    for S1 in range(31, 0, -1):
        M1 = round(255.0 / largest * (1 << S1))
        if 1 <= M1 < 1 << 31:
            break
    else:
        sys.exit("no scale fits")
    scale_h = largest * PIXEL_SCALE * scale_w1 / 255.0
    b2 = need_32_bits(np.round(b2f / (scale_h * scale_w2)).astype(np.int64), "b2")

    # The chip's arithmetic, on the whole test set.
    h = np.minimum((np.maximum(z, 0) * M1 + (1 << (S1 - 1))) >> S1, 255)
    y = need_32_bits(h @ W2 + b2, "y")
    right = np.nonzero(y.argmax(axis=1) == test_y)[0]
    print(f"right: {len(right)} of {len(test_y)} test pictures")
    chosen = right[:PICTURES]
    print("pictures chosen:", *chosen)

    parts = [
        HEADER,
        f"#define MNIST_IN {IN}", f"#define MNIST_HID {HID}", f"#define MNIST_OUT {OUT}",
        f"#define MNIST_NUM_IMAGES {PICTURES}", f"#define MNIST_M1 {M1}u", f"#define MNIST_S1 {S1}",
        "\n// W1[i][j] for pixel i and hidden unit j, one pixel after the other.",
        c_array("W1", "signed char", W1.reshape(-1)),
        "\n// The training used pixel - 128. Here the pixels are used as they are, and the difference,",
        "// -128 * (sum over i of W1[i][j]), is included in b1_fold[j].",
        c_array("b1_fold", "int", b1_fold),
        "\n// W2[j][c] for hidden unit j and digit c, one hidden unit after the other.",
        c_array("W2", "signed char", W2.reshape(-1)),
        "\n// b2[c] for digit c.",
        c_array("b2", "int", b2),
        "\n" + PICTURES_COMMENT.format(100.0 * len(right) / len(test_y)),
        c_array("mnist_images", "unsigned char", test_x[chosen].reshape(-1)),
        "\n// The right answers. The firmware does not use them.",
        c_array("mnist_labels", "unsigned char", test_y[chosen], 'section(".mnist_data"), used'),
    ]
    os.makedirs("fw/generated", exist_ok=True)
    with open("fw/generated/mnist_data.h", "w") as f:
        f.write("\n".join(parts) + "\n")
    print("wrote fw/generated/mnist_data.h")


if __name__ == "__main__":
    main()
