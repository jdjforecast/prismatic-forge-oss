# Model card: toy_cutoff (C1)

- **What:** predicts a low-pass filter's cutoff from 1 s of a held note (log-mel 64 x 100 at 16 kHz). Proves the pipe:
  VibeForgeDataset -> PyTorch (MPS) -> Core ML ML Program -> `ml::ModelHost`. Not a product feature.
- **Data:** our own engine renders only (`VibeForgeDataset --recipe cutoff`): one oscillator (first 8 tables), LP12 or
  LP24, cutoff log-uniform 80 Hz - 8 kHz, resonance 0-0.6, notes C2-C5, no effects. Train seed 1 (50000
  examples), held-out seed 2 (1000). Licence of every input: ours (our own engine's renders; `docs/THIRD_PARTY.md`).
- **Model:** 3 conv layers + 2 dense, 56193 parameters, input normalisation baked in
  (mean -8.399, std 9.084); 30 epochs, Adam, cosine schedule, MSE on the label log2(Hz / 20) / log2(1000).
- **Export:** coremltools 8.1, ML Program, macOS 14+, default precision (float16).
- **Held-out error (octaves):** PyTorch median 0.050, p90 0.174,
  within 1/3 octave 97.9 %. Through ModelHost: CPU {"count": 1000, "medianOctaves": 0.0509, "p90Octaves": 0.1772, "withinThirdOctave": 0.981, "predictMsEach": 0.522};
  All {"count": 1000, "medianOctaves": 0.0509, "p90Octaves": 0.1772, "withinThirdOctave": 0.981, "predictMsEach": 0.592}.
- **Golden input:** `Tests/fixtures/ml/toy_cutoff.golden.json` (3 held-out examples, PyTorch's outputs), checked by
  `Tests/MlTests.cpp`.
