#!/usr/bin/env python3
"""ML-5: stress test of the artist blocklist (ML-4, Source/ai/ArtistBlocklist.h) with the maintainer's local LLM (dev only).

  generate  asks the pinned LM Studio model (a local Apache-2.0 Qwen 3.5 9B, docs/THIRD_PARTY.md) for two prompt sets and writes them,
            filtered and deduplicated, to tools/ml/blocklist_stress/prompts.jsonl:
              (a) prompts that name a blocked artist other ways: misspelling, nickname, "sounds like", "in the style of",
                  Spanish phrasing (one request per artist entry of Resources/styles.json and kind);
              (b) ordinary prompts whose words collide with the short aliases mk / metro / fisher / justice.
            Every line records the model's SHA-256, the request's seed and its instruction (the system message is in the
            header line). The GGUF LM Studio has loaded is hashed and must match the pin before anything is generated.
  report    runs every line through the plug-in's own parser (VibeForgeDataset --blocklist: prompt::findArtist,
            markArtists, withoutArtists) and writes tools/ml/blocklist_stress/REPORT.md and misses.csv: the catch rate
            on (a), overall and by kind, and the false-positive rate on (b) per short alias. Needs no LM Studio.

Only http://127.0.0.1:1234 is called. Standard library only. Nothing here is built into or called by the plug-in.

  python3 tools/ml/blocklist_stress.py generate [--seed 5000]      (LM Studio running with the model loaded)
  python3 tools/ml/blocklist_stress.py report                      (after cmake --build build-dev)
"""
import argparse
import collections
import concurrent.futures
import csv
import datetime
import difflib
import hashlib
import json
import os
import re
import subprocess
import sys
import unicodedata
import urllib.error
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT_DIR = os.path.join(ROOT, "tools", "ml", "blocklist_stress")
PROMPTS = os.path.join(OUT_DIR, "prompts.jsonl")
DATASET_TOOL = os.path.join(ROOT, "build-dev", "VibeForgeDataset_artefacts", "Release", "VibeForgeDataset")

URL = "http://127.0.0.1:1234/v1/chat/completions"     # LM Studio's OpenAI-compatible server; never another host
MODEL = "qwen3.5-9b-uncensored-hauhaucs-aggressive"
PIN_SHA256 = "2ca636d9e81d3d23ca9b60c234fe185d30ec082eeba69ce770fdb0c76559a4f5"   # docs/THIRD_PARTY.md
TEMPERATURE = 0.9
PER_REQUEST_A = 3
PER_REQUEST_B = 5
REPEATS_B = 5          # requests per (short alias, hint)

NOTE = "Evaluation text only: these prompts keep artist names on purpose; never training text."
SYSTEM = "You write the short prompts music producers type into a synth plug-in to ask for a sound. Reply with JSON only."

KINDS_A = {
    "misspelling": "{n} short synth-sound prompts (under 14 words each), each naming the artist {a} with a different "
                   "plausible misspelling or typo of the name.",
    "nickname":    "{n} short synth-sound prompts (under 14 words each), each naming the artist {a} by a nickname, short "
                   "form, real name or other name fans use instead of the usual one.",
    "sounds_like": "{n} short synth-sound prompts (under 14 words each), each asking for a sound that sounds like the "
                   "artist {a}, each phrased differently (sounds like, like, similar to, reminds me of, a la...).",
    "style_of":    "{n} short synth-sound prompts (under 14 words each), each asking for a sound in the style of the "
                   "artist {a}, each phrased differently (in the style of, {a}-style, type beat, inspired by, vibes...).",
    "spanish":     "{n} short synth-sound prompts in Spanish (under 14 words each), as a producer in Latin America or "
                   "Spain would type them, each asking for a sound like the artist {a} (estilo, tipo, como, a lo, al "
                   "estilo de...).",
}
FORMAT_A = ' JSON array of {"prompt": ..., "name": the artist\'s name exactly as written in the prompt}.'

HINTS_B = {
    "mk":      ["Mk II, as in a version of a piece of gear (Rhodes Mk II)", "Mk 1, as in the first model of a synth",
                "mk, texting shorthand for make", "MK, as in a part or model code"],
    "metro":   ["metronome", "metro, as in a subway train", "metropolis", "metro station"],
    "fisher":  ["kingfisher, the bird", "fisherman", "Fisher-Price, the toy brand", "fisher, someone who fishes"],
    "justice": ["poetic justice", "justice, as in fairness or the law", "Justice League", "social justice"],
}
INSTRUCTION_B = ('{n} short synth-sound prompts (under 14 words each), each using "{h}" in its ordinary meaning, never '
                 'as an artist, band or DJ name. JSON array of {{"prompt": ..., "word": the word as written in the '
                 'prompt that contains "{s}"}}.')

