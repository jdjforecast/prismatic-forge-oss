#!/usr/bin/env python3
"""Builds the v3 data files for Prismatic Forge from the maintainer's v2.0.0 files.
Every conversion rule is explicit here so the result is reproducible."""
import json, os, sys, copy

# Usage: python3 tools/gen_v3/build_data.py <dir with v2 artist_dna_matrix_full.json> docs/gen_v3
# Only the artist matrix is read; vocabulary, archetypes and rules are written out in full below.
SRC = sys.argv[1] if len(sys.argv) > 1 else "legacy"
OUT = sys.argv[2] if len(sys.argv) > 2 else "docs/gen_v3"
os.makedirs(OUT, exist_ok=True)
old_dna = json.load(open(os.path.join(SRC, "artist_dna_matrix_full.json"), encoding="utf-8"))
V = "3.0.0"

def R(lo, default, hi):
    return {"min": lo, "default": default, "max": hi}

# ---------------------------------------------------------------- dimensions
DIMS = [
    ("brightness", "Target spectral centroid. centroid_hz = 200 * 60^x (200 Hz .. 12 kHz).", 0.5),
    ("warmth", "Low-mid weight and even-harmonic saturation (200-500 Hz).", 0.5),
    ("transient_snap", "Attack sharpness: energy concentrated in the first 25 ms.", 0.5),
    ("space_decay", "Reverb/delay send and tail length.", 0.3),
    ("drive_level", "Non-linear saturation amount.", 0.3),
    ("rhythm_subdiv", "Sequencer grid. <0.2 1/4, <0.4 1/8, <0.7 1/16, <0.85 1/16T, else 1/32.", 0.5),
    ("swing_bias", "Swing. swing_percent = 50 + 25 * x (50% .. 75%).", 0.0),
    ("sub_weight", "Fundamental energy 30-80 Hz vs harmonic bite.", 0.5),
    ("pitch_env_depth", "Pitch envelope drop amount (kicks, toms, 808 punch).", 0.3),
    ("glide_amount", "Portamento amount. 0 = none, 1 = long slides. Renamed from glide_rate (the old name read as 'speed', the values meant 'amount').", 0.0),
    ("metallic_inharmonicity", "Non-integer FM ratios and ring-mod content.", 0.1),
    ("noise_mix", "Noise vs tonal body.", 0.2),
    ("stereo_spread", "Unison spread and width above 120 Hz. Never affects content below 120 Hz.", 0.4),
    ("motion_rate", "LFO / trance-gate / sidechain-pump activity.", 0.3),
]
DIM_NAMES = [d[0] for d in DIMS]

# ---------------------------------------------------------------- canonical params (bridge to ParamTable)
def P(unit, lo, hi, engines, desc=""):
    return {"unit": unit, "min": lo, "max": hi, "engines": engines, "param_ids": [], "description": desc}
def E(values, engines, desc=""):
    return {"unit": "enum", "values": values, "engines": engines, "param_ids": [], "description": desc}
S, D, B = ["synth_voice"], ["drum_voice"], ["synth_voice", "drum_voice"]
CANON = {
    "osc_wave": E(["sine", "triangle", "saw", "square", "pulse", "wavetable"], S),
    "osc_b_octave": P("oct", -3, 3, S, "OSC B octave offset (used for octave doubling)"),
    "osc_sync": {"unit": "bool", "engines": S, "param_ids": []},
    "unison": P("voices", 1, 7, S),
    "detune": P("norm", 0, 1, S),
    "voice_mode": E(["poly", "mono", "legato"], S),
    "filter_model": E(["lp12", "lp24", "bp", "hp", "notch", "ladder", "formant", "comb", "diode", "scream"], S, "same names as filterTypes() in code"),
    "cutoff_hz": P("Hz", 20, 20000, B),
    "resonance": P("norm", 0, 1, S),
    "vowel": E(["a", "e", "i", "o", "u"], S, "formant filter only"),
    "filter_env_amount": P("norm", -1, 1, S),
    "filter_env_decay_ms": P("ms", 1, 5000, S),
    "drive_model": E(["tube", "fold", "crush", "hard", "tape", "transformer"], B, "same names as the Drive types in code"),
    "drive": P("norm", 0, 1, B),
    "bit_depth": P("bits", 4, 24, B, "realised with the Crush drive type"),
    "attack_ms": P("ms", 0, 10000, B),
    "decay_ms": P("ms", 1, 20000, B),
    "sustain": P("norm", 0, 1, S),
    "release_ms": P("ms", 1, 20000, S),
    "glide_ms": P("ms", 0, 1000, S),
    "pitch_bend_range_st": P("st", 0, 48, S),
    "pitch_drop_st": P("st", 0, 60, B, "pitch envelope depth"),
    "pitch_decay_ms": P("ms", 1, 500, B),
    "sub_level": P("norm", 0, 1, S),
    "noise_level": P("norm", 0, 1, S),
    "fm_amount": P("norm", 0, 1, B),
    "fm_ratio": P("ratio", 0.25, 16, B),
    "stereo_width": P("norm", 0, 1, B),
    "reverb_send": P("norm", 0, 1, B),
    "delay_send": P("norm", 0, 1, S),
    "delay_sync": E(["1/4", "1/8", "1/8d", "1/16", "1/8t"], S),
    "delay_pingpong": {"unit": "bool", "engines": S, "param_ids": []},
    "chorus": P("norm", 0, 1, S),
    "sidechain_duck": P("norm", 0, 1, S),
    "reverb_duck": P("norm", 0, 1, B, "reverb/delay tail ducked by the dry signal"),
    "trance_gate": P("norm", 0, 1, S),
    "tremolo_rate_hz": P("Hz", 0, 20, S),
    "wow_flutter": P("norm", 0, 1, S),
    "analog_drift": P("norm", 0, 1, S),
    "mono": {"unit": "bool", "engines": S, "param_ids": []},
    # drum voice
    "drum_mode": E(["kick", "snare", "clap", "rim", "hat_closed", "hat_open", "tom", "shaker", "bell", "cymbal"], D),
    "click": P("norm", 0, 1, D),
    "tone_hz": P("Hz", 40, 4000, D),
    "end_hz": P("Hz", 25, 120, D),
    "noise_color": E(["white", "pink"], D),
    "noise_mix": P("norm", 0, 1, D),
    "hp_hz": P("Hz", 500, 16000, D),
    "metal_tune": P("x", 0.5, 2.0, D, "multiplier on the 6-oscillator set"),
    "choke": {"unit": "bool", "engines": D, "param_ids": []},
    "cymbal_type": E(["crash", "ride", "splash"], D),
}

