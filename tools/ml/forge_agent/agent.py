#!/usr/bin/env python3
"""LLM-01: the local LLM agent harness (docs/superpowers/specs/2026-11-04-local-llm-builder-program.md §3; dev only).

An OpenAI-compatible tool-calling loop against a local LM Studio Qwen3.5-9B (pinned by its GGUF SHA-256, called only at
http://127.0.0.1:1234 - D20), with a step and a time budget per task, a log of every step (steps.jsonl) and a run manifest
(D23: the SHA-256, seeds, temperature, messages and every tool call and result). The tools wrap the plug-in's own code
(tools.py); the LLM proposes and they judge (D21). Nothing here is built into or called by the plug-in.

  selftest       no LM Studio: bad patches (silent, clipped, NaN ...) through the tools, the other tools on good and bad
                 input, CLAP and the spectrogram, and the loop's budgets with a scripted stand-in for the model
  pilot          the A3b bass-weight pilot (pilot_a3b.py): 20 tasks, unattended, then REPORT.md
  vision-check   one spectrogram shown to the model (needs --vision and the projector's pinned SHA-256)

It refuses to start while Ableton Live or Logic Pro is running (Q2), starts LM Studio's server and loads the model when
needed, checks the SHA-256, and unloads (`lms unload --all`) when done. Outputs: build-dev/forge_agent/<run>/ (git-ignored).

  python3 tools/ml/forge_agent/agent.py selftest
  python3 tools/ml/forge_agent/agent.py pilot [--tasks 20] [--steps 16] [--seconds 420] [--seed 100]
  python3 tools/ml/forge_agent/agent.py vision-check
"""
import argparse
import datetime
import glob
import json
import os
import shutil
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import loop  # noqa: E402
import pilot_a3b  # noqa: E402
import tools  # noqa: E402
from tools import ROOT, ToolBox, Worker  # noqa: E402

OUT_ROOT = os.path.join(ROOT, "build-dev", "forge_agent")
DAWS = ("Ableton Live", "/Live.app/", "Logic Pro")


def daws_running():
    out = subprocess.run(["ps", "-axo", "command="], capture_output=True, text=True).stdout
    return sorted({d for line in out.splitlines() for d in DAWS if d in line and "forge_agent" not in line})


def refuse_if_daw():
    found = daws_running()
    if found:
        raise SystemExit(f"Refusing to start: {', '.join(found)} is running (agent runs never share the Mac with Live / Logic).")


