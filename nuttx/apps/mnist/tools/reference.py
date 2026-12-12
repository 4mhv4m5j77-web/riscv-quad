"""Compute the two fully connected layers using the weights in the firmware header."""
import re
from pathlib import Path


def parse_header(path):
    text = re.sub(r"/\*.*?\*/|//[^\n]*", "", Path(path).read_text(), flags=re.S)
    defines = dict(re.findall(r"^#define MNIST_(\w+)\s+(\d+)u?\b", text, re.M))
    data = {key: int(defines[key]) for key in ("IN", "HID", "OUT", "M1", "S1")}
    data["N"] = int(defines["NUM_IMAGES"])
    if not (1 <= data["S1"] <= 31 and 1 <= data["M1"] < 2**31):
        raise ValueError("invalid first-layer scale or shift")

    inputs, hidden, outputs = data["IN"], data["HID"], data["OUT"]
    for key, count in (("W1", inputs * hidden), ("b1_fold", hidden), ("W2", hidden * outputs),
                       ("b2", outputs), ("images", inputs * data["N"]), ("labels", data["N"])):
        name = "mnist_" + key if key in ("images", "labels") else key
        match = re.search(r"\b" + name + r"\[[^;=]+?=\s*\{([^}]+)\}", text)
        if not match:
            raise ValueError(f"missing array {name}")
        data[key] = list(map(int, re.findall(r"-?\d+", match[1])))
        if len(data[key]) != count:
            raise ValueError(f"{name}: expected {count} values, got {len(data[key])}")
    return data


def layer(inputs, weights, biases):
    width = len(biases)
    return [bias + sum(x * w for x, w in zip(inputs, weights[j::width], strict=True))
            for j, bias in enumerate(biases)]


def infer(data):
    predictions, scores = [], []
    shift = data["S1"]
    for start in range(0, len(data["images"]), data["IN"]):
        pixels = data["images"][start:start + data["IN"]]
        sums = layer(pixels, data["W1"], data["b1_fold"])
        hidden = [min(255, (max(0, s) * data["M1"] + (1 << (shift - 1))) >> shift) for s in sums]
        row = layer(hidden, data["W2"], data["b2"])
        if any(not -2**31 <= score < 2**31 for score in row):
            raise ValueError("output exceeds int32")
        scores.append(row)
        predictions.append(row.index(max(row)))
    # make_data.py unpacks three values. The old transcript checksum is unused.
    return predictions, scores, None
