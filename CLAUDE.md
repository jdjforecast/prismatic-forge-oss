# Prismatic Forge (formerly VibeForge): rules for contributors and coding assistants

Read `ARCHITECTURE.md` first (layout and the rules below, explained). Third-party code, data and models:
`docs/THIRD_PARTY.md`.

## Commands
- Build: `cmake --build build-dev` (configure once: `cmake -S . -B build-dev -G Ninja -DCMAKE_BUILD_TYPE=Release`;
  JUCE 9 in `external/JUCE`, see `README.md`)
- Unit tests: `./build-dev/VibeForgeTests_artefacts/Release/VibeForgeTests` (exit 0 = pass)
- Headless (Linux, no GUI): `cmake -S . -B build-headless -DCMAKE_BUILD_TYPE=Release -DVF_HEADLESS=ON -DVF_WITH_ML=OFF`,
  `cmake --build build-headless`, then `./build-headless/VibeForgeTests_artefacts/Release/VibeForgeTests`. Engine code
  must keep building there: no Objective-C or Apple-only headers outside `#if VF_WITH_ML` and the plug-in / UI sources
- Param golden test: `./build-dev/VibeForgeTests_artefacts/Release/VibeForgeTests Prismatic`; after appending params only:
  `VF_UPDATE_GOLDEN=1 ./build-dev/VibeForgeTests_artefacts/Release/VibeForgeTests Prismatic`
- pluginval: `tools/pluginval.app/Contents/MacOS/pluginval --strictness-level 10 --validate-in-process <installed .vst3 / .component>`
- auval: `auval -v aumu Vfg1 Vbfg`
- VST3 vs AU null test: `./build-dev/VibeForgeNullTest_artefacts/Release/VibeForgeNullTest`
- Data check: `python3 tools/gen_v3/validate_data.py docs/gen_v3`
- SQ harness: `./build-dev/VibeForgeSQ_artefacts/Release/VibeForgeSQ` (~6 s, writes `build-dev/sq_report.csv`;
  `--only <prefix>` for one group). Compare with `docs/SQ_BASELINE.csv`; CPU and generation times depend on the machine.
  Some rows measure against a local reference library that is not part of the repository; they are skipped without it
- Review: run the `vibeforge-reviewer` agent (`.claude/agents/`) and fix Critical and Important findings before merging.

## Always
- One change per branch, with a description of what changed, how it was verified, and the risks.
- Existing code wins over any document for parameter IDs, order, ranges, choice lists, state format and plugin codes.
- New parameters are appended only, version hint 2, **non-automatable** unless there is a reason (few host slots left).
- Colours, fonts and sizes come from `Source/ui/Theme.h` only.
- Every number shown in the UI is real (measured or a parameter value). No artist names in the UI.
- Sound-quality claims need numbers from the SQ harness (`VibeForgeSQ`).

## Audio thread (`processBlock` and everything it calls)
- No allocation, no locks, no I/O, no logging, no Objective-C, no Core ML, no UI calls.
- `juce::ScopedNoDenormals`, bounded loops, sample-rate-derived coefficients, smoothed parameters.
- Buffers, voices and oversamplers are allocated in `prepareToPlay`.

## Never
- Add model inference code. This copy has no `Source/ml` and builds with `VF_WITH_ML=OFF`; model training and dataset
  generation are not part of it either.
- Call a language model from `Source/`.
- Use a model, dataset or sample source whose licence doesn't allow this use (list it in `docs/THIRD_PARTY.md`); never
  read or copy non-commercial / GPL / unknown-licence code you reimplement (clean-room from papers); never decompile
  other plug-ins or use their audio.
- Add network calls or third-party dependencies without discussing it first.
- Rename, reorder or delete an existing parameter.
- Change the frozen saved-set fixtures (`Tests/fixtures/sets`) or their digest without saying why: it breaks saved
  Live / Logic projects.

## Ask the maintainer when
- A change would break saved Live / Logic projects.
- Docs and code disagree on behaviour.