# ---------------------------------------------------------------- archetypes
G_SUB = "sub_mono"; G_TR = "transient"; G_MUD = "mud"; G_PI = "piercing"; G_KICK = "kick_attack"
ARCH = {
  "drums": {
    "kick":       {"engine": "drum_voice", "params": {"drum_mode": "kick", "pitch_drop_st": R(12, 36, 60), "pitch_decay_ms": R(10, 30, 80), "end_hz": R(38, 48, 60), "decay_ms": R(150, 350, 1500), "click": R(0, 0.4, 1), "drive": R(0, 0.3, 1), "stereo_width": 0}, "guards": [G_KICK, G_SUB]},
    "snare":      {"engine": "drum_voice", "params": {"drum_mode": "snare", "tone_hz": R(150, 195, 280), "noise_mix": R(0.3, 0.65, 0.9), "decay_ms": R(80, 220, 400), "hp_hz": R(1500, 4500, 8000), "noise_color": "white"}, "guards": [G_TR]},
    "clap":       {"engine": "drum_voice", "params": {"drum_mode": "clap", "decay_ms": R(100, 180, 400), "hp_hz": R(600, 800, 2000), "stereo_width": R(0, 0.45, 0.8)}, "guards": [G_TR]},
    "rim":        {"engine": "drum_voice", "params": {"drum_mode": "rim", "tone_hz": R(700, 840, 1800), "decay_ms": R(20, 60, 150)}, "guards": [G_TR]},
    "hat_closed": {"engine": "drum_voice", "params": {"drum_mode": "hat_closed", "hp_hz": R(6000, 7500, 11000), "decay_ms": R(15, 45, 90), "metal_tune": R(0.6, 1.0, 1.6), "choke": True}, "guards": [G_TR]},
    "hat_open":   {"engine": "drum_voice", "params": {"drum_mode": "hat_open", "hp_hz": R(6000, 7500, 11000), "decay_ms": R(150, 350, 900), "metal_tune": R(0.6, 1.0, 1.6)}, "guards": []},
    "tom":        {"engine": "drum_voice", "params": {"drum_mode": "tom", "tone_hz": R(60, 110, 300), "pitch_drop_st": R(0, 7, 24), "decay_ms": R(100, 300, 800)}, "guards": [G_KICK]},
    "shaker":     {"engine": "drum_voice", "params": {"drum_mode": "shaker", "hp_hz": R(3000, 6000, 10000), "decay_ms": R(20, 60, 150)}, "guards": [G_TR]},
    "perc_bell":  {"engine": "drum_voice", "params": {"drum_mode": "bell", "tone_hz": R(300, 840, 3000), "fm_ratio": R(1.4, 2.76, 3.5), "decay_ms": R(100, 500, 2000)}, "guards": []},
    "cymbal":     {"engine": "drum_voice", "status": "later", "fallback": "drums.hat_open", "params": {"drum_mode": "cymbal", "cymbal_type": "crash", "decay_ms": R(400, 2500, 4500), "hp_hz": R(3000, 6000, 9000), "stereo_width": R(0.5, 0.9, 1.0)}, "guards": []},
  },
  "basses": {
    "sub_bass":   {"engine": "synth_voice", "params": {"voice_mode": "legato", "osc_wave": "sine", "cutoff_hz": R(120, 180, 400), "drive": R(0, 0.2, 0.5), "glide_ms": R(0, 20, 120), "mono": True, "unison": 1}, "guards": [G_SUB, G_PI]},
    "bass_808":   {"engine": "synth_voice", "params": {"voice_mode": "legato", "osc_wave": "sine", "drive": R(0.3, 0.7, 1.0), "drive_model": "hard", "decay_ms": R(400, 1200, 3000), "pitch_drop_st": R(0, 12, 24), "pitch_decay_ms": R(10, 40, 120), "glide_ms": R(0, 80, 200), "pitch_bend_range_st": 24, "mono": True, "unison": 1}, "guards": [G_SUB, G_KICK]},
    "reese_bass": {"engine": "synth_voice", "params": {"voice_mode": "mono", "osc_wave": "saw", "unison": R(2, 3, 5), "detune": R(0.2, 0.35, 0.6), "cutoff_hz": R(300, 900, 3000), "sub_level": R(0.3, 0.6, 0.9), "chorus": R(0, 0.3, 0.6), "mono": True}, "guards": [G_SUB, G_MUD]},
    "pluck_bass": {"engine": "synth_voice", "params": {"voice_mode": "mono", "osc_wave": "saw", "cutoff_hz": R(200, 500, 2000), "filter_env_amount": R(0.4, 0.75, 1.0), "filter_env_decay_ms": R(90, 150, 220), "resonance": R(0.1, 0.4, 0.6), "sub_level": R(0.2, 0.5, 0.8), "mono": True}, "guards": [G_SUB, G_TR]},
    "acid_bass":  {"engine": "synth_voice", "params": {"voice_mode": "legato", "osc_wave": "saw", "filter_model": "diode", "cutoff_hz": R(200, 600, 3000), "resonance": R(0.5, 0.75, 0.95), "filter_env_amount": R(0.4, 0.7, 1.0), "filter_env_decay_ms": R(80, 200, 600), "glide_ms": R(20, 60, 120), "drive": R(0.1, 0.4, 0.8), "mono": True}, "guards": [G_SUB]},
    "growl_bass": {"engine": "synth_voice", "params": {"voice_mode": "mono", "osc_wave": "wavetable", "fm_amount": R(0.3, 0.6, 1.0), "filter_model": "formant", "drive": R(0.5, 0.8, 1.0), "drive_model": "fold", "trance_gate": R(0, 0.3, 0.7), "mono": True}, "guards": [G_SUB, G_PI]},
  },
  "pads": {
    "warm_pad":     {"engine": "synth_voice", "params": {"voice_mode": "poly", "osc_wave": "saw", "unison": R(3, 5, 7), "detune": R(0.2, 0.35, 0.5), "attack_ms": R(200, 600, 2000), "release_ms": R(800, 1800, 4000), "cutoff_hz": R(600, 1500, 4000), "analog_drift": R(0.1, 0.3, 0.5)}, "guards": [G_MUD, G_PI]},
    "ambient_pad":  {"engine": "synth_voice", "params": {"voice_mode": "poly", "osc_wave": "wavetable", "unison": 7, "attack_ms": R(600, 1200, 1800), "release_ms": R(1200, 2500, 3500), "reverb_send": R(0.4, 0.7, 0.9), "cutoff_hz": R(800, 2500, 8000)}, "guards": [G_MUD]},
    "supersaw_pad": {"engine": "synth_voice", "params": {"voice_mode": "poly", "osc_wave": "saw", "unison": 7, "detune": R(0.4, 0.65, 0.8), "trance_gate": R(0, 0.5, 1.0), "cutoff_hz": R(2000, 6000, 12000), "attack_ms": R(5, 40, 300)}, "guards": [G_MUD, G_PI]},
    "vocal_pad":    {"engine": "synth_voice", "params": {"voice_mode": "poly", "osc_wave": "saw", "filter_model": "formant", "vowel": "o", "sidechain_duck": R(0.3, 0.8, 1.0), "attack_ms": R(100, 400, 1200)}, "guards": [G_MUD]},
    "brass_pad":    {"engine": "synth_voice", "params": {"voice_mode": "poly", "osc_wave": "saw", "unison": R(2, 4, 7), "detune": R(0.2, 0.4, 0.6), "filter_env_amount": R(0.2, 0.4, 0.7), "attack_ms": R(40, 120, 400), "cutoff_hz": R(800, 2500, 6000)}, "guards": [G_MUD, G_PI]},
    "string_pad":   {"engine": "synth_voice", "params": {"voice_mode": "poly", "osc_wave": "saw", "unison": R(3, 5, 7), "detune": R(0.1, 0.25, 0.4), "attack_ms": R(150, 500, 1500), "cutoff_hz": R(600, 1400, 4000), "wow_flutter": R(0, 0.2, 0.5)}, "guards": [G_MUD, G_PI]},
  },
  "synths": {
    "saw_lead":      {"engine": "synth_voice", "params": {"voice_mode": "mono", "osc_wave": "saw", "unison": R(1, 3, 5), "cutoff_hz": R(1500, 4000, 12000), "drive": R(0.2, 0.6, 0.9), "glide_ms": R(0, 30, 120)}, "guards": [G_PI]},
    "supersaw_lead": {"engine": "synth_voice", "params": {"voice_mode": "poly", "osc_wave": "saw", "unison": 7, "detune": R(0.4, 0.65, 0.8), "filter_model": "ladder", "cutoff_hz": R(2000, 6000, 14000), "drive": R(0.3, 0.7, 0.9)}, "guards": [G_PI]},
    "mono_lead":     {"engine": "synth_voice", "params": {"voice_mode": "legato", "osc_wave": "saw", "filter_model": "ladder", "resonance": R(0.2, 0.5, 0.8), "glide_ms": R(30, 90, 200), "drive": R(0.4, 0.8, 1.0), "delay_send": R(0.2, 0.4, 0.6)}, "guards": [G_PI]},
    "sync_lead":     {"engine": "synth_voice", "params": {"voice_mode": "legato", "osc_wave": "saw", "osc_sync": True, "glide_ms": R(20, 60, 150), "delay_send": R(0.2, 0.4, 0.6)}, "guards": [G_PI]},
    "poly_stab":     {"engine": "synth_voice", "params": {"voice_mode": "poly", "osc_wave": "saw", "unison": R(1, 3, 5), "filter_env_amount": R(0.3, 0.6, 0.9), "filter_env_decay_ms": R(80, 180, 400), "decay_ms": R(100, 250, 600), "sustain": R(0, 0.1, 0.4)}, "guards": [G_TR, G_MUD]},
  },
  "keys": {
    "rhodes":     {"engine": "synth_voice", "params": {"voice_mode": "poly", "osc_wave": "sine", "fm_amount": R(0.15, 0.3, 0.5), "fm_ratio": 1.0, "decay_ms": R(800, 2000, 4000), "tremolo_rate_hz": R(0, 4.5, 7)}, "guards": [G_MUD], "note": "FM tine approximation"},
    "organ_stab": {"engine": "synth_voice", "params": {"voice_mode": "poly", "osc_wave": "square", "osc_b_octave": 1, "attack_ms": R(1, 3, 10), "decay_ms": R(100, 300, 800), "sustain": R(0, 0.3, 1.0)}, "guards": [G_MUD]},
    "piano_chop": {"engine": "synth_voice", "params": {"voice_mode": "poly", "osc_wave": "triangle", "fm_amount": R(0.05, 0.15, 0.3), "decay_ms": R(300, 600, 1500), "wow_flutter": R(0, 0.2, 0.4)}, "guards": [G_MUD, G_TR], "note": "synthesized approximation; a sampled piano layer comes from the SAMPLE tab"},
  },
  "plucks": {
    "saw_pluck":    {"engine": "synth_voice", "params": {"voice_mode": "poly", "osc_wave": "saw", "unison": R(1, 3, 7), "filter_env_amount": R(0.4, 0.7, 1.0), "filter_env_decay_ms": R(60, 120, 250), "decay_ms": R(80, 150, 400), "sustain": 0, "delay_send": R(0, 0.4, 0.6)}, "guards": [G_TR]},
    "fm_pluck":     {"engine": "synth_voice", "params": {"voice_mode": "poly", "osc_wave": "sine", "fm_amount": R(0.2, 0.4, 0.7), "fm_ratio": R(1.0, 2.0, 3.5), "decay_ms": R(100, 180, 400), "sustain": 0}, "guards": [G_TR]},
    "string_pluck": {"engine": "synth_voice", "params": {"voice_mode": "poly", "osc_wave": "saw", "cutoff_hz": R(800, 2500, 6000), "filter_env_amount": R(0.5, 0.8, 1.0), "filter_env_decay_ms": R(40, 90, 200), "decay_ms": R(120, 200, 500), "sustain": 0}, "guards": [G_TR], "note": "guitar / koto / pizzicato approximation"},
  },
  "bells": {
    "fm_bell": {"engine": "synth_voice", "params": {"voice_mode": "poly", "osc_wave": "sine", "fm_amount": R(0.3, 0.6, 0.9), "fm_ratio": R(1.4, 2.756, 3.5), "decay_ms": R(600, 1500, 4000), "reverb_send": R(0.2, 0.5, 0.8)}, "guards": [G_PI]},
    "chime":   {"engine": "synth_voice", "params": {"voice_mode": "poly", "osc_wave": "sine", "filter_model": "comb", "fm_amount": R(0.1, 0.3, 0.5), "decay_ms": R(800, 2000, 5000), "reverb_send": R(0.5, 0.75, 0.9)}, "guards": [G_PI]},
  },
}
LEGACY_ARCH = {
  "drums.hat": "drums.hat_closed", "cymbals.crash": "drums.cymbal", "cymbals.ride": "drums.cymbal",
  "basses.drill_808": "basses.bass_808", "pads.ambient_fdn_pad": "pads.ambient_pad", "pads.vocal_chiff_pad": "pads.vocal_pad",
  "synths.hypersaw_lead": "synths.supersaw_lead", "synths.sync_solo_lead": "synths.sync_lead",
  "plucks.kalimba_fm_pluck": "plucks.fm_pluck", "plucks.trance_pluck": "plucks.saw_pluck",
  "bells.fm_metallic_bell": "bells.fm_bell", "bells.chime_shimmer": "bells.chime",
}