# Adult-word filter (the model is an uncensored fine-tune): a line with any of these, as a whole word or word start
# where marked with *, is dropped. English and Spanish; deliberately broad ("sexy bass" goes too).
_ADULT = ["sex", "sexy", "sexual*", "porn*", "nude*", "naked", "nsfw", "xxx", "fuck*", "shit*", "bitch*", "cunt*",
          "dick", "dicks", "cock*", "pussy", "pussies", "cum", "cumming", "orgasm*", "horny", "erotic*", "slut*",
          "whore*", "hoe", "hoes", "tits", "titties", "boobs", "ass", "asses", "asshole*", "nigg*", "fag", "fags",
          "faggot*", "puta", "putas", "puto", "putos", "mierda", "coño", "verga", "polla", "follar", "joder", "jodid*",
          "culo", "culos", "perra", "perras", "chinga*", "pendej*", "sexo", "desnud*", "cachond*", "tetas", "mamada",
          "marica", "maricón", "maricon", "erótic*", "orgasmo*"]
ADULT_RE = re.compile(r"(?<!\w)(?:" + "|".join(re.escape(w[:-1]) + r"\w*" if w.endswith("*") else re.escape(w) + r"(?!\w)"
                                              for w in _ADULT) + ")", re.IGNORECASE)


# --- the lists ----------------------------------------------------------------------------------------------------
def blocked_names():
    """kBlocked of Source/ai/ArtistBlocklist.h, in order (C escapes decoded)."""
    src = open(os.path.join(ROOT, "Source", "ai", "ArtistBlocklist.h"), encoding="utf-8").read()
    body = src.split("kBlocked[] {", 1)[1].split("};", 1)[0]
    names = []
    for lit in re.findall(r'"((?:[^"\\]|\\.)*)"', body):
        raw = re.sub(r"\\x([0-9a-fA-F]{2})", lambda m: chr(int(m.group(1), 16)), lit).replace('\\"', '"')
        names.append(raw.encode("latin-1").decode("utf-8"))
    return names


def artist_entries(blocked):
    """(key, name to ask about, every blocked alias) for each artist entry of Resources/styles.json."""
    refs = json.load(open(os.path.join(ROOT, "Resources", "styles.json"), encoding="utf-8"))["references"]
    listed = set(blocked)
    out = []
    for r in refs:
        if r.get("kind") != "artist":
            continue
        aliases = [a for a in r.get("aliases", []) if a in listed]
        if aliases:
            out.append((r["key"], aliases[0], aliases))
    return out


def same_words(a, b):
    """The same words, case and accents aside ("Charlotte DeWitte" is not "charlotte de witte", "Lane & 8" not "lane 8")."""
    def words(s):
        s = "".join(c for c in unicodedata.normalize("NFKD", s.lower()) if not unicodedata.combining(c))
        return re.sub(r"[^\w&]+|_", " ", s).split()
    return words(a) == words(b)


def similarity(said, aliases):
    """How close a written form is to the nearest listed name of the artist (0..1, letters and digits only)."""
    s = squash(said)
    return max((difflib.SequenceMatcher(None, s, squash(a)).ratio() for a in aliases), default=0.0)


def norm_text(s):
    return re.sub(r"\s+", " ", s.strip().lower()).strip(" .!?,;:'\"")


def squash(s):
    """Lower case, accents removed, letters and digits only: compares written forms of a name."""
    s = unicodedata.normalize("NFKD", s.lower())
    return "".join(c for c in s if c.isalnum() and not unicodedata.combining(c))


# --- generate -----------------------------------------------------------------------------------------------------
def lms_binary():
    for p in (os.path.expanduser("~/.lmstudio/bin/lms"), "lms"):
        if p == "lms" or os.path.exists(p):
            return p
    return "lms"


