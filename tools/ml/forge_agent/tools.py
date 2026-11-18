"""The agent's tools: thin wrappers around the plug-in's own code (D21: the LLM proposes, these judge).

  render_patch    VibeForgeDataset --render           (generator + guards + offline renderer; rejects silent, clipped, NaN)
  measure         VibeForgeDataset --measure          (the A1 metrics, sub / low-mid balance; the render's guard verdict)
  clap_score      worker.py in tools/ml/.venv         (pinned LAION-CLAP, loudness-matched, only after the guards pass)
  parse_prompt    VibeForgeDataset --parse            (prompt::parse, the artist blocklist, words the parse ignores)
  compile_pattern VibeForgeDataset --compile-pattern  (MiniNotation grammar 2)
  check_theory    VibeForgeDataset --check-theory     (Source/theory: key, numerals, voice leading, notes in key)
  spectrogram     worker.py                            (a PNG for the vision model; only when vision is on)
  submit          the harness                          (ends the task; our code judges the submitted render)

The model never sees file paths: renders are named r1, r2 ... and their WAVs live in a per-task temporary folder that is
deleted when the task ends (generated audio is not stored). Standard library only; the worker runs in the venv.
"""
import json
import math
import os
import shutil
import subprocess
import tempfile
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
DATASET = os.path.join(ROOT, "build-dev", "VibeForgeDataset_artefacts", "Release", "VibeForgeDataset")
VENV_PY = os.path.join(ROOT, "tools", "ml", ".venv", "bin", "python")
WORKER = os.path.join(os.path.dirname(os.path.abspath(__file__)), "worker.py")
MAX_HITS_SHOWN = 32
MAX_ABS_VALUE = 1e6                       # a bigger number is never a real parameter value: refused before rendering

SCHEMAS = {
    "render_patch": {
        "description": "Render the task's sound with your parameter edits through the plug-in's engine (loudness-matched "
                       "by the tool), run its spectral guards and measure it. Returns a render id (for submit / "
                       "clap_score) with its measures, or why the patch was rejected (silent, clipped, NaN, a parameter "
                       "you may not change).",
        "parameters": {"type": "object", "properties": {
            "set": {"type": "object", "description": "parameter id -> absolute value (real units)"},
            "add": {"type": "object", "description": "parameter id -> amount added to the current value"}},
            "required": []}},
    "measure": {
        "description": "Measure a render again: sub_db (30-80 Hz energy against the whole spectrum), low_mid_db "
                       "(80-250 Hz), centroid_hz (brightness), crest_db, correlation (1 = mono), lufs, attack_ms, decay_ms, "
                       "and whether its guards pass. A band's share is against the whole spectrum, so energy added "
                       "elsewhere lowers it.",
        "parameters": {"type": "object", "properties": {"render": {"type": "string", "description": "a render id, e.g. r2"}},
                       "required": ["render"]}},
    "clap_score": {
        "description": "How well a render matches a text, by the CLAP audio-text model (cosine, -1..1; higher = closer). "
                       "Loudness-matched; only given for renders whose guards pass.",
        "parameters": {"type": "object", "properties": {"render": {"type": "string"}, "text": {"type": "string"}},
                       "required": ["render", "text"]}},
    "parse_prompt": {
        "description": "Run the plug-in's prompt parser on a user prompt: role, genre, descriptors, key, BPM, the artist "
                       "blocklist, and words the parser ignores.",
        "parameters": {"type": "object", "properties": {"text": {"type": "string"}}, "required": ["text"]}},
    "compile_pattern": {
        "description": "Compile a MiniNotation pattern line (grammar 2, e.g. 'kick*4', 'hat*8?60%') with the plug-in's "
                       "parser: its hits, or the error and column.",
        "parameters": {"type": "object", "properties": {"text": {"type": "string"}}, "required": ["text"]}},
    "check_theory": {
        "description": "Check a chord progression with the plug-in's theory code: key (e.g. 'A minor'), roman numerals "
                       "(as the plug-in writes them: i, VI, bVII, vii°), voice leading, notes in the key.",
        "parameters": {"type": "object", "properties": {
            "key": {"type": "string"}, "progression": {"type": "array", "items": {"type": "string"}},
            "voicing": {"type": "string"}, "notes": {"type": "array", "items": {"type": "integer"}},
            "max_move": {"type": "integer"}}, "required": ["key", "progression"]}},
    "spectrogram": {
        "description": "A spectrogram image of a render (log frequency 30 Hz-16 kHz, first 12 s), shown to you in the next "
                       "message. A second opinion only: the numbers from measure decide.",
        "parameters": {"type": "object", "properties": {"render": {"type": "string"}}, "required": ["render"]}},
    "submit": {
        "description": "Finish the task with the render you choose. The harness judges it with the plug-in's own measures.",
        "parameters": {"type": "object", "properties": {"render": {"type": "string"},
                                                        "note": {"type": "string", "description": "one sentence: why"}},
                       "required": ["render"]}},
}