# ---------------------------------------------------------------- styles (converted from artist matrix)
STYLE_META = {
  # old_id: (new_id, display_name, genre_category, filter_model, drive_model, reverb_type, modulation, pattern_hint)
  "rufus_du_sol": ("melodic_drift_house", "Melodic Drift House", "House", "ladder", "tape", "plate", {"sidechain_pump": 0.5, "analog_drift": 0.4}, "four_on_floor"),
  "fred_again": ("emotional_ukg", "Emotional UKG", "UKBass", "lp12", "hard", "room", {"sidechain_pump": 0.6, "analog_drift": 0.1}, "ukg_2step"),
  "funk_tribu": ("neo_rave_trance", "Neo-Rave Trance", "Electronic", "scream", "fold", "hall", {"trance_gate": 0.7}, "four_on_floor"),
  "metro_boomin": ("dark_cinematic_trap", "Dark Cinematic Trap", "Trap", "ladder", "hard", "room", {"sidechain_pump": 0.1}, "trap_halftime"),
  "mike_dean": ("epic_analog_hiphop", "Epic Analog Hip-Hop", "HipHop", "ladder", "tube", "hall", {"analog_drift": 0.3}, "hiphop"),
  "alchemist": ("dusty_boombap", "Dusty Boom Bap", "HipHop", "lp12", "crush", "room", {"tape_wobble": 0.4}, "boombap"),
  "tainy": ("neon_reggaeton", "Neon Reggaeton", "LatinUrban", "formant", "tube", "hall", {"sidechain_pump": 0.3, "trance_gate": 0.2}, "dembow"),
  "bizarrap": ("electro_dembow_session", "Electro Dembow Session", "LatinUrban", "ladder", "fold", "plate", {"sidechain_pump": 0.6}, "dembow"),
  "808_melo": ("sliding_drill", "Sliding Drill", "Drill", "lp12", "hard", "plate", {}, "drill"),
  "axl_beats": ("brooklyn_drill", "Brooklyn Drill", "Drill", "ladder", "hard", "room", {}, "drill"),
}
PROMPT_ALIASES = {
  "rufus_du_sol": ["rufus du sol", "rufus"], "fred_again": ["fred again"], "funk_tribu": ["funk tribu"],
  "metro_boomin": ["metro boomin", "metro"], "mike_dean": ["mike dean"], "alchemist": ["alchemist", "the alchemist"],
  "tainy": ["tainy"], "bizarrap": ["bizarrap", "biza"], "808_melo": ["808melo", "808 melo"], "axl_beats": ["axl beats", "axl"],
}
ROLLS = {"triplet_rolls": "triplet", "rolls_32nd_triplet": "32nd_triplet", "rolls_velocity_ramp": "32nd_ramp"}

