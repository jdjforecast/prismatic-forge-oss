#!/usr/bin/env python3
"""B3: LAION-CLAP (HTSAT, unfused) -> two Core ML ML Programs for the AI pack, plus the golden files the plug-in's tests
check its own C++ front ends against (log-mel, tokenizer) and the converted models against (embeddings).

Checkpoint: huggingface.co/laion/clap-htsat-unfused at the pinned revision below; model card licence Apache-2.0
(docs/THIRD_PARTY.md). Every file is checked against its SHA-256 before it is used. The reference implementation is
Hugging Face transformers 4.44.2 (Apache-2.0, dev only: its own ledger row); nothing from it ships.

Outputs (tools/ml/cache/clap/, git-ignored; build_ai_pack.py compiles them into the pack):
- clap_audio.mlpackage: `mel` (1, 1, 1001, 64) float32 log-mel, as ClapFeatureExtractor makes it (48 kHz, 10 s,
  repeat-padded, Slaney mel 50 Hz - 14 kHz, dB) -> `embedding` (1, 512), unit length.
- clap_text.mlpackage: `input_ids`, `attention_mask` (1, 77) int32 (RoBERTa byte-level BPE, <s> ... </s>, <pad> = 1)
  -> `embedding` (1, 512), unit length.
- vocab.json, merges.txt: the tokenizer's files, shipped in the pack for the plug-in's C++ tokenizer.
Golden files (Tests/fixtures/ml/): clap_mel.golden.json, clap_tokens.golden.json, clap_audio.golden.json,
clap_text.golden.json.

Usage: tools/ml/.venv/bin/python tools/ml/convert_clap.py [--golden-only]
"""
import argparse
import hashlib
import json
import os
import shutil
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
CACHE = os.path.join(HERE, "cache", "clap")
FIXTURES = os.path.join(REPO, "Tests", "fixtures", "ml")

MODEL = "laion/clap-htsat-unfused"
REVISION = "8fa0f1c6d0433df6e97c127f64b2a1d6c0dcda8a"
# SHA-256 of every file used (the weights' value is also the hub's LFS hash; the others match the hub's git blob ids).
FILES = {
    "config.json": "9efb9557bc804f2ca6e394486af2e45dfed0b18554909735a99c6220b84e4288",
    "preprocessor_config.json": "9739f58296aa6f9ac18008fd0150fb2649bc554985fbde86d0a4041c882ac753",
    "pytorch_model.bin": "1cd3c601bc4afe0fa87be3de4c13dd2cfadd249fac1e29acf74a9b296c3219bb",
    "vocab.json": "ed19656ea1707df69134c4af35c8ceda2cc9860bf2c3495026153a133670ab5e",
    "merges.txt": "fe36cab26d4f4421ed725e10a2e9ddb7f799449c603a96e7f29b5a3c82a95862",
    "tokenizer.json": "77ef92283d67f0d97e1454909a964afcbfa2019f0fb9f18f8e88d5c25c3ba729",
    "tokenizer_config.json": "377f91458f7729a4574a84c77bdce67dbc3c58c1a345a29bbf8c4eb1307948a3",
    "special_tokens_map.json": "06e405a36dfe4b9604f484f6a1e619af1a7f7d09e34a8555eb0b77b66318067f",
}

SR = 48000
SAMPLES = 480000                # 10 s
FRAMES = 1001
MELS = 64
TEXT_LEN = 77                   # LAION-CLAP's text length


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def checkpoint():
    """The pinned snapshot (downloaded once into the Hugging Face cache), every file checked."""
    from huggingface_hub import snapshot_download
    path = snapshot_download(MODEL, revision=REVISION, allow_patterns=list(FILES))
    for name, want in FILES.items():
        got = sha256(os.path.join(path, name))
        if got != want:
            sys.exit(f"{name}: SHA-256 {got} is not the pinned {want}")
    return path


