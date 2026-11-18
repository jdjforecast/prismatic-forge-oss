#!/usr/bin/env python3
"""GEN-01 / GEN-02: the v3 styles in Resources/styles.json, in the code's schema.

GEN-01 adds the styles the catalog did not have; GEN-02 gives every v3 style's roles the anchors' concrete values
("params", applied by recipes::applyParams) and, for the five styles the catalog already had, the roles it lacked.

Usage: python3 tools/gen_v3/merge_styles.py [--check]
  Reads docs/gen_v3/style_dna.json, writes Resources/styles.json (same formatting). --check: exit 1 if it would change.

Conversion (docs/SOUND_ENGINE_V2.md §5.3, docs/GEN_MERGE.md §1 and §3):
- key = legacy_id (styles.user.json merges by it); display = the v3 display_name, a style name (D1: never the artist);
  aliases = prompt_aliases + the display name.
- genres: the genre category through the code's genres (hiphop by tempo: boom bap under 100 BPM, trap above).
- dims: the §5.3 bridge (sub_weight -> weight; Pump = modulation.sidechain_pump; Length, Energy derived; Vintage = 0.5
  + tape_wobble, at least 0.7 for tape / crush drives). Only the dims that set the style apart (0.15 or more from the
  middle) are kept: the catalog's references are sparse, and each adds to every role at weight 0.6.
- roles: from the anchors. The archetype picks the code role and its recipe; the style's DSP profile adds its reverb
  and modulation recipes to the melodic roles, and its drive model only where the anchor asks for drive (0.5 or more:
  a drill style's bells stay clean); an anchor's own dna goes to the role's dims.
- params (GEN-02): the anchor's values by canonical name, minus the drum engine's own (tone, metal tune, cymbal, choke,
  the hat's high-pass: PF-042's kits; on a synth hat an 8-9.5 kHz high-pass that Brightness then raises leaves next to
  nothing) and reverb_duck (no equivalent); the style's filter model on melodic and bass roles (not bells, 808s or
  vocal / acid archetypes, whose filter is their sound).
- Styles the catalog already had keep their hand-made roles (recipes, dims) and get params; roles they lacked are added
  and marked "v3" so a re-run replaces only what this script made.
"""
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CATALOG = ROOT / "Resources" / "styles.json"
SOURCE = ROOT / "docs" / "gen_v3" / "style_dna.json"

BRIDGE = {
    "brightness": "brightness", "warmth": "warmth", "transient_snap": "punch", "space_decay": "space",
    "drive_level": "grit", "stereo_spread": "width", "sub_weight": "weight", "noise_mix": "texture",
    "metallic_inharmonicity": "metallic", "motion_rate": "movement",
}

REVERB = {"hall": "big-reverb", "plate": "plate-reverb", "room": "room-reverb", "spring": "spring-reverb",
          "shimmer": "shimmer"}
DRIVE = {"tube": "distorted-light", "tape": "tape-drive", "crush": "bitcrush", "hard": "distorted",
         "fold": "distorted", "transformer": "transformer-drive"}

# v3 anchor archetype -> (code role, recipes the archetype implies)
ARCHETYPE = {
    "drums.kick": ("kick", []), "drums.snare": ("snare", []), "drums.hat_closed": ("hihat", []),
    "drums.clap": ("clap", []), "drums.rim": ("perc", []), "drums.tom": ("perc", []),
    "basses.sub_bass": ("sub_808", []), "basses.bass_808": ("sub_808", ["808-slide"]),
    "basses.reese_bass": ("reese", ["reese"]), "basses.pluck_bass": ("bass", []), "basses.acid_bass": ("acid_bass", ["303"]),
    "basses.growl_bass": ("growl", []),
    "pads.warm_pad": ("pad", ["juno"]), "pads.ambient_pad": ("pad", []), "pads.supersaw_pad": ("pad", ["supersaw"]),
    "pads.vocal_pad": ("pad", ["formant"]), "pads.brass_pad": ("pad", ["cs80-brass"]), "pads.string_pad": ("pad", ["solina"]),
    "synths.saw_lead": ("lead", []), "synths.supersaw_lead": ("supersaw_lead", ["supersaw"]),
    "synths.mono_lead": ("lead", ["minimoog-lead"]), "synths.sync_lead": ("lead", []), "synths.poly_stab": ("stab", []),
    "keys.rhodes": ("keys", ["dx7-epiano"]), "keys.organ_stab": ("keys", ["m1-organ"]), "keys.piano_chop": ("keys", ["m1-piano"]),
    "plucks.saw_pluck": ("pluck", []), "plucks.fm_pluck": ("pluck", []), "plucks.string_pluck": ("pluck", []),
    "bells.fm_bell": ("bell", ["fm-bell"]), "bells.chime": ("bell", ["fm-bell", "icy"]),
}
MELODIC = {"pad", "lead", "supersaw_lead", "stab", "keys", "pluck", "bell"}
# Recipes (Source/ai/Recipes.cpp) that use LFO 2, and the one Mod FX slot: a style's modulation must not overwrite them
# (a juno pad's pulse-width wobble, a string machine's ensemble).
LFO2_RECIPES = {"pwm", "juno", "minimoog-lead", "solina", "reese", "gfunk-whine", "trance-gate", "slow-drift", "swell", "wind",
                "vocoder", "flute"}
