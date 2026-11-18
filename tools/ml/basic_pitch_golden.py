"""Golden input for the Basic Pitch model (F-03 rule, B2): Spotify's own Core ML package run by coremltools on a
deterministic input (a 440 Hz sine at amplitude 0.5, 43844 samples at 22.05 kHz). A few activations are stored; the
plug-in's ModelHost path must reproduce them (Tests/MlTests.cpp), so a conversion or plumbing change is caught.

Usage: tools/ml/.venv/bin/python tools/ml/basic_pitch_golden.py
"""
import json
import os

import coremltools as ct
import numpy as np

import vfdataset

FIX = os.path.join(vfdataset.REPO, "Tests", "fixtures", "ml")


def main():
    model = ct.models.MLModel(os.path.join(FIX, "basic_pitch.mlpackage"), compute_units=ct.ComputeUnit.CPU_ONLY)
    n = np.arange(43844)
    x = (0.5 * np.sin(2 * np.pi * 440.0 * n / 22050.0)).astype(np.float32).reshape(1, 43844, 1)
    out = model.predict({"input_2": x})
    note, onset = out["Identity_1"][0], out["Identity_2"][0]
    points = []
    for f in (20, 80, 150):
        for k in (36, 47, 48, 49, 60):           # key index = MIDI - 21 (A4 = 48)
            points.append({"frame": f, "key": k, "note": float(note[f, k]), "onset": float(onset[f, k])})
    with open(os.path.join(FIX, "basic_pitch.golden.json"), "w") as fh:
        json.dump({"input": "sine 440 Hz, amplitude 0.5, 43844 samples at 22050 Hz", "points": points}, fh, indent=1)
    print(points[:5])


if __name__ == "__main__":
    main()
