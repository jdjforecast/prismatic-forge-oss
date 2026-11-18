"""LLM-01's pilot: A3b bass weight. The agent edits finish and bass settings of one bass per task so that its sub
(30-80 Hz) and low-mid (80-250 Hz) energy, against the full band on the A1 reference clip at -18 LUFS, sit inside the A1
reference basses' spread, with no mono or mud guard failure and no other guard newly failing. The pilot only shows that
the loop works: it changes no factory sound and no generator output. A3b's own acceptance and a blind A/B listening test decide A3b.
"""
import json
import os
import re
import statistics

from tools import ROOT, run_dataset

def _reference_library():
    """~/Music/VibeForge/References/<kReferenceLibrary>: the folder name comes from Source/presets/LocalFolders.h, the one
    place that names it (the public export gives it a generic value there)."""
    header = os.path.join(ROOT, "Source", "presets", "LocalFolders.h")
    with open(header, encoding="utf-8") as f:
        name = re.search(r'kReferenceLibrary = "([^"]*)"', f.read()).group(1)
    return os.path.expanduser(os.path.join("~/Music/VibeForge/References", name))


REFERENCES = _reference_library()      # A1's reference renders (measured only)

# 14 factory bass prompts with the seeds the factory bank gives them (presets::factoryPrompts order, from 1001), the 5 A1
# bass rows' generated sounds (tools/SQ.cpp proGap: seeds 7000-7004), and one more generated bass.
BASSES = [
    ("dark rolling techno bass", 1001), ("acid techno 303 line", 1002), ("hard techno rumble", 1003),
    ("dark acid hard techno bass", 1007), ("analog arp melodic techno minimoo bass", 1009), ("tech house groovy bass", 1014),
    ("uk garage organ bass", 1017), ("pumping electro progressive bass", 1018), ("dubstep growl wobble bass", 1025),
    ("psytrance rolling bass", 1031), ("neuro reese bass", 1033), ("rolling dnb sub", 1036), ("trap 808 slide", 1037),
    ("reggaeton 808", 1048),
    ("big 808 bass", 7000), ("dark stomper bass", 7001), ("analog minimalist bass", 7002), ("fm bass", 7003),
    ("growl on me bass", 7004), ("deep sub bass", 7100),
]

# What the agent may change (render_patch refuses anything else), with what it means.
SETTINGS = [
    ("sub_level", "0..1", "sub oscillator level"),
    ("sub_oct", "0 or 1", "sub octave: 0 = one octave down, 1 = two octaves down"),
    ("sub_shape", "0, 1 or 2", "sub waveform: 0 sine, 1 triangle, 2 square"),
    ("a_level", "0..1", "oscillator A level"),
    ("b_level", "0..1", "oscillator B level"),
    ("flt_cutoff", "20..20000 Hz", "filter cutoff"),
    ("out_tilt", "-1..1", "output tilt EQ: negative darker, positive brighter"),
    ("out_hp", "20..2000 Hz", "output high-pass (20 = off)"),
    ("drv_on", "0 or 1", "drive on"),
    ("drv_amt", "0..1", "drive amount (adds harmonics)"),
    ("sq_on", "0 or 1", "squash (compressor) on"),
    ("sq_depth", "0..1", "squash depth"),
    ("warmth", "0..1", "analog warmth"),
]
ALLOW = [s[0] for s in SETTINGS]
TOOLS = ["render_patch", "measure", "clap_score", "submit"]
GUARDS_THAT_MUST_PASS = ("sub_mono", "mud")

SYSTEM = (
    "You are a sound-design agent for a synth plug-in. You improve one bass sound by changing a few of its settings, "
    "using tools that render and measure it with the plug-in's own code. You cannot hear: decide from the numbers the "
    "tools return. Each step, call render_patch with your settings: it returns the render's measures and how far they "
    "are from the target. Each render starts again from the original sound plus the settings you pass, so pass every "
    "change you want to keep. A band's share is measured against the whole spectrum, so energy added elsewhere lowers "
    "it. Loudness is matched by the tools, so louder never helps. When a render is inside the target with its guards "
    "passing, call submit with its id; when steps run short, submit the closest render. Reply with tool calls only.")


