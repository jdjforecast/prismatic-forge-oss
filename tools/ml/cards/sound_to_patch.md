# Model card: sound_to_patch (C2)

- **What:** 2 s of a sound (mid / side log-mel, 96 x 200 at 32 kHz) -> the matcher's 22 continuous dimensions
  (normalised) + oscillator A's table (6 classes) + the filter family (6). Seeds the matcher (B6).
- **Data:** our engine's renders only (`VibeForgeDataset --recipe patch`): 276 pool patches (every factory
  prompt's sounds only: `--make-pool --factory-only`, no imported presets; never third-party audio), each example jittered
  (sigma 0.12 normalised; table and filter re-drawn 30 %), held 1.6 s on a random note C2-C5, time-based effects off.
  Streamed: 600000 examples, each seen once (seed 1); held-out seed 99 (1,024), acceptance seed 1234.
- **Model:** 4 conv blocks (32-64-128-128, BatchNorm), 2 dense layers, three heads;
  1117090 parameters; AdamW, one-cycle 1e-3; loss 10 x MSE + 0.3 x CE + 0.3 x CE.
- **Held-out:** parameter MAE 0.0901 (normalised), table 81.6 %, filter 87.2 %.
- **Acceptance (50 held-out renders, log-mel distance of the re-render):** {"count":50,"networkCloser":32,"meanDistanceNetwork":3.4647,"meanDistanceMatcherGen1":4.4795,"networkMs":5.2,"matcherGen1Ms":975.9}
- **Licence of every input:** ours (our own engine's renders; docs/THIRD_PARTY.md). Methods from InverSynth (Barkan et
  al. 2019) and AST sound matching (DAFx 2024), implemented from the papers.
