#!/usr/bin/env python3
"""Builds the AI pack (F-02 format) from its sources: build-dev/packs/AI/ (and, with --install, a copy in
~/Music/VibeForge/Packs/AI, where the plug-in's pack scanner finds it).

Contents (each licence checked and listed in docs/THIRD_PARTY.md before it is added here):
- models/basic_pitch.mlmodelc - Spotify Basic Pitch (ICASSP 2022), Apache-2.0: the Core ML model the basic-pitch
  0.4.0 wheel ships (nmp.mlpackage), compiled on this Mac. Its LICENSE and NOTICE travel in licences/.
- models/sound_to_patch.mlmodelc - ours (C2, trained on our engine's renders: tools/ml/train_sound_to_patch.py); the
  package kept in Tests/fixtures/ml/ with its golden input.
- models/clap_audio.mlmodelc, models/clap_text.mlmodelc, clap/vocab.json, clap/merges.txt - LAION-CLAP HTSAT unfused
  (B3; laion/clap-htsat-unfused at a pinned revision, Apache-2.0 per its model card), converted to fp16 ML Programs by
  tools/ml/convert_clap.py (run here when tools/ml/cache/clap/ is empty). The Apache-2.0 text and a NOTICE saying what we
  changed travel in licences/.

Usage: tools/ml/.venv/bin/python tools/ml/build_ai_pack.py [--install]
"""
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import zipfile

import vfdataset

REPO = vfdataset.REPO
CACHE = os.path.join(REPO, "tools", "ml", "cache")
OUT = os.path.join(REPO, "build-dev", "packs", "AI")
BASIC_PITCH = "basic-pitch==0.4.0"
VERSION = "1.2"


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def basic_pitch_sources():
    os.makedirs(CACHE, exist_ok=True)
    wheels = [f for f in os.listdir(CACHE) if f.startswith("basic_pitch-0.4.0") and f.endswith(".whl")]
    if not wheels:
        subprocess.run([sys.executable, "-m", "pip", "download", BASIC_PITCH, "--no-deps", "--disable-pip-version-check",
                        "-d", CACHE], check=True)
        wheels = [f for f in os.listdir(CACHE) if f.startswith("basic_pitch-0.4.0") and f.endswith(".whl")]
    unpacked = os.path.join(CACHE, "basic_pitch-0.4.0")
    if not os.path.isdir(unpacked):
        with zipfile.ZipFile(os.path.join(CACHE, wheels[0])) as z:
            z.extractall(unpacked)
    return (os.path.join(unpacked, "basic_pitch", "saved_models", "icassp_2022", "nmp.mlpackage"),
            os.path.join(unpacked, "basic_pitch-0.4.0.dist-info", "LICENSE"),
            os.path.join(unpacked, "basic_pitch-0.4.0.dist-info", "NOTICE"))


def clap_sources():
    clap = os.path.join(CACHE, "clap")
    names = ("clap_audio.mlpackage", "clap_text.mlpackage", "vocab.json", "merges.txt")
    if not all(os.path.exists(os.path.join(clap, n)) for n in names):
        subprocess.run([sys.executable, os.path.join(os.path.dirname(__file__), "convert_clap.py")], check=True)
    return [os.path.join(clap, n) for n in names]