def archetype_for(role, label):
    L = label.lower()
    if role == "kick": return "drums.kick"
    if role == "hat": return "drums.hat_closed"
    if role == "cymbal": return "drums.cymbal"
    if role == "snare":
        if "clap" in L and "snare" not in L: return "drums.clap"
        if "rim" in L: return "drums.rim"
        return "drums.snare"
    if role == "bass":
        if "808" in L: return "basses.bass_808"
        if "reese" in L: return "basses.reese_bass"
        if "sub" in L and "pluck" not in L and "donk" not in L: return "basses.sub_bass"
        return "basses.pluck_bass"
    if role == "pad":
        if "supersaw" in L or "saw_swell" in L: return "pads.supersaw_pad"
        if "vocal" in L: return "pads.vocal_pad"
        if "brass" in L: return "pads.brass_pad"
        if "string" in L or "mellotron" in L: return "pads.string_pad"
        if "drone" in L or "cyber" in L: return "pads.ambient_pad"
        return "pads.warm_pad"
    if role == "synth":
        if "rhodes" in L: return "keys.rhodes"
        if "organ" in L: return "keys.organ_stab"
        if "piano" in L: return "keys.piano_chop"
        if "hypersaw" in L or "supersaw" in L: return "synths.supersaw_lead"
        if "moog" in L or "solo" in L: return "synths.mono_lead"
        if "stab" in L or "poly" in L: return "synths.poly_stab"
        return "synths.saw_lead"
    if role == "pluck":
        if "kalimba" in L: return "plucks.fm_pluck"
        if any(k in L for k in ("pizzicato", "nylon", "guitar", "koto")): return "plucks.string_pluck"
        if "stab" in L and "pluck" not in L: return "synths.poly_stab"
        return "plucks.saw_pluck"
    if role == "bell": return "bells.fm_bell"
    raise ValueError(role)

DNA_KEYS = {"sub_weight", "transient_snap", "space_decay", "warmth", "stereo_spread"}
def convert_anchor(role, anc, gdna, groove, report):
    label = anc.get("type") or anc.get("osc_type") or ""
    out = {"archetype": archetype_for(role, label), "label": label.replace("_", " "), "dna": {}, "params": {}}
    p, d, uns = out["params"], out["dna"], []
    for k, v in anc.items():
        if k in ("type", "osc_type"): continue
        elif k in DNA_KEYS: d[k] = v
        elif k == "glide_rate": d["glide_amount"] = v
        elif k in ("pitch_drop_st", "pitch_decay_ms", "decay_ms", "drive", "bit_depth", "unison", "detune",
                   "sidechain_duck", "analog_drift", "filter_env_decay_ms", "chorus", "glide_ms",
                   "pitch_bend_range_st", "reverb_send", "mono", "choke", "stereo_width", "cutoff_hz", "wow_flutter"):
            p[k] = v
        elif k == "click_level": p["click"] = v
        elif k == "tonal_pitch_hz": p["tone_hz"] = v
        elif k == "noise_type":
            p["noise_color"] = "pink" if "pink" in v.lower() else "white"
            if out["archetype"] == "drums.snare" and "clap" in v.lower(): uns.append("snare+clap layer: use snare mode, add clap on the perc lane")
            out["label"] = v.replace("_", " ")
            out["archetype"] = archetype_for("snare", v)
        elif k in ("reverb", "diffuse_plate"): p["reverb_send"] = v
        elif k in ("shimmer", "haunting_shimmer"): p["reverb_send"] = max(p.get("reverb_send", 0), v)
        elif k in ("room_duck", "ducking"): p["reverb_duck"] = v
        elif k in ("vinyl_grit", "vinyl_noise"):
            p["noise_mix" if out["archetype"].startswith("drums.") else "noise_level"] = v
        elif k == "analog_grit": p["drive"] = v
        elif k in ("tape_aging", "tape_wobble", "pitch_flutter", "pitch_jitter"): p["wow_flutter"] = max(p.get("wow_flutter", 0), v)
        elif k == "high_boost_8khz": d["brightness"] = round(min(1.0, gdna["brightness"] + 0.4 * v), 3)
        elif k == "dark_shelf": d["brightness"] = round(max(0.0, gdna["brightness"] - 0.4 * v), 3)
        elif k == "fm_metal_ratio": p["metal_tune"] = round(min(2.0, max(0.5, v / 2.0)), 3)
        elif k == "hp_cutoff_hz": p["hp_hz"] = v
        elif k == "swing": report.append(f"{role}: per-anchor swing {v} dropped (style swing comes from dna.swing_bias)")
        elif k in ROLLS: groove["hat_rolls"] = ROLLS[k]
        elif k == "sync_dembow_3_8": groove["pattern_hint"] = "dembow"
        elif k == "gated": uns.append("gated tail (use a short decay until the cymbal voice exists)")
        elif k in ("filter_cutoff", "lowpass_hz"): p["cutoff_hz"] = v
        elif k == "trance_gate": p["trance_gate"] = v
        elif k == "trance_gate_16th": p["trance_gate"] = 0.6 if v else 0
        elif k == "portamento_ms": p["glide_ms"] = v
        elif k == "filter_env_mod": p["filter_env_amount"] = v
        elif k in ("filter_resonance", "resonance"): p["resonance"] = v
        elif k == "octave_doubling": p["osc_b_octave"] = 1 if v else 0
        elif k == "delay": p["delay_send"] = v
        elif k == "delay_dotted_8th": p["delay_send"] = v; p["delay_sync"] = "1/8d"
        elif k == "delay_pingpong": p["delay_send"] = v; p["delay_pingpong"] = True
        elif k == "tremolo_rate": p["tremolo_rate_hz"] = v
        elif k == "metal_ratio": p["fm_ratio"] = v
        elif k == "sync_mod": p["osc_sync"] = True
        elif k == "pitch_dive_release": uns.append(f"pitch_dive_release={v} (no engine feature yet)")
        else: raise KeyError(f"unmapped anchor key {role}.{k}")
    if role == "cymbal":
        L = label.lower()
        p["cymbal_type"] = "ride" if "ride" in L else "splash" if "splash" in L else "crash"
    if uns: out["unsupported"] = uns
    if not d: del out["dna"]
    return out

