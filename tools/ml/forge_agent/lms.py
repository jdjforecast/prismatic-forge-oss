"""LM Studio: the pinned local model behind the agent (D20: only http://127.0.0.1:1234, never from the plug-in).

Reuses ML-5 (tools/ml/blocklist_stress.py): the model key, the GGUF SHA-256 pin, the endpoint, the `lms` binary and the
pin check. Standard library only.
"""
import hashlib
import json
import os
import subprocess
import sys
import time
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from blocklist_stress import MODEL, PIN_SHA256, URL, check_pin, lms_binary  # noqa: E402  (ML-5)

assert URL.startswith("http://127.0.0.1:1234/"), "D20: the local model is called at 127.0.0.1:1234 only"

# The vision projector LM Studio loads next to the pinned GGUF (LLM-01's spike found it, 2026-11-05):
# its mmproj-*-BF16.gguf, 921,704,448 bytes. Vision stays off unless --vision is given and the file hashes to this
# value.
MMPROJ_SHA256 = "05f662501f8bd45607b079723a3e238a4e888fd085a10a53f4057a0e250f6934"
CONTEXT = 32768
MODELS_DIR = os.path.expanduser("~/.lmstudio/models")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 22), b""):
            h.update(chunk)
    return h.hexdigest()


def lms(*args, check=True):
    return subprocess.run([lms_binary(), *args], capture_output=True, text=True, check=check)


def lms_version():
    out = lms("version", check=False).stdout
    for line in out.splitlines():
        if "commit" in line.lower():
            return line.strip()
    return out.strip().splitlines()[-1] if out.strip() else "unknown"


# D20: the conversation goes to 127.0.0.1:1234 and nowhere else. The default opener follows HTTP_PROXY and the macOS
# system proxy (whose bypass list has no loopback exception), so requests go through an opener with no proxies.
_OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))


def loaded_context(loaded):
    """The context length LM Studio reports for the pinned model in `lms ps --json` (None if it reports none)."""
    for m in loaded:
        if m.get("identifier") == MODEL or m.get("modelKey") == MODEL:
            for k in ("contextLength", "context_length", "loadedContextLength", "maxContextLength"):
                if isinstance(m.get(k), int):
                    return m[k]
    return None


class Session:
    """Starts the server and loads the model if needed, checks the pin, and on exit (also when starting fails) unloads
    every model (`lms unload --all`, models loaded before the run included) and stops the server if it was off."""

    def __init__(self, vision=False, log=print):
        self.vision_wanted = vision
        self.log = log
        self.server_was_running = False
        self.gguf = None
        self.mmproj = None
        self.mmproj_sha = None
        self.vision = False
        self.context_length = None

    def __enter__(self):
        try:
            return self._enter()
        except BaseException:                    # a failed load or pin check (SystemExit) still cleans up
            self.__exit__(None, None, None)
            raise

    def _enter(self):
        status = json.loads(lms("server", "status", "--json").stdout or "{}")
        self.server_was_running = bool(status.get("running"))
        if self.server_was_running and status.get("port") != 1234:
            raise SystemExit(f"LM Studio's server runs on port {status.get('port')}; the agent uses 1234 only")
        if not self.server_was_running:
            lms("server", "start", "-p", "1234")
        loaded = json.loads(lms("ps", "--json").stdout or "[]")
        if not any(m.get("identifier") == MODEL or m.get("modelKey") == MODEL for m in loaded):
            self.log(f"loading {MODEL} (context {CONTEXT})")
            lms("load", MODEL, "-y", "--context-length", str(CONTEXT), "--parallel", "1", "--identifier", MODEL)
            loaded = json.loads(lms("ps", "--json").stdout or "[]")
        self.context_length = loaded_context(loaded)
        if self.context_length is not None and self.context_length < CONTEXT:
            self.log(f"warning: {MODEL} is loaded with context {self.context_length}, below {CONTEXT}")
        self.gguf = check_pin(MODELS_DIR)          # exits on a mismatch (ML-5)
        folder = os.path.dirname(self.gguf)
        projectors = sorted(f for f in os.listdir(folder) if f.startswith("mmproj") and f.endswith(".gguf"))
        if projectors:
            self.mmproj = os.path.join(folder, projectors[0])
            if self.vision_wanted:
                self.mmproj_sha = sha256(self.mmproj)
                self.vision = self.mmproj_sha == MMPROJ_SHA256
                if not self.vision:
                    self.log(f"vision off: {self.mmproj} is {self.mmproj_sha}, not the pin {MMPROJ_SHA256}")
        elif self.vision_wanted:
            self.log("vision off: no mmproj next to the GGUF")
        return self

    def still_pinned(self):
        """The same file is still the one loaded (a reload during the run is caught, as ML-5 does)."""
        return check_pin(MODELS_DIR, rehash=False) == self.gguf

    def __exit__(self, *exc):
        lms("unload", "--all", check=False)
        if not self.server_was_running:
            lms("server", "stop", check=False)
        return False


def chat(messages, tools, seed, temperature, timeout, max_tokens=700):
    """One OpenAI-compatible chat completion with tools. Returns (message, finish_reason, usage, seconds)."""
    body = {"model": MODEL, "messages": messages, "seed": seed, "temperature": temperature, "max_tokens": max_tokens,
            "reasoning_effort": "none", "stream": False}
    if tools:
        body.update({"tools": tools, "tool_choice": "auto"})
    req = urllib.request.Request(URL, data=json.dumps(body).encode(), headers={"Content-Type": "application/json"})
    t0 = time.monotonic()
    r = json.load(_OPENER.open(req, timeout=max(1.0, timeout)))
    if r.get("model") != MODEL:
        raise RuntimeError(f"answered by {r.get('model')}, not {MODEL}")
    choice = r["choices"][0]
    return choice["message"], choice.get("finish_reason"), r.get("usage", {}), time.monotonic() - t0


__all__ = ["MODEL", "PIN_SHA256", "URL", "MMPROJ_SHA256", "Session", "chat", "lms_version", "sha256"]
