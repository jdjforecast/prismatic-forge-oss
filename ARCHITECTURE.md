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
| `Source/ml/` | `ModelHost` (Core ML on worker threads, models from the optional AI pack), feature front ends, note transcription, CLAP scoring |
| `Source/render/` | The offline renderer (same engine, no host) and the sound guards (mud, harshness, transients, level) |
| `Source/theory/` | Keys and chords, chord suggestions, the Vibe engine, sequencer lanes, Jam, drum machine and grooves, MIDI export |
| `Source/motion/` | Scene pads (Build, Drop, ...) and ear-candy renders |
| `Source/midi/` | Controller profiles, hardware detection, MIDI Learn |
| `Source/presets/` | Preset files, factory presets, the folder import (samples or preset previews -> presets) |
| `Source/packs/` | Optional packs (AI models, sounds) found under `~/Music/VibeForge/Packs` |
| `Source/ui/` | Pages, widgets, help, the preset browser; colours, fonts and sizes come only from `ui/Theme.h` |
| `Resources/` | Fonts (SIL OFL), style catalog, drum kits, grooves |
| `Tests/` | One console app (`VibeForgeTests`) with every unit test; fixtures include frozen saved-set states and golden renders |
| `tools/` | Dev tools: sound-quality harness (`VibeForgeSQ`), importer, snapshotter, dataset streamer, VST3 / AU null test; `tools/ml` holds the Python training code (never shipped) |

## Rules the code follows

- **Audio thread** (`processBlock` and everything it calls): no allocation, no locks, no I/O, no logging, no
  Objective-C, no Core ML, no UI calls. `juce::ScopedNoDenormals`, bounded loops, sample-rate-derived coefficients,
  smoothed parameters. Buffers, voices and oversamplers are allocated in `prepareToPlay`.
- **Parameters** are appended only, never renamed, reordered or deleted: saved Live and Logic projects depend on their
  IDs and order. The golden test (`VibeForgeTests Prismatic`) pins the table.
- **Saved sets** are frozen: `Tests/fixtures/sets` holds states saved by earlier builds and their reference renders,
  pinned by a digest. A change that alters them is a deliberate, reviewed decision.
- **Models** load only through `Source/ml/ModelHost`, on worker threads, from a pack. Training code lives in `tools/ml`
  and never ships. Every model has a card (`tools/ml/cards/`) and a golden input checked by the tests.
- **Every number the UI shows is real**: measured, or a parameter's value.
- **Sound-quality claims** come with numbers from the SQ harness (`VibeForgeSQ`, compare with `docs/SQ_BASELINE.csv`).

## Build and test

See `README.md`. In short: JUCE 9 in `external/JUCE`, then

```bash
cmake -S . -B build-dev -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-dev
./build-dev/VibeForgeTests_artefacts/Release/VibeForgeTests
```
