#!/usr/bin/env python3
"""The agent's venv tools (tools/ml/.venv: torch, numpy, transformers - their ledger rows): CLAP scores and spectrogram
PNGs. A persistent process: one JSON request per stdin line, one JSON answer per stdout line, so the CLAP model loads once.

  {"op": "ping"}                                           -> {"ok": true, "clap": true | false, "why": ...}
  {"op": "clap", "wav": path, "text": t, "lufs": x}        -> {"ok": true, "score": cosine, "gain_db": g}
  {"op": "spectrogram", "wav": path, "png": path}          -> {"ok": true, "png": path, "width": w, "height": h}

CLAP: the pinned LAION-CLAP HTSAT-unfused checkpoint (docs/LICENSES_AI.md; every file's SHA-256 checked by
tools/ml/convert_clap.py's checkpoint()), read from the Hugging Face cache with the hub offline: nothing is downloaded.
Without it, "clap" answers {"ok": false, "error": ...} and the agent runs on without CLAP. Every score is loudness-matched
first: the audio is brought to -18 LUFS (the render's measured loudness, `lufs`) before the encoder sees it, so a louder
render never scores higher. The encoder reads the first 10 s at 48 kHz (no random crop).
"""
import json
import os
import struct
import sys
import zlib

os.environ["HF_HUB_OFFLINE"] = "1"            # the cache only: no network call (tools/ml rule)
os.environ["TRANSFORMERS_OFFLINE"] = "1"
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

import numpy as np  # noqa: E402

TARGET_LUFS = -18.0
SR = 48000
CLAP_SAMPLES = 480000


