"""The tool-calling loop (LLM-01, spec §3): one task = a conversation with a step budget (LLM calls) and a time budget
(seconds, enforced through every request's and tool's timeout), every step logged. Standard library only.
"""
import base64
import json
import os
import re
import subprocess
import threading
import time

MAX_TOOL_CALLS_PER_STEP = 4


class Log:
    """steps.jsonl: one line per event (task start / end, each LLM call with the messages it added, each tool call with
    its full answer; images by their size only). Lines are flushed as written, so a cut-off run keeps what it did."""

    def __init__(self, path):
        self.path = path
        self.f = open(path, "a", encoding="utf-8")
        self.lock = threading.Lock()
        self.t0 = time.monotonic()

    def write(self, kind, **fields):
        line = {"t": round(time.monotonic() - self.t0, 3), "kind": kind, **fields}
        with self.lock:
            self.f.write(json.dumps(line, ensure_ascii=False, default=str) + "\n")
            self.f.flush()

    def close(self):
        self.f.close()


class Ram:
    """Samples memory every `period` s: the system's used memory (vm_stat: anonymous - purgeable + wired + compressed,
    what Activity Monitor calls Memory Used), swap in use, and the resident size of each process group (LM Studio,
    VibeForgeDataset renders, the CLAP worker). Keeps the peaks and the sample at the system peak."""

    GROUPS = {"lm_studio": re.compile(r"LM Studio|lmstudio|llmworker|llama", re.I),
              "render": re.compile(r"VibeForgeDataset"),
              "clap_worker": re.compile(r"forge_agent/worker\.py")}

    def __init__(self, period=0.5):
        self.period = period
        self.peak = {"system_used_gb": 0.0}
        self.at_peak = {}
        self.samples = 0
        self.start_sample = {}
        self.stop_flag = threading.Event()
        self.thread = threading.Thread(target=self.run, daemon=True)

    @staticmethod
    def system():
        out = subprocess.run(["vm_stat"], capture_output=True, text=True).stdout
        page = int(re.search(r"page size of (\d+)", out).group(1))
        v = {m.group(1): int(m.group(2)) for m in re.finditer(r"^(.+?):\s+(\d+)\.", out, re.M)}
        used = (v.get("Anonymous pages", 0) - v.get("Pages purgeable", 0) + v.get("Pages wired down", 0)
                + v.get("Pages occupied by compressor", 0)) * page
        swap = subprocess.run(["sysctl", "-n", "vm.swapusage"], capture_output=True, text=True).stdout
        m = re.search(r"used = ([\d.]+)M", swap)
        return used / 2 ** 30, (float(m.group(1)) / 1024 if m else 0.0)

    @classmethod
    def groups(cls):
        out = subprocess.run(["ps", "-axo", "rss=,command="], capture_output=True, text=True).stdout
        rss = {k: 0.0 for k in cls.GROUPS}
        for line in out.splitlines():
            parts = line.strip().split(None, 1)
            if len(parts) != 2 or not parts[0].isdigit():
                continue
            for k, pat in cls.GROUPS.items():
                if pat.search(parts[1]):
                    rss[k] += int(parts[0]) / 2 ** 20          # KB -> GB
                    break
        return rss

    def sample(self):
        used, swap = self.system()
        g = self.groups()
        self.samples += 1
        s = {"system_used_gb": round(used, 2), "swap_used_gb": round(swap, 2), **{k + "_rss_gb": round(v, 2) for k, v in g.items()}}
        if self.samples == 1:
            self.start_sample = s                                          # swap in use before the run counts here
        if s["system_used_gb"] >= self.peak["system_used_gb"]:
            self.at_peak = s
        for k, v in s.items():
            self.peak[k] = max(self.peak.get(k, 0.0), v)
        return s

    def run(self):
        while not self.stop_flag.wait(self.period):
            try:
                self.sample()
            except Exception:
                pass

    def start(self):
        self.sample()
        self.thread.start()
        return self

    def stop(self):
        self.stop_flag.set()
        self.thread.join(timeout=5)
        return {"peaks": self.peak, "at_system_peak": self.at_peak, "at_start": self.start_sample, "samples": self.samples,
                "physical_gb": round(int(subprocess.run(["sysctl", "-n", "hw.memsize"], capture_output=True,
                                                        text=True).stdout) / 2 ** 30, 1)}


def text_only(messages):
    """Messages with every image replaced by a marker: the log and the manifest keep text only (data budget)."""
    return [m if not isinstance(m.get("content"), list) else
            {**m, "content": [c if c.get("type") != "image_url" else {"type": "image_url", "omitted": True}
                              for c in m["content"]]} for m in messages]


