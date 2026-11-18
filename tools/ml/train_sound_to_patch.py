"""C2 sound -> patch network (MODELS §C2): 2 s of a sound (mid / side log-mel, ml::soundToPatchFeatures) -> the matcher's
22 continuous dimensions (normalised) + oscillator A's table + the filter family.

Data: VibeForgeDataset --recipe patch, streamed (never stored): pool patches (every factory prompt's sounds only, made
here with --make-pool --factory-only; OSS-02) jittered around, rendered by our engine - every example is new, so there are no epochs. Method from the papers
(InverSynth, Barkan et al. 2019; AST sound matching, DAFx 2024): a CNN on the spectrogram, regression + classification heads.
Ours, clean-room: no code from those papers.

Usage: tools/ml/.venv/bin/python tools/ml/train_sound_to_patch.py [--examples 300000] [--batch 64]
"""
import argparse
import json
import math
import os
import queue
import subprocess
import threading
import time

import coremltools as ct
import numpy as np
import torch
from torch import nn

import vfdataset

POOL = os.path.join(vfdataset.REPO, "build-dev", "ml", "s2p_pool.bin")
OUT = os.path.join(vfdataset.REPO, "build-dev", "ml")


def stream_patch(seed, count, out_queue, batch):
    proc = subprocess.Popen([vfdataset.TOOL, "--recipe", "patch", "--pool", POOL, "--seed", str(seed), "--count", str(count)],
                            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    header = json.loads(proc.stdout.readline())
    nl = header.get("labelCount", header["continuous"] + 3)   # version 2 adds the role (ML-1), unused here
    nf = header["melChannels"] * header["melBins"] * header["melFrames"]
    record = (nl + nf) * 4
    out_queue.put(header)
    labels, mels = [], []
    for _ in range(count):
        raw = proc.stdout.read(record)
        if len(raw) < record:
            break
        v = np.frombuffer(raw, dtype="<f4")
        labels.append(v[:nl].copy())
        mels.append(v[nl:].reshape(header["melChannels"], header["melBins"], header["melFrames"]).copy())
        if len(labels) == batch:
            out_queue.put((np.stack(labels), np.stack(mels)))
            labels, mels = [], []
    out_queue.put(None)
    proc.wait()


class SoundToPatch(nn.Module):
    def __init__(self, mean, std, n_params, n_tables, n_filters):
        super().__init__()
        self.register_buffer("mean", torch.tensor(mean, dtype=torch.float32).view(1, 2, 1, 1))
        self.register_buffer("std", torch.tensor(std, dtype=torch.float32).view(1, 2, 1, 1))

        def block(cin, cout):
            return nn.Sequential(nn.Conv2d(cin, cout, 3, padding=1), nn.BatchNorm2d(cout), nn.ReLU(),
                                 nn.Conv2d(cout, cout, 3, padding=1), nn.BatchNorm2d(cout), nn.ReLU(), nn.MaxPool2d(2))

        self.features = nn.Sequential(block(2, 32), block(32, 64), block(64, 128), block(128, 128),
                                      nn.AdaptiveAvgPool2d((6, 1)), nn.Flatten())
        self.trunk = nn.Sequential(nn.Linear(128 * 6, 512), nn.ReLU(), nn.Dropout(0.1), nn.Linear(512, 256), nn.ReLU())
        self.params = nn.Sequential(nn.Linear(256, n_params), nn.Sigmoid())
        self.table = nn.Linear(256, n_tables)
        self.filter = nn.Linear(256, n_filters)

    def forward(self, mel):
        h = self.trunk(self.features((mel - self.mean) / self.std))
        return self.params(h), self.table(h), self.filter(h)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--examples", type=int, default=300000)
    ap.add_argument("--batch", type=int, default=64)
    ap.add_argument("--check", type=int, default=50)
    args = ap.parse_args()
    torch.manual_seed(0)
    # The pool: factory sounds only (OSS-02: no imported presets in the published model's data).
    os.makedirs(OUT, exist_ok=True)
    made = subprocess.run([vfdataset.TOOL, "--make-pool", POOL, "--factory-only"], capture_output=True, text=True)
    print(made.stdout.strip() or made.stderr.strip(), flush=True)
    if made.returncode != 0:
        raise SystemExit("could not make the pool")
    device = "mps" if torch.backends.mps.is_available() else "cpu"

    # Held-out (seed 99) for the loss curve.
    _, held_l, held_m = None, [], []
    q = queue.Queue(maxsize=8)
    threading.Thread(target=stream_patch, args=(99, 1024, q, 256), daemon=True).start()
    header = q.get()
    while (item := q.get()) is not None:
        held_l.append(item[0]); held_m.append(item[1])
    held_l = np.concatenate(held_l); held_m = np.concatenate(held_m)
    n_params, n_tables, n_filters = header["continuous"], header["tables"], header["filters"]
    mean = held_m.mean(axis=(0, 2, 3)); std = held_m.std(axis=(0, 2, 3)) + 1e-3

    model = SoundToPatch(mean, std, n_params, n_tables, n_filters).to(device)
    opt = torch.optim.AdamW(model.parameters(), lr=1e-3, weight_decay=1e-4)
    steps = args.examples // args.batch
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, max_lr=1e-3, total_steps=steps, pct_start=0.05)
    hx = torch.tensor(held_m, device=device)
    hl = torch.tensor(held_l, device=device)

    def evaluate():
        # In batches of 64: all 1,024 at once needs several GB of activations (it swapped on a 16 GB Mac).
        model.eval()
        mae = ta = fa = 0.0
        with torch.no_grad():
            for i in range(0, len(hx), 64):
                p, t, f = model(hx[i:i + 64])
                y = hl[i:i + 64]
                mae += (p - y[:, :n_params]).abs().mean(1).sum().item()
                ta += (t.argmax(1) == y[:, n_params].long()).float().sum().item()
                fa += (f.argmax(1) == y[:, n_params + 1].long()).float().sum().item()
        model.train()
        return mae / len(hx), ta / len(hx), fa / len(hx)

    q = queue.Queue(maxsize=32)
    threading.Thread(target=stream_patch, args=(1, args.examples, q, args.batch), daemon=True).start()
    q.get()
    t0 = time.time()
    step = 0
    ce = nn.CrossEntropyLoss()
    while (item := q.get()) is not None and step < steps:
        labels = torch.tensor(item[0], device=device)
        mel = torch.tensor(item[1], device=device)
        p, t, f = model(mel)
        loss = (nn.functional.mse_loss(p, labels[:, :n_params]) * 10.0
                + 0.3 * ce(t, labels[:, n_params].long()) + 0.3 * ce(f, labels[:, n_params + 1].long()))
        opt.zero_grad()
        loss.backward()
        opt.step()
        sched.step()
        step += 1
        if step % 500 == 0:
            mae, ta, fa = evaluate()
            print(f"step {step}/{steps} ({step * args.batch} examples, {time.time() - t0:.0f} s): held-out param MAE {mae:.4f}, "
                  f"table {ta * 100:.1f} %, filter {fa * 100:.1f} %", flush=True)
    mae, ta, fa = evaluate()
    print(f"final held-out: param MAE {mae:.4f}, table {ta * 100:.1f} %, filter {fa * 100:.1f} %; {time.time() - t0:.0f} s", flush=True)

    model = model.cpu().eval()
    example = torch.tensor(held_m[:1])
    traced = torch.jit.trace(model, example)
    shape = (1, 2, header["melBins"], header["melFrames"])
    mlmodel = ct.convert(traced, inputs=[ct.TensorType(name="mel", shape=shape)],
                         outputs=[ct.TensorType(name="params"), ct.TensorType(name="table"), ct.TensorType(name="filter")],
                         convert_to="mlprogram", minimum_deployment_target=ct.target.macOS14)
    mlmodel.short_description = "C2 sound -> patch (ours, trained on our engine's renders)"
    package = os.path.join(OUT, "sound_to_patch.mlpackage")
    mlmodel.save(package)
    with torch.no_grad():
        p, t, f = model(torch.tensor(held_m[:3]))
    golden = {"model": "sound_to_patch.mlpackage", "input": "mel", "output": "params", "inputShape": list(shape),
              "cases": [{"mel": [float(v) for v in held_m[i].reshape(-1)], "params": [float(v) for v in p[i]]} for i in range(1)]}
    with open(os.path.join(OUT, "sound_to_patch.golden.json"), "w") as fh:
        json.dump(golden, fh)
    compiled = subprocess.run([vfdataset.TOOL, "--compile", package, OUT], capture_output=True, text=True).stdout.strip()
    print("compiled:", compiled, flush=True)
    r = subprocess.run([vfdataset.TOOL, "--check-s2p", compiled, "--pool", POOL, "--seed", "1234", "--count", str(args.check)],
                       capture_output=True, text=True)
    print("acceptance:", r.stdout.strip() or r.stderr.strip(), flush=True)
    card = os.path.join(vfdataset.REPO, "tools", "ml", "cards", "sound_to_patch.md")
    with open(card, "w") as fh:
        fh.write(f"""# Model card: sound_to_patch (C2)

- **What:** 2 s of a sound (mid / side log-mel, 96 x 200 at 32 kHz) -> the matcher's 22 continuous dimensions
  (normalised) + oscillator A's table ({n_tables} classes) + the filter family ({n_filters}). Seeds the matcher (B6).
- **Data:** our engine's renders only (`VibeForgeDataset --recipe patch`): {header['pool']} pool patches (every factory
  prompt's sounds only: `--make-pool --factory-only`, no imported presets; never third-party audio), each example jittered
  (sigma 0.12 normalised; table and filter re-drawn 30 %), held 1.6 s on a random note C2-C5, time-based effects off.
  Streamed: {step * args.batch} examples, each seen once (seed 1); held-out seed 99 (1,024), acceptance seed 1234.
- **Model:** 4 conv blocks (32-64-128-128, BatchNorm), 2 dense layers, three heads;
  {sum(x.numel() for x in model.parameters())} parameters; AdamW, one-cycle 1e-3; loss 10 x MSE + 0.3 x CE + 0.3 x CE.
- **Held-out:** parameter MAE {mae:.4f} (normalised), table {ta * 100:.1f} %, filter {fa * 100:.1f} %.
- **Acceptance (50 held-out renders, log-mel distance of the re-render):** {r.stdout.strip()}
- **Licence of every input:** ours (our own engine's renders; docs/THIRD_PARTY.md). Methods from InverSynth (Barkan et
  al. 2019) and AST sound matching (DAFx 2024), implemented from the papers.
""")
    print("card:", card)


if __name__ == "__main__":
    main()
