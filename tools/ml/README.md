# tools/ml: training and export (dev only, never shipped)

D17 (PROGRAM 2026-10-13): Python tooling for our own models lives here and only here. Nothing in this folder is built
into the plug-in, copied into a pack's code, or run by the plug-in. Models reach the plug-in as compiled Core ML folders
(`.mlmodelc`) inside the AI pack (F-02), loaded by `Source/ml/ModelHost` (F-03) on a worker thread.

## Rules

- Clean-room: implement from papers and public documentation (`docs/THIRD_PARTY.md`, "Papers"). Never read or copy code
  under a non-commercial, GPL / AGPL or unknown licence that we reimplement.
- Data: only sources whose licence has been checked for this use (our own engine renders first). Never another
  synth's audio (measurement only).
- Every model gets a model card (data recipe and seed, metrics, the licence of every input) and a golden-input file:
  `<model>.golden.json` with a few inputs and the reference outputs from the training framework. The plug-in's tests
  run it through `ml::checkGolden` (`Tests/MlTests.cpp` shows how), so a conversion change that moves the outputs fails.
- Budgets on this Mac (D14): checkpoints and caches under 20 GB; long runs overnight.

## Layout

| Path | What |
|---|---|
| `requirements.txt` | Pinned training / export packages (PyTorch for MPS, coremltools, NumPy). Set up in C1 |
| `make_test_model.py` | Writes `Tests/fixtures/ml/tiny_dense.mlmodel` + golden JSON (no packages needed: the protobuf is encoded by hand) |
| `vfdataset.py` | Reads `VibeForgeDataset`'s stream (renders made on the fly by our engine; features computed in C++) |
| `train_toy_cutoff.py` | C1 toy model end to end: train (MPS) -> ML Program -> golden JSON -> compile + check through ModelHost -> card |
| `train_<model>.py`, `eval_<model>.py`, `cards/<model>.md` | One set per model (C1 onward) |
| `forge_agent/` | LLM-01: the local LLM agent harness (below): `agent.py` the CLI, `loop.py` budgets / step log / RAM sampler, `tools.py` the tools, `lms.py` LM Studio and the pin checks, `worker.py` the venv worker (CLAP, spectrograms), `pilot_a3b.py` the A3b pilot's tasks and judge; `pilot/` the accepted run's report and manifest |
| `blocklist_stress.py`, `blocklist_stress/` | ML-5: prompts from the local LLM that name blocked artists other ways, or collide with the short aliases; checked through the parser (`VibeForgeDataset --blocklist`), `REPORT.md` has the rates. The prompts keep artist names on purpose: evaluation text only, never training text |

## Set up (C1)

```bash
python3.11 -m venv tools/ml/.venv
tools/ml/.venv/bin/pip install -r tools/ml/requirements.txt
```

Python 3.11. Installed in C1 (2026-10-14): torch 2.4.0 (the newest coremltools 8.1 is tested with), coremltools 8.1,
numpy 1.26.4. A change goes through the ledger like any other. Build `VibeForgeDataset` first (`cmake --build build-dev`).

Text data (C3 prompts, B3 / B5 test sets, ML-5, the LLM builder program) comes from a local Apache-2.0 Qwen 3.5 9B model in LM Studio, pinned by its GGUF SHA-256 (`tools/ml/blocklist_stress.py`), called only at `http://127.0.0.1:1234`, never a cloud API and never from the plug-in (D20). Start it with `lms server start` and `lms load`, check the SHA-256 before a run, and `lms unload --all` after (and before any GPU training). The agent harness below does all of that itself.

## The agent harness (LLM-01, `forge_agent/`)

The local LLM proposes and our own code judges (D21). It is an OpenAI-compatible tool-calling loop against LM Studio at
`127.0.0.1:1234` only, with a step budget (LLM calls) and a time budget per task, every step in `steps.jsonl`, and a run
manifest (D23: the GGUF SHA-256, the projector's when vision is on, seeds, temperature, the system and user messages, and
every tool call and result). Standard library only; CLAP and spectrograms run in the venv worker. Build first
(`cmake --build build-dev --target VibeForgeDataset`) and quit Ableton Live and Logic: the harness refuses to start while
either runs.