styles, report = {}, []
for old_id, a in old_dna["artists"].items():
    new_id, disp, cat, fm, dm, rv, mod, hint = STYLE_META[old_id]
    gdna = dict(a["global_dna"]); gdna["glide_amount"] = gdna.pop("glide_rate")
    groove = {"swing_percent": round(50 + 25 * gdna["swing_bias"], 1), "timing_offset_ms": 0, "hat_rolls": "none", "pattern_hint": hint}
    anchors = {role: convert_anchor(role, anc, a["global_dna"], groove, report) for role, anc in a["category_anchors"].items()}
    styles[new_id] = {
        "display_name": disp, "legacy_id": old_id, "inspired_by": a["name"], "prompt_aliases": PROMPT_ALIASES[old_id],
        "genre_category": cat, "genre_text": a["genre"], "tempo_range_bpm": a["tempo_range"],
        "dna": {k: gdna[k] for k in DIM_NAMES},
        "dsp_profile": {"filter_model": fm, "drive_model": dm, "reverb_type": rv, "modulation": mod,
                         "character": a["dsp_profile"]["character"]},
        "groove": groove, "anchors": anchors,
    }

style_file = {
  "schema_version": V,
  "$comment": "SOURCE MATERIAL, not loaded by the plugin. The runtime catalog is Resources/styles.json (code schema). GEN tickets merge from here. Converted from artist_dna_matrix_full.json v2.0.0 by build_data.py. Values are the maintainer's; enums, modulation amounts and pattern hints are Claude's proposals (marked in HANDOFF). display_name is what the UI shows; inspired_by and prompt_aliases are never displayed (decision D1).",
  "dimensions": [{"name": n, "range": [0.0, 1.0], "default": dflt, "description": desc} for n, desc, dflt in DIMS],
  "enums": {"genre_category": ["Electronic", "House", "Techno", "HipHop", "Trap", "Drill", "LatinUrban", "UKBass", "Ambient", "Synthwave", "Other"],
            "reverb_type": ["hall", "plate", "room", "spring", "shimmer"],
            "hat_rolls": ["none", "triplet", "32nd", "32nd_triplet", "32nd_ramp"],
            "pattern_hint": ["four_on_floor", "ukg_2step", "trap_halftime", "hiphop", "boombap", "dembow", "drill", "breakbeat"],
            "modulation_keys": ["sidechain_pump", "analog_drift", "trance_gate", "tape_wobble"]},
  "styles": styles,
}

# ---------------------------------------------------------------- vocabulary
def g(aliases, styles_w, bias, tempo=None, pending=None):
    o = {"aliases": aliases, "styles": [{"style_id": s, "weight": w} for s, w in styles_w], "bias": bias}
    if tempo: o["tempo_range_bpm"] = tempo
    if pending: o["pending_styles"] = pending
    return o
GENRES = {
  "hiphop":        g(["hip hop", "hiphop", "rap"], [("epic_analog_hiphop", 0.4), ("dusty_boombap", 0.3), ("dark_cinematic_trap", 0.3)], {"warmth": 0.75}, [85, 100]),
  "trap":          g(["trap"], [("dark_cinematic_trap", 0.7), ("epic_analog_hiphop", 0.3)], {"sub_weight": 0.95, "rhythm_subdiv": 0.75}, [130, 150]),
  "boombap":       g(["boom bap", "boombap"], [("dusty_boombap", 1.0)], {"swing_bias": 0.7, "noise_mix": 0.5}, [82, 95]),
  "lofi":          g(["lofi", "lo fi", "chillhop"], [("dusty_boombap", 0.8)], {"brightness": 0.35, "noise_mix": 0.6, "swing_bias": 0.55}, [70, 90]),
  "drill":         g(["drill"], [("sliding_drill", 0.6), ("brooklyn_drill", 0.4)], {"glide_amount": 0.9, "transient_snap": 0.97}, [140, 145]),
  "uk_drill":      g(["uk drill", "ukdrill"], [("sliding_drill", 1.0)], {"glide_amount": 0.95, "pitch_env_depth": 0.85}, [140, 145]),
  "ny_drill":      g(["ny drill", "brooklyn drill", "bk drill"], [("brooklyn_drill", 1.0)], {}, [140, 145]),
  "reggaeton":     g(["reggaeton", "regueton", "reguetón", "perreo"], [("neon_reggaeton", 0.7), ("electro_dembow_session", 0.3)], {"sub_weight": 0.95}, [88, 100]),
  "dembow":        g(["dembow"], [("neon_reggaeton", 0.5), ("electro_dembow_session", 0.5)], {"transient_snap": 0.95}, [95, 125]),
  "latin_trap":    g(["latin trap", "trap latino"], [("electro_dembow_session", 0.5), ("dark_cinematic_trap", 0.5)], {}, [130, 150]),
  "house":         g(["house"], [("melodic_drift_house", 0.5), ("emotional_ukg", 0.3)], {"rhythm_subdiv": 0.5, "motion_rate": 0.6}, [120, 128]),
  "melodic_house": g(["melodic house", "melodic techno", "afterlife"], [("melodic_drift_house", 1.0)], {"warmth": 0.85, "space_decay": 0.8}, [118, 126]),
  "ukg":           g(["ukg", "uk garage", "garage", "2 step", "2step"], [("emotional_ukg", 1.0)], {"swing_bias": 0.62}, [128, 136]),
  "trance":        g(["trance", "rave", "hard dance", "eurodance"], [("neo_rave_trance", 1.0)], {"brightness": 0.9, "motion_rate": 0.9}, [138, 150]),
  "techno":        g(["techno"], [], {"brightness": 0.45, "drive_level": 0.65, "space_decay": 0.6, "motion_rate": 0.6, "swing_bias": 0.0}, [125, 145], ["peak_time_acid_techno", "industrial_techno"]),
  "dnb":           g(["dnb", "drum and bass", "drum n bass", "jungle"], [], {"transient_snap": 0.9, "rhythm_subdiv": 0.8, "sub_weight": 0.9}, [170, 176], ["neurofunk", "liquid_dnb"]),
  "dubstep":       g(["dubstep", "riddim", "bass music"], [], {"drive_level": 0.9, "metallic_inharmonicity": 0.6, "sub_weight": 0.9}, [140, 150], ["modern_bass_growl"]),
  "synthwave":     g(["synthwave", "retrowave", "80s", "outrun"], [], {"warmth": 0.7, "stereo_spread": 0.8, "space_decay": 0.6}, [80, 118], ["darksynth"]),
  "ambient":       g(["ambient", "drone", "atmospheric"], [], {"space_decay": 0.95, "transient_snap": 0.1, "motion_rate": 0.2}, [60, 90], ["generative_ambient"]),
  "afrobeats":     g(["afrobeats", "afrobeat", "amapiano"], [], {"swing_bias": 0.3, "warmth": 0.7, "transient_snap": 0.8}, [100, 115]),
  "baile_funk":    g(["baile funk", "funk carioca", "brazilian funk"], [], {"transient_snap": 0.95, "drive_level": 0.7}, [125, 135]),
  "cinematic":     g(["cinematic", "epic", "film score"], [("epic_analog_hiphop", 0.4)], {"space_decay": 0.85, "stereo_spread": 0.85}, [70, 120]),
}
def role(archetype, aliases, hint=None):
    o = {"archetype": archetype, "aliases": aliases}
    if hint: o["sequencer_hint"] = hint
    return o
