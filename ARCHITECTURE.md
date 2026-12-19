# Architecture

Prismatic Forge is a JUCE plug-in (VST3 and AU, macOS on Apple Silicon): a wavetable synth with a drum engine, an
effect chain, a text-to-sound generator, sample matching, a chord / sequencer page and motion scenes. Everything runs
on the user's Mac; there are no network calls.

## Layout

| Folder | What lives there |
|---|---|
| `Source/PluginProcessor.*`, `PluginEditor.*` | The JUCE processor (parameters, state, `processBlock`) and the editor window |
| `Source/params/` | The parameter table (`ParamTable`: IDs, order, ranges, choice lists), `Patch` (one sound's values), macros |
| `Source/dsp/` | The audio engine: voices, oscillators, wavetables, filter, envelopes, LFOs, sample layer; `drums/` and `fx/` |
| `Source/core/` | Glue between threads: patch hand-off to the audio thread, morphs, applying a patch, the UI bridge |
| `Source/ai/` | The rule-based "AI": prompt parser, vocabulary and style catalog, the patch generator and its recipes, patch edits ("darker", "less reverb"), the artist-name blocklist (names are never shown) |
| `Source/analysis/` | Audio features, sample loading, the sound matcher (sample -> patch), loop analysis (groove, chords) |
| `Source/render/` | The offline renderer (same engine, no host) and the sound guards (mud, harshness, transients, level) |
| `Source/theory/` | Keys and chords, chord suggestions, the Vibe engine, sequencer lanes, Jam, drum machine and grooves, MIDI export |
| `Source/motion/` | Scene pads (Build, Drop, ...) and ear-candy renders |
| `Source/midi/` | Controller profiles, hardware detection, MIDI Learn |
| `Source/presets/` | Preset files, factory presets, the folder import (samples or preset previews -> presets) |
| `Source/packs/` | Optional packs (AI models, sounds) found under `~/Music/VibeForge/Packs` |
| `Source/ui/` | Pages, widgets, help, the preset browser; colours, fonts and sizes come only from `ui/Theme.h` |
| `Resources/` | Fonts (SIL OFL), style catalog, drum kits, grooves |
| `Tests/` | One console app (`VibeForgeTests`) with every unit test; fixtures include frozen saved-set states and golden renders |
| `tools/` | Dev tools: sound-quality harness (`VibeForgeSQ`), importer, snapshotter, VST3 / AU null test. Model training and dataset tools are not part of the public repository |

## Rules the code follows

- **Audio thread** (`processBlock` and everything it calls): no allocation, no locks, no I/O, no logging, no
  Objective-C, no Core ML, no UI calls. `juce::ScopedNoDenormals`, bounded loops, sample-rate-derived coefficients,
  smoothed parameters. Buffers, voices and oversamplers are allocated in `prepareToPlay`.
- **Parameters** are appended only, never renamed, reordered or deleted: saved Live and Logic projects depend on their
  IDs and order. The golden test (`VibeForgeTests Prismatic`) pins the table.
- **Saved sets** are frozen: `Tests/fixtures/sets` holds states saved by earlier builds and their reference renders,
  pinned by a digest. A change that alters them is a deliberate, reviewed decision.
- **No model code** in this copy: `Source/ml` (Core ML inference) is left out and the build's `VF_WITH_ML` switch is
  off, so the code that would use a model takes its path without one. Don't add model inference here.
- **Every number the UI shows is real**: measured, or a parameter's value.
- **Sound-quality claims** come with numbers from the SQ harness (`VibeForgeSQ`, compare with `docs/SQ_BASELINE.csv`).

## Build and test

See `README.md`. In short: JUCE 9 in `external/JUCE`, then

```bash
cmake -S . -B build-dev -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-dev
./build-dev/VibeForgeTests_artefacts/Release/VibeForgeTests
```

Build switches: `VF_HEADLESS=ON` builds only the engine, `VibeForgeTests` (without the tests that need the processor,
editor or MIDI hardware) and `VibeForgeSQ`, against JUCE's non-GUI modules, so it builds on Linux without desktop
libraries; `VF_WITH_ML` (ON on macOS when `Source/ml` is present, otherwise OFF) compiles the Core ML model code, and
with it OFF every caller takes its path without a model (`#if VF_WITH_ML`).