MODFX_RECIPES = {"ensemble", "chorus", "juno", "solina", "hoover", "tape-wobble"}
LFO2_PARAMS = {"tremolo_rate_hz", "trance_gate", "analog_drift"}
MODFX_PARAMS = {"wow_flutter", "chorus"}
KIT_ONLY = {"tone_hz", "metal_tune", "cymbal_type", "choke", "reverb_duck", "hp_hz"}
OWN_FILTER = {"pads.vocal_pad", "basses.acid_bass", "bells.fm_bell", "bells.chime", "basses.bass_808", "basses.sub_bass"}
BASSES = {"sub_808", "bass", "reese", "acid_bass", "growl"}

# Words that name gear or brands, replaced in the (never shown, but stored) signature.
BRANDS = {"Rhodes": "electric piano", "Moog": "ladder", "CS80": "brass", "Taurus": "pedal"}


def genres_for(style):
    cat = style["genre_category"].lower()
    lo, hi = style["tempo_range_bpm"]
    text = style["genre_text"].lower()
    if cat == "hiphop":
        g = {"boom_bap": 1.0} if (lo + hi) / 2 < 100 else {"trap": 1.0}
        if "lo-fi" in text or "lofi" in text:
            g["lofi"] = 0.4
        return g
    if cat == "drill":
        return {"drill": 1.0}
    if cat == "latinurban":
        g = {"dembow": 1.0} if "dembow" in text else {"reggaeton": 1.0}
        if "trap" in text:
            g["trap"] = 0.4
        return g
    raise SystemExit(f"no genre mapping for {style['legacy_id']}: {cat}")


def bridged_dims(dna, dsp):
    dims = {BRIDGE[k]: v for k, v in dna.items() if k in BRIDGE}
    mod = dsp.get("modulation", {})
    if mod.get("sidechain_pump", 0) > 0:
        dims["pump"] = mod["sidechain_pump"]
    if "punch" in dims:
        dims["length"] = 1.0 - dims["punch"] * 0.5
    if all(k in dims for k in ("brightness", "punch", "grit")):
        dims["energy"] = (dims["brightness"] + dims["punch"] + dims["grit"]) / 3.0
    vintage = 0.0
    if mod.get("tape_wobble", 0) > 0:
        vintage = 0.5 + mod["tape_wobble"]
    if dsp.get("drive_model") in ("tape", "crush"):
        vintage = max(vintage, 0.7)
    if vintage > 0:
        dims["vintage"] = min(0.95, vintage)
    return dims


def sparse(dims):
    return {k: round(v, 3) for k, v in dims.items() if abs(v - 0.5) >= 0.15}


def anchor_params(style, anchor, role, recipes=()):
    params = {k: v for k, v in anchor.get("params", {}).items() if k not in KIT_ONLY}
    if any(r in LFO2_RECIPES for r in recipes):
        params = {k: v for k, v in params.items() if k not in LFO2_PARAMS}
    if any(r in MODFX_RECIPES for r in recipes):
        params = {k: v for k, v in params.items() if k not in MODFX_PARAMS}
    model = style["dsp_profile"].get("filter_model")
    if model == "formant" and role != "vocal_chop":
        model = None                                     # a formant pad loses its low end (-4 dB under 300 Hz)
    if model and role in (MELODIC | BASSES) and anchor["archetype"] not in OWN_FILTER and "filter_model" not in params:
        params["filter_model"] = model
    return params


def enrich(ref, style):
    """GEN-02 on a style the catalog already had: params on its roles, the roles it lacked (marked v3)."""
    built = build_roles(style)
    roles = ref.setdefault("roles", {})
    for role, entry in built.items():
        if role in roles and not roles[role].get("v3"):
            anchor = next(a for a in style["anchors"].values() if ARCHETYPE.get(a["archetype"], ("",))[0] == role)
            params = anchor_params(style, anchor, role, roles[role].get("recipes", []))
            if params:
                roles[role]["params"] = params
            elif "params" in roles[role]:
                del roles[role]["params"]
        else:
            roles[role] = dict(entry, v3=True)


