#!/usr/bin/env python3
"""Validates Prismatic Forge data files and every cross-reference between them.
Usage: python3 tools/gen_v3/validate_data.py docs/gen_v3
Exit code 0 = valid. Prints one line per problem."""
import json, os, re, sys, unicodedata

d = sys.argv[1] if len(sys.argv) > 1 else "docs/gen_v3"
L = lambda n: json.load(open(os.path.join(d, n), encoding="utf-8"))
vocab, styles, arch, pmap, rules = (L("semantic_vocabulary.json"), L("style_dna.json"), L("sound_archetypes.json"),
                                    L("dna_param_map.json"), L("generator_rules.json"))
errs = []
def err(msg): errs.append(msg)

versions = {f["schema_version"] for f in (vocab, styles, arch, pmap, rules)}
if len(versions) != 1: err(f"schema_version differs across files: {versions}")

dims = [x["name"] for x in styles["dimensions"]]
canon = pmap["canonical_params"]
arch_ids = {f"{c}.{s}" for c, subs in arch["categories"].items() for s in subs}
style_ids = set(styles["styles"])
E = styles["enums"]

def check_value(where, key, val):
    if key not in canon: return err(f"{where}: unknown canonical param '{key}'")
    spec = canon[key]; u = spec["unit"]
    if u == "enum":
        if val not in spec["values"]: err(f"{where}.{key}: '{val}' not in {spec['values']}")
    elif u == "bool":
        if not isinstance(val, bool): err(f"{where}.{key}: expected bool")
    else:
        vals = [val["min"], val["default"], val["max"]] if isinstance(val, dict) else [val]
        if isinstance(val, dict) and not (val["min"] <= val["default"] <= val["max"]): err(f"{where}.{key}: min<=default<=max violated")
        for v in vals:
            if not isinstance(v, (int, float)) or isinstance(v, bool): err(f"{where}.{key}: not a number"); continue
            if not (spec["min"] <= v <= spec["max"]): err(f"{where}.{key}: {v} outside [{spec['min']}, {spec['max']}]")

def check_dna(where, dna, full=False):
    for k, v in dna.items():
        if k not in dims: err(f"{where}: unknown dimension '{k}'")
        elif not (0.0 <= v <= 1.0): err(f"{where}.{k}: {v} outside 0..1")
    if full and set(dna) != set(dims): err(f"{where}: missing dims {sorted(set(dims) - set(dna))}")

# archetypes
for c, subs in arch["categories"].items():
    for s, a in subs.items():
        w = f"archetype {c}.{s}"
        if a["engine"] not in ("synth_voice", "drum_voice"): err(f"{w}: bad engine")
        for k, v in a["params"].items():
            check_value(w, k, v)
            if k in canon and a["engine"] not in canon[k]["engines"]: err(f"{w}.{k}: param not available on {a['engine']}")
        for gname in a.get("guards", []):
            if gname not in rules["guards"]: err(f"{w}: unknown guard '{gname}'")
        if "fallback" in a and a["fallback"] not in arch_ids: err(f"{w}: fallback '{a['fallback']}' missing")
for old, new in arch["legacy_ids"].items():
    if new not in arch_ids: err(f"legacy_ids: {old} -> {new} missing")

# styles
for sid, s in styles["styles"].items():
    w = f"style {sid}"
    if not re.fullmatch(r"[a-z0-9_]{3,40}", sid): err(f"{w}: bad id")
    check_dna(w + ".dna", s["dna"], full=True)
    if s["genre_category"] not in E["genre_category"]: err(f"{w}: bad genre_category")
    dp = s["dsp_profile"]
    check_value(w + ".dsp_profile", "filter_model", dp["filter_model"])
    check_value(w + ".dsp_profile", "drive_model", dp["drive_model"])
    if dp["reverb_type"] not in E["reverb_type"]: err(f"{w}: bad reverb_type")
    for k, v in dp["modulation"].items():
        if k not in E["modulation_keys"] or not 0 <= v <= 1: err(f"{w}: bad modulation {k}={v}")
    gr = s["groove"]
    if not 50 <= gr["swing_percent"] <= 75: err(f"{w}: swing out of range")
    if gr["hat_rolls"] not in E["hat_rolls"]: err(f"{w}: bad hat_rolls")
    if gr["pattern_hint"] not in E["pattern_hint"]: err(f"{w}: bad pattern_hint")
    lo, hi = s["tempo_range_bpm"]
    if not 50 <= lo <= hi <= 200: err(f"{w}: bad tempo range")
    for role, a in s["anchors"].items():
        aw = f"{w}.anchors.{role}"
        if a["archetype"] not in arch_ids: err(f"{aw}: archetype '{a['archetype']}' missing"); continue
        c, sub = a["archetype"].split(".")
        eng = arch["categories"][c][sub]["engine"]
        check_dna(aw + ".dna", a.get("dna", {}))
        for k, v in a["params"].items():
            check_value(aw, k, v)
            if k in canon and eng not in canon[k]["engines"]: err(f"{aw}.{k}: param not available on {eng}")
    if "display_name" not in s or not s["display_name"]: err(f"{w}: missing display_name")

