#!/bin/sh
# Party's second panel (PA-GAME-031) on the null display (the fake core, two panels at 640x480): HELLO carries
# panel-image and PANEL follows it; a PANEL_IMG lands on the second panel (--dump-second-frame) and PANEL_CLEAR
# or a closed channel brings the core's own card back; a wrong size is dropped and the picture stays; with one
# panel there is no cap and no PANEL line; a room host says LINKST once; and 5 pictures a second add no late
# frames (--stats).
#   tests/panel.sh build/pixelado-core-fake
set -eu
BIN=${1:?the frontend built with the fake core}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
: > "$T/game.bin"
export PIXELADO_CORE_CONFIG="$T/conf"
python3 - "$BIN" "$T" <<'PY'
import os, re, socket, struct, subprocess, sys, tempfile, threading, time
BIN, T = sys.argv[1], sys.argv[2]
XR24 = 0x34325258
GREEN = (0x00, 0xFF, 0x00)
RED = (0xFF, 0x00, 0x00)
W, H = 640, 480
fails = []
def check(name, ok):
    print(("ok   " if ok else "FAIL ") + name)
    if not ok: fails.append(name)

_fill = {}
def fill(w, h, col):
    key = (w, h, col)
    if key not in _fill:
        _fill[key] = struct.pack("<I", col) * (w * h)
    return _fill[key]

def send_img(sock, seq, w, h, col):
    """a PANEL_IMG: an unlinked file with the header and w*h XRGB8888 pixels, its fd on the line"""
    f = tempfile.TemporaryFile()
    f.write(b"PXP1" + struct.pack("<7I", 32, seq, w, h, w * 4, XR24, 0) + fill(w, h, col))
    f.flush()
    f.seek(0)
    line = ("PANEL_IMG seq=%d w=%d h=%d\n" % (seq, w, h)).encode()
    socket.send_fds(sock, [line], [f.fileno()])
    f.close()

def send(sock, line):
    sock.sendall((line + "\n").encode())

def wait_line(seen, prefix, timeout=5.0):
    end = time.time() + timeout
    while time.time() < end:
        for l in seen:
            if l.startswith(prefix):
                return l
        time.sleep(0.02)
    return None

