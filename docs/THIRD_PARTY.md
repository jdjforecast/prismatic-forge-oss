# Third-party code, data and models

Everything third-party that is in this repository, that the build needs, or that the optional packs and dev tools use.
Each entry gives its licence as its owner states it. A model, dataset or sample source is used only after its licence
has been checked for this use; code under a non-commercial, GPL / AGPL or unknown licence is never read or copied
(features like that are implemented clean-room from the papers listed below).

## Needed to build (not in the repository)

| Name | Licence | Notes |
|---|---|---|
| JUCE 9 (`external/JUCE`, fetched separately) | AGPLv3 or a commercial JUCE licence | MIT covers this project's own code only, not JUCE or binaries linked with it. Official binaries are built under a JUCE licence |
| VST3 SDK (ships with JUCE) | MIT (Steinberg) | VST is a registered trademark of Steinberg Media Technologies GmbH |
| Apple frameworks (Core ML, AudioToolbox, ...) | Apple SDK terms | system frameworks on macOS, not redistributed |

## In the repository

| Name | Where | Licence | Notes |
|---|---|---|---|
| Inter, JetBrains Mono, Space Grotesk | `Resources/fonts/` | SIL Open Font License 1.1 | licence texts beside the fonts (`OFL-*.txt`) |
| Basic Pitch model (Spotify) | `Tests/fixtures/ml/basic_pitch*` | Apache-2.0, © 2022 Spotify AB | `basic_pitch-LICENSE.txt`, `basic_pitch-NOTICE.txt`; test fixture, also in the optional AI pack |
| LAION-CLAP tokenizer files (`laion/clap-htsat-unfused`) | `Tests/fixtures/ml/clap/` | Apache-2.0 (LAION) | test fixture; `tools/ml/licences/Apache-2.0.txt` |
| sound_to_patch, toy_cutoff, tiny_dense models | `Tests/fixtures/ml/` | ours (MIT) | trained only on this synth's own renders of its factory sounds (`tools/ml/cards/`) |

## Optional packs (separate downloads, never in the repository)

| Pack | Contents | Licence |
|---|---|---|
| AI pack | Basic Pitch (Apache-2.0), LAION-CLAP HTSAT unfused (Apache-2.0), our own models | as listed |
| Vocals pack | built by `tools/vocals/build_vocals_pack.py` from ACE Studio's "License Free" premade singers | ACE Studio Terms of Use §2.2 (the builder states the rules it follows) |

## Dev tools only (never shipped in the plug-in)

| Name | Licence | Use |
|---|---|---|
| PyTorch, coremltools, NumPy | BSD-3-Clause | `tools/ml` training and Core ML export |
| Hugging Face transformers, tokenizers, huggingface_hub | Apache-2.0 | `tools/ml/convert_clap.py` |
| A local Qwen 3.5 9B model or a fine-tune of it (GGUF, run in LM Studio on the developer's Mac), pinned by its SHA-256 | Apache-2.0 (base and fine-tune model cards) | text data for tests and the artist-name blocklist stress test; never called by the plug-in, never a cloud API |

## Papers (methods implemented from the paper, no code copied)

- Cherep et al., "Creative Text-to-Audio Generation via Synthesizer Programming" (CTAG), ICML 2024
- Bittner et al., "A Lightweight Instrument-Agnostic Model for Polyphonic Note Transcription" (Basic Pitch), ICASSP 2022
- Wu et al., "Large-scale Contrastive Language-Audio Pretraining" (CLAP), ICASSP 2023
- Barkan et al., "InverSynth: Deep Estimation of Synthesizer Parameter Configurations from Audio Signals", 2019
- Sound matching with Audio Spectrogram Transformers, DAFx 2024
- Engel et al., "DDSP: Differentiable Digital Signal Processing", ICLR 2020
- Hansen, "The CMA Evolution Strategy: A Tutorial"

## Trademarks

All product names are trademarks of their owners and are used only to identify hosts and hardware (for example,
controller names the code recognises). No affiliation is implied.
