#!/usr/bin/env python3
"""VOX-01: the optional "Vocals" pack (F-02 format) from the maintainer's ACE Studio renders.

Rules that bind (ACE Studio Terms of Use §2.2; docs/THIRD_PARTY.md, "Optional packs"):
- License Free singers only. Each singer's dated proof of its License Free label goes in <renders>/licences/ and
  travels in the pack.
- Audio only: no ACE software, interface or voice model goes in the pack.
- §2.2.4: the renders are never used to train or fine-tune a model. This tool only checks, slices and hashes them. It
  lives outside tools/ml/ on purpose, uses the Python standard library only and imports nothing from tools/ml/.

The plan below (singers, notes, syllables, grid) is the one source: the render list for the maintainer
(docs/VOCALS_RENDER_LIST.md), the optional MIDI files and the builder's checks all come from it.

Usage (system python3, no packages needed):
  python3 tools/vocals/build_vocals_pack.py --render-list docs/VOCALS_RENDER_LIST.md
  python3 tools/vocals/build_vocals_pack.py --midi build-dev/vocals/midi --singers <renders>/singers.json
  python3 tools/vocals/build_vocals_pack.py --build <renders> [--out build-dev/packs/Vocals]
  python3 tools/vocals/build_vocals_pack.py --self-test     # synthetic WAVs under build-dev/vocals-selftest
"""
import argparse
import datetime
import hashlib
import json
import math
import os
import random
import re
import shutil
import struct
import subprocess
import sys
from array import array
from dataclasses import dataclass, field

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BUILD = os.path.join(REPO, os.environ.get("BUILD", "build-dev"))
SNAPSHOT = os.path.join(BUILD, "VibeForgeSnapshot_artefacts", "Release", "VibeForgeSnapshot")
RENDER_LIST = os.path.join(REPO, "docs", "VOCALS_RENDER_LIST.md")

PACK_ID, PACK_NAME, VERSION, MIN_PLUGIN = "vocals", "Vocals", "1.0", "0.2.0"
LEDGER = "ACE Studio, License Free premade singers (Timedomain Inc.)"
TERMS = "ACE Studio Terms of Use (effective 2026-08-11) §2.2"
NO_TRAINING = "§2.2.4: these renders may not be used to train or tune any model"
LICENCE_TEXT = TERMS + ", License Free singer, audio only. " + NO_TRAINING + "."

# --- The plan ---------------------------------------------------------------------------------------------------------
RATE, BITS = 48000, 24
TEMPO = 120                                          # 4/4; a beat is 0.5 s
VOWELS = ["a", "e", "i", "o", "u"]                   # sung as Spanish vowels: pure, no glide
DYNAMICS = ["soft", "loud"]
# PROPOSED (B9 / EXP-21 name no notes): two chromatic octaves inside each voice's comfortable range, so B9's retune
# never moves a vowel more than 50 cents inside the range. Flagged in the render list for the maintainer.
RANGES = {"high": (57, 80), "low": (45, 68)}         # A3-G#5 and A2-G#4, 24 notes each
PITCHES = {"high": [60, 67, 74], "low": [48, 55, 62]}  # syllable takes, a fifth apart: C4 G4 D5 / C3 G3 D4
PITCH_NAMES = ["low", "mid", "high"]
SINGER_IDS = ["s1", "s2", "s3"]


@dataclass(frozen=True)
class Grid:
    seconds: float          # one slot per note
    note_on: float          # where the note starts in its slot
    note_len: float


VOWEL_GRID = Grid(4.0, 0.5, 2.0)                     # 2 bars a note: on beat 2, 4 beats long
SYLLABLE_GRID = Grid(2.0, 0.5, 1.0)                  # 1 bar a syllable: on beat 2, 2 beats long

ES_CONSONANTS = [  # id, Spanish spelling for a e i o u
    ("b", "ba be bi bo bu"), ("ch", "cha che chi cho chu"), ("d", "da de di do du"), ("f", "fa fe fi fo fu"),
    ("g", "ga gue gui go gu"), ("j", "ja je ji jo ju"), ("k", "ca que qui co cu"), ("l", "la le li lo lu"),
    ("m", "ma me mi mo mu"), ("n", "na ne ni no nu"), ("ny", "ña ñe ñi ño ñu"), ("p", "pa pe pi po pu"),
    ("r", "ra re ri ro ru"), ("s", "sa se si so su"), ("t", "ta te ti to tu"), ("y", "ya ye yi yo yu"),
]
EN_CONSONANTS = [  # id, spelling, ARPAbet
    ("b", "b", "B"), ("ch", "ch", "CH"), ("d", "d", "D"), ("dh", "th", "DH"), ("f", "f", "F"), ("g", "gh", "G"),
    ("h", "h", "HH"), ("j", "j", "JH"), ("k", "k", "K"), ("l", "l", "L"), ("m", "m", "M"), ("n", "n", "N"),
    ("p", "p", "P"), ("r", "r", "R"), ("s", "s", "S"), ("sh", "sh", "SH"), ("t", "t", "T"), ("th", "th", "TH"),
    ("v", "v", "V"), ("w", "w", "W"), ("y", "y", "Y"), ("z", "z", "Z"),
]
EN_VOWELS = {"a": ("ah", "AA"), "e": ("eh", "EH"), "i": ("ee", "IY"), "o": ("oh", "OW"), "u": ("oo", "UW")}

# --- Checks -----------------------------------------------------------------------------------------------------------
CLIP = 0.999            # any sample at or above this fraction of full scale (-0.009 dBFS) counts as clipped
SOUND_DB = -30.0        # each note's peak must reach this
SILENT_DB = -45.0       # a 10 ms block quieter than this is silence (gaps between notes)
END_DB = -60.0          # a slice ends after its last block above this
LEAD_QUIET = 0.15       # each slot's first 0.15 s is silent (the previous note has ended; the grid lines up)
TAIL_QUIET = 0.25       # and its last 0.25 s
RELEASE = 0.25          # a take runs at least this long past its last note-off (the export may stop before the slot ends)
LATE = 0.25             # the sound starts at most 0.25 s after the note's grid time
BLOCK = RATE // 100
FULL = float(1 << 31)   # decoded samples are scaled to 32-bit
PROOF_EXT = (".png", ".jpg", ".jpeg", ".pdf")
SAFE_NAME = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._ -]*$")


@dataclass
class Item:             # one note of a take
    midi: int
    lyric: str
    phonemes: str
    path: str           # where its slice goes in the pack
    meta: dict


@dataclass
class Take:             # one file the maintainer renders
    name: str
    singer: str
    kind: str
    lang: str
    grid: Grid
    items: list = field(default_factory=list)

    def seconds(self):
        return len(self.items) * self.grid.seconds

    def bars(self):
        return round(self.seconds() / (4 * 60.0 / TEMPO))