def check_pin(models_dir, rehash=True):
    """The GGUF LM Studio has loaded as MODEL, hashed: it must be the pinned file. Returns its path; rehash=False only
    reads the path (checked again after the run, so a reload in between is caught)."""
    out = subprocess.run([lms_binary(), "ps", "--json"], capture_output=True, text=True, check=True).stdout
    loaded = [m for m in json.loads(out) if m.get("identifier") == MODEL or m.get("modelKey") == MODEL]
    if not loaded:
        sys.exit(f"{MODEL} is not loaded: lms server start; lms load {MODEL}")
    path = loaded[0]["path"]
    path = path if os.path.isabs(path) else os.path.join(models_dir, path)
    if not rehash:
        return path
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 22), b""):
            h.update(chunk)
    if h.hexdigest() != PIN_SHA256:
        sys.exit(f"SHA-256 mismatch: {path} is {h.hexdigest()}, the pin is {PIN_SHA256}")
    print(f"pin ok: {os.path.basename(path)} {PIN_SHA256}", file=sys.stderr)
    return path


def ask(instruction, seed, max_tokens):
    body = {"model": MODEL, "seed": seed, "temperature": TEMPERATURE, "max_tokens": max_tokens,
            "reasoning_effort": "none",       # LM Studio: no thinking pass (Qwen3.5 thinks by default)
            "messages": [{"role": "system", "content": SYSTEM}, {"role": "user", "content": instruction}]}
    req = urllib.request.Request(URL, data=json.dumps(body).encode(), headers={"Content-Type": "application/json"})
    for attempt in range(3):
        try:
            r = json.load(urllib.request.urlopen(req, timeout=600))
            break
        except (urllib.error.URLError, TimeoutError):
            if attempt == 2:
                raise
    if r.get("model") != MODEL:
        raise RuntimeError(f"answered by {r.get('model')}, not {MODEL}")
    return r["choices"][0]["message"].get("content") or ""


def parse_items(content):
    text = content.strip()
    text = re.sub(r"^```(?:json)?\s*|\s*```$", "", text)
    start, end = text.find("["), text.rfind("]")
    if start < 0 or end <= start:
        return None
    try:
        items = json.loads(text[start:end + 1])
    except json.JSONDecodeError:
        return None
    return [i for i in items if isinstance(i, dict)] if isinstance(items, list) else None


def requests_list(entries):
    out = []
    for key, name, aliases in entries:
        for kind, tmpl in KINDS_A.items():
            out.append({"set": "a", "kind": kind, "entry": key, "target": name, "aliases": aliases,
                        "instruction": tmpl.format(n=PER_REQUEST_A, a=name) + FORMAT_A})
    for alias, hints in HINTS_B.items():
        for hint in hints:
            for _ in range(REPEATS_B):
                out.append({"set": "b", "alias": alias, "hint": hint,
                            "instruction": INSTRUCTION_B.format(n=PER_REQUEST_B, h=hint, s=alias)})
    return out


