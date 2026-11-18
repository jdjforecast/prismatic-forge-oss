"""C1 toy model, end to end: predict a low-pass filter's cutoff from the audio of a held note.

Proves the pipe (VibeForgeDataset stream -> PyTorch on the Apple GPU -> Core ML -> ModelHost in the plug-in):
  1. train on renders streamed from VibeForgeDataset (seed 1), test on held-out renders (seed 2)
  2. export an ML Program (.mlpackage) and a golden-input file with PyTorch's own outputs
  3. compile it and check it through ModelHost (VibeForgeDataset --compile / --check), as the plug-in runs it
Acceptance (MODELS §C1): within 1/3 octave on held-out renders.

Usage: tools/ml/.venv/bin/python tools/ml/train_toy_cutoff.py [--train 20000] [--epochs 12]
"""
import argparse
import json
import math
import os
import subprocess
import time

import coremltools as ct
import numpy as np
import torch
from torch import nn

import vfdataset

OUT = os.path.join(vfdataset.REPO, "Tests", "fixtures", "ml")
OCTAVES = math.log2(1000.0)            # the label spans 20 Hz .. 20 kHz


class ToyCutoff(nn.Module):
    def __init__(self, mean, std):
        super().__init__()
        self.register_buffer("mean", torch.tensor(mean, dtype=torch.float32))
        self.register_buffer("std", torch.tensor(std, dtype=torch.float32))
        self.net = nn.Sequential(
            nn.Conv2d(1, 16, 3, padding=1), nn.ReLU(), nn.MaxPool2d(2),
            nn.Conv2d(16, 32, 3, padding=1), nn.ReLU(), nn.MaxPool2d(2),
            nn.Conv2d(32, 64, 3, padding=1), nn.ReLU(),
            nn.AdaptiveAvgPool2d((8, 1)),          # keep the frequency layout, average over time
            nn.Flatten(), nn.Linear(64 * 8, 64), nn.ReLU(), nn.Linear(64, 1), nn.Sigmoid())

    def forward(self, mel):                         # mel: [N, 1, bins, frames], raw log-mel from ml::logMel
        return self.net((mel - self.mean) / self.std)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--train", type=int, default=20000)
    ap.add_argument("--test", type=int, default=1000)
    ap.add_argument("--epochs", type=int, default=12)
    args = ap.parse_args()
    torch.manual_seed(0)
    device = "mps" if torch.backends.mps.is_available() else "cpu"

    t0 = time.time()
    header, y_train, x_train = vfdataset.load("cutoff", 1, args.train)
    _, y_test, x_test = vfdataset.load("cutoff", 2, args.test)
    print(f"data: {len(x_train)} train + {len(x_test)} held-out in {time.time() - t0:.1f} s")
    mean, std = float(x_train.mean()), float(x_train.std())
    model = ToyCutoff(mean, std).to(device)
    xt = torch.tensor(x_train[:, None], device=device)
    yt = torch.tensor(y_train[:, :1], device=device)
    opt = torch.optim.Adam(model.parameters(), lr=1e-3)
    sched = torch.optim.lr_scheduler.CosineAnnealingLR(opt, T_max=args.epochs)
    t0 = time.time()
    for epoch in range(args.epochs):
        model.train()
        perm = torch.randperm(len(xt), device=device)
        total = 0.0
        for i in range(0, len(xt), 64):
            idx = perm[i:i + 64]
            loss = nn.functional.mse_loss(model(xt[idx]), yt[idx])
            opt.zero_grad()
            loss.backward()
            opt.step()
            total += loss.item() * len(idx)
        sched.step()
        print(f"epoch {epoch + 1}: train rmse {math.sqrt(total / len(xt)) * OCTAVES:.3f} octaves")
    print(f"training {time.time() - t0:.1f} s on {device}")

    model = model.cpu().eval()
    with torch.no_grad():
        pred = model(torch.tensor(x_test[:, None])).numpy()[:, 0]
    err = np.abs(pred - y_test[:, 0]) * OCTAVES
    torch_metrics = {"medianOctaves": float(np.median(err)), "p90Octaves": float(np.percentile(err, 90)),
                     "withinThirdOctave": float(np.mean(err <= 1 / 3))}
    print("held-out (PyTorch):", torch_metrics)

    # Export: ML Program, input "mel" [1, 1, bins, frames], output "cutoff" [1, 1].
    shape = (1, 1, header["melBins"], header["melFrames"])
    traced = torch.jit.trace(model, torch.tensor(x_test[:1, None]))
    mlmodel = ct.convert(traced, inputs=[ct.TensorType(name="mel", shape=shape)], outputs=[ct.TensorType(name="cutoff")],
                         convert_to="mlprogram", minimum_deployment_target=ct.target.macOS14)
    mlmodel.short_description = "C1 toy: low-pass cutoff from a held note's log-mel (ours, trained on our renders)"
    package = os.path.join(OUT, "toy_cutoff.mlpackage")
    mlmodel.save(package)
    golden = {"model": "toy_cutoff.mlpackage", "input": "mel", "output": "cutoff", "inputShape": list(shape),
              "cases": [{"mel": [float(v) for v in x_test[i].reshape(-1)], "cutoff": [float(pred[i])]} for i in range(3)]}
    with open(os.path.join(OUT, "toy_cutoff.golden.json"), "w") as f:
        json.dump(golden, f)

    # Through ModelHost, as the plug-in runs it.
    compiled_dir = os.path.join(vfdataset.REPO, "build-dev", "ml")
    out = subprocess.run([vfdataset.TOOL, "--compile", package, compiled_dir], capture_output=True, text=True)
    print("compile:", out.stdout.strip() or out.stderr.strip())
    compiled = out.stdout.strip()
    host = {}
    for units in ("cpu", "all"):
        r = subprocess.run([vfdataset.TOOL, "--check", compiled, "--seed", "2", "--count", str(args.test), "--units", units],
                           capture_output=True, text=True)
        print(f"held-out (ModelHost, {units}):", r.stdout.strip() or r.stderr.strip())
        host[units] = json.loads(r.stdout) if r.stdout.startswith("{") else {"error": r.stdout + r.stderr}

    card = os.path.join(vfdataset.REPO, "tools", "ml", "cards", "toy_cutoff.md")
    os.makedirs(os.path.dirname(card), exist_ok=True)
    with open(card, "w") as f:
        f.write(f"""# Model card: toy_cutoff (C1)

- **What:** predicts a low-pass filter's cutoff from 1 s of a held note (log-mel 64 x 100 at 16 kHz). Proves the pipe:
  VibeForgeDataset -> PyTorch (MPS) -> Core ML ML Program -> `ml::ModelHost`. Not a product feature.
- **Data:** our own engine renders only (`VibeForgeDataset --recipe cutoff`): one oscillator (first 8 tables), LP12 or
  LP24, cutoff log-uniform 80 Hz - 8 kHz, resonance 0-0.6, notes C2-C5, no effects. Train seed 1 ({args.train}
  examples), held-out seed 2 ({args.test}). Licence of every input: ours (our own engine's renders; `docs/THIRD_PARTY.md`).
- **Model:** 3 conv layers + 2 dense, {sum(p.numel() for p in model.parameters())} parameters, input normalisation baked in
  (mean {mean:.3f}, std {std:.3f}); {args.epochs} epochs, Adam, cosine schedule, MSE on the label log2(Hz / 20) / log2(1000).
- **Export:** coremltools {ct.__version__}, ML Program, macOS 14+, default precision (float16).
- **Held-out error (octaves):** PyTorch median {torch_metrics['medianOctaves']:.3f}, p90 {torch_metrics['p90Octaves']:.3f},
  within 1/3 octave {torch_metrics['withinThirdOctave'] * 100:.1f} %. Through ModelHost: CPU {json.dumps(host.get('cpu'))};
  All {json.dumps(host.get('all'))}.
- **Golden input:** `Tests/fixtures/ml/toy_cutoff.golden.json` (3 held-out examples, PyTorch's outputs), checked by
  `Tests/MlTests.cpp`.
""")
    print("card:", card)


if __name__ == "__main__":
    main()