# ---- deterministic test signals (the C++ tests make the same ones: Tests/ClapTests.cpp) ---------------------------
def test_signal(kind, n):
    """float32 mono. Computed in float64 like the C++ side, then rounded once."""
    t = np.arange(n, dtype=np.float64) / SR
    if kind == "tone":
        x = 0.5 * np.sin(2 * np.pi * 220.0 * t) * np.exp(-t) \
            + 0.3 * np.sin(2 * np.pi * 3520.0 * t + 0.5 * np.sin(2 * np.pi * 5.0 * t))
    elif kind == "noise":
        # 32-bit LCG (Numerical Recipes), uniform in [-1, 1), shaped by a decay
        state = 12345
        vals = np.empty(n, dtype=np.float64)
        for i in range(n):
            state = (1664525 * state + 1013904223) & 0xFFFFFFFF
            vals[i] = state / 2147483648.0 - 1.0
        x = 0.25 * vals * np.exp(-3.0 * t)
    elif kind == "chord":
        x = sum(0.2 * np.sign(np.sin(2 * np.pi * f * t)) for f in (130.81, 155.56, 196.0)) * np.minimum(1.0, t / 0.05)
    else:
        raise ValueError(kind)
    return x.astype(np.float32)


SIGNALS = [("tone", 96480), ("noise", 17760), ("chord", 480000)]


# ---- conversion -----------------------------------------------------------------------------------------------------
def load(path):
    import torch
    from transformers import ClapModel
    model = ClapModel.from_pretrained(path, torch_dtype=torch.float32)
    model.eval()
    return model


def bicubic_matrix(n_in, n_out):
    """HTSAT stretches the 1001 mel frames to 1024 with bicubic interpolation (align_corners): a fixed linear map,
    applied here as a matrix so the converted graph needs no bicubic op."""
    import torch
    eye = torch.eye(n_in, dtype=torch.float64).reshape(1, 1, n_in, n_in)
    return torch.nn.functional.interpolate(eye, (n_out, n_in), mode="bicubic", align_corners=True)[0, 0].float()


