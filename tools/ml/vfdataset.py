"""Reads VibeForgeDataset's stream (C1): renders made on the fly by the plug-in's own engine, never stored in full.

    for labels, mel in stream("cutoff", seed=1, count=1000): ...   # numpy float32: labels [L], mel [bins, frames]
"""
import json
import os
import subprocess

import numpy as np

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
TOOL = os.path.join(REPO, "build-dev", "VibeForgeDataset_artefacts", "Release", "VibeForgeDataset")


def stream(recipe, seed, count, seconds=1.0):
    """Yields (labels, mel) per example; the header (dict) is available as the generator's first .send() result via
    header(), or simply read it from load()."""
    proc = subprocess.Popen([TOOL, "--recipe", recipe, "--seed", str(seed), "--count", str(count), "--seconds", str(seconds)],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    header = json.loads(proc.stdout.readline())
    n_labels, bins, frames = len(header["labels"]), header["melBins"], header["melFrames"]
    record = (n_labels + bins * frames) * 4
    for _ in range(header["count"]):
        raw = proc.stdout.read(record)
        if len(raw) < record:
            raise RuntimeError("VibeForgeDataset stopped early: " + proc.stderr.read().decode())
        values = np.frombuffer(raw, dtype="<f4")
        yield header, values[:n_labels].copy(), values[n_labels:].reshape(bins, frames).copy()
    proc.wait()


def load(recipe, seed, count, seconds=1.0):
    """All examples as arrays: header, labels [N, L], mel [N, bins, frames]."""
    labels, mels, header = [], [], None
    for header, l, m in stream(recipe, seed, count, seconds):
        labels.append(l)
        mels.append(m)
    return header, np.stack(labels), np.stack(mels)