def note_name(midi):
    return ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"][midi % 12] + str(midi // 12 - 1)


def hz(midi):
    return 440.0 * 2 ** ((midi - 69) / 12)


def syllables(lang):
    out = []      # (id, consonant, vowel, lyric, phonemes)
    if lang == "es":
        for cid, spell in ES_CONSONANTS:
            for v, s in zip(VOWELS, spell.split()):
                out.append((cid + v, cid, v, s, ""))
    else:
        for cid, spell, arpa in EN_CONSONANTS:
            for v in VOWELS:
                out.append((cid + v, cid, v, spell + EN_VOWELS[v][0], arpa + " " + EN_VOWELS[v][1]))
    return out


def plan(singers, mini=False):
    """singers: [(id, voice)]. mini: a few notes per take, same grid and names (the self-test)."""
    takes = []
    for sid, voice in singers:
        lo, hi = RANGES[voice]
        notes = list(range(lo, hi + 1))[: 3 if mini else None]
        for v in VOWELS[: 2 if mini else None]:
            for d in DYNAMICS:
                t = Take(f"{sid}_vowel_{v}_{d}.wav", sid, "vowel", "es", VOWEL_GRID)
                for m in notes:
                    t.items.append(Item(m, v, "", f"{sid}/vowels/{v}_{d}_{m:03d}.wav",
                                        {"kind": "vowel", "lang": "es", "vowel": v, "dynamic": d}))
                takes.append(t)
        for lang in ("es", "en"):
            syl = syllables(lang)[: (2 if lang == "es" else 1) if mini else None]
            for pname, p in zip(PITCH_NAMES, PITCHES[voice]):
                t = Take(f"{sid}_{lang}_{pname}.wav", sid, "syllable", lang, SYLLABLE_GRID)
                for ident, c, v, lyric, ph in syl:
                    t.items.append(Item(p, lyric, ph, f"{sid}/{lang}/{ident}_{p:03d}.wav",
                                        {"kind": "syllable", "lang": lang, "syllable": ident, "consonant": c,
                                         "vowel": v, "pitch": pname}))
                takes.append(t)
    return takes


def estimate(takes):
    """Bytes: the renders as delivered (mono / stereo) and the pack (mono slices, nominal lengths)."""
    seconds = sum(t.seconds() for t in takes)
    slice_s = sum(len(t.items) * (t.grid.note_len + (0.15 if t.kind == "vowel" else 0.25)) for t in takes)
    bps = RATE * BITS // 8
    return {"takes": len(takes), "notes": sum(len(t.items) for t in takes), "render_s": seconds,
            "render_mono": seconds * bps, "render_stereo": 2 * seconds * bps, "pack": slice_s * bps}


def mb(n):
    return f"{n / 1e6:.0f} MB" if n >= 1e7 else f"{n / 1e6:.1f} MB"


# --- WAV --------------------------------------------------------------------------------------------------------------
def read_wav(path):
    """(rate, channels, bits, format, data bytes) or raises ValueError with what is wrong."""
    with open(path, "rb") as f:
        raw = f.read()
    if len(raw) < 12 or raw[:4] != b"RIFF" or raw[8:12] != b"WAVE":
        raise ValueError("not a WAV file")
    pos, fmt, data = 12, None, None
    while pos + 8 <= len(raw):
        cid, size = raw[pos:pos + 4], struct.unpack("<I", raw[pos + 4:pos + 8])[0]
        body = raw[pos + 8:pos + 8 + size]
        if cid == b"fmt ":
            if len(body) < 16:
                raise ValueError("fmt chunk too short")
            tag, ch, rate = struct.unpack("<HHI", body[:8])
            bits = struct.unpack("<H", body[14:16])[0]
            if tag == 0xFFFE and len(body) >= 26:
                tag = struct.unpack("<H", body[24:26])[0]      # WAVE_FORMAT_EXTENSIBLE: the sub-format's tag
            fmt = (tag, ch, rate, bits)
        elif cid == b"data":
            data = body
        pos += 8 + size + (size & 1)
    if fmt is None or data is None:
        raise ValueError("no fmt or data chunk")
    tag, ch, rate, bits = fmt
    return rate, ch, bits, ("float" if tag == 3 else "pcm" if tag == 1 else f"format {tag}"), data


def decode24(data, channels):
    """(mono samples scaled to 32-bit, peak of every channel before folding, channels identical). Stereo folds to
    mono (identical channels: the left one)."""
    n = len(data) // (3 * channels) * channels
    buf = bytearray(4 * n)
    buf[1::4], buf[2::4], buf[3::4] = data[0:3 * n:3], data[1:3 * n:3], data[2:3 * n:3]
    a = array("i")
    a.frombytes(bytes(buf))
    if sys.byteorder != "little":
        a.byteswap()
    peak = max(max(a), -min(a)) if len(a) else 0
    if channels == 1:
        return a, peak, True
    left, right = a[0::2], a[1::2]
    if left == right:
        return left, peak, True
    return array("i", ((x >> 1) + (y >> 1) for x, y in zip(left, right))), peak, False