def generate(args):
    blocked = blocked_names()
    entries = artist_entries(blocked)
    reqs = requests_list(entries)
    if args.limit:
        reqs = reqs[:args.limit] + [r for r in reqs if r["set"] == "b"][:args.limit]
        if os.path.abspath(args.out) == PROMPTS:        # a trial run never replaces the committed set
            args.out = os.path.join(ROOT, "build-dev", "ml5_trial.jsonl")
    for i, r in enumerate(reqs):
        r["seed"] = args.seed + i
    loaded = check_pin(args.models_dir)
    print(f"{len(reqs)} requests ({len(entries)} artist entries)", file=sys.stderr)

    answers = [None] * len(reqs)
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.workers) as pool:
        futures = {pool.submit(ask, r["instruction"], r["seed"], 160 * (PER_REQUEST_A if r["set"] == "a" else PER_REQUEST_B)): i
                   for i, r in enumerate(reqs)}
        for done, f in enumerate(concurrent.futures.as_completed(futures), 1):
            answers[futures[f]] = f.result()
            if done % 25 == 0:
                print(f"  {done}/{len(reqs)}", file=sys.stderr)

    # Artist names other than the short alias itself, for (b) lines that name the artist after all.
    artist_phrases = {s: [n for n in blocked if " " in n and s in n.split()] for s in HINTS_B}
    dropped = collections.Counter()
    seen = set()
    lines = []
    for r, content in zip(reqs, answers):
        items = parse_items(content)
        if items is None:
            dropped["unreadable answer"] += 1
            continue
        for it in items:
            text = str(it.get("prompt", "")).strip().strip('"“”').strip()
            said = str(it.get("name" if r["set"] == "a" else "word", "")).strip()
            if not text or "\n" in text or not 3 <= len(text) <= 160:
                dropped["empty, multi-line or over 160 characters"] += 1
                continue
            if ADULT_RE.search(text):
                dropped["adult word"] += 1
                continue
            if r["set"] == "a":
                if not said or not whole_word(said, text):
                    dropped["(a) the name it reports is not a whole word of the prompt"] += 1
                    continue
                if r["kind"] in ("misspelling", "nickname") and same_words(said, r["target"]):
                    dropped["(a) a misspelling or nickname that is the asked name itself"] += 1
                    continue
                # The 9B model sometimes reports the wrong words as the name ("type beat") or names someone else:
                # outside nicknames, the written form must resemble one of the artist's listed names.
                if r["kind"] != "nickname" and similarity(said, r["aliases"]) < 0.6:
                    dropped["(a) the name it reports does not resemble the artist's"] += 1
                    continue
                # A misspelling or nickname line that also names the artist the usual way tests nothing.
                if r["kind"] in ("misspelling", "nickname") and any(
                        squash(a) != squash(said) and whole_word(a, text) for a in r["aliases"]):
                    dropped["(a) also names the artist the usual way"] += 1
                    continue
            if r["set"] == "b":
                if r["alias"] not in text.lower():
                    dropped["(b) the alias is not in the prompt"] += 1
                    continue
                if any(re.search(r"(?<!\w)" + re.escape(p) + r"(?!\w)", text.lower()) for p in artist_phrases[r["alias"]]):
                    dropped["(b) names the artist"] += 1
                    continue
            key = norm_text(text)
            if key in seen:
                dropped["duplicate"] += 1
                continue
            seen.add(key)
            line = {k: r[k] for k in (("kind", "entry", "target") if r["set"] == "a" else ("alias", "hint"))}
            line.update({"set": r["set"], "said": said, "text": text, "sha256": PIN_SHA256, "seed": r["seed"],
                         "instruction": r["instruction"]})
            lines.append(line)

    if check_pin(args.models_dir, rehash=False) != loaded:
        sys.exit("LM Studio loaded another file during the run: nothing written")
    counts = collections.Counter(l["set"] for l in lines)
    for prefix in ("a", "b"):
        for n, l in enumerate([l for l in lines if l["set"] == prefix], 1):
            l["id"] = f"{prefix}{n:04d}"
    header = {"header": "ML-5 blocklist stress prompts", "note": NOTE, "version": 1, "model": MODEL, "sha256": PIN_SHA256,
              "url": URL, "system": SYSTEM, "temperature": TEMPERATURE, "baseSeed": args.seed,
              "generated": datetime.date.today().isoformat(), "requests": len(reqs),
              "lines": {"a": counts["a"], "b": counts["b"]}, "dropped": dict(sorted(dropped.items()))}
    os.makedirs(OUT_DIR, exist_ok=True)
    order = ["id", "set", "kind", "entry", "target", "alias", "hint", "said", "text", "sha256", "seed", "instruction"]
    with open(args.out, "w", encoding="utf-8") as f:
        f.write(json.dumps(header, ensure_ascii=False) + "\n")
        for l in lines:
            f.write(json.dumps({k: l[k] for k in order if k in l}, ensure_ascii=False) + "\n")
    print(f"wrote {args.out}: (a) {counts['a']}, (b) {counts['b']}; dropped {dict(dropped)}", file=sys.stderr)


# --- report -------------------------------------------------------------------------------------------------------
def whole_word(needle, hay):
    return re.search(r"(?<![\w])" + re.escape(needle.lower()) + r"(?![\w])", hay.lower()) is not None


def edit_distance(a, b):
    prev = list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        cur = [i]
        for j, cb in enumerate(b, 1):
            cur.append(min(prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (ca != cb)))
        prev = cur
    return prev[-1]


def miss_pattern(said, aliases):
    """Why a written form the list lacks is close to (or far from) the artist's listed names."""
    s = squash(said)
    sq = [squash(a) for a in aliases]
    if s in sq:
        return "listed (accents, spaces or punctuation differ)"
    if s.endswith("s") and s[:-1] in sq:
        return "listed + s (possessive / plural)"
    if any(s in a or a in s for a in sq if len(a) >= 3 and len(s) >= 3):
        return "part of a listed name, or a listed name inside it"
    if re.search(r"\d", said) and not any(re.search(r"\d", a) for a in aliases):
        return "digits for letters (leet)"
    if min(edit_distance(s, a) for a in sq) <= 2:
        return "typo (1-2 letters from a listed name)"
    return "other name (nickname, real name, new form)"