def schemas(names):
    return [{"type": "function", "function": {"name": n, **SCHEMAS[n]}} for n in names]


def run_dataset(args, timeout):
    """VibeForgeDataset with a JSON-lines answer. Returns a list of parsed lines (an error object if none)."""
    try:
        p = subprocess.run([DATASET, *args], capture_output=True, text=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return [{"ok": False, "error": f"timed out after {timeout:.0f} s"}]
    lines = [json.loads(l) for l in p.stdout.splitlines() if l.strip().startswith("{")]
    return lines or [{"ok": False, "error": (p.stderr.strip() or f"exit {p.returncode}")[-400:]}]


class Worker:
    """The venv worker (CLAP + spectrogram), started on first use and kept for the run."""

    def __init__(self):
        self.proc = None
        self.lock = threading.Lock()
        self.status = None

    def call(self, req, timeout=120.0):
        with self.lock:
            if self.proc is None:
                if not os.path.exists(VENV_PY):
                    return {"ok": False, "error": "no tools/ml/.venv (see tools/ml/README.md, Set up)"}
                self.proc = subprocess.Popen([VENV_PY, WORKER], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                             stderr=subprocess.DEVNULL, text=True, bufsize=1)
            self.proc.stdin.write(json.dumps(req) + "\n")
            self.proc.stdin.flush()
            box = {}
            t = threading.Thread(target=lambda: box.setdefault("line", self.proc.stdout.readline()), daemon=True)
            t.start()
            t.join(timeout)
            if "line" not in box or not box["line"]:
                self.close()
                return {"ok": False, "error": f"the venv worker did not answer within {timeout:.0f} s"}
            return json.loads(box["line"])

    def ping(self):
        if self.status is None:
            self.status = self.call({"op": "ping"}, timeout=300.0)
        return self.status

    @property
    def pid(self):
        return self.proc.pid if self.proc else None

    def close(self):
        if self.proc:
            self.proc.kill()
            self.proc.wait()
            self.proc = None


class ToolBox:
    """One task's tools. `base` and `allow` come from the task, never from the model; loudness is always matched, and
    every render plays the 28 s A1 reference clip (the clip the targets are measured on), so a render and its target
    are always comparable. `must_pass`: guards the task's judge refuses even when the base already failed them, so the
    model is shown the judge's own rule."""

    def __init__(self, worker, base, allow, role="bass", clap_text=None, vision=False, tmp_root=None, must_pass=()):
        self.worker = worker
        self.base = base
        self.allow = list(allow)
        self.role = role
        self.clap_text = clap_text
        self.vision = vision
        self.must_pass = tuple(must_pass)
        self.dir = tempfile.mkdtemp(prefix="forge_agent_", dir=tmp_root)
        self.renders = {}                 # id -> {"wav", "render" (C++ answer), "measure"}
        self.images = []                  # PNGs to show the model after this step's tool results
        self.target = None                # {"sub_db": (lo, hi), ...} for vs_target in measure

    def close(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def guards_pass(self, g):
        return not g["new_failing"] and not any(x in g["failing"] for x in self.must_pass)

    @staticmethod
    def edit_errors(args):
        """What is wrong with render_patch's arguments before anything renders (an empty list when nothing is)."""
        errors = []
        stray = sorted(k for k in args if k not in ("set", "add"))
        if stray:
            errors.append(f"unknown argument(s) {', '.join(stray)}: put parameter values inside \"set\" or \"add\"")
        for key in ("set", "add"):
            v = args.get(key)
            if v is None:
                continue
            if not isinstance(v, dict):
                errors.append(f"\"{key}\" must be an object of parameter id -> number")
                continue
            big = sorted(k for k, x in v.items() if isinstance(x, (int, float)) and not isinstance(x, bool)
                         and math.isfinite(x) and abs(x) > MAX_ABS_VALUE)       # NaN / Inf: the C++ side refuses them
            if big:
                errors.append(f"value out of range ({', '.join(big)})")
        return errors

    # -- render_patch -------------------------------------------------------------------------------------------------
    def render_patch(self, args, timeout, extra=None):
        deadline = time.monotonic() + timeout
        errors = self.edit_errors(args)
        if errors:
            return {"ok": False, "rejected": errors}, {"ok": False, "rejected": errors}
        rid = f"r{len(self.renders) + 1}"
        request = {"base": self.base, "allow": self.allow, "loudness": "match",
                   "set": args.get("set") or {}, "add": args.get("add") or {}}
        if extra:
            request.update(extra)           # the self-test's corruptions and as-is loudness; never the model's
        path = os.path.join(self.dir, rid + ".json")
        with open(path, "w") as f:
            json.dump(request, f, allow_nan=True)    # a NaN goes out as NaN: the C++ side must refuse it
        wav = os.path.join(self.dir, rid + ".wav")
        r = run_dataset(["--render", path, "--out", wav], timeout)[0]
        os.remove(path)
        out = {"ok": bool(r.get("ok"))}
        if r.get("ok"):
            self.renders[rid] = {"wav": wav, "render": r, "measure": None, "clap": None}
            g = r["guards"]
            out.update({"render": rid, "guards_failing": g["failing"], "new_guard_failures": g["new_failing"],
                        "guards_pass": self.guards_pass(g)})
            m, _ = self.measure({"render": rid}, max(0.5, deadline - time.monotonic()))   # at once: one step per candidate
            if m.get("ok"):
                out["measured"] = {k: v for k, v in m.items() if k not in ("ok", "render", "guards_failing", "guards_pass")}
        else:
            out.update({"rejected": r.get("rejected") or [r.get("error", "error")]})
            if r.get("error"):
                out["error"] = r["error"]
        e = r.get("edits", {})
        if e.get("applied"):
            out["applied"] = e["applied"]
        for k in ("clamped", "unknown", "not_allowed", "not_finite_numbers"):
            if e.get(k):
                out[k] = e[k]
        return out, r

    # -- measure ------------------------------------------------------------------------------------------------------
    def measure(self, args, timeout):
        rid = str(args.get("render", ""))
        if rid not in self.renders:
            return {"ok": False, "error": f"no render {rid!r} (renders so far: {', '.join(self.renders) or 'none'})"}, None
        rec = self.renders[rid]
        clip = rec["render"].get("clip", "reference")
        m = run_dataset(["--measure", rec["wav"], "--clip", clip, "--role", self.role], timeout)[0]
        if not m.get("ok"):
            return {"ok": False, "error": m.get("error", "measure failed")}, m
        g = rec["render"]["guards"]
        m["attack_ms"], m["decay_ms"] = g["measures"]["attack_ms"], g["measures"]["decay_ms"]
        m["guards_failing"], m["new_guard_failures"] = g["failing"], g["new_failing"]
        m["guards_pass"] = self.guards_pass(g)
        rec["measure"] = m
        keys = ["sub_db", "low_mid_db", "centroid_hz", "crest_db", "correlation", "body_db", "tilt_db_oct", "lufs",
                "attack_ms", "decay_ms", "guards_failing", "guards_pass"]
        out = {"ok": True, "render": rid, **{k: (round(m[k], 2) if isinstance(m.get(k), float) else m.get(k)) for k in keys}}
        if self.target and clip == "reference":          # the targets are measured on the reference clip only
            out["vs_target"] = {k: target_word(m.get(k), lo, hi) for k, (lo, hi) in self.target.items()}
        return out, m

    # -- clap_score ---------------------------------------------------------------------------------------------------
    def clap_score(self, args, timeout):
        rid = str(args.get("render", ""))
        if rid not in self.renders:
            return {"ok": False, "error": f"no render {rid!r}"}, None
        rec = self.renders[rid]
        if rec["render"]["guards"]["new_failing"]:
            return {"ok": False, "error": "not scored: its guards fail (CLAP counts only after the guards pass)"}, None
        text = str(args.get("text") or self.clap_text or "")
        r = self.worker.call({"op": "clap", "wav": rec["wav"], "text": text, "lufs": rec["render"].get("wav_lufs", -18.0)},
                             timeout=timeout)
        if r.get("ok"):
            rec.setdefault("claps", {})[text] = r["score"]
            if text == self.clap_text:
                rec["clap"] = r["score"]
            return {"ok": True, "render": rid, "text": text, "score": r["score"]}, r
        return {"ok": False, "error": r.get("error", "CLAP failed"), "note": "run on without CLAP"}, r

    # -- parse_prompt, compile_pattern, check_theory ------------------------------------------------------------------
    def _lines(self, mode, line, timeout):
        path = os.path.join(self.dir, f"{mode.strip('-')}_{time.monotonic_ns()}.jsonl")
        with open(path, "w") as f:
            f.write(json.dumps(line) + "\n")
        r = run_dataset([mode, path], timeout)[0]
        os.remove(path)
        return r

    def parse_prompt(self, args, timeout):
        r = self._lines("--parse", {"text": str(args.get("text", ""))}, timeout)
        return r, r

    def compile_pattern(self, args, timeout):
        r = self._lines("--compile-pattern", {"text": str(args.get("text", ""))}, timeout)
        shown = dict(r)
        if len(shown.get("hits", [])) > MAX_HITS_SHOWN:
            shown["hits"] = shown["hits"][:MAX_HITS_SHOWN]
            shown["hits_not_shown"] = r["count"] - MAX_HITS_SHOWN
        return shown, r

    def check_theory(self, args, timeout):
        line = {k: args[k] for k in ("key", "progression", "voicing", "notes", "max_move") if k in args}
        r = self._lines("--check-theory", line, timeout)
        return r, r

    # -- spectrogram --------------------------------------------------------------------------------------------------
    def spectrogram(self, args, timeout):
        if not self.vision:
            return {"ok": False, "error": "vision is off in this run: use measure"}, None
        rid = str(args.get("render", ""))
        if rid not in self.renders:
            return {"ok": False, "error": f"no render {rid!r}"}, None
        png = os.path.join(self.dir, rid + ".png")
        r = self.worker.call({"op": "spectrogram", "wav": self.renders[rid]["wav"], "png": png}, timeout=timeout)
        if r.get("ok"):
            self.images.append((rid, png))
            return {"ok": True, "render": rid, "note": "the image follows in the next message"}, r
        return {"ok": False, "error": r.get("error")}, r

    def call(self, name, args, timeout):
        fn = {"render_patch": self.render_patch, "measure": self.measure, "clap_score": self.clap_score,
              "parse_prompt": self.parse_prompt, "compile_pattern": self.compile_pattern,
              "check_theory": self.check_theory, "spectrogram": self.spectrogram}.get(name)
        if fn is None:
            return {"ok": False, "error": f"unknown tool {name}"}, None
        return fn(args, timeout)


def target_word(x, lo, hi):
    if not isinstance(x, (int, float)):
        return "not measured"
    if x < lo:
        return f"{x:.2f} is {lo - x:.2f} below {lo:.2f}..{hi:.2f}"
    if x > hi:
        return f"{x:.2f} is {x - hi:.2f} above {lo:.2f}..{hi:.2f}"
    return f"{x:.2f} inside {lo:.2f}..{hi:.2f}"