def write_wav(path, samples, rate=RATE, channels=1, bits=BITS):
    """samples: array 'i' scaled to 32-bit, interleaved when channels > 1. 24- or 16-bit PCM."""
    if sys.byteorder == "little":
        b = samples.tobytes()
    else:
        swapped = array("i", samples)
        swapped.byteswap()
        b = swapped.tobytes()
    n = len(samples)
    if bits == 24:
        out = bytearray(3 * n)
        out[0::3], out[1::3], out[2::3] = b[1::4], b[2::4], b[3::4]
    else:
        out = bytearray(2 * n)
        out[0::2], out[1::2] = b[2::4], b[3::4]
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(out) + (len(out) & 1)) + b"WAVE")
        f.write(b"fmt " + struct.pack("<IHHIIHH", 16, 1, channels, rate, rate * channels * bits // 8,
                                      channels * bits // 8, bits))
        f.write(b"data" + struct.pack("<I", len(out)) + out)
        if len(out) & 1:
            f.write(b"\0")


def db(peak):
    return 20 * math.log10(peak / FULL) if peak > 0 else -200.0


def envelope(a):
    """Peak dBFS of each 10 ms block."""
    env = []
    for i in range(0, len(a), BLOCK):
        seg = a[i:i + BLOCK]
        env.append(db(max(max(seg), -min(seg))))
    return env


# --- Checking a render set ---------------------------------------------------------------------------------------------
def read_singers(renders, errors):
    path = os.path.join(renders, "singers.json")
    try:
        with open(path, encoding="utf-8") as f:
            doc = json.load(f)
    except (OSError, ValueError) as e:
        errors.append(f"singers.json: cannot read it ({e})")
        return []
    singers, seen = [], set()
    entries = doc.get("singers") if isinstance(doc, dict) else None
    if not isinstance(entries, list) or not 1 <= len(entries) <= 3 or not all(isinstance(s, dict) for s in entries):
        errors.append("singers.json: needs \"singers\": a list of 1-3 singers, each {\"id\", \"voice\", \"proof\"}")
        return []
    today = datetime.date.today()
    for s in entries:
        sid, voice, proof = s.get("id"), s.get("voice"), s.get("proof")
        if isinstance(proof, str):
            proof = proof.replace("\\", "/")
            parts = proof.split("/")
            if proof.startswith("/") or any(p in ("", ".", "..") or p.startswith(".") for p in parts):
                errors.append(f"singers.json: {sid}: proof {proof!r} must be a file inside licences/ (no '..', no "
                              "hidden names)")
                continue
        if sid not in SINGER_IDS or sid in seen:
            errors.append(f"singers.json: id must be one of {', '.join(SINGER_IDS)}, each once (got {sid!r})")
            continue
        seen.add(sid)
        if voice not in RANGES:
            errors.append(f"singers.json: {sid}: voice must be \"high\" or \"low\" (got {voice!r})")
            continue
        if not isinstance(proof, str) or not proof:
            errors.append(f"{sid}: no License Free proof named in singers.json (\"proof\": a file in licences/)")
            continue
        full = os.path.join(renders, "licences", proof)
        m = re.search(r"(\d{4}-\d{2}-\d{2})", os.path.basename(proof))
        if not os.path.isfile(full) or os.path.getsize(full) == 0:
            errors.append(f"{sid}: License Free proof licences/{proof} is missing or empty")
        elif not proof.lower().endswith(PROOF_EXT):
            errors.append(f"{sid}: proof licences/{proof} must be a screenshot or PDF ({', '.join(PROOF_EXT)})")
        elif m is None:
            errors.append(f"{sid}: proof licences/{proof} needs its date in the name (YYYY-MM-DD, the day it was taken)")
        else:
            try:
                taken = datetime.date.fromisoformat(m.group(1))
            except ValueError:
                taken = None
            if taken is None or taken > today:
                errors.append(f"{sid}: proof licences/{proof}: {m.group(1)} is not a real date up to today")
        singers.append((sid, voice, proof))
    return singers


def check_take(path, take, errors, warnings):
    """Returns (mono samples, envelope, peak dB) or None; appends what is wrong."""
    where = take.name
    try:
        rate, ch, bits, fmt, data = read_wav(path)
    except (OSError, ValueError, struct.error) as e:
        errors.append(f"{where}: {e}")
        return None
    bad = []
    if fmt != "pcm":
        bad.append(f"{fmt} samples (export {BITS}-bit PCM)")
    if rate != RATE:
        bad.append(f"sample rate {rate} Hz (needs {RATE})")
    if bits != BITS:
        bad.append(f"{bits}-bit (needs {BITS}-bit)")
    if ch not in (1, 2):
        bad.append(f"{ch} channels (needs mono or stereo)")
    if bad:
        errors.append(f"{where}: " + "; ".join(bad))
        return None
    a, peak_all, identical = decode24(data, ch)
    if peak_all >= CLIP * FULL:
        errors.append(f"{where}: clipped (a sample at full scale); lower the track volume in ACE and export again")
        return None
    if not identical:
        warnings.append(f"{where}: left and right differ (stereo effect or pan?); folded to mono")
    peak = max(max(a), -min(a)) if len(a) else 0
    g = take.grid
    need = (len(take.items) - 1) * g.seconds + g.note_on + g.note_len + RELEASE
    if len(a) < need * RATE:
        errors.append(f"{where}: {len(a) / RATE:.2f} s long, needs at least {need:.2f} s for {len(take.items)} notes on "
                      f"the grid (tempo {TEMPO}; export the range bar 1 to the end of bar {take.bars()})")
        return None
    full = int(round(take.seconds() * RATE))
    if len(a) < full:                          # the export stopped before the last slot's end: the rest is silence
        a.extend(array("i", [0]) * (full - len(a)))
    env = envelope(a)
    per_slot, bad_slots = int(round(g.seconds * 100)), []
    for i, item in enumerate(take.items):
        s0 = i * per_slot
        blocks = env[s0:s0 + per_slot]
        label = f"note {i + 1} ({item.lyric}, {note_name(item.midi)})"
        lead = blocks[:int(LEAD_QUIET * 100)]
        tail = blocks[per_slot - int(TAIL_QUIET * 100):]
        loud = max(blocks) if blocks else -200.0
        first = next((k for k, v in enumerate(blocks) if v >= SILENT_DB), None)
        if loud < SOUND_DB:
            bad_slots.append(f"{label} is silent or too quiet (peak {loud:.0f} dBFS)")
        elif max(lead) >= SILENT_DB:
            bad_slots.append(f"{label}: sound in the slot's first {LEAD_QUIET:.2f} s (the grid is off, or a breath)")
        elif tail and max(tail) >= SILENT_DB:
            bad_slots.append(f"{label}: still sounding at the end of its slot (the grid is off, or a note too long)")
        elif first is not None and first / 100 > g.note_on + LATE:
            bad_slots.append(f"{label}: starts {first / 100 - g.note_on:.2f} s late")
    after = env[len(take.items) * per_slot:]
    if after and max(after) >= SILENT_DB:
        bad_slots.append(f"sound after the last note ({len(take.items)} expected): extra notes?")
    if bad_slots:
        errors.append(f"{where}: " + "; ".join(bad_slots[:4]) + (f"; and {len(bad_slots) - 4} more" if len(bad_slots) > 4 else ""))
        return None
    if peak >= 10 ** (-1 / 20) * FULL:
        warnings.append(f"{where}: peak {db(peak):.1f} dBFS, close to clipping")
    return a, env, db(peak)


def slice_item(a, env, take, i):
    """(samples, note_on in the slice) for note i: from 10 ms before its first sound to 30 ms after its last."""
    g = take.grid
    per_slot = int(round(g.seconds * 100))
    blocks = env[i * per_slot:(i + 1) * per_slot]
    first = next(k for k, v in enumerate(blocks) if v >= SILENT_DB)
    while first > int(LEAD_QUIET * 100) and blocks[first - 1] >= END_DB:   # keep a soft consonant's start
        first -= 1
    last = max(k for k, v in enumerate(blocks) if v >= END_DB)
    start = i * int(round(g.seconds * RATE)) + max(0, first * BLOCK - RATE // 100)
    end = min(i * int(round(g.seconds * RATE)) + min(per_slot, last + 1) * BLOCK + 3 * RATE // 100,
              (i + 1) * int(round(g.seconds * RATE)), len(a))
    s = a[start:end]
    fade_in, fade_out = RATE // 500, RATE // 100
    for k in range(min(fade_in, len(s))):
        s[k] = int(s[k] * k / fade_in)
    for k in range(min(fade_out, len(s))):
        s[len(s) - 1 - k] = int(s[len(s) - 1 - k] * k / fade_out)
    note_on = (i * g.seconds + g.note_on) - start / RATE
    return s, note_on


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def build(renders, out, mini=False, quiet=False):
    """Checks the render set and writes the pack to `out`. Returns (ok, errors, report)."""
    errors, warnings = [], []
    renders = os.path.abspath(renders)
    out = os.path.abspath(out)
    if out == renders or out.startswith(renders + os.sep) or renders.startswith(out + os.sep):
        return False, ["--out and the render folder must not contain each other"], {}
    if os.path.lexists(out) and not is_vocals_pack(out):
        return False, [f"--out {out} exists and is not a Vocals pack; the builder only replaces a missing or empty "
                       "folder or an earlier Vocals pack (did you mean .../Packs/Vocals?)"], {}
    singers = read_singers(renders, errors)
    takes = plan([(s, v) for s, v, _ in singers], mini)
    expected = {t.name for t in takes}
    present = {n for n in os.listdir(renders) if not n.startswith(".")} if os.path.isdir(renders) else set()
    for name in sorted(expected - present):
        errors.append(f"{name}: missing")
    for name in sorted(present - expected - {"singers.json", "licences"}):
        sid = name.split("_")[0]
        hint = f" (singer {sid} is not in singers.json; add it with its License Free proof)" \
            if sid in SINGER_IDS and sid not in {s for s, _, _ in singers} else ""
        errors.append(f"{name}: not in the render list{hint}")
    licence_dir = os.path.join(renders, "licences")
    licence_files = []
    if os.path.isdir(licence_dir):
        for root, dirs, names in os.walk(licence_dir):
            dirs[:] = sorted(d for d in dirs if not d.startswith("."))
            for n in sorted(names):
                if n.startswith("."):
                    continue
                rel = os.path.relpath(os.path.join(root, n), licence_dir).replace(os.sep, "/")
                if not all(SAFE_NAME.match(part) for part in rel.split("/")):
                    errors.append(f"licences/{rel}: use letters, digits, '.', '_', '-' or spaces in names")
                elif rel.lower() == "notice-vocals.txt":
                    errors.append(f"licences/{rel}: the builder writes NOTICE-vocals.txt; rename yours")
                else:
                    licence_files.append(rel)
    elif singers:
        errors.append("licences/: missing (each singer's dated License Free proof goes there)")
    for s, _, p in singers:   # the proof must travel in the pack
        if os.path.isfile(os.path.join(licence_dir, p)) and p not in licence_files:
            errors.append(f"{s}: proof licences/{p} would not be copied into the pack (rename it: letters, digits, "
                          "'.', '_', '-' or spaces)")

    checked = {}
    for t in takes:
        if t.name in present and not errors_for(errors, t.name):
            r = check_take(os.path.join(renders, t.name), t, errors, warnings)
            if r:
                checked[t.name] = r
    for s, _, _ in singers:   # soft and loud should differ
        for v in VOWELS:
            soft, loud = checked.get(f"{s}_vowel_{v}_soft.wav"), checked.get(f"{s}_vowel_{v}_loud.wav")
            if soft and loud and loud[2] < soft[2] + 1.0:
                warnings.append(f"{s} vowel {v}: loud peaks {loud[2]:.1f} dBFS, soft {soft[2]:.1f}: barely different")
    if errors:
        return False, errors, {"warnings": warnings}

    tmp = os.path.join(os.path.dirname(out), "." + os.path.basename(out) + ".building")   # hidden: scanners skip it
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    index = []
    for t in takes:
        a, env, _ = checked[t.name]
        for i, item in enumerate(t.items):
            s, note_on = slice_item(a, env, t, i)
            dest = os.path.join(tmp, item.path)
            os.makedirs(os.path.dirname(dest), exist_ok=True)
            write_wav(dest, s)
            peak = max(max(s), -min(s))
            index.append(dict({"path": item.path, "singer": t.singer, "midi": item.midi, "lyric": item.lyric,
                               "noteOn": round(note_on, 4), "noteSeconds": t.grid.note_len,
                               "seconds": round(len(s) / RATE, 4), "peakDb": round(db(peak), 2)}, **item.meta))
    os.makedirs(os.path.join(tmp, "licences"), exist_ok=True)
    for rel in licence_files:
        dest = os.path.join(tmp, "licences", rel)
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        shutil.copyfile(os.path.join(licence_dir, rel), dest)
    with open(os.path.join(tmp, "licences", "NOTICE-vocals.txt"), "w", encoding="utf-8") as f:
        f.write("Prismatic Forge Vocals pack\n\n"
                "Sung audio rendered by the Prismatic Forge developer in ACE Studio (Timedomain Inc.) with License Free\n"
                f"premade singers, under the {TERMS}. Each singer's dated proof of its License Free label is in this\n"
                "folder. The pack holds audio only: no ACE software, interface or voice model.\n\n"
                f"Restriction ({NO_TRAINING.split(':')[0]}): never use these files, or anything made from them, to train\n"
                "or fine-tune any machine-learning model.\n")
    singers_meta = [{"id": s, "voice": v, "range": list(RANGES[v]), "syllablePitches": PITCHES[v],
                     "proof": "licences/" + p} for s, v, p in singers]
    with open(os.path.join(tmp, "index.json"), "w", encoding="utf-8") as f:
        json.dump({"schemaVersion": 1, "sampleRate": RATE, "bitDepth": BITS, "channels": 1,
                   "restriction": "ACE " + NO_TRAINING, "singers": singers_meta, "samples": index}, f, indent=1,
                  ensure_ascii=False)
    with open(os.path.join(tmp, "README.txt"), "w", encoding="utf-8") as f:
        f.write("Prismatic Forge Vocals pack. Copy this folder to ~/Music/VibeForge/Packs/Vocals and press Settings > "
                "Scan packs.\nRendered in ACE Studio with License Free singers; proofs and terms in licences/.\n"
                "Never train or tune a model on these files (ACE Terms of Use §2.2.4).\n")
    files = []
    for root, dirs, names in os.walk(tmp):
        dirs.sort()
        for n in sorted(names):
            rel = os.path.relpath(os.path.join(root, n), tmp).replace(os.sep, "/")
            if rel != "README.txt":
                files.append({"path": rel, "sha256": sha256(os.path.join(root, n))})
    manifest = {"schemaVersion": 1, "id": PACK_ID, "name": PACK_NAME, "version": VERSION,
                "minPluginVersion": MIN_PLUGIN, "files": sorted(files, key=lambda e: e["path"]),
                "licences": [{"name": f"ACE Studio License Free singer {s} (renders)", "licence": LICENCE_TEXT,
                              "ledger": LEDGER, "proof": "licences/" + p, "noTraining": True} for s, _, p in singers]}
    with open(os.path.join(tmp, "manifest.json"), "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=1, ensure_ascii=False)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    os.rename(tmp, out)

    size = sum(os.path.getsize(os.path.join(r, n)) for r, _, ns in os.walk(out) for n in ns)
    audio_s = sum(e["seconds"] for e in index)
    report = {"warnings": warnings, "files": len(files), "slices": len(index), "bytes": size, "audio_s": audio_s,
              "singers": len(singers)}
    if not quiet:
        print(f"Vocals pack {VERSION}: {len(index)} slices ({audio_s:.0f} s of audio), {len(files)} files, "
              f"{mb(size)} -> {out}")
        for n in (1, 2, 3):
            e = estimate(plan([(sid, "high") for sid in SINGER_IDS[:n]]))
            print(f"  full render set, {n} singer{'s' if n > 1 else ''}: {e['takes']} takes, {e['notes']} notes, "
                  f"{e['render_s'] / 60:.0f} min to render ({mb(e['render_stereo'])} stereo / {mb(e['render_mono'])} mono); "
                  f"pack about {mb(e['pack'])}")
        for w in warnings:
            print("  warning:", w)
    return True, [], report


def errors_for(errors, name):
    return any(e.startswith(name + ":") for e in errors)


def is_vocals_pack(path):
    """A folder the builder may replace: empty, or an earlier Vocals pack."""
    if not os.path.isdir(path) or os.path.islink(path):
        return False
    if not os.listdir(path):
        return True
    try:
        with open(os.path.join(path, "manifest.json"), encoding="utf-8") as f:
            return json.load(f).get("id") == PACK_ID
    except (OSError, ValueError, AttributeError):
        return False


# --- MIDI aid ---------------------------------------------------------------------------------------------------------
def vlq(n):
    out = [n & 0x7F]
    while n > 0x7F:
        n >>= 7
        out.insert(0, (n & 0x7F) | 0x80)
    return bytes(out)


def write_midi(path, take):
    """Format 0, 480 ticks a beat: the notes on the grid with their lyrics as lyric events."""
    tpb, beat = 480, 60.0 / TEMPO
    ev = [(0, b"\xff\x51\x03" + (int(beat * 1e6)).to_bytes(3, "big")), (0, b"\xff\x58\x04\x04\x02\x18\x08"),
          (0, b"\xff\x03" + vlq(len(take.name[:-4])) + take.name[:-4].encode())]
    vel = 100 if take.name.endswith("_loud.wav") else 70
    for i, item in enumerate(take.items):
        on = round((i * take.grid.seconds + take.grid.note_on) / beat * tpb)
        off = on + round(take.grid.note_len / beat * tpb)
        lyric = item.lyric.encode("utf-8")
        ev += [(on, b"\xff\x05" + vlq(len(lyric)) + lyric), (on, bytes([0x90, item.midi, vel])),
               (off, bytes([0x80, item.midi, 0]))]
    ev.sort(key=lambda e: e[0])   # stable: lyric before its note-on
    body, now = bytearray(), 0
    for t, data in ev:
        body += vlq(t - now) + data
        now = t
    end = round(take.seconds() / beat * tpb)       # the clip lasts to the last slot's end, so its release is exported
    body += vlq(end - now) + b"\xff\x2f\x00"
    with open(path, "wb") as f:
        f.write(b"MThd" + struct.pack(">IHHH", 6, 0, 1, tpb) + b"MTrk" + struct.pack(">I", len(body)) + body)


# --- The render list for the maintainer -------------------------------------------------------------------------------------------
def render_list():
    one = plan([("s1", "high")])
    e = [estimate(plan([(sid, "high") for sid in SINGER_IDS[:n]])) for n in (1, 2, 3)]
    vt = [t for t in one if t.kind == "vowel"][0]
    es = [t for t in one if t.lang == "es" and t.kind == "syllable"][0]
    en = [t for t in one if t.lang == "en"][0]
    L = []
    w = L.append
    w("# Vocals pack: render list for ACE Studio (VOX-01)")
    w("")
    w("Generated by `python3 tools/vocals/build_vocals_pack.py --render-list docs/VOCALS_RENDER_LIST.md` from the plan in")
    w("that script; don't edit by hand (the builder's self-test fails if this file and the plan differ). The same plan")
    w("drives the builder's checks, so a render set made from this list passes them.")
    w("")
    w("## Rules (ACE Studio Terms of Use §2.2, the maintainer's decision 2026-11-03)")
    w("")
    w("- **License Free singers only.** For each singer, save a screenshot (or PDF) of its License Free label on the day")
    w("  you render, with the date in the file name: `licences/s1_license_free_2026-11-05.png`. The builder refuses a")
    w("  singer without one, and the proof travels in the pack.")
    w("- **Audio only.** No ACE project files, software or voice models go in the pack.")
    w("- **Never train or tune a model on these renders** (§2.2.4). The pack's manifest and `licences/NOTICE-vocals.txt`")
    w("  say so; the builder only checks, slices and hashes the audio.")
    w("- Singers are called `s1`, `s2`, `s3` here and in the pack. Their ACE names stay in your proofs; the plug-in shows")
    w("  no singer names.")
    w("")
    w("## What to render")
    w("")
    w(f"Per singer: **{e[0]['takes']} files** ({e[0]['notes']} notes, {e[0]['render_s'] / 60:.0f} minutes of audio):")
    w("")
    w(f"- 10 vowel takes: the 5 vowels (a e i o u, sung as Spanish vowels so they stay pure) x 2 dynamics (soft, loud),")
    w(f"  each one note per slot over the singer's 24 chromatic notes, low to high ({vt.seconds():.0f} s a take).")
    w(f"- 3 Spanish syllable takes and 3 English syllable takes, one per pitch (low, mid, high): {len(es.items)} Spanish")
    w(f"  syllables ({es.seconds():.0f} s a take) and {len(en.items)} English syllables ({en.seconds():.0f} s a take).")
    w("")
    w("| Singers | Files | Notes | Minutes of audio | Renders as exported (24-bit, 48 kHz) | Pack (mono slices, estimate) |")
    w("|---|---|---|---|---|---|")
    for n, x in zip((1, 2, 3), e):
        w(f"| {n} | {x['takes']} | {x['notes']} | {x['render_s'] / 60:.0f} | {mb(x['render_stereo'])} stereo, "
          f"{mb(x['render_mono'])} mono | about {mb(x['pack'])} |")
    w("")
    w("Pack estimate: each slice keeps its note plus a short consonant lead and tail (vowels about 2.15 s, syllables")
    w("about 1.25 s). The builder prints the real size after a build. Start with one singer: its pack shows the real")
    w("numbers before you render more.")
    w("")
    w("## Notes (proposed: please confirm)")
    w("")
    w("B9 (`docs/superpowers/specs/2026-10-13-on-device-ai-design.md` §B9) and EXP-21 name no notes, so this is a")
    w("proposal. Pick a voice type for each singer in `singers.json`:")
    w("")
    w("| Voice | Vowel notes (24, chromatic) | Syllable pitches (low, mid, high) |")
    w("|---|---|---|")
    for voice in ("high", "low"):
        lo, hi = RANGES[voice]
        w(f"| {voice} | MIDI {lo}-{hi}: {note_name(lo)} ({hz(lo):.0f} Hz) to {note_name(hi)} ({hz(hi):.0f} Hz) | "
          + ", ".join(f"{note_name(p)} (MIDI {p}, {hz(p):.0f} Hz)" for p in PITCHES[voice]) + " |")
    w("")
    lo, hi = RANGES["high"]
    ps = PITCHES["high"]
    edge = max(min(abs(n - p) for p in ps) for n in range(lo, hi + 1))
    w("Why: two chromatic octaves (the 24 notes LIC-02 estimated) cover a lead line, and with a vowel on every semitone")
    w("B9's retune needs no pitch shift for an in-tune target (at most 50 cents for a bent or detuned one), so the")
    w("formants stay natural. The ranges sit inside each voice's comfortable singing range, where rendered voices sound")
    w("best; below or above them B9 transposes the nearest note. Syllables are sung at three pitches a fifth apart: a")
    w(f"target between the lowest and highest of them is at most 3.5 semitones from a sung one, and at the top of the")
    w(f"range up to {edge} (B12 approximates lyrics from this bank anyway).")
    w("Note names use C4 = MIDI 60 and A4 = 440 Hz; if ACE labels octaves differently, go by the Hz.")
    w("")
    w("## ACE Studio settings")
    w("")
    w(f"- New project: **tempo {TEMPO} BPM, 4/4**, sample rate 48 kHz. One take is one track, exported on its own.")
    w(f"- **Grid** (one slot per note, starting at bar 1): vowel takes use 2 bars a note (the note starts on beat 2 of")
    w(f"  the slot and lasts 4 beats = {VOWEL_GRID.note_len:.0f} s); syllable takes use 1 bar a syllable (on beat 2,")
    w(f"  2 beats = {SYLLABLE_GRID.note_len:.0f} s). Leave the rest of each slot empty: the builder finds each note by")
    w(f"  its slot and refuses sound in a slot's first {LEAD_QUIET:.2f} s or last {TAIL_QUIET:.2f} s.")
    w("- **Language:** Spanish for the vowel takes and the Spanish syllables, English for the English syllables. If")
    w("  ACE sings an English spelling wrongly, type the phonemes (ARPAbet, in the table) instead.")
    w("- **Dynamics:** soft = the take with the singer's energy / power lowered for every note (or its soft style, if it")
    w("  has one); loud = raised. Keep the track volume the same for both. Syllable takes use the default.")
    w("- Turn off automatic breaths. Vowel takes: vibrato depth 0 (a steady pitch, so B9's 10-cent tuning check measures")
    w("  the retune, not the vibrato; B9 can add its own). Otherwise leave pitch curves, vibrato and timing at their")
    w("  defaults (no expression edits).")
    w("- **Export:** WAV, 48 kHz, 24-bit PCM (not 32-bit float), mono if offered (stereo is fine when both channels are")
    w("  the same), **dry**: no reverb, EQ, compressor or other effect on the track or the master, **no normalising**, no")
    w("  limiter, master and track at 0 dB, pan centre. **Export the range from bar 1 to the end of the take's last bar**")
    w(f"  (the table's \"Bars\" column), not just to the last note, so the last note's release is kept; the builder")
    w(f"  refuses a take that stops less than {RELEASE:.2f} s after its last note.")
    w("- Faster entry: `python3 tools/vocals/build_vocals_pack.py --midi build-dev/vocals/midi --singers singers.json`")
    w("  writes one MIDI file per take with the notes on the grid and each note's lyric as a MIDI lyric event. If ACE")
    w("  drops the lyrics on import, select the notes and paste the take's lyric line from the tables below.")
    w("  A take can also be copied to the next pitch by transposing the whole track (+7 semitones).")
    w("")
    w("## Files per singer (s1 shown; s2 and s3 the same with their own prefix)")
    w("")
    w("| File | Language | Lyric | Notes | Bars | Length |")
    w("|---|---|---|---|---|---|")
    for t in one:
        if t.kind == "vowel":
            notes = "the 24 notes of the singer's range, low to high"
            lyric = f"`{t.items[0].lyric}` on every note"
        else:
            notes = f"all at the {t.name.split('_')[2][:-4]} pitch"
            lyric = "the " + ("Spanish" if t.lang == "es" else "English") + " table, in order"
        w(f"| `{t.name}` | {'Spanish' if t.lang == 'es' else 'English'} | {lyric} | {notes} | 1-{t.bars()} | "
          f"{t.seconds():.0f} s |")
    w("")
    w(f"### Spanish syllables ({len(es.items)}, in this order)")
    w("")
    w("Lyric line: `" + " ".join(i.lyric for i in es.items) + "`")
    w("")
    w("| Consonant | a | e | i | o | u |")
    w("|---|---|---|---|---|---|")
    for cid, spell in ES_CONSONANTS:
        w(f"| {cid} | " + " | ".join(spell.split()) + " |")
    w("")
    w("`r` is a word-start r (trilled in Spanish); `ny` is ñ. Pack names use the consonant id plus the vowel (`nya`).")
    w("")
    w(f"### English syllables ({len(en.items)}, in this order)")
    w("")
    w("Lyric line: `" + " ".join(i.lyric for i in en.items) + "`")
    w("")
    w("| Consonant | ah (AA) | eh (EH) | ee (IY) | oh (OW) | oo (UW) |")
    w("|---|---|---|---|---|---|")
    for cid, spell, arpa in EN_CONSONANTS:
        w(f"| {cid} ({arpa}) | " + " | ".join(spell + EN_VOWELS[v][0] for v in VOWELS) + " |")
    w("")
    w("## Hand-over folder")
    w("")
    w("```")
    w("renders/")
    w("  singers.json          {\"singers\": [{\"id\": \"s1\", \"voice\": \"high\", \"proof\": \"s1_license_free_2026-11-05.png\"}]}")
    w("  licences/             each singer's dated License Free proof (png, jpg or pdf), plus any terms you save")
    w("  s1_vowel_a_soft.wav   ... every file in the table above, nothing else")
    w("```")
    w("")
    w("Then: `python3 tools/vocals/build_vocals_pack.py --build renders` writes `build-dev/packs/Vocals` (the F-02 format:")
    w("`manifest.json` with every file's SHA-256 and one licence entry per singer, `index.json` describing each slice,")
    w("`licences/`). It refuses the set, and writes nothing, when a file is missing or extra, the rate is not 48 kHz,")
    w("the format is not 24-bit PCM, a take clips, a note is silent or off the grid, or a singer has no dated proof.")
    w("Copy the folder to `~/Music/VibeForge/Packs/Vocals` and press Settings > Scan packs.")
    return "\n".join(L) + "\n"


# --- Self-test ----------------------------------------------------------------------------------------------------------
def synth_take(path, take, *, rate=RATE, bits=BITS, shift=0.0, clip=False, clip_left=False, stereo=False, end=None,
               seed=1):
    """A harmonic tone per note on the grid (soft quieter than loud), with a noise burst before syllables."""
    rnd = random.Random(seed)
    n = int(round(take.seconds() * rate))
    out = [0.0] * n
    amp = 0.12 if take.name.endswith("_soft.wav") else 0.4 if take.name.endswith("_loud.wav") else 0.25
    for i, item in enumerate(take.items):
        f0 = hz(item.midi)
        on = int(round((i * take.grid.seconds + take.grid.note_on + shift) * rate))
        length = int(take.grid.note_len * rate)
        if take.kind == "syllable":
            for k in range(int(0.06 * rate)):
                j = on - int(0.06 * rate) + k
                if 0 <= j < n:
                    out[j] += 0.05 * (rnd.random() * 2 - 1)
        w = 2 * math.pi * f0 / rate
        for k in range(length):
            j = on + k
            if j >= n:
                break
            env = min(1.0, k / (0.02 * rate), (length - k) / (0.05 * rate))
            out[j] += amp * env * (math.sin(w * k) + 0.5 * math.sin(2 * w * k) + 0.25 * math.sin(3 * w * k)) / 1.75
    scale = (1 << 31) - 256
    right = array("i", (max(-scale, min(scale, int(x * scale))) for x in out))
    if clip or clip_left:
        mid = int((take.grid.note_on + 0.5) * rate)
        for k in range(mid, mid + 20):
            out[k] = 1.0
    mono = array("i", (max(-scale, min(scale, int(x * scale))) for x in out))
    if end is not None:                        # the export stopped `end` s after the last note-off
        g = take.grid
        keep = int(((len(take.items) - 1) * g.seconds + g.note_on + g.note_len + end) * rate)
        mono, right, n = mono[:keep], right[:keep], keep
    if stereo or clip_left:
        inter = array("i", [0]) * (2 * n)
        inter[0::2], inter[1::2] = mono, (right if clip_left else mono)
        write_wav(path, inter, rate, 2, bits)
    else:
        write_wav(path, mono, rate, 1, bits)


def scan(base):
    p = subprocess.run([SNAPSHOT, "--scan-packs", base], capture_output=True, text=True, timeout=300)
    if p.returncode != 0:
        raise RuntimeError(f"VibeForgeSnapshot --scan-packs failed ({p.returncode}): {p.stderr[-400:]}")
    return json.loads(p.stdout[p.stdout.index("{"):])


def self_test():
    if not os.path.isfile(SNAPSHOT):
        print(f"self-test needs {SNAPSHOT} (cmake --build {BUILD} --target VibeForgeSnapshot)")
        return 1
    root = os.path.join(BUILD, "vocals-selftest")
    shutil.rmtree(root, ignore_errors=True)
    good = os.path.join(root, "renders")
    os.makedirs(os.path.join(good, "licences"))
    today = datetime.date.today().isoformat()
    proof = f"s1_license_free_{today}.png"
    with open(os.path.join(good, "licences", proof), "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + b"\0" * 64)       # stands in for the screenshot
    with open(os.path.join(good, "singers.json"), "w") as f:
        json.dump({"singers": [{"id": "s1", "voice": "high", "proof": proof}]}, f)
    takes = plan([("s1", "high")], mini=True)
    for k, t in enumerate(takes):
        synth_take(os.path.join(good, t.name), t, stereo=(k == 0), seed=k + 1)
    results, failed = [], 0

    def expect(name, cond, detail=""):
        nonlocal failed
        results.append(f"{'ok  ' if cond else 'FAIL'} {name}" + (f" ({detail})" if detail else ""))
        failed += 0 if cond else 1

    def variant(name, change, want, out=None):
        d = os.path.join(root, name)
        shutil.copytree(good, d)
        change(d)
        out = out or os.path.join(root, name + "-out")
        existed = os.path.exists(out)
        ok, errs, _ = build(d, out, mini=True, quiet=True)
        if want is None:   # this one must build
            expect(f"accepts {name}", ok, "; ".join(errs)[:200])
            return
        hit = [e for e in errs if want in e]
        expect(f"rejects {name}", not ok and bool(hit) and os.path.exists(out) == existed and os.path.isdir(d),
               hit[0] if hit else "; ".join(errs)[:200])

    def set_proof(d, name):
        with open(os.path.join(d, "singers.json"), "w") as f:
            json.dump({"singers": [{"id": "s1", "voice": "high", "proof": name}]}, f)

    def hidden_proof(d):
        os.rename(os.path.join(d, "licences", proof), os.path.join(d, "licences", "." + proof))
        set_proof(d, "." + proof)

    def outside_proof(d):
        os.makedirs(os.path.join(d, "shots"))
        os.rename(os.path.join(d, "licences", proof), os.path.join(d, "shots", proof))
        set_proof(d, "../shots/" + proof)

    elsewhere = os.path.join(root, "installed-packs")
    os.makedirs(os.path.join(elsewhere, "AI"))
    with open(os.path.join(elsewhere, "AI", "manifest.json"), "w") as f:
        json.dump({"id": "ai"}, f)

    vt = takes[0]
    variant("missing-file", lambda d: os.remove(os.path.join(d, "s1_es_mid.wav")), "s1_es_mid.wav: missing")
    variant("extra-file", lambda d: shutil.copy(os.path.join(d, "s1_es_mid.wav"), os.path.join(d, "s1_vowel_o_soft.wav")),
            "not in the render list")
    variant("extra-singer", lambda d: shutil.copy(os.path.join(d, "s1_es_mid.wav"), os.path.join(d, "s2_es_mid.wav")),
            "singer s2 is not in singers.json")
    variant("wrong-rate", lambda d: synth_take(os.path.join(d, vt.name), vt, rate=44100), "sample rate 44100")
    variant("16-bit", lambda d: synth_take(os.path.join(d, vt.name), vt, bits=16), "16-bit")
    variant("clipping", lambda d: synth_take(os.path.join(d, vt.name), vt, clip=True), "clipped")
    variant("no-licence-proof", lambda d: os.remove(os.path.join(d, "licences", proof)), "proof")
    def undated(d):
        os.rename(os.path.join(d, "licences", proof), os.path.join(d, "licences", "s1.png"))
        with open(os.path.join(d, "singers.json"), "w") as f:
            json.dump({"singers": [{"id": "s1", "voice": "high", "proof": "s1.png"}]}, f)

    variant("undated-proof", undated, "needs its date")
    variant("off-grid", lambda d: synth_take(os.path.join(d, vt.name), vt, shift=-0.45), "first 0.15 s")
    variant("hidden-proof", hidden_proof, "inside licences/")
    variant("proof-outside-licences", outside_proof, "inside licences/")
    variant("one-channel-clipping", lambda d: synth_take(os.path.join(d, vt.name), vt, clip_left=True), "clipped")
    variant("release-cut", lambda d: synth_take(os.path.join(d, vt.name), vt, end=0.05), "end of bar 6")
    variant("export-stops-after-release", lambda d: synth_take(os.path.join(d, vt.name), vt, end=0.3), None)
    variant("out-holding-other-packs", lambda d: None, "is not a Vocals pack", out=elsewhere)
    variant("renders-inside-out", lambda d: None, "contain each other", out=root)
    expect("other packs untouched", os.path.isfile(os.path.join(elsewhere, "AI", "manifest.json")))

    out_base = os.path.join(root, "scan")
    pack_dir = os.path.join(out_base, "Packs", "Vocals")
    ok, errs, rep = build(good, pack_dir, mini=True, quiet=True)
    expect("builds the good set", ok, "; ".join(errs)[:300] if errs else f"{rep['slices']} slices, {mb(rep['bytes'])}")
    if ok:
        with open(os.path.join(pack_dir, "manifest.json"), encoding="utf-8") as f:
            manifest = json.load(f)
        s = scan(out_base)
        p = next((x for x in s["packs"] if x["id"] == PACK_ID), None)
        expect("F-02 scanner finds the pack", p is not None)
        if p:
            verified = sum(1 for f in p["files"] if f["verified"] and f["fileFor"])
            expect("every listed file present and its SHA-256 checked", verified == len(manifest["files"]) == len(p["files"]),
                   f"{verified} of {len(manifest['files'])} files")
            expect("pack ready, nothing skipped", p["ready"] and p["unusable"] == 0 and not s["skipped"],
                   json.dumps(s["skipped"])[:200])
            expect("licence entry carries ACE §2.2.4", len(p["licences"]) == 1 and "2.2.4" in p["licences"][0]["licence"]
                   and "train" in p["licences"][0]["licence"])
        idx = json.load(open(os.path.join(pack_dir, "index.json"), encoding="utf-8"))
        expect("index lists every slice", len(idx["samples"]) == sum(len(t.items) for t in takes))
        # Tamper with one slice: the scanner must refuse it.
        victim = next(f["path"] for f in manifest["files"] if f["path"].endswith(".wav"))
        with open(os.path.join(pack_dir, victim), "r+b") as f:
            f.seek(-3, os.SEEK_END)
            f.write(b"\x01\x02\x03")
        s = scan(out_base)
        p = next((x for x in s["packs"] if x["id"] == PACK_ID), None)
        hit = [k for k in s["skipped"] if k["file"] == victim and "SHA-256" in k["reason"]]
        expect("scanner rejects a changed slice", bool(hit) and p is not None and not p["ready"],
               hit[0]["reason"] if hit else json.dumps(s["skipped"])[:200])
        # Built again from the same renders: identical hashes (the build is deterministic).
        ok2, _, _ = build(good, pack_dir, mini=True, quiet=True)
        with open(os.path.join(pack_dir, "manifest.json"), encoding="utf-8") as f:
            expect("rebuild is byte-identical", ok2 and json.load(f) == manifest)

    midi_dir = os.path.join(root, "midi")
    os.makedirs(midi_dir)
    for t in plan([("s1", "high")]):
        write_midi(os.path.join(midi_dir, t.name[:-4] + ".mid"), t)
    expect("writes a MIDI file per take", len(os.listdir(midi_dir)) == 16)
    if os.path.isfile(RENDER_LIST):          # the maintainer's copy (not in the public repository)
        current = open(RENDER_LIST, encoding="utf-8").read()
        expect("docs/VOCALS_RENDER_LIST.md matches the plan", current == render_list(), "regenerate with --render-list")

    print("\n".join(results))
    if ok:
        print(f"self-test pack: {rep['slices']} slices, {rep['files']} files, {mb(rep['bytes'])} ({rep['audio_s']:.1f} s)")
    for n in (1, 3):
        e = estimate(plan([(sid, "high") for sid in SINGER_IDS[:n]]))
        print(f"full render set, {n} singer(s): {e['takes']} takes, {e['notes']} notes, {e['render_s'] / 60:.0f} min, "
              f"{mb(e['render_stereo'])} stereo renders; pack about {mb(e['pack'])}")
    print(f"{len(results) - failed} of {len(results)} checks passed")
    return 1 if failed else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--build", metavar="RENDERS")
    g.add_argument("--render-list", metavar="FILE")
    g.add_argument("--midi", metavar="DIR")
    g.add_argument("--self-test", action="store_true")
    ap.add_argument("--out", default=os.path.join(BUILD, "packs", "Vocals"))
    ap.add_argument("--singers", help="singers.json for --midi (default: one high singer)")
    args = ap.parse_args()
    if args.self_test:
        return self_test()
    if args.render_list:
        with open(args.render_list, "w", encoding="utf-8") as f:
            f.write(render_list())
        print("wrote", args.render_list)
        return 0
    if args.midi:
        singers = [("s1", "high")]
        if args.singers:
            with open(args.singers, encoding="utf-8") as f:
                singers = [(s["id"], s["voice"]) for s in json.load(f)["singers"]]
        os.makedirs(args.midi, exist_ok=True)
        takes = plan(singers)
        for t in takes:
            write_midi(os.path.join(args.midi, t.name[:-4] + ".mid"), t)
        print(f"wrote {len(takes)} MIDI files to {args.midi}")
        return 0
    ok, errors, _ = build(args.build, args.out)
    if not ok:
        print(f"Render set refused ({len(errors)} problems); nothing written:")
        for e in errors:
            print("  -", e)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
