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
| Apple frameworks (AudioToolbox, ...) | Apple SDK terms | system frameworks on macOS, not redistributed (none on Linux) |

## In the repository

| Name | Where | Licence | Notes |
|---|---|---|---|
| Inter, JetBrains Mono, Space Grotesk | `Resources/fonts/` | SIL Open Font License 1.1 | licence texts beside the fonts (`OFL-*.txt`) |

## Optional packs (separate downloads, never in the repository)

| Pack | Contents | Licence |
|---|---|---|
| Vocals pack | built by `tools/vocals/build_vocals_pack.py` from ACE Studio's "License Free" premade singers | ACE Studio Terms of Use §2.2 (the builder states the rules it follows) |

This copy of the source has no model code (`Source/ml`) and no model files: it builds with `VF_WITH_ML=OFF`, and the
features that would use the optional AI pack take their path without it.

## Development tools outside the public repository

Model training, dataset generation and the local language-model tools are kept outside the public repository. They use
PyTorch, coremltools and NumPy (BSD-3-Clause), Hugging Face transformers / tokenizers / huggingface_hub (Apache-2.0) and
a local Apache-2.0 Qwen 3.5 9B model; the plug-in never calls any of them.

## Papers (methods implemented from the paper, no code copied)

- Cherep et al., "Creative Text-to-Audio Generation via Synthesizer Programming" (CTAG), ICML 2024
- Barkan et al., "InverSynth: Deep Estimation of Synthesizer Parameter Configurations from Audio Signals", 2019
- Sound matching with Audio Spectrogram Transformers, DAFx 2024
- Engel et al., "DDSP: Differentiable Digital Signal Processing", ICLR 2020
- Hansen, "The CMA Evolution Strategy: A Tutorial"

## Trademarks

All product names are trademarks of their owners and are used only to identify hosts and hardware (for example,
controller names the code recognises). No affiliation is implied.
