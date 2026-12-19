# Prismatic Forge (formerly VibeForge)

An AI-assisted VST3 / AU synthesizer for Ableton Live (macOS, Apple Silicon), built for electronic music:
techno, house, EDM, drum & bass, hip hop and reggaeton.

Describe a sound in plain words ("dark rolling techno bass", "cold pads", "progressive house bass", "bajo
oscuro de reggaeton") and get four variations. Drop a sample and get a synth patch that sounds like
it. Play one-finger chords that stay in key, get next-chord ideas, run patterns and a step
sequencer, fire motion scenes and render ear candy — all inside one instrument.

## Install

Requirements: macOS 14+ on Apple Silicon, Ableton Live 12 or Logic Pro 11, CMake ≥ 3.25 and Ninja, Xcode Command
Line Tools. JUCE 9 is expected in `external/JUCE` (not included: clone it there from https://github.com/juce-framework/JUCE).

**Building from source needs your own JUCE licence, or JUCE's AGPLv3 terms.** This project's own code is MIT
(`LICENSE`); that does not relicense JUCE or binaries linked with it (`NOTICE`, `docs/THIRD_PARTY.md`).

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target VibeForge_VST3 VibeForge_AU
```

The build copies `Prismatic Forge.vst3` to `~/Library/Audio/Plug-Ins/VST3` and `Prismatic Forge.component` (Logic) to
`~/Library/Audio/Plug-Ins/Components`. In Live: *Settings → Plug-Ins →
Use VST3 Plug-In Custom Folder* (or the system folder) → *Rescan*, then drag **Prismatic Forge** from
*Plug-Ins → VST3* onto a MIDI track.

Run the tests: `cmake --build build --target VibeForgeTests && ./build/VibeForgeTests_artefacts/Release/VibeForgeTests`

## Linux / headless build (engine and tests only)

The engine, its unit tests and the sound-quality harness also build without the plug-in, the editor or any desktop
library (no X11, GTK, WebKit, freetype or ALSA headers), with gcc or clang on Linux or macOS. `VF_HEADLESS=ON` uses
only JUCE's non-GUI modules and configures JUCE without its juceaide helper; `VF_WITH_ML=OFF` (the default outside
macOS) leaves out the Core ML model code. Nothing is downloaded at build time once JUCE 9.0.2 is in `external/JUCE`
(on an offline machine, copy a JUCE 9.0.2 checkout there).

```bash
git clone --depth 1 --branch 9.0.2 https://github.com/juce-framework/JUCE external/JUCE
cmake -S . -B build-headless -DCMAKE_BUILD_TYPE=Release -DVF_HEADLESS=ON -DVF_WITH_ML=OFF
cmake --build build-headless --parallel 4
./build-headless/VibeForgeTests_artefacts/Release/VibeForgeTests
```

Tests that need the plug-in processor, the editor or MIDI hardware are left out of this build (the list is in
`CMakeLists.txt`). Warnings are errors only when `VF_WARNINGS_AS_ERRORS=ON` (the default on macOS).
`.github/workflows/linux-headless.yml` runs this build on Ubuntu with gcc and clang, and in a bare Ubuntu container
with only a compiler, CMake, git and Python.

## Quick tour

| Where | What you do |
|---|---|
| **Prompt bar** | Describe a sound → **Generate** → pick A–D. **Reroll** for new takes, **Locks** keeps parts (oscillators, filter, envelopes, modulation, effects), **mutate** sets how far variations stray, ◀ ▶ walks the history. Tweaks like "darker", "less reverb", "too harsh" change the current sound. Several sounds at once: "progressive house bass, funky pluck, trance pads". Kits: "cold techno drums". |
| **Header** | Preset browser (factory, user, imported), Save, the AI status pill, oscilloscope. |
| **Macros** | Energy, Tone, Space, Movement, Grit, Length, Pump, Texture — mapped to CC 70–77 (Akai MPK knobs) out of the box. |
| **SOUND / MOD / FX** | The full synth: two wavetable oscillators (drag the waveform to morph, click the shape chips), sub, noise, filter with response curve, envelopes you can drag, LFOs, mod matrix, and the effect chain (drive, squash, chorus/ensemble/flanger/phaser/tape, granular, delay, reverb, pump, output). Right-click any knob → **MIDI Learn**. |
| **SAMPLE** | Drop a WAV/AIFF/FLAC/MP3 (or drag audio from Live's browser anywhere onto the window) → **Match sound**. You get *Synth* (the matched patch), *Layer* (synth + your sample) and *Grain* (synth + a granular texture of the sample). The match reads *close* / *similar* / *loose* with a calibrated % (an exact synth sound reads ≥ 85 %). Phrases and chords are matched note by note in their own register. The sample is saved inside your Live set. |
| **VIBE** | Type a vibe ("dark reggaeton in F# minor", "en la menor", "F sharp minor") → **Set vibe**. White keys play the chords of the key (C = I, D = ii …) and the **black keys play borrowed chords** (the major V in minor, bVI, bVII…); the **Next chord** chips suggest where to go next (click to hear, the keys to press light up). The chord track holds any chord (borrowed ones in amber). The **Sequencer** has four **lanes** — Chords, Bass, Arp, Free — each with its own grid, style, rate, octave, **Long** notes and output (this synth, MIDI out on its own channel, or both); the Bass lane plays chord roots. **Jam** is pure vibe mode: play a chord and it keeps grooving until your next one, with lanes planned from the sound, tempo and genre (leads get long notes, pads hold the chord). Drag **Capture** (Result / Keys played / one lane), **Generate** or **Lane clip** into Live for MIDI. The page warns when a sound is too slow for its pattern. |
| **MOTION** | Scene pads — Build, Drop, Breakdown, Fill, Tape Stop, Wash Out — start on the next bar. Right-click a pad to map a controller pad: pads that send notes (Akai MPK default, learned with their channel — the note is not played by the synth), momentary CC or toggle CC. **Print to Live automation** writes your scene hits as trigger automation (Automation Arm on); playback replays them on the same bars. Breakdown and Wash Out fade back over a bar. **Ear candy** renders risers, impacts, reverse swells, stutters… from your sound as you hear it (macros and sample layer included), key and tempo; drag the WAV into Live. **Ideas** suggests what fits the section. |
| **SETTINGS** | MIDI mappings (knobs, pads, notes), the Akai knob map, **On stop** (what Live's Stop does to the sound), **Local AI** (runs 100% on this Mac, rebuild factory presets), **Import sounds as presets** (sample folders or a folder of preset previews). |

## AI, privacy and your data

- The AI (vocabulary, styles, artists, generator, sample matching, chords, Jam) runs
  entirely on your Mac, offline, without machine-learning models. This copy of the source has no model code
  (`Source/ml` is left out and the build's `VF_WITH_ML` switch is off): the features that use the optional AI models
  (note transcription, CLAP scoring, the sound-to-patch network) take their path without them.
- There is no online path: no network calls, no API keys.
- Sample matching and library import analyse audio locally. Imported presets are Prismatic Forge synth
  patches — no audio from another library (or its previews) is copied into them. They're for
  your personal use.

## Files

`~/Music/VibeForge/`: `Presets/{Factory,User,Imported}`, `Clips` (MIDI exports), `Renders` (ear candy).
Your own moods/artists can be added in `styles.user.json` (same format as `Resources/styles.json`).

## Command-line tools

- `VibeForgeImporter <folder> [--seconds 3] [--name <folder name>] [--out dir]` — turn a folder of sounds or
  library previews into presets (resumable; weak matches are tagged "rough"). `--relevel <folder>`
  re-runs loudness matching; `--evaluate <presets> [--limit N]` scores an imported folder against
  its previews with the calibrated similarity.
- `VibeForgeSnapshot <outDir> [scale] [prompt] [sample|-] [vibe]` — renders every page to PNG.

## Project docs

`ARCHITECTURE.md` (how the code is laid out and the rules it follows), `docs/THIRD_PARTY.md` (third-party code, data
and models), `CLAUDE.md` (contributor rules, also read by coding assistants).

## Licence

MIT, see `LICENSE` and `NOTICE`. Copyright (c) 2026 Jaime Forero.
