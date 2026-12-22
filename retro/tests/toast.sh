#!/bin/sh
# Party's TOAST/TOAST_CLEAR on the null display (the fake core at 640x480): the plate lands bottom-left over the
# game's picture, and TOAST_CLEAR takes it away again (ttl_ms long enough that only the clear can). The HUD's corner
# (top-right) stays free.
#   tests/toast.sh build/pixelado-core-fake
set -eu
BIN=${1:?the frontend built with the fake core}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
: > "$T/game.bin"
export PIXELADO_CORE_CONFIG="$T/conf"
python3 - "$BIN" "$T" <<'PY'
import os, socket, subprocess, sys, threading, time
BIN, T = sys.argv[1], sys.argv[2]
fails = []
def check(name, ok):
    print(("ok   " if ok else "FAIL ") + name)
    if not ok: fails.append(name)

def run(name, script):
    a, b = socket.socketpair(socket.AF_UNIX, socket.SOCK_STREAM)
    fd = b.fileno()
    ppm = os.path.join(T, name + ".ppm")
    p = subprocess.Popen([BIN, "--video", "null", "--null-size", "640x480", "--audio", "null", "--input", "none",
                          "--party-fd", str(fd), "--frames", "110", "--dump-frame", "90:" + ppm,
                          "--log", os.path.join(T, name + ".log"), os.path.join(T, "game.bin")],
                         pass_fds=[fd], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    b.close()
    def talk():
        buf = b""
        try:
            end = time.time() + 10
            while b"\n" not in buf and time.time() < end:
                a.settimeout(0.2)
                try: d = a.recv(4096)
                except socket.timeout: continue
                if not d: return
                buf += d
            if b"HELLO" not in buf: return
            script(a)
        except Exception as e:
            print("party error", repr(e))
    th = threading.Thread(target=talk, daemon=True)
    th.start()
    rc = p.wait(timeout=20)
    th.join(2)
    a.close()
    return rc, ppm, p.stderr.read().decode()

def send(sock, line):
    sock.sendall((line + "\n").encode())

def toast_shown(a):
    send(a, "TOAST seq=1 text=Ana%20se%20uni%C3%B3%20a%20la%20sala tone=info ttl_ms=60000")

def toast_cleared(a):
    toast_shown(a)
    time.sleep(0.25)
    send(a, "TOAST_CLEAR")

def pixel(ppm, x, y):
    d = open(ppm, "rb").read()
    parts = d.split(b"\n", 3)
    w, h = map(int, parts[1].split())
    o = (y * w + x) * 3
    return tuple(parts[3][o:o + 3])

rc, ppm, err = run("shown", toast_shown)
check("shown: exit 0", rc == 0)
if rc == 0:
    # the info plate's frame on the bottom row 10 px in from the left (past the rounded corner): accent.light
    check("shown: the toast plate is at the bottom-left", pixel(ppm, 16, 473) == (0x9C, 0xBE, 0xFF))
    check("shown: the plate is night.950 inside the frame", pixel(ppm, 16, 472) == (0x07, 0x0B, 0x17))
    check("shown: the HUD corner stays free", pixel(ppm, 632, 8) != (0x9C, 0xBE, 0xFF))

rc, ppm, err = run("cleared", toast_cleared)
check("cleared: exit 0", rc == 0)
if rc == 0:
    check("cleared: TOAST_CLEAR took the plate away", pixel(ppm, 16, 473) != (0x9C, 0xBE, 0xFF))

print("toast: all passed" if not fails else "toast: %d FAILED" % len(fails))
sys.exit(1 if fails else 0)
PY