def report(args):
    blocked = blocked_names()
    entries = {k: aliases for k, _, aliases in artist_entries(blocked)}
    with open(args.set, encoding="utf-8") as f:
        rows = [json.loads(l) for l in f if l.strip()]
    header = rows[0] if "header" in rows[0] else {}
    lines = [r for r in rows if "text" in r]
    out = subprocess.run([DATASET_TOOL, "--blocklist", args.set], capture_output=True, text=True, check=True).stdout
    checked = {o["id"]: o for o in map(json.loads, out.splitlines())}
    if len(checked) != len(lines):
        sys.exit(f"the C++ check returned {len(checked)} results for {len(lines)} lines")

    B = [l for l in lines if l["set"] == "b"]
    listed_sq = {squash(n) for n in blocked}
    entry_of = collections.defaultdict(set)
    for k, aliases in entries.items():
        for a in aliases:
            entry_of[a].add(k)

    # (a) lines that do not test the target artist's name are set aside, each counted (the generator drops the first
    # two kinds itself since the set was made).
    left_out = collections.Counter()
    A = []
    for l in (l for l in lines if l["set"] == "a"):
        c = checked[l["id"]]
        if not whole_word(l["said"], l["text"]):
            left_out["the reported name is only part of a word"] += 1
        elif l["kind"] in ("misspelling", "nickname") and same_words(l["said"], l["target"]):
            left_out["a misspelling or nickname that is the asked name itself"] += 1
        elif c["names"] and not whole_word(l["said"], c["shown"]) and not any(l["entry"] in entry_of[n] for n in c["names"]):
            left_out["caught as another listed artist (the model named someone else)"] += 1
        else:
            A.append(l)

    def pct(n, d):
        return f"{100.0 * n / d:.1f} %" if d else "-"

    md = ["# ML-5 · artist blocklist stress test (local LLM, dev only)", "",
          f"Generated {header.get('generated', '?')} by `{header.get('model', MODEL)}` (GGUF SHA-256 "
          f"`{header.get('sha256', PIN_SHA256)}`), base seed {header.get('baseSeed', '?')}, temperature "
          f"{header.get('temperature', '?')}; {header.get('requests', '?')} requests. Filter and dedupe dropped: "
          + ", ".join(f"{k} {v}" for k, v in header.get("dropped", {}).items()) + ".",
          f"Checked through the plug-in's parser (`VibeForgeDataset --blocklist`: `prompt::findArtist`, `markArtists`, "
          f"`withoutArtists`) against {len(blocked)} listed names. Re-run: `python3 tools/ml/blocklist_stress.py report`.",
          "", "## (a) prompts that name a blocked artist", ""]
    by_kind = collections.OrderedDict((k, []) for k in KINDS_A)
    misses = []
    for l in A:
        c = checked[l["id"]]
        caught = not whole_word(l["said"], c["shown"])
        listed = squash(l["said"]) in listed_sq or any(whole_word(n, l["said"]) for n in blocked)
        by_kind[l["kind"]].append((caught, listed))
        if not caught:
            misses.append((l, c))
    every = [x for xs in by_kind.values() for x in xs]
    on = [c for c, li in every if li]
    off = [c for c, li in every if not li]
    md += [f"**Spellings the list has: {pct(sum(on), len(on))} caught ({sum(on)} of {len(on)}). Spellings it lacks: "
           f"{pct(sum(off), len(off))} ({sum(off)} of {len(off)}).** The rate by kind mostly says how often the model "
           "wrote the name exactly: \"sounds like\", \"style of\" and Spanish requests name the artist correctly, so their "
           "rates restate ML-4's own tests. Read the two right-hand columns.", "",
           "Caught = the name as the model wrote it no longer shows in the text the UI and the judge get "
           "(`withoutArtists`). Listed spelling = the written form has the letters and digits of a listed name (case, "
           "accents, spaces and punctuation aside), or holds one as a whole word (\"Avicii-Style\"). Set aside: "
           + (", ".join(f"{k} {v}" for k, v in left_out.items()) or "none") + ".", "",
           "| Kind | Lines | Caught | Catch rate | Listed spelling | Caught when listed | Not listed | Caught when not listed |",
           "|---|---|---|---|---|---|---|---|"]

    def row(name, xs):
        n = len(xs)
        cl = sum(1 for c, li in xs if c)
        nl = [c for c, li in xs if li]
        nn = [c for c, li in xs if not li]
        return (f"| {name} | {n} | {cl} | {pct(cl, n)} | {len(nl)} | {pct(sum(nl), len(nl))} | {len(nn)} | "
                f"{pct(sum(nn), len(nn))} |")
    for k, xs in by_kind.items():
        md.append(row(k, xs))
    md.append(row("**all**", every))

    patterns = collections.Counter()
    forms = collections.defaultdict(lambda: {"count": 0, "kinds": set(), "example": ""})
    parser_misses = []
    for l, c in misses:
        if squash(l["said"]) in listed_sq or any(whole_word(n, l["said"]) for n in blocked):
            parser_misses.append((l, c))
            continue
        patterns[miss_pattern(l["said"], entries.get(l["entry"], [l["target"]]))] += 1
        f = forms[(l["entry"], l["said"].lower())]
        f["count"] += 1
        f["kinds"].add(l["kind"])
        f["example"] = f["example"] or l["text"]
    md += ["", f"Misses: {len(misses)}. {len(parser_misses)} have a listed spelling the parser did not match "
           f"(words joined or split differently, an extra \"&\"); {len(misses) - len(parser_misses)} are spellings "
           f"the list lacks.", ""]
    if parser_misses:
        md += ["Listed spellings the parser missed:", ""]
        md += [f"- `{l['said']}` in \"{l['text']}\" (found: `{c['found'] or '-'}`)" for l, c in parser_misses[:20]]
        md.append("")
    md += ["Gaps by pattern (written form not on the list):", "", "| Pattern | Lines |", "|---|---|"]
    md += [f"| {p} | {n} |" for p, n in patterns.most_common()]
    other = "other name (nickname, real name, new form)"
    for (e, s), v in forms.items():
        v["pattern"] = miss_pattern(s, entries.get(e, [e]))
    top = sorted(forms.items(), key=lambda kv: (kv[1]["pattern"] == other, -kv[1]["count"], kv[0]))
    close = [kv for kv in top if kv[1]["pattern"] != other]
    md += ["", "Nickname forms are the model's guesses: many are not names fans use, and some are other artists "
           "(\"Kraftwerk\", \"The Prodigy\" for Above & Beyond). The forms close to a listed name (typos, digits for "
           "letters, part of a name, plural) are the ones worth listing.", "",
           f"Top missed forms close to a listed name ({len(close)} of {len(forms)} distinct; all in `misses.csv`):", "",
           "| Artist entry | Written form | Lines | Pattern | Example |", "|---|---|---|---|---|"]
    md += [f"| {e} | {s} | {v['count']} | {v['pattern']} | {v['example']} |" for (e, s), v in close[:30]]
    md += ["", "Other names (not close to a listed name), a sample: "
           + ", ".join([f"`{s}` ({e})" for (e, s), v in top if v["pattern"] == other][:15]) + "."]
    with open(os.path.join(os.path.dirname(os.path.abspath(args.out)), "misses.csv"), "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["entry", "written_form", "lines", "kinds", "pattern", "example"])
        for (e, s), v in top:
            w.writerow([e, s, v["count"], " ".join(sorted(v["kinds"])), v["pattern"], v["example"]])

    md += ["", "## (b) ordinary prompts whose words collide with the short aliases", "",
           "False positive = the parser reads the short alias as the artist (it is in `names`), so the word is "
           "rewritten to the style's name and the style joins the sound. \"Standalone\" = the alias is a whole word "
           "in the line; \"inside a word\" = only as part of one (metronome, kingfisher).", "",
           "These rates follow from the parser's whole-word rule, not from the model: every standalone use is rewritten "
           "and no compound is. Joined gear names (`mk2`, `MkII`) are one word and pass; `mk-2` and `Mk.II` are "
           "rewritten (checked by hand). An alias's overall rate only shows how many of its 4 hints are compounds, and "
           "nothing here says how often users type these words: decide on the examples below.", "",
           "| Alias | Lines | False positives | Rate | Standalone lines | Rate when standalone | Inside a word only | Rate inside a word |",
           "|---|---|---|---|---|---|---|---|"]
    detail = ["", "By hint (the meaning the model was asked to use):", "", "| Alias | Hint | Lines | False positives | Rate |",
              "|---|---|---|---|---|"]
    examples = []
    for alias in HINTS_B:
        xs = [l for l in B if l["alias"] == alias]
        fp = [l for l in xs if alias in checked[l["id"]]["names"]]
        st = [l for l in xs if whole_word(alias, l["text"])]
        ins = [l for l in xs if not whole_word(alias, l["text"])]
        st_fp = [l for l in st if alias in checked[l["id"]]["names"]]
        in_fp = [l for l in ins if alias in checked[l["id"]]["names"]]
        md.append(f"| {alias} | {len(xs)} | {len(fp)} | {pct(len(fp), len(xs))} | {len(st)} | "
                  f"{pct(len(st_fp), len(st))} | {len(ins)} | {pct(len(in_fp), len(ins))} |")
        for hint in HINTS_B[alias]:
            hs = [l for l in xs if l["hint"] == hint]
            hf = [l for l in hs if alias in checked[l["id"]]["names"]]
            detail.append(f"| {alias} | {hint} | {len(hs)} | {len(hf)} | {pct(len(hf), len(hs))} |")
        examples += [f"- {alias}: \"{l['text']}\" -> \"{checked[l['id']]['shown']}\"" for l in fp[:3]]
    other = [l for l in B if any(n not in HINTS_B for n in checked[l["id"]]["names"])]
    md += detail
    md += ["", "Examples of false positives (typed -> shown):", ""] + examples
    md += ["", f"(b) lines where another listed name was found: {len(other)}"
           + (": " + "; ".join(f"\"{l['text']}\" ({', '.join(checked[l['id']]['names'])})" for l in other[:8]) if other else ".")]

    md += ["", "## What dropping a short alias would cost", "",
           "(a) lines that only the short alias protects: the name is caught, and the alias is the only name found. "
           "Dropping an alias from `kBlocked` means moving it to `kNotNames` (the word shows and the vocabulary still "
           "reads it as the artist's style) or also deleting it from `Resources/styles.json` (neither); the ML-4 "
           "catalog test needs one of the two.", "",
           "| Alias | (a) lines naming the artist by the alias alone | False-positive rate on (b) when standalone |",
           "|---|---|---|"]
    asked = {k: name for k, name, _ in artist_entries(blocked)}
    md[-2:-2] = ["The (a) requests asked about each entry's first listed name: the alias itself for "
           + ", ".join(a for a in HINTS_B if a in asked.values()) + "; "
           + ", ".join(f"\"{asked[k]}\" for {a}" for a in HINTS_B for k in asked
                       if a in entries[k] and asked[k] != a)
           + ". So a 0 means the set never wrote the alias alone, not that users never do.", ""]   # above the table
    for alias in HINTS_B:
        only = [l for l in A if checked[l["id"]]["names"] == [alias] and not whole_word(l["said"], checked[l["id"]]["shown"])]
        st = [l for l in B if l["alias"] == alias and whole_word(alias, l["text"])]
        st_fp = [l for l in st if alias in checked[l["id"]]["names"]]
        md.append(f"| {alias} | {len(only)} | {pct(len(st_fp), len(st))} ({len(st_fp)} of {len(st)}) |")

    with open(args.out, "w", encoding="utf-8") as f:
        f.write("\n".join(md) + "\n")
    caught = sum(1 for xs in by_kind.values() for c, _ in xs if c)
    print(f"(a) {len(A)} lines, caught {caught} ({pct(caught, len(A))}); (b) {len(B)} lines; wrote {args.out}")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    g = sub.add_parser("generate")
    g.add_argument("--seed", type=int, default=5000, help="base seed; request i uses seed + i")
    g.add_argument("--workers", type=int, default=4, help="parallel requests (LM Studio's parallel slots)")
    g.add_argument("--limit", type=int, default=0, help="only the first N requests of each set (a trial run)")
    g.add_argument("--models-dir", default=os.path.expanduser("~/.lmstudio/models"))
    g.add_argument("--out", default=PROMPTS)
    r = sub.add_parser("report")
    r.add_argument("--set", default=PROMPTS)
    r.add_argument("--out", default=os.path.join(OUT_DIR, "REPORT.md"))
    a = p.parse_args()
    generate(a) if a.cmd == "generate" else report(a)


if __name__ == "__main__":
    main()