def build_roles(style):
    dsp = style["dsp_profile"]
    mod = dsp.get("modulation", {})
    style_recipes = []
    if dsp.get("reverb_type") in REVERB:
        style_recipes.append(REVERB[dsp["reverb_type"]])
    if mod.get("analog_drift", 0) >= 0.2:
        style_recipes.append("slow-drift")
    if mod.get("tape_wobble", 0) >= 0.2:
        style_recipes.append("tape-wobble")
    if mod.get("trance_gate", 0) >= 0.2:
        style_recipes.append("trance-gate")

    roles = {}
    for name, anchor in style["anchors"].items():
        if anchor["archetype"] not in ARCHETYPE:
            continue                                     # cymbal: no voice (GEN_MERGE §2)
        role, recipes = ARCHETYPE[anchor["archetype"]]
        if role in roles:
            continue
        recipes = list(recipes)
        params = anchor.get("params", {})
        if role in BASSES and style["dna"].get("glide_amount", 0) >= 0.7 and role == "sub_808" and "808-slide" not in recipes:
            recipes.append("808-slide")
        if role == "sub_808" and dsp.get("drive_model") in ("hard", "fold") and "808-slide" in recipes:
            recipes[recipes.index("808-slide")] = "808-distorted"
        if role in MELODIC:
            for r in style_recipes:
                lfo_busy = any(x in LFO2_RECIPES for x in recipes)
                fx_busy = any(x in MODFX_RECIPES for x in recipes)
                if r in recipes or (r in LFO2_RECIPES and lfo_busy) or (r in MODFX_RECIPES and fx_busy):
                    continue
                if r == "trance-gate" and role not in ("pad", "stab"):
                    continue                              # a gated pad or stab; a gated lead or bell is a different sound
                recipes.append(r)
            if params.get("delay_send", 0) >= 0.4:
                recipes.append("ping-delay")
        elif role in ("kick", "snare", "hihat", "clap", "perc"):
            if dsp.get("drive_model") == "crush":
                recipes.append("bitcrush")                # 12-bit sampler drums
            if role == "snare" and dsp.get("reverb_type") in REVERB:
                recipes.append(REVERB[dsp["reverb_type"]])
        drive = DRIVE.get(dsp.get("drive_model"))
        if params.get("drive", 0) >= 0.5 and drive and role != "sub_808" and drive not in recipes:
            recipes.append(drive)
        if mod.get("sidechain_pump", 0) >= 0.5 and role in MELODIC - {"bell", "lead"}:
            recipes.append("sidechain")
        entry = {"recipes": recipes}
        dims = sparse(bridged_dims(anchor.get("dna", {}), {}))
        if dims:
            entry["dims"] = dims
        entry["params"] = anchor_params(style, anchor, role, recipes)
        if not entry["params"]:
            del entry["params"]
        roles[role] = entry

    return roles


def reference(style):
    dsp = style["dsp_profile"]
    roles = build_roles(style)

    signature = dsp.get("character", "")
    for brand, plain in BRANDS.items():
        signature = signature.replace(brand, plain)
    lo, hi = style["tempo_range_bpm"]
    ref = {
        "key": style["legacy_id"],
        "display": style["display_name"],
        "kind": "artist",
        "aliases": list(dict.fromkeys(style["prompt_aliases"] + [style["display_name"].lower()])),
        "genres": genres_for(style),
        "dims": sparse(bridged_dims(style["dna"], dsp)),
        "bpm": round((lo + hi) / 2),
    }
    if style["groove"].get("pattern_hint") == "drill" or "minor" in signature.lower():
        ref["scale"] = "minor"
    ref["signature"] = signature[:1].lower() + signature[1:]
    ref["roles"] = roles
    return ref


def main():
    check = "--check" in sys.argv
    text = CATALOG.read_text(encoding="utf-8")
    catalog = json.loads(text)
    source = json.loads(SOURCE.read_text(encoding="utf-8"))
    refs = catalog["references"]
    keys = [r["key"] for r in refs]
    added = []
    for style in source["styles"].values():
        key = style["legacy_id"]
        if key in keys and not any(r.get("from_v3") for r in refs if r["key"] == key):
            enrich(refs[keys.index(key)], style)         # a style the catalog already had (GEN-02)
            continue
        new = reference(style)
        new["from_v3"] = True
        if key in keys:
            refs[keys.index(key)] = new
        else:
            last_artist = max(i for i, r in enumerate(refs) if r.get("kind") == "artist")
            refs.insert(last_artist + 1, new)
            keys = [r["key"] for r in refs]
        added.append(key)
        # The new style owns its aliases: an older reference that carried them before the style existed lets go
        # (pop_smoke had "808melo" and "brooklyn drill").
        owned = {a.lower() for a in new["aliases"]}
        for r in refs:
            if r["key"] != key:
                kept = [a for a in r["aliases"] if a.lower() not in owned]
                if len(kept) != len(r["aliases"]):
                    print(f"  {r['key']} lets go of", [a for a in r["aliases"] if a.lower() in owned])
                    r["aliases"] = kept
    out = json.dumps(catalog, indent=1, ensure_ascii=False) + ("\n" if text.endswith("\n") else "")
    if check:
        sys.exit(0 if out == text else 1)
    CATALOG.write_text(out, encoding="utf-8")
    print("references from v3:", ", ".join(added))


if __name__ == "__main__":
    main()