def reference_spread():
    """sub_db and low_mid_db of the A1 reference basses (manifest "use_these"), measured with the agent's own measure."""
    manifest = json.load(open(os.path.join(REFERENCES, "manifest.json")))
    rows = []
    for name in manifest["use_these"]["bass"]:
        m = run_dataset(["--measure", os.path.join(REFERENCES, name), "--clip", "reference", "--role", "bass"], 60)[0]
        if not m.get("ok"):
            raise SystemExit(f"cannot measure reference {name}: {m.get('error')}")
        rows.append({"file": name, "sub_db": round(m["sub_db"], 3), "low_mid_db": round(m["low_mid_db"], 3),
                     "centroid_hz": round(m["centroid_hz"], 1)})
    spread = {k: (min(r[k] for r in rows), max(r[k] for r in rows)) for k in ("sub_db", "low_mid_db")}
    return spread, rows


def context_spread(rows):
    """The references' brightness range, shown as context (never judged)."""
    return min(r["centroid_hz"] for r in rows), max(r["centroid_hz"] for r in rows)


def tasks(n):
    return [{"id": f"a3b-{i + 1:02d}", "prompt": p, "base": {"prompt": p, "seed": s}} for i, (p, s) in enumerate(BASSES[:n])]


def user_message(task, spread, base_render, base_measure, step_budget, time_budget, brightness):
    values = base_render.get("values", {})
    lines = [f'Bass: "{task["prompt"]}" (role {base_render["role"]}). Render r1 is the sound as it is now.',
             "Goal: put its low-end balance inside the reference range (measured on the 28 s reference clip at -18 LUFS):"]
    for k, what in (("sub_db", "30-80 Hz energy against the full band"), ("low_mid_db", "80-250 Hz energy against the full band")):
        lo, hi = spread[k]
        lines.append(f"- {k} ({what}): {lo:.2f} .. {hi:.2f} dB; r1 has {base_measure[k]:.2f}")
    lines.append(f"- r1's brightness (centroid_hz) is {base_measure['centroid_hz']:.0f} (the reference basses: "
                 f"{brightness[0]:.0f} .. {brightness[1]:.0f}, for context, not a target); guards failing now: "
                 f"{', '.join(base_render['guards']['failing']) or 'none'}. Keep sub_mono and mud passing and add no new "
                 "guard failure.")
    lines.append('Settings you may change (render_patch: "set" for absolute values, "add" to change by an amount), now:')
    for k, rng, what in SETTINGS:
        v = values.get(k)
        lines.append(f"- {k} = {v:.3g} ({rng}): {what}" if isinstance(v, (int, float)) else f"- {k} ({rng}): {what}")
    lines.append("r1 is already measured (above).")
    lines.append(f"Budget: {step_budget} steps (each reply of yours is one step) and {time_budget:.0f} s.")
    return "\n".join(lines)


def refused(rid, why):
    """A verdict for a render the judge cannot count: every key a counted one has, so the report and best_found work."""
    return {"render": rid, "reached": False, "inside": False, "guards_ok": False, "distance_db": None, "why": why}