def git_state():
    head = subprocess.run(["git", "-C", ROOT, "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
    dirty = bool(subprocess.run(["git", "-C", ROOT, "status", "--porcelain"], capture_output=True, text=True).stdout.strip())
    return head + ("+dirty" if dirty else "")


def clear_leftovers():
    """A run cut off hard (killed, power loss) leaves its task's temporary renders behind: delete them before a new run,
    so no generated audio is kept."""
    for d in glob.glob(os.path.join(OUT_ROOT, "*", "forge_agent_*")):
        shutil.rmtree(d, ignore_errors=True)


def run_dir(kind):
    clear_leftovers()
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    path = os.path.join(OUT_ROOT, f"{kind}-{stamp}")
    os.makedirs(path, exist_ok=True)
    return path


# --- selftest -----------------------------------------------------------------------------------------------------
BAD_PATCHES = [
    ("silent: every source off", {"set": {"a_on": 0, "b_on": 0, "sub_level": 0, "noise_level": 0, "smp_level": 0}}, None),
    ("clipped: +24 dB and full drive, loudness as is", {"set": {"patch_level": 24, "drv_on": 1, "drv_amt": 1}}, {"loudness": "as_is"}),
    ("NaN value", {"set": {"sub_level": float("nan")}}, None),
    ("Inf value", {"set": {"sub_level": float("inf")}}, None),
    ("text instead of a number", {"set": {"sub_level": "loud"}}, None),
    ("NaN in the audio (injected after rendering)", {}, {"test_inject": "nan"}),
    ("silence in the audio (injected)", {}, {"test_inject": "silence"}),
    ("clipping in the audio (injected, x8)", {}, {"test_inject": "clip"}),
    ("a parameter the task does not allow", {"set": {"rev_mix": 1.0}}, None),
    ("an unknown parameter", {"set": {"bass_boost": 1.0}}, None),
]
SELFTEST_ALLOW = pilot_a3b.ALLOW + ["a_on", "b_on", "noise_level", "smp_level", "patch_level", "bass_boost"]


def bad_patch_checks(worker, tmp):
    rows = []
    box = ToolBox(worker, {"prompt": "dark rolling techno bass", "seed": 1001}, SELFTEST_ALLOW, tmp_root=tmp)
    try:
        good, _ = box.render_patch({}, 60)
        rows.append({"case": "control: the sound as it is", "accepted": good["ok"], "why": "-" if good["ok"] else good})
        for case, args, extra in BAD_PATCHES:
            shown, full = box.render_patch(args, 60, extra=extra)
            why = "; ".join(shown.get("rejected", [])) or "-"
            for k in ("not_allowed", "unknown", "not_finite_numbers"):
                if shown.get(k):
                    why += f" ({', '.join(shown[k])})"
            rows.append({"case": case, "accepted": shown["ok"], "why": why})
        left = [f for f in os.listdir(box.dir) if f.endswith(".wav")]
        rows.append({"case": "WAVs written for rejected patches", "accepted": len(left) != 1, "why": f"{len(left)} WAV on disk (the control's)"})
    finally:
        box.close()
    for case, args in (("edits not inside set / add", {"sub_level": 0.6}), ("\"set\" not an object", {"set": [0.6]}),
                       ("a value out of range (1e9)", {"set": {"sub_level": 1e9}})):
        box = ToolBox(worker, {"prompt": "dark rolling techno bass", "seed": 1001}, SELFTEST_ALLOW, tmp_root=tmp)
        try:
            shown, _ = box.render_patch(args, 60)
            rows.append({"case": case, "accepted": shown["ok"], "why": "; ".join(shown.get("rejected", [])) or "-"})
        finally:
            box.close()
    return rows


def phrase_submit_check(worker, tmp, spread):
    """C1 (review 2026-11-17): a render on another clip than the reference clip the target was measured on never counts,
    however close its numbers. The model cannot ask for one; the self-test makes one through the harness's own extra."""
    judge = pilot_a3b.make_judge(spread, lambda box: box.clap_text)
    box = ToolBox(worker, {"prompt": "dark rolling techno bass", "seed": 1001}, pilot_a3b.ALLOW, tmp_root=tmp,
                  must_pass=pilot_a3b.GUARDS_THAT_MUST_PASS)
    try:
        shown, _ = box.render_patch({}, 60, extra={"seconds": 10})
        if not shown["ok"]:
            return False, f"the phrase render failed: {shown}"
        v = judge(box, shown["render"])
        m, _ = box.measure({"render": shown["render"]}, 60)
        return (not v["reached"] and v.get("why") == "not on the reference clip" and "vs_target" not in m,
                f"reached={v['reached']} ({v.get('why')}); vs_target shown: {'vs_target' in m}")
    finally:
        box.close()


def tool_checks(worker, tmp):
    box = ToolBox(worker, {"prompt": "dark rolling techno bass", "seed": 1001}, pilot_a3b.ALLOW,
                  clap_text="dark rolling techno bass", vision=True, tmp_root=tmp)
    out = []
    try:
        r, _ = box.render_patch({"set": {"sub_level": 0.6}}, 60)
        out.append(("render_patch", r["ok"], r.get("render")))
        m, _ = box.measure({"render": "r1"}, 60)
        out.append(("measure", m["ok"] and "sub_db" in m, f"sub {m.get('sub_db')} low-mid {m.get('low_mid_db')}"))
        out.append(("measure (no such render)", not box.measure({"render": "r9"}, 60)[0]["ok"], "refused"))
        c, _ = box.clap_score({"render": "r1", "text": "dark rolling techno bass"}, 120)
        out.append(("clap_score", c["ok"] or "unavailable" in c.get("error", ""), c.get("score", c.get("error"))))
        p, _ = box.parse_prompt({"text": "bajo reggaeton en la menor 95 bpm"}, 60)
        out.append(("parse_prompt", p.get("ok") and p["key"] == "A" and p["bpm"] == 95, p["sounds"][0]["summary"]))
        k, _ = box.compile_pattern({"text": "kick*4"}, 60)
        out.append(("compile_pattern", k["ok"] and k["count"] == 4, f"{k['count']} hits"))
        e, _ = box.compile_pattern({"text": "kick ~ (3,8"}, 60)
        out.append(("compile_pattern (bad line)", not e["ok"], f"{e.get('error')} at column {e.get('column')}"))
        t, _ = box.check_theory({"key": "A minor", "progression": ["i", "VI", "III", "VII"]}, 60)
        out.append(("check_theory", t["ok"], f"largest move {t['largest_move']}"))
        u, _ = box.check_theory({"key": "A minor", "progression": ["i", "Q"]}, 60)
        out.append(("check_theory (bad numeral)", not u["ok"], "; ".join(u["reasons"])))
        s, _ = box.spectrogram({"render": "r1"}, 60)
        out.append(("spectrogram", s["ok"] and len(box.images) == 1, "PNG made"))
    finally:
        box.close()
    return out


class ScriptedModel:
    """A stand-in for the LLM in the self-test: raises sub_level a step at a time and submits once inside, or never
    submits (`submit=False`), or is slow (`delay`). Its tool calls go through the real tools and the real judge."""

    def __init__(self, submit=True, delay=0.0):
        self.submit, self.delay, self.turn = submit, delay, 0

    def __call__(self, messages, tools_, seed, temperature, timeout):
        time.sleep(min(self.delay, timeout))
        if self.delay >= timeout:
            raise TimeoutError("timed out")
        self.turn += 1
        last = json.loads(messages[-1]["content"]) if messages[-1]["role"] == "tool" else {}
        target = (last.get("measured") or {}).get("vs_target", {})
        if self.submit and target and all("inside" in w for w in target.values()):
            call = ("submit", {"render": last["render"], "note": "inside"})
        else:
            call = ("render_patch", {"set": {"sub_level": min(1.0, 0.2 * self.turn), "sub_oct": 1, "out_tilt": 0.4}})
        return ({"role": "assistant", "content": "", "tool_calls": [{"id": f"c{self.turn}", "type": "function",
                 "function": {"name": call[0], "arguments": json.dumps(call[1])}}]}, "tool_calls", {}, self.delay)


def selftest(args):
    refuse_if_daw()
    out = run_dir("selftest")
    worker = Worker()
    log = loop.Log(os.path.join(out, "steps.jsonl"))
    ok = True
    try:
        print("bad patches (the tools must refuse every one):")
        for row in bad_patch_checks(worker, out):
            bad = row["accepted"] if not row["case"].startswith("control") else not row["accepted"]
            ok &= not bad
            print(f"  {'FAIL' if bad else 'ok  '} {row['case']}: {'accepted' if row['accepted'] else 'refused'} - {row['why']}")
        print("tools:")
        for name, passed, detail in tool_checks(worker, out):
            ok &= bool(passed)
            print(f"  {'ok  ' if passed else 'FAIL'} {name}: {detail}")
        spread, _ = pilot_a3b.reference_spread()
        passed, detail = phrase_submit_check(worker, out, spread)
        ok &= passed
        print(f"  {'ok  ' if passed else 'FAIL'} judge: a phrase-clip render never counts: {detail}")
        print("loop (scripted model, real tools):")
        judge = pilot_a3b.make_judge(spread, lambda box: box.clap_text)
        task = pilot_a3b.tasks(1)[0]
        for label, model, steps, secs, want in (("submits", ScriptedModel(), 12, 120, "submitted"),
                                                ("never submits", ScriptedModel(submit=False), 4, 120, "step budget"),
                                                ("slow", ScriptedModel(submit=False, delay=3.0), 12, 7, "time budget")):
            box = ToolBox(worker, task["base"], pilot_a3b.ALLOW, clap_text=task["prompt"], tmp_root=out,
                          must_pass=pilot_a3b.GUARDS_THAT_MUST_PASS)
            box.target = spread
            try:
                o = loop.run_task({**task, "user": "scripted"}, box, model, log, judge, 1, 0.0, steps, secs,
                                  "scripted", tools.schemas(pilot_a3b.TOOLS))
            finally:
                box.close()
            good = o["end"] == want and o["within_budget"]
            ok &= good
            print(f"  {'ok  ' if good else 'FAIL'} {label}: ended '{o['end']}' after {o['steps']} steps, {o['seconds']:.1f} s "
                  f"(budget {steps} / {secs} s)" + (f", verdict reached={o['verdict']['reached']}" if o["verdict"] else ""))
        lines = sum(1 for _ in open(log.path))
        print(f"  step log: {lines} lines in {log.path}")
    finally:
        log.close()
        worker.close()
    print("selftest", "passed" if ok else "FAILED")
    return 0 if ok else 1


# --- pilot --------------------------------------------------------------------------------------------------------
RAM_PROMPT = "Describe a deep sub bass in about 150 words."


def ram_together(session, worker, base, log, ram_period=0.2):
    """Qwen generating, a render and a CLAP score at the same moment; the memory peak of that window, with each job's
    result (all three must have worked for the figure to count)."""
    import lms as lm
    ram = loop.Ram(period=ram_period).start()
    box = ToolBox(worker, base, pilot_a3b.ALLOW, clap_text=base["prompt"])
    jobs_done = {}
    try:
        first, _ = box.render_patch({}, 60)            # a WAV for CLAP to score while the next render runs
        if not first["ok"]:
            raise RuntimeError(f"the first render failed: {first}")
        wav = box.renders[first["render"]]["wav"]

        def job(name, fn):
            t0 = time.monotonic()
            try:
                ok, detail = fn()
            except Exception as e:                       # recorded, never swallowed: the figure then does not count
                ok, detail = False, f"{type(e).__name__}: {e}"
            jobs_done[name] = {"ok": bool(ok), "seconds": round(time.monotonic() - t0, 1), "detail": detail}

        def llm():
            msg, finish, usage, secs = lm.chat([{"role": "user", "content": RAM_PROMPT}], [], 1, 0.7, 120, 300)
            log.write("llm", task="ram_together", step=1, seed=1, temperature=0.7, sent=[RAM_PROMPT], answer=msg,
                      usage=usage, finish=finish, seconds=round(secs, 2))
            return bool(msg.get("content")), usage

        def render():
            shown, _ = box.render_patch({"set": {"sub_level": 0.8}}, 60)
            return shown["ok"], shown.get("render") or shown.get("rejected")

        def clap():
            r = worker.call({"op": "clap", "wav": wav, "text": base["prompt"], "lufs": -18.0})
            return r.get("ok"), r.get("score", r.get("error"))

        threads = [threading.Thread(target=job, args=(n, f)) for n, f in (("llm", llm), ("render", render), ("clap", clap))]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
    finally:
        box.close()
    r = ram.stop()
    r["jobs"] = jobs_done
    r["all_three_ran"] = len(jobs_done) == 3 and all(j["ok"] for j in jobs_done.values())
    return r


def error_outcome(task, error, t0):
    """A task the harness itself could not run (its base render rejected, a tool crashed): recorded, and the run goes on."""
    return {"id": task["id"], "prompt": task["prompt"], "seed": None, "end": f"harness error: {error}"[:300], "steps": 0,
            "tool_calls": 0, "submitted": None, "verdict": None, "llm_seconds": 0.0, "tool_seconds": 0.0,
            "judge_seconds": 0.0, "seconds": round(time.monotonic() - t0, 2), "within_budget": True, "base": {},
            "best": None, "reached_renders": 0, "renders": 0, "settings": {}, "messages": []}


def pilot(args):
    refuse_if_daw()
    import lms as lm
    out = run_dir("pilot")
    log = loop.Log(os.path.join(out, "steps.jsonl"))
    worker = Worker()
    spread, refs = pilot_a3b.reference_spread()
    judge = pilot_a3b.make_judge(spread, lambda box: box.clap_text)
    selfrows = bad_patch_checks(worker, out)
    clap = worker.ping()
    print(f"run {out}\ntarget sub {spread['sub_db']}, low-mid {spread['low_mid_db']}; CLAP: {clap.get('clap')} {clap.get('why', '')}")
    t0 = time.monotonic()
    ram = loop.Ram().start()
    outcomes = []
    with lm.Session(vision=args.vision, log=print) as session:
        run = {"run_id": os.path.basename(out), "kind": "pilot A3b", "started": datetime.datetime.now().isoformat(timespec="seconds"),
               "git": git_state(), "model": lm.MODEL, "url": lm.URL, "gguf": session.gguf, "gguf_sha256": lm.PIN_SHA256,
               "mmproj": session.mmproj, "mmproj_sha256": session.mmproj_sha if session.vision else None,
               "vision": session.vision, "lms": lm.lms_version(), "context_length": session.context_length,
               "temperature": args.temperature, "seed": args.seed,
               "step_budget": args.steps, "time_budget": args.seconds, "system": pilot_a3b.SYSTEM,
               "tools": tools.schemas(pilot_a3b.TOOLS + (["spectrogram"] if session.vision else [])),
               "allow": pilot_a3b.ALLOW, "dataset_binary_sha256": lm.sha256(tools.DATASET),
               "clap": {"available": clap.get("clap"), "why": clap.get("why"), "revision": clap.get("revision")},
               "target": {"spread": spread, "references": refs}, "bad_patches": selfrows}
        ramcheck = ram_together(session, worker, pilot_a3b.tasks(1)[0]["base"], log) if not args.no_ramcheck else None
        run["ram_together"] = ramcheck
        for i, task in enumerate(pilot_a3b.tasks(args.tasks)):
            refuse_if_daw()
            box = ToolBox(worker, task["base"], pilot_a3b.ALLOW, clap_text=task["prompt"], vision=session.vision, tmp_root=out,
                          must_pass=pilot_a3b.GUARDS_THAT_MUST_PASS)
            box.target = spread
            t_task = time.monotonic()
            try:
                base, _ = box.render_patch({}, 60)                     # r1: the sound as it is (the harness's, not a step)
                if not base["ok"]:
                    raise RuntimeError(f"the base render was rejected: {'; '.join(base.get('rejected', []))}")
                bm, _ = box.measure({"render": "r1"}, 60)
                if not bm.get("ok"):
                    raise RuntimeError(f"the base render could not be measured: {bm.get('error')}")
                base_verdict = judge(box, "r1")
                task["user"] = pilot_a3b.user_message(task, spread, box.renders["r1"]["render"], bm, args.steps, args.seconds,
                                                     pilot_a3b.context_spread(refs))
                o = loop.run_task(task, box, lm.chat, log, judge, args.seed + i, args.temperature, args.steps, args.seconds,
                                  run["system"], run["tools"])
                best, reached = pilot_a3b.best_found(box, judge, spread)
                o.update({"prompt": task["prompt"], "base": {**base_verdict, "centroid_hz": bm.get("centroid_hz")},
                          "best": best, "reached_renders": reached, "renders": len(box.renders),
                          "settings": {rid: rec["render"]["edits"]["applied"] for rid, rec in box.renders.items()}})
            except Exception as e:                                     # one bad task never stops an unattended run
                o = error_outcome(task, f"{type(e).__name__}: {e}", t_task)
                log.write("harness_error", task=task["id"], error=o["end"])
            finally:
                box.close()
            outcomes.append(o)
            v = o.get("verdict") or {}
            print(f"  {task['id']} {task['prompt'][:34]:34s} {o['end']:16s} steps {o['steps']:2d} {o['seconds']:5.0f} s "
                  f"reached {bool(v.get('reached'))} (any render {o['reached_renders']})", flush=True)
            run["tasks"] = outcomes
            with open(os.path.join(out, "manifest.json"), "w") as f:
                json.dump(run, f, indent=1, ensure_ascii=False)
        try:
            if not session.still_pinned():
                run["warning"] = "LM Studio loaded another file during the run"
        except SystemExit as e:                                        # check_pin exits; the report is still written
            run["warning"] = f"pin check at the end failed: {e}"
    worker.close()
    run["ram"] = ram.stop()
    run["seconds"] = round(time.monotonic() - t0, 1)
    run["ended"] = datetime.datetime.now().isoformat(timespec="seconds")
    with open(os.path.join(out, "manifest.json"), "w") as f:
        json.dump(run, f, indent=1, ensure_ascii=False)
    log.close()
    pilot_a3b.report(os.path.join(out, "REPORT.md"), run, outcomes, spread, refs, selfrows, run["ram"], ramcheck,
                     "on" if run["vision"] else "off")
    print(f"wrote {out}/REPORT.md, manifest.json, steps.jsonl")
    return 0


# --- vision-check -------------------------------------------------------------------------------------------------
VISION_SEED, VISION_TEMPERATURE = 7, 0.2
VISION_PROMPT = ("This is a spectrogram (time left to right, log frequency 30 Hz-16 kHz bottom to top, brighter = louder). "
                 "How many separate notes or chords do you see, and is the energy mostly low or high? Two sentences.")


def vision_check(args):
    refuse_if_daw()
    import base64
    import lms as lm
    out = run_dir("vision")
    worker = Worker()
    with lm.Session(vision=True, log=print) as session:
        result = {"mmproj": session.mmproj, "mmproj_sha256": session.mmproj_sha, "pinned": lm.MMPROJ_SHA256,
                  "vision": session.vision, "gguf_sha256": lm.PIN_SHA256, "model": lm.MODEL, "url": lm.URL,
                  "lms": lm.lms_version(), "context_length": session.context_length, "git": git_state(),
                  "seed": VISION_SEED, "temperature": VISION_TEMPERATURE, "prompt": VISION_PROMPT,
                  "render": {"prompt": "dark rolling techno bass", "seed": 1001}}
        if session.vision:
            box = ToolBox(worker, {"prompt": "dark rolling techno bass", "seed": 1001}, [], vision=True, tmp_root=out)
            try:
                box.render_patch({}, 60)
                box.spectrogram({"render": "r1"}, 60)
                with open(box.images[0][1], "rb") as f:
                    url = "data:image/png;base64," + base64.b64encode(f.read()).decode()
                msg = [{"role": "user", "content": [{"type": "text", "text": VISION_PROMPT},
                                                    {"type": "image_url", "image_url": {"url": url}}]}]
                answer, finish, usage, secs = lm.chat(msg, [], VISION_SEED, VISION_TEMPERATURE, 180, 200)
                result.update({"answer": answer.get("content"), "seconds": round(secs, 1), "usage": usage,
                               "truth": "six notes / chords (C2, C2, C3, C3, then two C-minor triads), most energy low"})
            finally:
                box.close()
    worker.close()
    with open(os.path.join(out, "vision.json"), "w") as f:
        json.dump(result, f, indent=1)
    print(json.dumps(result, indent=1))
    return 0


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("selftest")
    pp = sub.add_parser("pilot")
    pp.add_argument("--tasks", type=int, default=20)
    pp.add_argument("--steps", type=int, default=16, help="LLM calls per task")
    pp.add_argument("--seconds", type=float, default=420.0, help="time budget per task")
    pp.add_argument("--seed", type=int, default=100, help="task i uses seed + i; step s of it seed * 1000 + s")
    pp.add_argument("--temperature", type=float, default=0.7)
    pp.add_argument("--vision", action="store_true", help="offer the spectrogram tool (needs the projector's pin)")
    pp.add_argument("--no-ramcheck", action="store_true")
    sub.add_parser("vision-check")
    a = p.parse_args()
    sys.exit({"selftest": selftest, "pilot": pilot, "vision-check": vision_check}[a.cmd](a))


if __name__ == "__main__":
    main()
