#!/usr/bin/env python3
"""Cable regression check for 2861bc9: RAM code first translated during the child's burst look-ahead must
not remain reachable through the RAM tag table after the snapshot restore, once its cache bytes are
overwritten.

Env: BIN (pixelado-core-gpsp), FSROM (fsbench.gba), OUT (results dir, default /tmp/cablebench-regress).
Runs the Four Swords-like bench with two players and one guest for 30 frames at 0 and 1.2 ms one-way.
The guest's SRAM bytes 28-31 (fs_main.c's corrupt counter) count stale RAM translations executed: both
cases (ARM first reached during the prediction at frame 5, Thumb at frame 9) must stay 0, and the run
must have reached frame 10 and completed packets. Exits 1 and prints FAIL otherwise.
"""
import os, shutil, struct, subprocess, sys

BIN = os.environ["BIN"]
FSROM = os.environ["FSROM"]
OUT = os.environ.get("OUT") or "/tmp/cablebench-regress"
HERE = os.path.dirname(os.path.abspath(__file__))
FRAMES = 30
DELAYS = ("0", "1.2")

def run_once(delay):
    out = os.path.join(OUT, "d" + delay)
    shutil.rmtree(out, ignore_errors=True)
    env = dict(os.environ, BIN=BIN, FSROM=FSROM, OUT=out, FS="1", FS_PLAYERS="2", FS_DELAYS=delay,
               FS_FRAMES=str(FRAMES))
    subprocess.run([sys.executable, os.path.join(HERE, "run.py")], env=env, check=True,
                   stdout=subprocess.DEVNULL)
    tags = [d for d in os.listdir(out) if d.startswith("p2-mF-d")]
    if len(tags) != 1:
        raise RuntimeError(f"expected one run directory in {out}, got {tags}")
    res = {}
    for role in ("h", "g1"):
        path = os.path.join(out, tags[0], role, "fsbench.srm")
        b = open(path, "rb").read()
        res[role] = {
            "complete": b[8] | b[9] << 8,
            "badck": b[10] | b[11] << 8,
            "frame": int.from_bytes(b[24:28], "little"),
            "corrupt": struct.unpack_from("<I", b, 28)[0],
        }
    return res

fail = 0
for delay in DELAYS:
    try:
        res = run_once(delay)
    except (OSError, RuntimeError, subprocess.CalledProcessError) as e:
        print(f"FAIL cable regression: delay {delay} ms: {e}")
        fail = 1
        continue
    g = res["g1"]
    bad = []
    if g["corrupt"] != 0:
        bad.append(f"guest ran {g['corrupt']} stale RAM translation(s) (corrupt must be 0)")
    if res["h"]["corrupt"] != 0:
        bad.append(f"host ran {res['h']['corrupt']} stale RAM translation(s)")
    if g["frame"] < 10:
        bad.append(f"guest only reached frame {g['frame']} (the cases are at frames 5 and 9)")
    if g["complete"] < 12:
        bad.append(f"guest only completed {g['complete']} packets")
    if g["badck"] != 0:
        bad.append(f"guest saw {g['badck']} bad checksums")
    if bad:
        for b in bad:
            print(f"FAIL cable regression: delay {delay} ms: {b}")
        fail = 1
    else:
        print(f"ok   cable regression (2861bc9): delay {delay} ms: guest corrupt 0, "
              f"complete {g['complete']}, frame {g['frame']}")

if fail:
    print("cable regression: FAILED")
    sys.exit(1)
print("cable regression: all passed")