ROLES = {
  "kick": role("drums.kick", ["kick", "kick drum", "bd", "bombo"]),
  "snare": role("drums.snare", ["snare", "sd", "caja", "redoblante"]),
  "clap": role("drums.clap", ["clap", "claps", "palmas", "aplauso"]),
  "rim": role("drums.rim", ["rim", "rimshot", "aro", "timbal", "timbau"]),
  "hat": role("drums.hat_closed", ["hat", "hihat", "hi hat", "hh", "closed hat", "charles"]),
  "open_hat": role("drums.hat_open", ["open hat", "oh", "hat abierto"]),
  "cymbal": role("drums.cymbal", ["cymbal", "crash", "ride", "splash", "platillo"]),
  "tom": role("drums.tom", ["tom", "toms"]),
  "shaker": role("drums.shaker", ["shaker", "maraca", "maracas", "guiro"]),
  "perc": role("drums.perc_bell", ["perc", "percussion", "percusion", "cowbell", "cencerro"]),
  "808": role("basses.bass_808", ["808", "808s", "ocho cero ocho"]),
  "bass": role("basses.pluck_bass", ["bass", "bassline", "bajo", "linea de bajo"]),
  "sub": role("basses.sub_bass", ["sub", "sub bass", "subbass", "sub bajo"]),
  "reese": role("basses.reese_bass", ["reese"]),
  "pad": role("pads.warm_pad", ["pad", "pads", "colchon", "atmosfera"]),
  "strings": role("pads.string_pad", ["strings", "cuerdas"]),
  "brass": role("pads.brass_pad", ["brass", "metales", "horns"]),
  "lead": role("synths.saw_lead", ["lead", "melody", "melodia", "solo"]),
  "synth": role("synths.saw_lead", ["synth", "sinte", "sintetizador"]),
  "stab": role("synths.poly_stab", ["stab", "stabs", "chord stab", "chords", "acordes"]),
  "keys": role("keys.rhodes", ["keys", "rhodes", "electric piano", "ep", "piano electrico"]),
  "organ": role("keys.organ_stab", ["organ", "organo"]),
  "piano": role("keys.piano_chop", ["piano"]),
  "pluck": role("plucks.saw_pluck", ["pluck", "plucks", "punteo"]),
  "arp": role("plucks.saw_pluck", ["arp", "arpeggio", "arpegio"], "arp"),
  "bell": role("bells.fm_bell", ["bell", "bells", "campana", "campanas"]),
  "chime": role("bells.chime", ["chime", "chimes", "music box", "caja de musica"]),
}
def desc(aliases, deltas, hint=None):
    o = {"aliases": aliases, "deltas": deltas}
    if hint: o["archetype_hint"] = hint
    return o
DESC = {
  "dark": desc(["dark", "oscuro", "oscura", "sombrio"], {"brightness": -0.3, "warmth": 0.2}),
  "bright": desc(["bright", "brillante", "shiny"], {"brightness": 0.35, "transient_snap": 0.1}),
  "warm": desc(["warm", "calido", "calida"], {"warmth": 0.3, "brightness": -0.1}),
  "cold": desc(["cold", "icy", "frio", "fria", "helado"], {"warmth": -0.3, "metallic_inharmonicity": 0.15}),
  "distorted": desc(["distorted", "distorsionado", "saturated", "saturado"], {"drive_level": 0.45, "warmth": 0.2}),
  "dirty": desc(["dirty", "grimy", "gritty", "sucio", "sucia"], {"drive_level": 0.35, "noise_mix": 0.3}),
  "clean": desc(["clean", "limpio", "limpia", "pure"], {"drive_level": -0.35, "noise_mix": -0.2}),
  "punchy": desc(["punchy", "con punch", "pegado", "contundente"], {"sub_weight": 0.2, "transient_snap": 0.3}),
  "hard": desc(["hard", "heavy", "duro", "pesado"], {"transient_snap": 0.2, "drive_level": 0.25, "sub_weight": 0.15}),
  "soft": desc(["soft", "gentle", "suave"], {"transient_snap": -0.3, "drive_level": -0.2}),
  "aggressive": desc(["aggressive", "agresivo", "agresiva", "angry"], {"drive_level": 0.4, "transient_snap": 0.25, "brightness": 0.15}),
  "sliding": desc(["sliding", "slide", "slides", "gliding", "deslizante"], {"glide_amount": 0.5, "pitch_env_depth": 0.3}),
  "ambient": desc(["spacey", "espacial", "ambiental", "washed"], {"space_decay": 0.4, "transient_snap": -0.2}),
  "dry": desc(["dry", "seco", "seca"], {"space_decay": -0.5}),
  "wide": desc(["wide", "ancho", "amplio", "stereo"], {"stereo_spread": 0.35}),
  "narrow": desc(["mono", "narrow", "centered"], {"stereo_spread": -0.5}),
  "metallic": desc(["metallic", "metalico", "metalica"], {"brightness": 0.2, "metallic_inharmonicity": 0.5}),
  "glassy": desc(["glassy", "crystal", "crystalline", "cristalino"], {"brightness": 0.3, "metallic_inharmonicity": 0.3}),
  "lofi": desc(["dusty", "vintage", "polvoriento", "vinyl", "vinilo", "retro"], {"brightness": -0.25, "noise_mix": 0.35, "warmth": 0.2}),
  "analog": desc(["analog", "analogico", "analogica"], {"warmth": 0.2, "stereo_spread": 0.1}),
  "digital": desc(["digital"], {"warmth": -0.2, "brightness": 0.1}),
  "deep": desc(["deep", "profundo", "profunda"], {"sub_weight": 0.3, "brightness": -0.2}),
  "fat": desc(["fat", "thick", "gordo", "grueso"], {"sub_weight": 0.2, "stereo_spread": 0.2, "warmth": 0.15}),
  "thin": desc(["thin", "delgado", "fino"], {"sub_weight": -0.3, "warmth": -0.2}),
  "short": desc(["short", "tight", "corto", "corta"], {"transient_snap": 0.2, "space_decay": -0.2}),
  "long": desc(["long", "sustained", "largo", "larga"], {"transient_snap": -0.2, "space_decay": 0.2}),
  "evolving": desc(["evolving", "moving", "evolutivo", "animated"], {"motion_rate": 0.4}),
  "rolling": desc(["rolling", "driving"], {"motion_rate": 0.25, "rhythm_subdiv": 0.15}),
  "pumping": desc(["pumping", "pump", "bombeo"], {"motion_rate": 0.4}),
  "dreamy": desc(["dreamy", "sonador", "soñador", "ethereal", "etereo"], {"space_decay": 0.35, "stereo_spread": 0.25, "transient_snap": -0.2}),
  "airy": desc(["airy", "breathy", "aireado"], {"brightness": 0.2, "noise_mix": 0.2}),
  "underwater": desc(["underwater", "submarino", "muffled", "filtered"], {"brightness": -0.45, "space_decay": 0.2}),
  "haunting": desc(["haunting", "eerie", "creepy", "tenebroso", "siniestro"], {"space_decay": 0.3, "metallic_inharmonicity": 0.2, "brightness": -0.1}),
  "detuned": desc(["detuned", "desafinado"], {"stereo_spread": 0.3, "motion_rate": 0.1}),
  "acid": desc(["acid", "acido", "squelch", "squelchy", "303"], {"drive_level": 0.2, "motion_rate": 0.2}, {"basses": "basses.acid_bass"}),
  "growl": desc(["growl", "growling", "wobble", "wobbly"], {"metallic_inharmonicity": 0.4, "motion_rate": 0.4, "drive_level": 0.3}, {"basses": "basses.growl_bass"}),
  "supersaw": desc(["supersaw", "hypersaw"], {"stereo_spread": 0.3}, {"synths": "synths.supersaw_lead", "pads": "pads.supersaw_pad"}),
  "happy": desc(["happy", "uplifting", "feliz", "alegre"], {"brightness": 0.2}),
  "sad": desc(["sad", "melancholic", "triste", "melancolico"], {"brightness": -0.15, "space_decay": 0.2}),
}
vocab = {
  "schema_version": V,
  "$comment": "Offline prompt vocabulary. English + Spanish. Genres give weighted style mixes plus absolute biases; descriptors give additive deltas; roles pick an archetype.",
  "normalization": {"lowercase": True, "strip_accents": True, "separators_to_space": ["-", "_", "/", ",", "."],
                     "strip_plural_s": False, "match": "longest_phrase_first", "max_phrase_words": 4},
  "combination_rules": {
    "genre_bias_weight": 0.5,
    "$comment": "dna = mix(style dnas by weight); then dna[d] = lerp(dna[d], genre.bias[d], genre_bias_weight); then add descriptor deltas * intensity; clamp 0..1. Several genres: average them by order of appearance weights 1.0, 0.6, 0.4.",
    "max_descriptors": 6, "duplicate_descriptors": "count once (acid + squelch = one acid)"},
  "intensity_modifiers": {"very": 1.5, "super": 1.6, "extremely": 1.8, "really": 1.4, "slightly": 0.5, "a bit": 0.5, "a little": 0.5, "kinda": 0.6,
                           "muy": 1.5, "re": 1.4, "demasiado": 1.7, "un poco": 0.5, "algo": 0.6, "ligeramente": 0.5},
  "negation": {"words": ["no", "not", "without", "less", "non", "sin", "menos", "nada de", "ni"], "scope_words": 2,
                "descriptor_effect": "multiply delta by -0.7", "effect_noun_effect": "cap the dimension at 0.1"},
  "effect_nouns": {
    "reverb": {"aliases": ["reverb", "verb", "reverberacion", "hall", "room"], "dimension": "space_decay", "with_delta": 0.3},
    "delay": {"aliases": ["delay", "echo", "eco"], "dimension": "space_decay", "with_delta": 0.2},
    "distortion": {"aliases": ["distortion", "drive", "saturation", "distorsion", "saturacion"], "dimension": "drive_level", "with_delta": 0.3},
    "noise": {"aliases": ["noise", "ruido", "hiss", "crackle"], "dimension": "noise_mix", "with_delta": 0.3},
    "glide": {"aliases": ["glide", "portamento"], "dimension": "glide_amount", "with_delta": 0.4},
    "sidechain": {"aliases": ["sidechain", "ducking"], "dimension": "motion_rate", "with_delta": 0.3},
  },
  "with_words": ["with", "con", "plus", "and"],
  "patterns": {
    "bpm": {"regex": "\\b(\\d{2,3})\\s*(?:bpm)\\b", "min": 60, "max": 200},
    "key_en": {"regex": "\\b(?:in|key of|key)\\s+([a-g])\\s*(#|b|sharp|flat)?\\s*(major|minor|maj|min|m)?\\b"},
    "key_compact": {"regex": "\\b([a-g])(#|b)?(m|min|maj)\\b", "$comment": "F#m, Cmaj, Abm. Never matches a lone 'a' (article)."},
    "key_es": {"regex": "\\ben\\s+(do|re|mi|fa|sol|la|si)\\s*(sostenido|bemol|#|b)?\\s*(mayor|menor)?\\b",
               "solfege_to_letter": {"do": "c", "re": "d", "mi": "e", "fa": "f", "sol": "g", "la": "a", "si": "b"}},
    "scale_words": {"major": ["major", "mayor", "maj"], "minor": ["minor", "menor", "min", "m"], "dorian": ["dorian", "dorico"],
                    "phrygian": ["phrygian", "frigio"], "lydian": ["lydian", "lidio"], "mixolydian": ["mixolydian", "mixolidio"],
                    "harmonic_minor": ["harmonic minor", "menor armonica"]},
  },
  "defaults": {"role": "synth", "$comment": "used when no role word is found"},
  "genres": GENRES, "sound_roles": ROLES, "descriptors": DESC,
}