```bash
python3 tools/ml/forge_agent/agent.py selftest
python3 tools/ml/forge_agent/agent.py pilot
python3 tools/ml/forge_agent/agent.py pilot --tasks 2 --steps 16 --seconds 360 --seed 100
python3 tools/ml/forge_agent/agent.py vision-check
```

- `selftest` needs no LM Studio: bad patches through the tools, every tool on good and bad input, the judge refusing a
  render on another clip than the target's, and the loop's budgets with a scripted stand-in for the model.
- `pilot` runs the A3b pilot: 20 tasks, unattended, about 2 hours (overnight is fine).
- `vision-check` shows the model one spectrogram (needs the projector's pinned SHA-256).

It starts the server and loads the model when needed (context 32768, recorded in the manifest), checks the GGUF's
SHA-256 against the pin before anything runs, and on exit, or when starting fails, runs `lms unload --all` (models loaded
before the run included) and stops the server if it was off. Requests go to `127.0.0.1:1234` through an opener with no
proxies, so a system or `HTTP_PROXY` setting cannot reroute them (D20). Runs write to `build-dev/forge_agent/<run>/`
(git-ignored): `steps.jsonl`, `manifest.json`, `REPORT.md`. Renders live in a per-task temporary folder that is deleted
when the task ends, and a new run first deletes any a killed run left, so no generated audio is kept. A task the
harness cannot run (its base render refused, a tool crashing) is recorded as `harness error` and the run goes on.
Judging a submitted render is the harness's time, kept off the model's clock (`judge_seconds`).

| Tool | Wraps | The model gets |
|---|---|---|
| `render_patch` | `VibeForgeDataset --render`: the generator's sound (or a preset / patch) with the edits, `offline::matchLoudness` + `guards::limitPeak`, the guards on the role's test phrase, then the A1 reference clip (always: the targets are measured on it, and the judge counts no other clip) | a render id with its measures, or why it was refused: silent, clipped (peak above -0.5 dBFS), NaN / Inf in the input or the audio, an unknown parameter or one the task does not allow, edits not inside `set` / `add`, a value beyond 1e6 either way, a WAV that could not be written |
| `measure` | `VibeForgeDataset --measure`: `tools/ProMetrics.h` at -18 LUFS, plus sub (30-80 Hz) and low-mid (80-250 Hz) against 20 Hz-20 kHz | sub_db, low_mid_db, centroid_hz, crest, correlation, LUFS, attack / decay from the guard render, guard pass / fail |
| `clap_score` | the pinned LAION-CLAP checkpoint (`convert_clap.py`'s hashes; the Hugging Face cache, offline) | the cosine, loudness-matched to -18 LUFS, only for renders whose guards pass; "unavailable" when the checkpoint is missing (the run continues) |
| `parse_prompt` | `VibeForgeDataset --parse` (`prompt::parse`, the artist blocklist) | intents, key / scale / BPM, the artist found, the text as shown, words the parse ignores |
| `compile_pattern` | `VibeForgeDataset --compile-pattern` (MiniNotation grammar 2) | hits, or the error and its column |
| `check_theory` | `VibeForgeDataset --check-theory` (`Source/theory`) | pass / fail with reasons: key, numerals as the plug-in writes them, voice leading, notes in the key |
| `spectrogram` | `worker.py` (numpy; the PNG written with zlib) | an image in the next message, only with `--vision` (a second opinion: numbers decide); logs and manifests keep its size, not the image |
| `submit` | the harness | the harness's verdict on the render, from our measures |

A task gives the model a base sound, the parameters it may change (`allow`) and the tools it needs. Loudness is always
matched, so louder never wins. To reuse it in a later item, call `loop.run_task` with your own task list, system
message, judge and tool subset (`tools.schemas([...])`), as `agent.py`'s `pilot` does with `pilot_a3b.py`'s tasks and
judge.

## Export

Convert with coremltools to an ML Program (`.mlpackage`), then compile on this Mac:
`ml::ModelHost::compile` (or `xcrun coremlcompiler compile` when Xcode is installed). The pack ships the
`.mlmodelc` folder with every file listed in its manifest with its SHA-256.