CLAP_NOTICE = """LAION-CLAP (HTSAT audio encoder, unfused; RoBERTa text encoder)
Source: https://huggingface.co/laion/clap-htsat-unfused, revision 8fa0f1c6d0433df6e97c127f64b2a1d6c0dcda8a
Licence: Apache License 2.0 (the model card's licence; full text in clap-LICENSE.txt).
Paper: Wu, Chen, Zhang, Hui, Berg-Kirkpatrick, Dubnov, "Large-scale Contrastive Language-Audio Pretraining with
Feature Fusion and Keyword-to-Caption Augmentation", ICASSP 2023. Credit: LAION.

Changes made by Prismatic Forge (Apache-2.0 section 4(b)): the audio and text encoders with their projections were
converted to Core ML ML Programs with float16 weights (coremltools 8.1); HTSAT's bicubic resize of the mel frames is
applied as an equivalent fixed matrix, and the text encoder's attention mask is scaled to fit float16. vocab.json and
merges.txt are the checkpoint's tokenizer files, unchanged.
"""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--install", action="store_true")
    args = ap.parse_args()

    package, licence, notice = basic_pitch_sources()
    shutil.rmtree(OUT, ignore_errors=True)
    os.makedirs(os.path.join(OUT, "models"))
    os.makedirs(os.path.join(OUT, "licences"))
    # Compile with the plug-in's own ModelHost (Core ML on this Mac), then rename.
    tmp = os.path.join(REPO, "build-dev", "packs", "compile")
    out = subprocess.run([vfdataset.TOOL, "--compile", package, tmp], capture_output=True, text=True, check=True).stdout.strip()
    shutil.move(out, os.path.join(OUT, "models", "basic_pitch.mlmodelc"))
    ours = os.path.join(REPO, "Tests", "fixtures", "ml", "sound_to_patch.mlpackage")
    out = subprocess.run([vfdataset.TOOL, "--compile", ours, tmp], capture_output=True, text=True, check=True).stdout.strip()
    shutil.move(out, os.path.join(OUT, "models", "sound_to_patch.mlmodelc"))
    audio, text, vocab, merges = clap_sources()
    for name, src in (("clap_audio", audio), ("clap_text", text)):
        out = subprocess.run([vfdataset.TOOL, "--compile", src, tmp], capture_output=True, text=True, check=True).stdout.strip()
        shutil.move(out, os.path.join(OUT, "models", name + ".mlmodelc"))
    os.makedirs(os.path.join(OUT, "clap"))
    shutil.copy(vocab, os.path.join(OUT, "clap", "vocab.json"))
    shutil.copy(merges, os.path.join(OUT, "clap", "merges.txt"))
    shutil.copy(os.path.join(os.path.dirname(__file__), "licences", "Apache-2.0.txt"), os.path.join(OUT, "licences", "clap-LICENSE.txt"))
    with open(os.path.join(OUT, "licences", "clap-NOTICE.txt"), "w") as f:
        f.write(CLAP_NOTICE)
    shutil.copy(licence, os.path.join(OUT, "licences", "basic-pitch-LICENSE.txt"))
    shutil.copy(notice, os.path.join(OUT, "licences", "basic-pitch-NOTICE.txt"))
    with open(os.path.join(OUT, "README.txt"), "w") as f:
        f.write("Prismatic Forge AI pack. Copy this folder to ~/Music/VibeForge/Packs/AI and press Settings > Scan packs.\n"
                "Third-party models and their licences: see licences/.\n")

    files = []
    for root, _, names in os.walk(OUT):
        for name in sorted(names):
            path = os.path.join(root, name)
            rel = os.path.relpath(path, OUT).replace(os.sep, "/")
            if rel in ("manifest.json", "README.txt") or name.startswith("."):
                continue
            files.append({"path": rel, "sha256": sha256(path)})
    manifest = {
        "schemaVersion": 1, "id": "ai", "name": "AI", "version": VERSION, "minPluginVersion": "0.2.0",
        "files": sorted(files, key=lambda e: e["path"]),
        "licences": [{"name": "Basic Pitch (Spotify)", "licence": "Apache-2.0", "ledger": "Basic Pitch (Spotify)"},
                     {"name": "Sound -> patch network (ours)", "licence": "ours", "ledger": "Our own engine renders"},
                     {"name": "LAION-CLAP HTSAT (unfused)", "licence": "Apache-2.0",
                      "ledger": "LAION-CLAP HTSAT (unfused) checkpoint"}],
    }
    with open(os.path.join(OUT, "manifest.json"), "w") as f:
        json.dump(manifest, f, indent=1)
    print(f"AI pack {VERSION}: {len(files)} files -> {OUT}")

    if args.install:
        dest = os.path.join(os.path.expanduser("~"), "Music", "VibeForge", "Packs", "AI")
        shutil.rmtree(dest, ignore_errors=True)
        shutil.copytree(OUT, dest)
        print("installed ->", dest)


if __name__ == "__main__":
    main()
