#!/usr/bin/env python3
"""Cable rate check: the Four Swords-like bench for 60 s, host and one guest; the frontend's one-second
[stats] lines must show 32768 sound samples per real second (within 0.3%) for both roles.

Env: BIN (pixelado-core-gpsp), FSROM (fsbench.gba), OUT (results dir, default /tmp/cablebench-rate).
Exits 1 and prints FAIL if a role is outside the tolerance. A run where a role comes out low (the host's
system stall makes the frame loop miss a few deadlines) is tried once more: the guest running fast is the
bug this checks for, never retried away.
"""
import os, re, shutil, subprocess, sys

BIN = os.environ["BIN"]
FSROM = os.environ["FSROM"]
OUT = os.environ.get("OUT") or "/tmp/cablebench-rate"
HERE = os.path.dirname(os.path.abspath(__file__))
RATE = 32768
TOL = 0.003

def run_once():
    shutil.rmtree(OUT, ignore_errors=True)   # (the frontend appends its log; a retry starts clean)
    env = dict(os.environ, BIN=BIN, FSROM=FSROM, OUT=OUT, FS="1", FS_PLAYERS="2", FS_DELAYS="0",
               FS_FRAMES="3600")
    subprocess.run([sys.executable, os.path.join(HERE, "run.py")], env=env, check=True,
                   stdout=subprocess.DEVNULL)
    res = {}
    for role in ("h", "g1"):
        log = os.path.join(OUT, "p2-mF-d0.0", role, "core.log")
        s = open(log, encoding="utf-8", errors="replace").read()
        v = [int(x) for x in re.findall(r"\[stats\] 1 s: \d+ frames, \d+ late \| samples (\d+)/s", s)]
        res[role] = v
    return res

def check(res):
    bad = []
    vals = {}
    for role in ("h", "g1"):
        v = res[role]
        if not v:
            bad.append(f"{role}: no [stats] lines")
            continue
        avg = sum(v) / len(v)
        vals[role] = avg
        if abs(avg - RATE) > RATE * TOL:
            bad.append(f"{role}: {avg:.0f} samples/s ({(avg - RATE) / RATE * 100:+.2f}%)")
    return vals, bad

res = run_once()
vals, bad = check(res)
# A single environmental stall can make the host's 60 s average a little low; retry only when nothing ran fast.
if bad and all(v <= RATE * (1 + TOL) for role in ("h", "g1") if role in vals for v in [vals[role]]) and \
        any(vals.get(role, RATE) < RATE * (1 - TOL) for role in ("h", "g1")):
    res = run_once()
    vals, bad = check(res)
if bad:
    for b in bad:
        print(f"FAIL cable rate: {b}")
    print("cable rate: FAILED")
    sys.exit(1)
print(f"ok   cable rate: host {vals['h']:.0f} samples/s, guest {vals['g1']:.0f} samples/s "
      f"(both within 0.3% of {RATE} over 60 s)")
print("cable rate: all passed")
