#!/usr/bin/env python3
"""Writes the ModelHost golden-input fixture (F-03): a tiny Core ML neural network, y = relu(W x + b), 4 inputs and
3 outputs, plus its golden inputs and outputs.

No third-party packages: the .mlmodel protobuf (Core ML's public Model.proto: Model, ModelDescription,
FeatureDescription, ArrayFeatureType, NeuralNetwork, InnerProductLayerParams, ActivationParams) is encoded by hand, so
the fixture can be rebuilt without coremltools. Real models come from coremltools in this folder (see README.md).

Usage: python3 tools/ml/make_test_model.py [out_dir]   (default Tests/fixtures/ml)
"""
import json
import os
import struct
import sys

W = [[0.5, -1.0, 2.0, 0.25],
     [-0.75, 0.5, 1.0, -1.0],
     [0.125, 0.25, -0.5, 1.5]]
B = [0.1, -0.2, 0.05]
INPUTS = [[1.0, -2.0, 0.5, 3.0],
          [-1.0, 0.5, 2.0, -0.5],
          [0.0, 0.0, 0.0, 0.0]]

FLOAT32 = 65568          # ArrayFeatureType.ArrayDataType.FLOAT32
EXACT_ARRAY_MAPPING = 1  # NeuralNetworkMultiArrayShapeMapping


def varint(n):
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def key(field, wire):
    return varint((field << 3) | wire)


def f_varint(field, n):
    return key(field, 0) + varint(n)


def f_bytes(field, data):
    return key(field, 2) + varint(len(data)) + data


def f_str(field, s):
    return f_bytes(field, s.encode("utf-8"))


def f_packed_floats(field, values):
    return f_bytes(field, b"".join(struct.pack("<f", v) for v in values))


def array_feature(name, size):
    array_type = f_varint(1, size) + f_varint(2, FLOAT32)            # shape, dataType
    feature_type = f_bytes(5, array_type)                             # FeatureType.multiArrayType
    return f_str(1, name) + f_bytes(3, feature_type)                  # FeatureDescription: name, type


def model_bytes():
    description = f_bytes(1, array_feature("x", 4)) + f_bytes(10, array_feature("y", 3))
    weights = f_packed_floats(1, [w for row in W for w in row])       # WeightParams.floatValue, [out][in]
    bias = f_packed_floats(1, B)
    inner = f_varint(1, 4) + f_varint(2, 3) + f_varint(10, 1) + f_bytes(20, weights) + f_bytes(21, bias)
    dense = f_str(1, "dense") + f_str(2, "x") + f_str(3, "h") + f_bytes(140, inner)
    relu = f_str(1, "relu") + f_str(2, "h") + f_str(3, "y") + f_bytes(130, f_bytes(10, b""))   # ActivationParams.ReLU
    network = f_bytes(1, dense) + f_bytes(1, relu) + f_varint(5, EXACT_ARRAY_MAPPING)
    return f_varint(1, 4) + f_bytes(2, description) + f_bytes(500, network)   # specificationVersion 4 (macOS 10.15)


def expected(x):
    out = []
    for row, b in zip(W, B):
        v = sum(w * xi for w, xi in zip(row, x)) + b
        out.append(max(0.0, v))
    return out


def main():
    out_dir = sys.argv[1] if len(sys.argv) > 1 else os.path.join("Tests", "fixtures", "ml")
    os.makedirs(out_dir, exist_ok=True)
    with open(os.path.join(out_dir, "tiny_dense.mlmodel"), "wb") as f:
        f.write(model_bytes())
    golden = {
        "model": "tiny_dense.mlmodel",
        "input": "x",
        "output": "y",
        "cases": [{"x": x, "y": expected(x)} for x in INPUTS],
    }
    with open(os.path.join(out_dir, "tiny_dense.golden.json"), "w") as f:
        json.dump(golden, f, indent=1)
        f.write("\n")
    print("wrote", out_dir)


if __name__ == "__main__":
    main()