# ---------------------------------------------------------------- DNA -> params map
MAP = {
  "schema_version": V,
  "$comment": "How a 0..1 DNA value moves canonical params inside the archetype range. curve: lin | log (geometric between min and max) | inv (1-x, linear) | inv_log (1-x, geometric) | step. 'within_archetype' means the target range is the archetype's min/max for that param. Mappings run after archetype defaults and before anchor params (anchor params win).",
  "canonical_params": CANON,
  "dimension_map": {
    "brightness":      [{"param": "cutoff_hz", "curve": "log", "range": "within_archetype"}, {"param": "hp_hz", "curve": "log", "range": "within_archetype", "engine": "drum_voice"}],
    "warmth":          [{"param": "drive", "curve": "lin", "scale": 0.25, "mode": "add", "only_if_drive_model": ["tube", "tape"]}],
    "transient_snap":  [{"param": "attack_ms", "curve": "inv_log", "range": "within_archetype"}, {"param": "click", "curve": "lin", "range": "within_archetype"}, {"param": "filter_env_decay_ms", "curve": "inv_log", "range": "within_archetype"}],
    "space_decay":     [{"param": "reverb_send", "curve": "lin", "range": [0.0, 0.6]}, {"param": "delay_send", "curve": "lin", "range": [0.0, 0.35]}],
    "drive_level":     [{"param": "drive", "curve": "lin", "range": "within_archetype"}],
    "rhythm_subdiv":   [{"target": "sequencer.rate", "curve": "step", "steps": [[0.2, "1/4"], [0.4, "1/8"], [0.7, "1/16"], [0.85, "1/16T"], [1.01, "1/32"]]}],
    "swing_bias":      [{"target": "sequencer.swing_percent", "formula": "50 + 25*x"}],
    "sub_weight":      [{"param": "sub_level", "curve": "lin", "range": "within_archetype"}, {"param": "end_hz", "curve": "inv", "range": "within_archetype", "engine": "drum_voice"}],
    "pitch_env_depth": [{"param": "pitch_drop_st", "curve": "lin", "range": "within_archetype"}],
    "glide_amount":    [{"param": "glide_ms", "curve": "lin", "range": "within_archetype", "only_if_voice_mode": ["mono", "legato"]}],
    "metallic_inharmonicity": [{"param": "fm_amount", "curve": "lin", "range": "within_archetype"}, {"param": "metal_tune", "curve": "lin", "range": "within_archetype", "engine": "drum_voice"}],
    "noise_mix":       [{"param": "noise_level", "curve": "lin", "range": [0.0, 0.5]}, {"param": "noise_mix", "curve": "lin", "range": "within_archetype", "engine": "drum_voice"}],
    "stereo_spread":   [{"param": "detune", "curve": "lin", "range": "within_archetype"}, {"param": "stereo_width", "curve": "lin", "range": [0.0, 1.0]}],
    "motion_rate":     [{"param": "trance_gate", "curve": "lin", "range": "within_archetype"}, {"target": "lfo1.depth_to_cutoff", "curve": "lin", "range": [0.0, 0.4]}, {"param": "sidechain_duck", "curve": "lin", "range": [0.0, 0.8], "only_if_style_modulation": "sidechain_pump"}],
  },
  "macros": {"$comment": "Generated patches always leave the 8 macros at 0.5 (neutral). The generator writes base parameters only."},
}

