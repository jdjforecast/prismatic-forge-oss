#!/usr/bin/env python3
"""PF-042: the ten v3 styles' drum anchors as built-in drum kits (SPEC §11.2 schema) in Resources/drumkits/.

Usage: python3 tools/gen_v3/build_kits.py [--check]   (--check: exit 1 if a file would change)

Conversions (docs/GEN_MERGE.md §1): kick start = end * 2^(pitch_drop_st / 12); the snare anchor's archetype picks the
snare mode (snare / clap / rim); pink noise lowers the snare's noise high-pass; the open hat lasts ~7.8 closed hats
(the schema's default ratio); the cymbal has no voice. The anchors carry no kick body, kick end or perc: those follow
the genre (808-style long bodies for trap and drill, a cowbell bell for them, a timbal tom for Latin urban). Every value
is clamped to the schema's range. Names are the style names (D1); the four hand-made kits (classic, trap_808, dembow,
uk_garage) are not written here.
"""
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "docs" / "gen_v3" / "style_dna.json"
OUT = ROOT / "Resources" / "drumkits"

RANGES = {
    ("kick", "startHz"): (80, 800), ("kick", "endHz"): (25, 90), ("kick", "pitchDecayMs"): (5, 150),
    ("kick", "bodyDecayMs"): (50, 3000), ("kick", "drive"): (0, 1), ("kick", "click"): (0, 1),
    ("snare", "toneHz"): (120, 260), ("snare", "noiseMix"): (0, 1), ("snare", "decayMs"): (60, 600),
    ("snare", "noiseHpHz"): (500, 8000),
    ("hat", "hpHz"): (3000, 12000), ("hat", "closedDecayMs"): (15, 150), ("hat", "openDecayMs"): (150, 1200),
    ("perc", "freqHz"): (60, 4000), ("perc", "ratio"): (0.5, 8), ("perc", "decayMs"): (20, 2000),
}

# genre -> (kick end Hz, kick body ms, perc)
GENRE = {
    "Trap":       (42, 750, {"mode": "bell", "freqHz": 540, "ratio": 1.48, "decayMs": 300}),
    "Drill":      (42, 700, {"mode": "bell", "freqHz": 560, "ratio": 1.48, "decayMs": 260}),
    "HipHop":     (48, 300, {"mode": "tom", "freqHz": 110, "ratio": 2.76, "decayMs": 280}),
    "LatinUrban": (50, 300, {"mode": "tom", "freqHz": 200, "ratio": 2.76, "decayMs": 180}),
    "House":      (48, 340, {"mode": "rim", "freqHz": 840, "ratio": 2.76, "decayMs": 90}),
    "UKBass":     (50, 300, {"mode": "rim", "freqHz": 840, "ratio": 2.76, "decayMs": 80}),
    "Electronic": (45, 360, {"mode": "bell", "freqHz": 840, "ratio": 2.76, "decayMs": 400}),
}
SNARE_MODE = {"drums.snare": "snare", "drums.clap": "clap", "drums.rim": "rim"}


def clamp(section, key, value):
    lo, hi = RANGES[(section, key)]
    return round(min(hi, max(lo, value)), 3)


def kit(key, style):
    a = style["anchors"]
    end, body, perc = GENRE[style["genre_category"]]
    kp = a["kick"].get("params", {})
    sp = a["snare"].get("params", {})
    hp = a["hat"].get("params", {})
    closed = hp.get("decay_ms", 45)
    out = {
        "schemaVersion": 1,
        "kitId": key,
        "name": style["display_name"],
        "kick": {
            "startHz": clamp("kick", "startHz", end * 2 ** (kp.get("pitch_drop_st", 24) / 12)),
            "endHz": clamp("kick", "endHz", end),
            "pitchDecayMs": clamp("kick", "pitchDecayMs", kp.get("pitch_decay_ms", 35)),
            "bodyDecayMs": clamp("kick", "bodyDecayMs", kp.get("decay_ms", body)),
            "drive": clamp("kick", "drive", kp.get("drive", 0.4)),
            "click": clamp("kick", "click", kp.get("click", 0.5)),
        },
        "snare": {
            "mode": SNARE_MODE.get(a["snare"]["archetype"], "snare"),
            "toneHz": clamp("snare", "toneHz", sp.get("tone_hz", 195)),
            "noiseMix": clamp("snare", "noiseMix", sp.get("noise_mix", 0.65)),
            "decayMs": clamp("snare", "decayMs", sp.get("decay_ms", 240)),
            "noiseHpHz": clamp("snare", "noiseHpHz", 2500 if sp.get("noise_color") == "pink" else 4500),
        },
        "hat": {
            "source": "metallic6",
            "hpHz": clamp("hat", "hpHz", hp.get("hp_hz", 7500)),
            "closedDecayMs": clamp("hat", "closedDecayMs", closed),
            "openDecayMs": clamp("hat", "openDecayMs", closed * 7.8),
        },
        "perc": {k: (clamp("perc", k, v) if ("perc", k) in RANGES else v) for k, v in perc.items()},
    }
    return out


def main():
    check = "--check" in sys.argv
    styles = json.loads(SOURCE.read_text(encoding="utf-8"))["styles"]
    changed = False
    for n, (key, style) in enumerate(styles.items()):
        path = OUT / f"kit_{10 + n:02d}_{key}.json"
        text = json.dumps(kit(key, style), indent=1, ensure_ascii=False) + "\n"
        if not path.exists() or path.read_text(encoding="utf-8") != text:
            changed = True
            if not check:
                path.write_text(text, encoding="utf-8")
    if check:
        sys.exit(1 if changed else 0)
    print("kits written to", OUT)


if __name__ == "__main__":
    main()