# vocabulary
def norm(t):
    t = unicodedata.normalize("NFKD", t.lower())
    return "".join(ch for ch in t if not unicodedata.combining(ch))
seen = {}
def claim(alias, owner):
    a = norm(alias)
    if a in seen and seen[a] != owner: err(f"vocabulary: alias '{alias}' used by both {seen[a]} and {owner}")
    seen[a] = owner
for gid, gn in vocab["genres"].items():
    for a in gn["aliases"]: claim(a, f"genre:{gid}")
    for st in gn["styles"]:
        if st["style_id"] not in style_ids: err(f"genre {gid}: style '{st['style_id']}' missing")
    check_dna(f"genre {gid}.bias", gn["bias"])
for rid, r in vocab["sound_roles"].items():
    for a in r["aliases"]: claim(a, f"role:{rid}")
    if r["archetype"] not in arch_ids: err(f"role {rid}: archetype '{r['archetype']}' missing")
for did, de in vocab["descriptors"].items():
    for a in de["aliases"]: claim(a, f"descriptor:{did}")
    for k, v in de["deltas"].items():
        if k not in dims: err(f"descriptor {did}: unknown dim '{k}'")
        if not -1 <= v <= 1: err(f"descriptor {did}.{k}: delta out of range")
    for cat, aid in de.get("archetype_hint", {}).items():
        if aid not in arch_ids: err(f"descriptor {did}: hint '{aid}' missing")
for nid, n in vocab["effect_nouns"].items():
    for a in n["aliases"]: claim(a, f"effect:{nid}")
    if n["dimension"] not in dims: err(f"effect {nid}: unknown dim")
for sid, s in styles["styles"].items():
    for a in s["prompt_aliases"]: claim(a, f"style:{sid}")
for name, p in vocab["patterns"].items():
    if "regex" in p:
        try: re.compile(p["regex"])
        except re.error as e: err(f"pattern {name}: {e}")
if vocab["defaults"]["role"] not in vocab["sound_roles"]: err("defaults.role missing")

# param map + rules
for dim, targets in pmap["dimension_map"].items():
    if dim not in dims: err(f"dimension_map: unknown dim '{dim}'")
    for t in targets:
        if "param" in t and t["param"] not in canon: err(f"dimension_map.{dim}: unknown param '{t['param']}'")
for dim in dims:
    if dim not in pmap["dimension_map"]: err(f"dimension_map: dimension '{dim}' has no mapping")
for vid, v in rules["variants"].items():
    for k in v["dna_deltas"]:
        if k not in dims: err(f"variant {vid}: unknown dim '{k}'")
    for k in v["param_multipliers"]:
        if k not in canon: err(f"variant {vid}: unknown param '{k}'")
for k in rules["invariants"]["locked_params"]:
    if k not in canon: err(f"invariants: unknown param '{k}'")
for cat, ws in rules["category_weights"].items():
    if cat.startswith("$"): continue
    for k in ws:
        if not k.startswith("$") and k not in dims: err(f"category_weights.{cat}: unknown dim '{k}'")
for gname, gd in rules["guards"].items():
    at = gd.get("applies_to")
    if isinstance(at, list):
        for x in at:
            if x not in arch["categories"] and x not in arch_ids: err(f"guard {gname}: applies_to '{x}' unknown")

if errs:
    print("\n".join(errs)); print(f"FAILED: {len(errs)} problem(s)"); sys.exit(1)
print(f"OK: {len(style_ids)} styles, {len(arch_ids)} archetypes, {len(vocab['genres'])} genres, "
      f"{len(vocab['sound_roles'])} roles, {len(vocab['descriptors'])} descriptors, {len(canon)} canonical params, {len(seen)} aliases")