def wrappers(model):
    import torch
    from torch import nn

    encoder = model.audio_model.audio_encoder
    spec_width = int(encoder.spec_size * encoder.freq_ratio)
    stretch = bicubic_matrix(FRAMES, spec_width)

    def reshape_mel2img(x):
        x = torch.matmul(stretch, x)                         # (B, 1, 1024, 64), exactly the bicubic resize
        b, c, t, f = x.shape
        x = x.reshape(b, c * encoder.freq_ratio, t // encoder.freq_ratio, f)
        x = x.permute(0, 1, 3, 2).contiguous()
        return x.reshape(b, c, f * encoder.freq_ratio, t // encoder.freq_ratio)

    class Audio(nn.Module):
        def __init__(self):
            super().__init__()
            self.audio = model.audio_model
            self.projection = model.audio_projection

        def forward(self, mel):
            pooled = self.audio(input_features=mel).pooler_output
            e = self.projection(pooled)
            return e / torch.linalg.vector_norm(e, dim=-1, keepdim=True)

    class Text(nn.Module):
        def __init__(self):
            super().__init__()
            self.text = model.text_model
            self.projection = model.text_projection

        def forward(self, input_ids, attention_mask):
            ids = input_ids.to(torch.int32)
            notPad = (ids != 1).to(torch.int32)
            positions = torch.cumsum(notPad, dim=1).to(torch.int32) * notPad + 1    # RoBERTa: pads sit at padding_idx
            hidden = self.text.embeddings(input_ids=ids, position_ids=positions, token_type_ids=torch.zeros_like(ids))
            # An additive mask that fp16 can hold (transformers' finfo(float32).min would be -inf, and 0 * -inf = NaN).
            bias = (1.0 - attention_mask.to(torch.float32))[:, None, None, :] * -10000.0
            states = self.text.encoder(hidden, attention_mask=bias)[0]
            e = self.projection(self.text.pooler(states))
            return e / torch.linalg.vector_norm(e, dim=-1, keepdim=True)

    return Audio().eval(), Text().eval(), reshape_mel2img


def tokenize(tokenizer, text):
    enc = tokenizer(text, padding="max_length", truncation=True, max_length=TEXT_LEN, return_tensors="np")
    return enc["input_ids"].astype(np.int32), enc["attention_mask"].astype(np.int32)


def convert(model, path):
    import coremltools as ct
    import torch
    from transformers import AutoFeatureExtractor, AutoTokenizer

    fe = AutoFeatureExtractor.from_pretrained(path)
    tok = AutoTokenizer.from_pretrained(path)
    audio, text, reshape = wrappers(model)

    # The matrix resize against transformers' own path, before anything is traced.
    mel = torch.from_numpy(fe(test_signal("tone", 96480), sampling_rate=SR, return_tensors="np")["input_features"]).float()
    with torch.no_grad():
        ref = model.get_audio_features(input_features=mel)
        model.audio_model.audio_encoder.reshape_mel2img = reshape
        ours = audio(mel)
    print(f"audio wrapper vs transformers: max |diff| {float((ref - ours).abs().max()):.2e}")

    ids, mask = tokenize(tok, "a dark techno bass")
    with torch.no_grad():
        ref = model.get_text_features(input_ids=torch.from_numpy(ids).long(), attention_mask=torch.from_numpy(mask).long())
        ours = text(torch.from_numpy(ids), torch.from_numpy(mask))
    print(f"text wrapper vs transformers: max |diff| {float((ref - ours).abs().max()):.2e}")

    os.makedirs(CACHE, exist_ok=True)
    with torch.no_grad():
        traced_audio = torch.jit.trace(audio, mel)
        traced_text = torch.jit.trace(text, (torch.from_numpy(ids), torch.from_numpy(mask)))

    common = dict(convert_to="mlprogram", compute_precision=ct.precision.FLOAT16,
                  minimum_deployment_target=ct.target.macOS14)
    ml_audio = ct.convert(traced_audio, inputs=[ct.TensorType(name="mel", shape=(1, 1, FRAMES, MELS), dtype=np.float32)],
                          outputs=[ct.TensorType(name="embedding", dtype=np.float32)], **common)
    ml_audio.short_description = "LAION-CLAP HTSAT (unfused) audio encoder: log-mel -> unit embedding (Apache-2.0)"
    ml_audio.save(os.path.join(CACHE, "clap_audio.mlpackage"))
    ml_text = ct.convert(traced_text, inputs=[ct.TensorType(name="input_ids", shape=(1, TEXT_LEN), dtype=np.int32),
                                              ct.TensorType(name="attention_mask", shape=(1, TEXT_LEN), dtype=np.int32)],
                         outputs=[ct.TensorType(name="embedding", dtype=np.float32)], **common)
    ml_text.short_description = "LAION-CLAP RoBERTa text encoder: BPE ids -> unit embedding (Apache-2.0)"
    ml_text.save(os.path.join(CACHE, "clap_text.mlpackage"))
    for name in ("vocab.json", "merges.txt"):
        shutil.copy(os.path.join(path, name), os.path.join(CACHE, name))

    # Core ML (fp16, CPU + Neural Engine) against PyTorch (fp32).
    for units in (ct.ComputeUnit.CPU_AND_NE,):
        a = ct.models.MLModel(os.path.join(CACHE, "clap_audio.mlpackage"), compute_units=units)
        t = ct.models.MLModel(os.path.join(CACHE, "clap_text.mlpackage"), compute_units=units)
        for kind, n in SIGNALS:
            m = fe(test_signal(kind, n), sampling_rate=SR, return_tensors="np")["input_features"].astype(np.float32)
            with torch.no_grad():
                r = audio(torch.from_numpy(m)).numpy()[0]
            c = a.predict({"mel": m})["embedding"][0]
            print(f"  audio {kind:6s} cos(coreml, torch) {float(np.dot(c, r)):.5f}  max |diff| {float(np.abs(c - r).max()):.4f}")
        for s in ("a dark techno bass", "warm dreamy pad with lots of reverb"):
            i, k = tokenize(tok, s)
            with torch.no_grad():
                r = text(torch.from_numpy(i), torch.from_numpy(k)).numpy()[0]
            c = t.predict({"input_ids": i, "attention_mask": k})["embedding"][0]
            print(f"  text  {s[:20]:20s} cos(coreml, torch) {float(np.dot(c, r)):.5f}  max |diff| {float(np.abs(c - r).max()):.4f}")
    return audio, text


# ---- golden files ---------------------------------------------------------------------------------------------------
GOLDEN_TEXTS = [
    "a dark techno bass", "warm dreamy pad with lots of reverb", "bajo oscuro de reggaeton", "pad cálido y soñador",
    "Very BRIGHT punchy UKG stab, 130 bpm!", "808 deslizante estilo drill", "it's a 'detuned' saw-lead (90s)",
    "  two  spaces\tand a tab\n", "ñandú über café naïve", "",
]


def corpus():
    texts = list(GOLDEN_TEXTS)
    with open(os.path.join(REPO, "Tests", "fixtures", "prompts.tsv"), encoding="utf-8") as f:
        for line in f:
            if line.strip() and not line.startswith("#"):
                texts.append(line.split("\t")[0])
    return texts


def golden(model, path, audio, text):
    import torch
    from transformers import AutoFeatureExtractor, AutoTokenizer
    fe = AutoFeatureExtractor.from_pretrained(path)
    tok = AutoTokenizer.from_pretrained(path)

    def dump(name, obj):
        with open(os.path.join(FIXTURES, name), "w") as f:
            json.dump(obj, f, separators=(",", ":"))
        print("wrote", name, os.path.getsize(os.path.join(FIXTURES, name)), "bytes")

    # Log-mel: every 20th frame of each test signal (plus the frame mean of all 64 bins), from ClapFeatureExtractor.
    cases = []
    mels = {}
    for kind, n in SIGNALS:
        m = fe(test_signal(kind, n), sampling_rate=SR, return_tensors="np")["input_features"][0, 0]
        mels[kind] = m.astype(np.float32)
        cases.append({"signal": kind, "samples": n, "frames": list(range(0, FRAMES, 20)),
                      "mel": [[round(float(v), 4) for v in m[i]] for i in range(0, FRAMES, 20)],
                      "mean": [round(float(v), 4) for v in m.mean(axis=0)]})
    dump("clap_mel.golden.json", {"sampleRate": SR, "frames": FRAMES, "mels": MELS, "cases": cases})

    # Tokenizer: ids for the prompt corpus and some awkward strings (without padding).
    toks = []
    for s in corpus():
        ids = tok(s, truncation=True, max_length=TEXT_LEN)["input_ids"]
        toks.append({"text": s, "ids": ids})
    dump("clap_tokens.golden.json", {"maxLength": TEXT_LEN, "cases": toks})

    # Embeddings from PyTorch (fp32): audio from the same mel as above, text from the ids above.
    acases = []
    for kind, n in SIGNALS:
        with torch.no_grad():
            e = audio(torch.from_numpy(mels[kind][None, None])).numpy()[0]
        acases.append({"signal": kind, "samples": n, "embedding": [round(float(v), 6) for v in e]})
    dump("clap_audio.golden.json", {"cases": acases})
    tcases = []
    for s in GOLDEN_TEXTS[:6]:
        i, k = tokenize(tok, s)
        with torch.no_grad():
            e = text(torch.from_numpy(i), torch.from_numpy(k)).numpy()[0]
        tcases.append({"text": s, "embedding": [round(float(v), 6) for v in e]})
    dump("clap_text.golden.json", {"cases": tcases})


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--golden-only", action="store_true", help="skip the Core ML export")
    args = ap.parse_args()
    import torch
    torch.manual_seed(0)
    path = checkpoint()
    model = load(path)
    if args.golden_only:
        audio, text, reshape = wrappers(model)
        model.audio_model.audio_encoder.reshape_mel2img = reshape
    else:
        audio, text = convert(model, path)
    golden(model, path, audio, text)


if __name__ == "__main__":
    main()
