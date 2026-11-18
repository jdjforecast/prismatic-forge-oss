#!/usr/bin/env python3
"""Reference prompt parser for semantic_vocabulary.json v3 (behaviour spec for the C++ Vocabulary).
Usage: python3 tools/gen_v3/prompt_parse_ref.py docs/gen_v3 "dark reggaeton in F# minor"
       python3 tools/gen_v3/prompt_parse_ref.py docs/gen_v3 --golden   (runs the golden prompt table)"""
import json, os, re, sys, unicodedata

def load(d):
    return json.load(open(os.path.join(d, "semantic_vocabulary.json"), encoding="utf-8")), \
           json.load(open(os.path.join(d, "style_dna.json"), encoding="utf-8"))

def norm(t, seps):
    t = unicodedata.normalize("NFKD", t.lower())
    t = "".join(c for c in t if not unicodedata.combining(c))
    for s in seps:
        if s != "#": t = t.replace(s, " ")
    return re.sub(r"\s+", " ", t).strip()

def parse(prompt, vocab, styles):
    n = vocab["normalization"]
    raw = prompt.lower()
    text = norm(prompt, n["separators_to_space"])
    out = {"role": None, "genres": [], "styles": [], "descriptors": [], "effects": [], "bpm": None, "key": None, "scale": None}
    P = vocab["patterns"]
    m = re.search(P["bpm"]["regex"], text)
    if m and P["bpm"]["min"] <= int(m.group(1)) <= P["bpm"]["max"]:
        out["bpm"] = int(m.group(1)); text = text.replace(m.group(0), " ")
    scale_of = {w: s for s, ws in P["scale_words"].items() for w in ws}
    for name in ("key_es", "key_en", "key_compact"):
        m = re.search(P[name]["regex"], raw if name != "key_es" else norm(prompt, []))
        if m:
            letter = P["key_es"]["solfege_to_letter"].get(m.group(1), m.group(1)) if name == "key_es" else m.group(1)
            acc = {"#": "#", "sharp": "#", "sostenido": "#", "b": "b", "flat": "b", "bemol": "b"}.get(m.group(2) or "", "")
            out["key"] = letter.upper() + acc
            if m.group(3): out["scale"] = scale_of.get(m.group(3))
            text = norm(text.replace(norm(m.group(0), n["separators_to_space"]), " "), [])
            break
    # alias table: phrase -> (kind, id)
    table = {}
    for gid, g in vocab["genres"].items():
        for a in g["aliases"]: table[norm(a, n["separators_to_space"])] = ("genre", gid)
    for rid, r in vocab["sound_roles"].items():
        for a in r["aliases"]: table[norm(a, n["separators_to_space"])] = ("role", rid)
    for did, de in vocab["descriptors"].items():
        for a in de["aliases"]: table[norm(a, n["separators_to_space"])] = ("descriptor", did)
    for eid, e in vocab["effect_nouns"].items():
        for a in e["aliases"]: table[norm(a, n["separators_to_space"])] = ("effect", eid)
    for sid, s in styles["styles"].items():
        for a in s["prompt_aliases"]: table[norm(a, n["separators_to_space"])] = ("style", sid)
    mods = {norm(k, []): v for k, v in vocab["intensity_modifiers"].items() if not k.startswith("$")}
    negs = set(vocab["negation"]["words"])
    words = text.split()
    i, pending_mult, neg_left = 0, 1.0, 0
    while i < len(words):
        hit = None
        for L in range(min(n["max_phrase_words"], len(words) - i), 0, -1):
            ph = " ".join(words[i:i + L])
            if ph in table: hit = (ph, L); break
            if ph in mods: hit = (ph, L); break
            if L == 1 and ph in negs: hit = (ph, 1); break
        if not hit: i += 1; neg_left = max(0, neg_left - 1); continue
        ph, L = hit
        if ph in negs and ph not in table: neg_left = vocab["negation"]["scope_words"] + 1
        elif ph in mods and ph not in table: pending_mult = mods[ph]
        else:
            kind, ident = table[ph]
            if kind == "role" and out["role"] is None: out["role"] = ident
            elif kind == "genre": out["genres"].append(ident)
            elif kind == "style": out["styles"].append(ident)
            elif kind == "descriptor" and ident not in [d for d, _ in out["descriptors"]]: out["descriptors"].append((ident, round(pending_mult * (-0.7 if neg_left else 1), 2)))
            elif kind == "effect": out["effects"].append((ident, "capped" if neg_left else "with"))
            pending_mult = 1.0
        i += L; neg_left = max(0, neg_left - L)
    if out["role"] is None: out["role"] = vocab["defaults"]["role"]
    arch = vocab["sound_roles"][out["role"]]["archetype"]
    cat = arch.split(".")[0]
    for did, _ in out["descriptors"]:
        hint = vocab["descriptors"][did].get("archetype_hint", {})
        if cat in hint: arch = hint[cat]
    out["archetype"] = arch
    return out

GOLDEN = [
    ("dark rolling techno bass with acid squelch", {"genres": ["techno"], "archetype": "basses.acid_bass"}),
    ("dreamy reggaeton pluck", {"genres": ["reggaeton"], "role": "pluck"}),
    ("dark reggaeton in F# minor", {"genres": ["reggaeton"], "key": "F#", "scale": "minor"}),
    ("bajo reggaeton en la menor 95 bpm", {"role": "bass", "genres": ["reggaeton"], "key": "A", "scale": "minor", "bpm": 95}),
    ("808 deslizante estilo drill", {"role": "808", "genres": ["drill"]}),
    ("pad oscuro sin reverb", {"role": "pad", "effects": [("reverb", "capped")]}),
    ("very bright punchy ukg stab 130 bpm", {"genres": ["ukg"], "role": "stab", "bpm": 130}),
    ("metro boomin bells", {"styles": ["dark_cinematic_trap"], "role": "bell"}),
    ("happy house chords", {"genres": ["house"], "role": "stab"}),
    ("not too distorted reese", {"role": "reese"}),
]

if __name__ == "__main__":
    vocab, styles = load(sys.argv[1])
    if len(sys.argv) > 2 and sys.argv[2] == "--golden":
        bad = 0
        for p, exp in GOLDEN:
            r = parse(p, vocab, styles)
            ok = all(r.get(k) == v for k, v in exp.items())
            bad += not ok
            print(("PASS " if ok else "FAIL ") + p + "  ->  " + json.dumps({k: r[k] for k in r if r[k]}, ensure_ascii=False))
        sys.exit(1 if bad else 0)
    print(json.dumps(parse(" ".join(sys.argv[2:]), vocab, styles), indent=2, ensure_ascii=False))