def run(name, script, frames=120, dump_at=90, extra=(), inp="none"):
    a, b = socket.socketpair(socket.AF_UNIX, socket.SOCK_STREAM)
    fd = b.fileno()
    ppm = os.path.join(T, name + ".ppm")
    logp = os.path.join(T, name + ".log")
    p = subprocess.Popen([BIN, "--video", "null", "--null-size", "640x480", "--audio", "null", "--input", inp,
                          "--party-fd", str(fd), "--frames", str(frames),
                          "--dump-second-frame", "%d:%s" % (dump_at, ppm),
                          "--log", logp] + list(extra) + [os.path.join(T, "game.bin")],
                         pass_fds=[fd], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    b.close()
    seen = []
    def talk():
        buf = b""
        a.settimeout(0.2)
        while True:
            try:
                d = a.recv(4096)
            except socket.timeout:
                continue
            except OSError:
                return
            if d == b"":
                return
            buf += d
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                seen.append(line.decode(errors="replace"))
    def act():
        # the script runs on its own thread, after the HELLO: the reader above never stops collecting lines
        end = time.time() + 10
        while not any(l.startswith("HELLO") for l in seen) and time.time() < end:
            time.sleep(0.02)
        try:
            script(a, seen)
        except Exception as e:
            print("party error", repr(e))
    th = threading.Thread(target=talk, daemon=True)
    th.start()
    st = threading.Thread(target=act, daemon=True)
    st.start()
    rc = p.wait(timeout=30)
    th.join(2)
    st.join(2)
    try: a.close()
    except OSError: pass
    log = open(logp, "rb").read().decode(errors="replace") if os.path.exists(logp) else ""
    return rc, ppm, log, seen

def pixel(ppm, x, y):
    d = open(ppm, "rb").read()
    parts = d.split(b"\n", 3)
    w, h = map(int, parts[1].split())
    o = (y * w + x) * 3
    return tuple(parts[3][o:o + 3])

caps = {}
def shown(a, seen):
    wait_line(seen, "PANEL ")
    send_img(a, 1, W, H, 0xFF00FF00)
    time.sleep(0.3)

rc, ppm, log, seen = run("shown", shown)
hello = next((l for l in seen if l.startswith("HELLO")), "")
caps["shown"] = "panel-image" in hello
check("shown: exit 0", rc == 0)
check("shown: HELLO carries panel-image", caps["shown"])
check("shown: PANEL w=640 h=480 follows HELLO", "PANEL w=640 h=480" in seen)
if rc == 0:
    check("shown: the picture is on the second panel", pixel(ppm, 320, 240) == GREEN)
    check("shown: the picture fills the panel", pixel(ppm, 5, 5) == GREEN and pixel(ppm, 635, 475) == GREEN)

# before Party's first picture the panel is plain (no text of our own card), and an older Party that never sends one gets
# the card after 3 s
BG = (0x0B, 0x15, 0x30)
def plain_of(ppm):
    return all(pixel(ppm, x, y) == BG for x in range(0, 640, 5) for y in range(0, 480, 5))
rc, ppm, log, seen = run("waiting", lambda a, seen: time.sleep(1.0), frames=60, dump_at=40)
check("waiting: exit 0", rc == 0)
if rc == 0: check("waiting: a plain panel until Party's picture", plain_of(ppm))
rc, ppm, log, seen = run("older", lambda a, seen: time.sleep(4.5), frames=260, dump_at=240)
check("older: exit 0", rc == 0)
if rc == 0: check("older: no picture in 3 s: our card", not plain_of(ppm))

def cleared(a, seen):
    send_img(a, 1, W, H, 0xFF00FF00)
    time.sleep(0.4)
    send(a, "PANEL_CLEAR")

rc, ppm, log, seen = run("cleared", cleared)
check("cleared: exit 0", rc == 0)
if rc == 0:
    check("cleared: PANEL_CLEAR brought the card back", pixel(ppm, 320, 240) != GREEN)

def closed(a, seen):
    send_img(a, 1, W, H, 0xFF00FF00)
    time.sleep(0.4)
    a.close()   # Party has gone: the card shows again

rc, ppm, log, seen = run("closed", closed)
check("closed: exit 0", rc == 0)
if rc == 0:
    check("closed: a closed channel brought the card back", pixel(ppm, 320, 240) != GREEN)

def wrongsize(a, seen):
    send_img(a, 1, W, H, 0xFF00FF00)
    time.sleep(0.3)
    send_img(a, 2, 320, H, 0xFFFF0000)   # the line and header agree; the panel does not: dropped
    time.sleep(0.3)

rc, ppm, log, seen = run("wrongsize", wrongsize)
check("wrongsize: exit 0 (the game goes on)", rc == 0)
if rc == 0:
    check("wrongsize: the previous picture stays", pixel(ppm, 320, 240) == GREEN and pixel(ppm, 100, 240) == GREEN)
    check("wrongsize: one log line says why", "[panel] dropped: width does not match the panel" in log)

def nothing(a, seen):
    time.sleep(0.5)

rc, ppm, log, seen = run("nopanel", nothing, frames=60, dump_at=40, extra=("--null-panels", "1"))
hello = next((l for l in seen if l.startswith("HELLO")), "")
check("nopanel: exit 0", rc == 0)
check("nopanel: no panel-image cap with one panel", "panel-image" not in hello)
check("nopanel: no PANEL line with one panel", not any(l.startswith("PANEL") for l in seen))

def linkst(a, seen):
    wait_line(seen, "LINKST ")

rc, ppm, log, seen = run("linkst", linkst, frames=150, dump_at=100,
                         extra=("--room", "host", "--room-port", "7191"))
linksts = [l for l in seen if l.startswith("LINKST ")]
check("linkst: exit 0", rc == 0)
check("linkst: the room host says LINKST waiting, once per change (%s / all: %s)" % (linksts, seen),
      "LINKST state=waiting players=1" in linksts and linksts[-1].startswith("LINKST state=waiting") and
      all(linksts[i] != linksts[i - 1] for i in range(1, len(linksts))))

def five(a, seen):
    t0 = time.time()
    for seq in range(1, 21):
        send_img(a, seq, W, H, 0xFF00FF00)
        t = t0 + seq * 0.2
        d = t - time.time()
        if d > 0:
            time.sleep(d)

rc, ppm, log, seen = run("stats", five, frames=300, dump_at=290, extra=("--stats",))
stats = re.findall(r"\[stats\] 1 s: (\d+) frames, (\d+) late", log)
late = sum(int(n) for _, n in stats)
check("stats: exit 0", rc == 0)
check("stats: lines were logged", len(stats) >= 2)
check("stats: 5 pictures a second add no late frames (%s)" % (stats,), late == 0)
loopmax = [float(x) for x in re.findall(r"loop [0-9.]+/([0-9.]+) ms", log)]
print("stats: worst loop %.2f ms over %d s-lines (5 pictures/s)" % (max(loopmax) if loopmax else -1, len(loopmax)))

def ownpause(a, seen):
    wait_line(seen, "PANEL ")
    send_img(a, 1, W, H, 0xFF00FF00)
    time.sleep(0.4)
    # Party never takes the screen: the core falls back to its own pause (the script's menu at frame 60),
    # shows its card there, and after it the same picture must come back (show 0->1, changes unchanged)

open(os.path.join(T, "ownpause.script"), "w").write("60 menu\n")
rc, ppm, log, seen = run("ownpause", ownpause, frames=220, dump_at=200,
                         extra=("--test-pause-ms", "800"), inp="script:" + os.path.join(T, "ownpause.script"))
check("ownpause: exit 0", rc == 0)
if rc == 0:
    check("ownpause: the same picture is back after the core's own pause", pixel(ppm, 320, 240) == GREEN)

print("panel: all passed" if not fails else "panel: %d FAILED" % len(fails))
sys.exit(1 if fails else 0)
PY