def make_judge(spread, clap_text_of, timeout=60.0):
    """Our code's verdict on a render (never the model's claim): measured on the reference clip (the clip the spread was
    measured on), inside the spread, guards passing."""
    def judge(toolbox, rid):
        if rid not in toolbox.renders:
            return refused(rid, f"no render {rid!r}")
        rec = toolbox.renders[rid]
        if rec["render"].get("clip") != "reference":
            return refused(rid, "not on the reference clip")
        if rec["measure"] is None:
            toolbox.measure({"render": rid}, timeout)
        m = rec["measure"]
        if m is None:
            return refused(rid, "could not be measured")
        dist = {k: max(0.0, lo - m[k], m[k] - hi) for k, (lo, hi) in spread.items()}
        g = rec["render"]["guards"]
        guards_ok = not g["new_failing"] and not any(x in g["failing"] for x in GUARDS_THAT_MUST_PASS)
        v = {"render": rid, "sub_db": round(m["sub_db"], 2), "low_mid_db": round(m["low_mid_db"], 2),
             "inside": all(d == 0.0 for d in dist.values()), "distance_db": round(sum(dist.values()), 2),
             "guards_ok": guards_ok, "guards_failing": g["failing"], "new_guard_failures": g["new_failing"]}
        v["reached"] = v["inside"] and guards_ok
        if guards_ok and rec.get("clap") is None and toolbox.worker.ping().get("clap"):
            toolbox.clap_score({"render": rid, "text": clap_text_of(toolbox)}, 2 * timeout)
        v["clap"] = rec.get("clap")
        return v
    return judge


def best_found(toolbox, judge, spread):
    """The harness's own pick among every render of the task: reached first, then the CLAP score (loudness-matched,
    counted only because the guards passed), else the distance from the spread's centre."""
    centre = {k: (lo + hi) / 2 for k, (lo, hi) in spread.items()}
    verdicts = [judge(toolbox, rid) for rid in toolbox.renders]
    if not verdicts:
        return None, 0
    reached = [v for v in verdicts if v["reached"]]

    def off_centre(v):
        return sum(abs(v[k] - centre[k]) for k in centre)
    if reached:
        best = max(reached, key=lambda v: (v["clap"] if v["clap"] is not None else -2.0, -off_centre(v)))
    else:
        best = min(verdicts, key=lambda v: (not v["guards_ok"], v["distance_db"] if v["distance_db"] is not None else 1e9))
    return best, len(reached)