def run_task(task, toolbox, chat, log, judge, seed, temperature, step_budget, time_budget, system, tool_schemas):
    """Runs one task to its end: submit, out of steps, out of time, or an error. Returns the outcome (with the whole
    conversation for the manifest). `chat(messages, tools, seed, temperature, timeout)` -> (message, finish, usage, s);
    `judge(toolbox, render_id)` -> the harness's verdict on a render. Judging a submitted render is the harness's work,
    not the model's: its time (judge_seconds) is kept off the task's clock."""
    t0 = time.monotonic()
    judge_seconds = 0.0
    messages = [{"role": "system", "content": system}, {"role": "user", "content": task["user"]}]
    log.write("task_start", task=task["id"], seed=seed, temperature=temperature, step_budget=step_budget,
              time_budget=time_budget, messages=messages)
    outcome = {"id": task["id"], "seed": seed, "end": None, "steps": 0, "tool_calls": 0, "submitted": None,
               "verdict": None, "llm_seconds": 0.0, "tool_seconds": 0.0}
    logged = len(messages)
    remaining = lambda: time_budget - (time.monotonic() - t0 - judge_seconds)          # noqa: E731
    nudged = False
    while outcome["end"] is None:
        if outcome["steps"] >= step_budget:
            outcome["end"] = "step budget"
            break
        if remaining() <= 1.0:
            outcome["end"] = "time budget"
            break
        step = outcome["steps"] + 1
        try:
            msg, finish, usage, secs = chat(messages, tool_schemas, seed * 1000 + step, temperature, remaining())
        except Exception as e:                                         # a timeout counts as the time budget
            timeout = "timed out" in str(e).lower() or isinstance(e, TimeoutError)
            outcome["end"] = "time budget" if timeout or remaining() <= 1.0 else f"error: {type(e).__name__}: {e}"
            log.write("llm_error", task=task["id"], step=step, error=f"{type(e).__name__}: {e}")
            break
        outcome["steps"] = step
        outcome["llm_seconds"] += secs
        assistant = {"role": "assistant", "content": msg.get("content") or ""}
        calls = msg.get("tool_calls") or []
        if calls:
            assistant["tool_calls"] = calls
        messages.append(assistant)
        log.write("llm", task=task["id"], step=step, seed=seed * 1000 + step, seconds=round(secs, 2), finish=finish,
                  usage=usage, sent=text_only(messages[logged:-1]), answer=assistant)
        logged = len(messages)
        if not calls:
            if nudged:
                outcome["end"] = "stopped without submitting"
                break
            nudged = True
            messages.append({"role": "user", "content": "Use the tools: render_patch, measure, then submit a render id."})
            continue
        for i, call in enumerate(calls):
            name = call.get("function", {}).get("name", "")
            raw = call.get("function", {}).get("arguments") or "{}"
            t1 = time.monotonic()
            full = None
            if i >= MAX_TOOL_CALLS_PER_STEP:
                shown = {"ok": False, "error": f"skipped: at most {MAX_TOOL_CALLS_PER_STEP} tool calls per step"}
            else:
                try:
                    args = json.loads(raw) if isinstance(raw, str) else dict(raw)
                    if not isinstance(args, dict):
                        raise ValueError("arguments must be a JSON object")
                except Exception as e:
                    args, shown = None, {"ok": False, "error": f"arguments are not a JSON object: {e}"}
                if args is not None:
                    rid = str(args.get("render", ""))
                    if name == "submit" and rid not in toolbox.renders:
                        shown = {"ok": False, "error": f"no render {rid!r} to submit (renders so far: "
                                                       f"{', '.join(toolbox.renders) or 'none'})"}
                    elif name == "submit":
                        tj = time.monotonic()
                        verdict = judge(toolbox, rid)
                        judge_seconds += time.monotonic() - tj
                        outcome["submitted"], outcome["verdict"] = rid, verdict
                        shown = {"ok": True, "verdict": verdict}
                        outcome["end"] = "submitted"
                    elif remaining() <= 1.0:
                        shown = {"ok": False, "error": "time budget used up"}
                    else:
                        shown, full = toolbox.call(name, args, remaining())
            if outcome["end"] != "submitted":
                shown = {**shown, "steps_left": step_budget - step}
                if step_budget - step <= 1:
                    shown["note"] = "last step: submit the render closest to the target now"
            secs = time.monotonic() - t1
            outcome["tool_seconds"] += secs
            outcome["tool_calls"] += 1
            messages.append({"role": "tool", "tool_call_id": call.get("id", f"call_{step}_{i}"), "name": name,
                             "content": json.dumps(shown, ensure_ascii=False)})
            log.write("tool", task=task["id"], step=step, name=name, arguments=raw, seconds=round(secs, 3),
                      shown=shown, full=full)
            if outcome["end"] == "submitted":
                break
        for rid, png in toolbox.images:                                # vision: the images after the tool results
            with open(png, "rb") as f:
                url = "data:image/png;base64," + base64.b64encode(f.read()).decode()
            messages.append({"role": "user", "content": [{"type": "text", "text": f"Spectrogram of {rid}."},
                                                         {"type": "image_url", "image_url": {"url": url}}]})
            log.write("image", task=task["id"], step=step, render=rid, png_bytes=os.path.getsize(png))
        toolbox.images.clear()
    outcome["seconds"] = round(time.monotonic() - t0 - judge_seconds, 2)
    outcome["judge_seconds"] = round(judge_seconds, 2)
    outcome["llm_seconds"] = round(outcome["llm_seconds"], 2)
    outcome["tool_seconds"] = round(outcome["tool_seconds"], 2)
    outcome["within_budget"] = outcome["steps"] <= step_budget and outcome["seconds"] <= time_budget + 2.0
    outcome["messages"] = text_only(messages)            # an image is recorded by its size (the log's "image" line)
    log.write("task_end", task=task["id"], **{k: v for k, v in outcome.items() if k != "messages"})
    return outcome