# ---------------------------------------------------------------- generator rules
RULES = {
  "schema_version": V,
  "$comment": "Rewritten from generator_drift_rules.json v2.0.0. The maintainer's variant deltas and guard thresholds are kept unless a note says otherwise.",
  "pipeline": ["parse_prompt", "resolve_dna", "pick_archetype", "map_dna_to_params", "apply_anchor_params", "make_variants", "run_guards", "diversity_check", "loudness_match", "emit_patches"],
  "invariants": {
    "$comment": "Never changed by variants or jitter. User Locks (lockGroup) are added on top.",
    "locked_params": ["filter_model", "osc_wave", "voice_mode", "drum_mode", "osc_sync", "cymbal_type"],
    "per_category": {"drums": {"stereo_width_max": 0.0, "applies_to": ["kick", "tom"]}, "basses": {"mono": True}},
    "attack_ms_max_for": {"drums": 2.0, "plucks": 5.0},
  },
  "jitter": {"distribution": "uniform", "base": 0.10, "max": 0.25, "mutate_slider_scales": True,
             "rng": "pcg32 or splitmix64 implemented in project code (std::uniform_real_distribution is not identical across standard libraries)",
             "seed": "hash(normalized_prompt) xor reroll_counter; stored in the patch so a variant can be rebuilt exactly",
             "applies_to": "continuous canonical params only, as a fraction of each param's archetype range"},
  "variants": {
    "A": {"name": "Direct match", "dna_deltas": {}, "param_multipliers": {}, "jitter_scale": 0.0},
    "B": {"name": "Darker / atmospheric", "dna_deltas": {"brightness": -0.25, "warmth": 0.2, "space_decay": 0.3, "drive_level": -0.15}, "param_multipliers": {"cutoff_hz": 0.65}, "jitter_scale": 0.5},
    "C": {"name": "Aggressive / punchy", "dna_deltas": {"transient_snap": 0.25, "drive_level": 0.35, "brightness": 0.15, "space_decay": -0.2, "pitch_env_depth": 0.2}, "param_multipliers": {}, "jitter_scale": 0.5},
    "D": {"name": "Experimental / warped", "dna_deltas": {"metallic_inharmonicity": 0.4, "motion_rate": 0.35, "stereo_spread": 0.3, "drive_level": 0.25}, "param_multipliers": {}, "jitter_scale": 1.0},
  },
  "category_weights": {
    "$comment": "Multiplies variant dna_deltas per category so 'darker' does not ruin a hat or put reverb on an 808.",
    "drums": {"space_decay": 0.4, "stereo_spread": 0.0, "brightness": 0.5},
    "basses": {"space_decay": 0.2, "stereo_spread": 0.3},
    "default": {},
  },
  "render": {
    "sample_rate": 48000, "block_size": 512, "velocity": 100,
    "notes_by_category": {"drums": [60], "basses": [36], "pads": [60, 63, 67], "keys": [60, 63, 67], "synths": [72], "plucks": [72], "bells": [84]},
    "note_length_ms": {"drums": 100, "basses": 600, "pads": 1500, "keys": 800, "synths": 600, "plucks": 300, "bells": 300},
    "tail_ms": 800, "$comment": "Pads and keys render a minor triad because mud builds up with polyphony.",
  },
  "guards": {
    "silence": {"applies_to": "all", "measure": "rms_dbfs", "min": -50, "on_fail": "reject variant, reseed, max 3 retries"},
    "clip": {"applies_to": "all", "measure": "sample_peak_dbfs", "max": -1.0, "also": "no NaN or Inf", "on_fail": "lower output gain to reach -1 dBFS"},
    "mud": {"applies_to": ["pads", "keys", "synths", "plucks", "basses.reese_bass"], "band_hz": [200, 400],
            "measure": "band_power_db - total_power_db", "max_db": -6.0,
            "$comment": "The maintainer's -4 dB kept as the ceiling for basses; -6 dB for everything else. Tune with GEN-07.",
            "max_db_by_category": {"basses": -4.0},
            "fix": "Filter 2 in serial HP mode: cutoff 150 Hz, raise by x1.25 per iteration", "max_iterations": 3},
    "piercing": {"applies_when_tags": ["warm", "dark", "sub", "lofi", "deep", "underwater", "soft"], "measure": "spectral_centroid_hz", "max": 6500,
                 "fix": "cutoff_hz x0.8 per iteration, then Output tilt -2 dB", "max_iterations": 3},
    "transient": {"applies_to": ["drums.snare", "drums.clap", "drums.rim", "drums.hat_closed", "drums.shaker", "plucks", "synths.poly_stab", "basses.pluck_bass"],
                  "window_ms": 25, "measure": "energy_first_window / energy_total", "min": 0.6,
                  "fix": "attack_ms = min(attack_ms, 1.5); click or filter_env_amount +0.15", "max_iterations": 2,
                  "$comment": "The maintainer's rule, but no longer applied to kicks: an 808 kick with a 1 s tail can never put 60% of its energy in 25 ms."},
    "kick_attack": {"applies_to": ["drums.kick", "drums.tom", "basses.bass_808"], "measure": "time_to_peak_ms", "max": 5.0,
                    "fix": "attack_ms = 0, click +0.1", "max_iterations": 2},
    "sub_mono": {"applies_to": "all", "action": "set Output mono_bass on (crossover 120 Hz) in every generated patch; check side-channel energy below 120 Hz is < -40 dB relative to mid"},
  },
  "diversity": {"features": ["log_onset_time", "spectral_centroid", "spectral_flux", "rms_envelope_decay"],
                "normalize": "z-score: each feature difference over its standard deviation across the factory prompts' 276 variations (kStd in featureDistance, Source/ai/PatchGenerator.cpp; printed by VibeForgeSQ --only guard, refreshed in GEN-07c and GEN-07e; differences need no means). Onset: 10-50 % of the 1 ms RMS envelope's maximum; decay: from the onset's end until it stays 20 dB down (GEN-07e: a held level's ripple moves neither)",
                "min_distance_between_variants": 0.41, "max_distance_from_A": 2.5,
                "on_fail": "too close: double that variant's jitter_scale and retry once; too far: halve it and retry once",
                "$comment": "The practical, deterministic part of 'generative timbre spaces': distances in a perceptual feature space."},
  "loudness_match": {"measure": "rms over note duration, K-weighted if available", "tolerance_db": 1.0,
                     "action": "set variant output gain so B, C, D sit within 1 dB of A (louder always sounds better in A/B)"},
  "budget": {"max_total_ms": 600, "machine": "M1 base, all 4 variants incl. guards, on a worker thread"},
}

for name, obj in [("semantic_vocabulary.json", vocab), ("style_dna.json", style_file), ("sound_archetypes.json", {"schema_version": V, "$comment": "Per-category synthesis archetypes. Numbers are either fixed values or {min, default, max}. Params use canonical keys from dna_param_map.json.", "legacy_ids": LEGACY_ARCH, "categories": ARCH}), ("dna_param_map.json", MAP), ("generator_rules.json", RULES)]:
    with open(os.path.join(OUT, name), "w", encoding="utf-8") as f:
        json.dump(obj, f, indent=2, ensure_ascii=False)
        f.write("\n")
with open(os.path.join(OUT, "_conversion_report.txt"), "w") as f:
    f.write("\n".join(report) + "\n")
print("ok", len(styles), "styles;", sum(len(c) for c in ARCH.values()), "archetypes;", len(GENRES), "genres;", len(ROLES), "roles;", len(DESC), "descriptors")
