#!/usr/bin/env python3
"""The saved-set fixtures digest (Tests/SetFixtures.cpp fixturesDigest), computed without a build: every reference
render and round trip in references.json, then every other file in the folder by name. Same bytes, same 64-bit FNV-1a.

Usage: python3 tools/sets_digest.py [Tests/fixtures/sets]       prints the digest (kFrozenDigest in SetFixtureTests.cpp)
"""
import json
import os
import sys

MASK = (1 << 64) - 1


class Fnv:
    def __init__(self):
        self.h = 1469598103934665603

    def add_bytes(self, data):
        h = self.h
        for b in data:
            h = ((h ^ b) * 1099511628211) & MASK
        self.h = h

    def add(self, text):                       # juce::String: its UTF-8 bytes and the terminating zero
        self.add_bytes(text.encode("utf-8") + b"\0")


def digest(folder):
    refs = json.load(open(os.path.join(folder, "references.json"), encoding="utf-8"))
    h = Fnv()
    for r in refs["renders"]:
        h.add(f"{r['name']}|{r['state']}|{float(r['rate']):.1f}|{int(r['block'])}|{r['clip']}|"
              f"{int(bool(r['offline']))}{int(bool(r['restore_while_playing']))}|{r['hash']}|{int(r['latency'])}")
    for s in refs["states"]:
        h.add(f"{s['state']}|{s['resave']}|{s['resave_render']}")
    skip = {"references.json", "known_differences.json"}
    for name in sorted(os.listdir(folder)):
        path = os.path.join(folder, name)
        if name in skip or name.startswith(".") or not os.path.isfile(path):
            continue
        h.add(name)
        with open(path, "rb") as f:
            h.add_bytes(f.read())
    return f"{h.h:016x}"


if __name__ == "__main__":
    print(digest(sys.argv[1] if len(sys.argv) > 1 else os.path.join("Tests", "fixtures", "sets")))