def read_wav(path):
    """float32 / PCM16 / PCM24 / PCM32 WAV -> (float32 [frames, channels], rate)."""
    data = open(path, "rb").read()
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise ValueError("not a WAV file")
    pos, fmt, raw = 12, None, None
    while pos + 8 <= len(data):
        cid, size = data[pos:pos + 4], struct.unpack("<I", data[pos + 4:pos + 8])[0]
        body = data[pos + 8:pos + 8 + size]
        if cid == b"fmt ":
            tag, ch, rate, _, _, bits = struct.unpack("<HHIIHH", body[:16])
            if tag == 0xFFFE and len(body) >= 26:
                tag = struct.unpack("<H", body[24:26])[0]
            fmt = (tag, ch, rate, bits)
        elif cid == b"data":
            raw = body
        pos += 8 + size + (size & 1)
    if fmt is None or raw is None:
        raise ValueError("no fmt or data chunk")
    tag, ch, rate, bits = fmt
    if tag == 3 and bits == 32:
        x = np.frombuffer(raw, dtype="<f4")
    elif tag == 1 and bits == 16:
        x = np.frombuffer(raw, dtype="<i2").astype(np.float32) / 32768.0
    elif tag == 1 and bits == 32:
        x = np.frombuffer(raw, dtype="<i4").astype(np.float32) / 2147483648.0
    elif tag == 1 and bits == 24:
        b = np.frombuffer(raw[:len(raw) // 3 * 3], dtype=np.uint8).reshape(-1, 3).astype(np.int32)
        x = ((b[:, 0] | (b[:, 1] << 8) | (b[:, 2] << 16)) << 8 >> 8).astype(np.float32) / 8388608.0
    else:
        raise ValueError(f"unsupported WAV format {tag} / {bits} bits")
    return x[:len(x) // ch * ch].reshape(-1, ch), rate


class Clap:
    def __init__(self):
        self.model = self.processor = None
        self.why = ""
        self.texts = {}
        try:
            import torch
            from transformers import ClapModel, ClapProcessor
            import convert_clap                                       # tools/ml: the pin and the hash check
            path = convert_clap.checkpoint()
            torch.manual_seed(0)
            self.torch = torch
            self.model = ClapModel.from_pretrained(path, torch_dtype=torch.float32).eval()
            self.processor = ClapProcessor.from_pretrained(path)
            self.revision = convert_clap.REVISION
        except SystemExit as e:                                       # checkpoint(): a hash mismatch
            self.why = f"CLAP checkpoint failed its hash check: {e}"
        except Exception as e:                                        # not in the cache, packages missing
            self.why = f"CLAP unavailable: {type(e).__name__}: {e}"

    def text(self, t):
        if t not in self.texts:
            with self.torch.no_grad():
                inp = self.processor(text=[t], return_tensors="pt", padding=True)
                e = self.model.get_text_features(**inp)[0]
                self.texts[t] = e / e.norm()
        return self.texts[t]

    def score(self, wav, text, lufs):
        x, rate = read_wav(wav)
        if rate != SR:
            raise ValueError(f"{rate} Hz: CLAP reads 48 kHz renders")
        if not np.isfinite(x).all():
            raise ValueError("non-finite samples")
        gain_db = TARGET_LUFS - float(lufs)
        mono = x.mean(axis=1).astype(np.float64) * 10.0 ** (gain_db / 20.0)
        mono = mono[:CLAP_SAMPLES].astype(np.float32)
        with self.torch.no_grad():
            inp = self.processor(audios=[mono], sampling_rate=SR, return_tensors="pt")
            a = self.model.get_audio_features(**inp)[0]
            a = a / a.norm()
            return float((a * self.text(text)).sum()), gain_db


def png(path, rgb):
    """Writes an 8-bit RGB PNG (zlib + struct, no imaging package)."""
    h, w, _ = rgb.shape
    raw = b"".join(b"\x00" + rgb[y].tobytes() for y in range(h))

    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body) & 0xFFFFFFFF)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def spectrogram(wav, out, width=640, height=256, seconds=12.0):
    """Log-frequency spectrogram (30 Hz-16 kHz, 80 dB range) of the first `seconds`, as a heat-map PNG."""
    x, rate = read_wav(wav)
    mono = x.mean(axis=1)[:int(seconds * rate)]
    n, hop = 2048, max(1, (len(mono) - 2048) // width)
    win = np.hanning(n)
    frames = [np.abs(np.fft.rfft(mono[i:i + n] * win)) ** 2 for i in range(0, max(1, len(mono) - n), hop)][:width]
    s = np.array(frames).T + 1e-12                                     # [bins, frames]
    freqs = np.fft.rfftfreq(n, 1.0 / rate)
    rows = np.geomspace(30.0, min(16000.0, rate / 2), height)
    idx = np.clip(np.searchsorted(freqs, rows), 1, len(freqs) - 1)
    db = 10.0 * np.log10(s[idx])[::-1]                                # high frequencies on top
    v = np.clip((db - (db.max() - 80.0)) / 80.0, 0.0, 1.0)
    rgb = np.stack([np.clip(3 * v, 0, 1), np.clip(3 * v - 1, 0, 1), np.clip(3 * v - 2, 0, 1)], axis=-1)
    rgb = (rgb * 255).astype(np.uint8)
    png(out, rgb)
    return rgb.shape[1], rgb.shape[0]


def main():
    clap = None
    for line in sys.stdin:
        if not line.strip():
            continue
        try:
            req = json.loads(line)
            op = req.get("op")
            if op in ("ping", "clap") and clap is None:
                clap = Clap()
            if op == "ping":
                out = {"ok": True, "clap": clap.model is not None, "why": clap.why,
                       "revision": getattr(clap, "revision", None)}
            elif op == "clap":
                if clap.model is None:
                    out = {"ok": False, "error": clap.why}
                else:
                    score, gain = clap.score(req["wav"], req["text"], req["lufs"])
                    out = {"ok": True, "score": round(score, 4), "gain_db": round(gain, 2)}
            elif op == "spectrogram":
                w, h = spectrogram(req["wav"], req["png"])
                out = {"ok": True, "png": req["png"], "width": w, "height": h}
            else:
                out = {"ok": False, "error": f"unknown op {op}"}
        except Exception as e:
            out = {"ok": False, "error": f"{type(e).__name__}: {e}"}
        sys.stdout.write(json.dumps(out) + "\n")
        sys.stdout.flush()


if __name__ == "__main__":
    main()
