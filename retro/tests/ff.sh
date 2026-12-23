#!/bin/sh
# Fast-forward (retro/README.md) on the fake core: the button's press toggles it (default R2; PIXELADO_FF_BUTTON
# none, l2, r2, l3 or r3, missing, empty or unknown: r2); Party's CMD op=set key=ff.button changes it live (out of
# range ignored, not saved); in a room (--room, or a room socket given) it never turns on, and it is turned off if it
# is on; the game never sees L2, R2, L3 or R3; two core runs a loop: 600 frames in 5 s, the stats' frames a second ~120.
#   tests/ff.sh build/pixelado-core-fake
set -eu
BIN=${1:?the frontend built with the fake core}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
: > "$T/game.bin"
python3 - "$BIN" "$T" <<'PY'
import os, socket, subprocess, sys, threading, time
BIN, T = sys.argv[1], sys.argv[2]
fails = []
def check(name, ok):
    print(("ok   " if ok else "FAIL ") + name)
    if not ok: fails.append(name)

def run(name, script, env="", extra=(), frames=80, party=None):
    """one frontend run on the fake core with the script's buttons: (exit code, log, fake's stderr, seconds)"""
    sp = os.path.join(T, name + ".script")
    with open(sp, "w") as f: f.write(script)
    logp = os.path.join(T, name + ".log")
    env_vars = dict(os.environ, PIXELADO_CORE_CONFIG=os.path.join(T, name + ".conf"))
    env_vars.pop("PIXELADO_FF_BUTTON", None)
    if env is not None: env_vars["PIXELADO_FF_BUTTON"] = env
    args = [BIN, "--video", "null", "--audio", "null", "--input", "script:" + sp, "--frames", str(frames),
            "--log", logp] + list(extra) + [os.path.join(T, "game.bin")]
    fd = None
    if party is not None:
        a, b = socket.socketpair(socket.AF_UNIX, socket.SOCK_STREAM)
        fd = b.fileno()
        args += ["--party-fd", str(fd)]
    t0 = time.time()
    p = subprocess.Popen(args, env=env_vars, pass_fds=[fd] if fd is not None else [],
                         stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    if party is not None:
        b.close()
        def talk():
            buf = b""
            end = time.time() + 10
            while b"\n" not in buf and time.time() < end:
                a.settimeout(0.2)
                try: d = a.recv(4096)
                except socket.timeout: continue
                if not d: return
                buf += d
            if b"HELLO" in buf:
                for line in party: a.sendall((line + "\n").encode())
        th = threading.Thread(target=talk, daemon=True)
        th.start()
    rc = p.wait(timeout=60)
    secs = time.time() - t0
    err = p.stderr.read().decode(errors="replace")
    if party is not None:
        a.close()
    log = open(logp, encoding="utf-8", errors="replace").read() if os.path.exists(logp) else ""
    return rc, log, err, secs

PRESS_R2 = "10 r2\n12 -\n40 r2\n42 -\n"
rc, log, err, _ = run("default", PRESS_R2, env=None)
check("default: exit 0", rc == 0)
check("default: R2 turns it on, then off (one line each)",
      log.count("[ff] on") == 1 and log.count("[ff] off") == 1)

rc, log, err, _ = run("none", "10 r2\n12 -\n20 l2\n22 -\n30 l3\n32 -\n40 r3\n42 -\n", env="none")
check("none: exit 0", rc == 0)
check("none: no button turns it on or off", "[ff] " not in log)

for env in ("", "x"):
    rc, log, err, _ = run("unset-" + (env or "empty"), PRESS_R2, env=env)
    check("env %r: falls back to R2" % env, rc == 0 and log.count("[ff] on") == 1 and log.count("[ff] off") == 1)

rc, log, err, _ = run("l3", "10 r2\n12 -\n20 l3\n22 -\n", env="l3")
check("env l3: L3 turns it on, R2 does nothing", rc == 0 and log.count("[ff] on") == 1 and log.count("[ff] off") == 0)

party = ["CMD op=set key=ff.button value=7", "CMD op=set key=ff.button value=3"]
rc, log, err, _ = run("live", "30 r2\n32 -\n60 l3\n62 -\n", env=None, party=party, )
check("live: exit 0", rc == 0)
check("live: CMD value=7 is out of range (ignored), value=3 sets L3", log.count("[ff] button ") == 1 and "[ff] button l3" in log)
check("live: after the change, L3 turns it on and R2 does nothing", log.count("[ff] on") == 1 and log.count("[ff] off") == 0)
check("live: the core does not save the button", not os.path.exists(os.path.join(T, "live.conf")) or
      "ff" not in open(os.path.join(T, "live.conf")).read())

rc, log, err, _ = run("room-host", "10 r2\n12 -\n20 l3\n22 -\n", env=None,
                      extra=["--room", "host", "--room-port", str(21000 + os.getpid() % 10000)])
check("room host: exit 0", rc == 0)
check("room host: no button turns it on", "[ff] on" not in log)

rc, log, err, _ = run("room-ctl", "10 r2\n12 -\n", env=None, extra=["--set", "room.ctl=" + os.path.join(T, "nope.ctl")])
check("room socket given (no socket): exit 0", rc == 0)
check("room socket given: R2 does not turn it on", "[room] no room socket" in log and "[ff] on" not in log)

rc, log, err, _ = run("pad", "10 l2\n12 -\n14 r2\n16 -\n18 l3\n20 -\n22 r3\n24 -\n26 a\n28 -\n", env=None)
check("pad: exit 0", rc == 0)
check("pad: the core never sees L2, R2, L3 or R3", "fake: ext=" not in log)
check("pad: the core does see A (the control)", "fake: a=1" in log)

rc, log, err, secs = run("double", "0 r2\n1 -\n", env=None, frames=600, extra=["--stats"])
frames = [int(x) for x in __import__("re").findall(r"\[stats\] 1 s: (\d+) frames", log)]
check("double: exit 0, 600 core frames run (fake: %s)" % (err.strip().split("frames=")[-1] if "frames=" in err else "?"),
      rc == 0 and "frames=600" in err)
check("double: 600 frames with fast-forward take 5 s (%.2f s)" % secs, rc == 0 and 4.7 <= secs <= 5.5)
check("double: the stats show about 120 frames a second (%s)" % frames,
      len(frames) >= 3 and all(100 <= n <= 140 for n in frames))

print("ff: all passed" if not fails else "ff: %d FAILED" % len(fails))
sys.exit(1 if fails else 0)
PY