def report(path, run, outcomes, spread, refs, selftest, ram, ramcheck, vision):
    n = len(outcomes)
    within = sum(1 for o in outcomes if o["within_budget"])
    sub_reached = sum(1 for o in outcomes if (o.get("verdict") or {}).get("reached"))
    any_reached = sum(1 for o in outcomes if o.get("reached_renders", 0) > 0)
    steps = [o["steps"] for o in outcomes]
    secs = [o["seconds"] for o in outcomes]
    ends = {}
    for o in outcomes:
        ends[o["end"]] = ends.get(o["end"], 0) + 1
    md = ["# LLM-01 pilot: A3b bass weight (local LLM agent, dev only)", "",
          f"Run `{run['run_id']}`: `{run['model']}` (GGUF SHA-256 `{run['gguf_sha256']}`), temperature {run['temperature']}, "
          f"base seed {run['seed']}, budgets {run['step_budget']} steps / {run['time_budget']:.0f} s per task. "
          f"Tools: {', '.join(TOOLS)}. Vision: {vision}.", "",
          "The pilot shows whether the loop works; it changes no factory sound and no generator output. A3b's own acceptance "
          "and a blind A/B listening test decide A3b.", "",
          "## Summary", "",
          f"- Tasks: {n}, all unattended; within their step and time budget: **{within} of {n}**.",
          f"- Ends: " + ", ".join(f"{k} {v}" for k, v in sorted(ends.items())) + ".",
          f"- Steps per task: median {statistics.median(steps):.0f}, max {max(steps)}; seconds per task: median "
          f"{statistics.median(secs):.0f}, max {max(secs):.0f} (judging a submit is the harness's time, off the clock: "
          f"max {max(o.get('judge_seconds', 0.0) for o in outcomes):.1f} s); whole run {run['seconds'] / 60:.1f} min.",
          f"- Reached the target (judged by our code): submitted render **{sub_reached} of {n}**; any render in the task "
          f"{any_reached} of {n}.",
          f"- Target (A1 reference basses, full spread of {len(refs)}): sub_db {spread['sub_db'][0]:.2f} .. "
          f"{spread['sub_db'][1]:.2f}, low_mid_db {spread['low_mid_db'][0]:.2f} .. {spread['low_mid_db'][1]:.2f}.",
          "", "## Tasks", "",
          "| Task | Prompt | Steps | s | End | Before sub / low-mid | Submitted sub / low-mid | Reached | Any render reached | Guards failing before -> after | CLAP before -> submitted |",
          "|---|---|---|---|---|---|---|---|---|---|---|"]
    for o in outcomes:
        b, v = o.get("base", {}), o.get("verdict") or {}
        md.append(f"| {o['id']} | {o['prompt']} | {o['steps']} | {o['seconds']:.0f} | {o['end']} | "
                  f"{b.get('sub_db', float('nan')):.2f} / {b.get('low_mid_db', float('nan')):.2f} | "
                  + (f"{v['sub_db']:.2f} / {v['low_mid_db']:.2f}" if "sub_db" in v else "-") + " | "
                  f"{'yes' if v.get('reached') else 'no'} | {o.get('reached_renders', 0)} | "
                  f"{len(b.get('guards_failing', []))} -> {len(v.get('guards_failing', [])) if 'guards_failing' in v else '-'} | "
                  f"{b.get('clap') if b.get('clap') is not None else '-'} -> {v.get('clap') if v.get('clap') is not None else '-'} |")
    md += ["", "## Reference basses (measured with the agent's measure tool; no audio stored)", "",
           "| File | sub_db | low_mid_db | centroid_hz |", "|---|---|---|---|"]
    md += [f"| {r['file']} | {r['sub_db']:.2f} | {r['low_mid_db']:.2f} | {r['centroid_hz']:.0f} |" for r in refs]
    md += ["", "## Bad patches (rejected by the tools, not the LLM)", "", "| Case | Accepted? | Rejected because |", "|---|---|---|"]
    md += [f"| {c['case']} | {'yes' if c['accepted'] else 'no'} | {c['why']} |" for c in selftest]
    md += ["", "## Memory (16 GB Mac)", ""]
    if ramcheck:
        p = ramcheck["peaks"]
        jobs = ", ".join(f"{k} {'ok' if j['ok'] else 'FAILED (' + str(j['detail'])[:80] + ')'} {j['seconds']:.1f} s"
                         for k, j in ramcheck.get("jobs", {}).items())
        md.append(f"- Qwen generating, a render and a CLAP score at the same time ({jobs}"
                  f"{'' if ramcheck.get('all_three_ran') else '; NOT all three ran, so this figure does not count'}): "
                  f"system memory used peaked at **{p['system_used_gb']:.1f} GB** of {ramcheck['physical_gb']} GB (swap in "
                  f"use {p.get('swap_used_gb', 0):.1f} GB, {ramcheck.get('at_start', {}).get('swap_used_gb', 0):.1f} GB before); "
                  f"resident: LM Studio {p.get('lm_studio_rss_gb', 0):.1f} GB, render {p.get('render_rss_gb', 0):.2f} GB, "
                  f"CLAP worker {p.get('clap_worker_rss_gb', 0):.2f} GB.")
    p = ram["peaks"]
    md.append(f"- Whole run: system used peak {p['system_used_gb']:.1f} GB (swap {p.get('swap_used_gb', 0):.1f} GB, "
              f"{ram.get('at_start', {}).get('swap_used_gb', 0):.1f} GB at the start); "
              f"resident peaks: LM Studio {p.get('lm_studio_rss_gb', 0):.1f} GB, render {p.get('render_rss_gb', 0):.2f} GB, "
              f"CLAP worker {p.get('clap_worker_rss_gb', 0):.2f} GB; {ram['samples']} samples. LM Studio's Metal buffers "
              "count in the system figure (wired), not in its resident size.")
    if run.get("warning"):
        md.append(f"- Warning: {run['warning']}")
    md += ["", f"Every step is in the run's `steps.jsonl`; `manifest.json` has the SHA-256, seeds, messages and every tool "
           "call and result (D23). Generated audio was deleted with each task."]
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(md) + "\n")
