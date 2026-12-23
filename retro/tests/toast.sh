#!/bin/sh
# Party's TOAST_IMG / TOAST_CLEAR on the null display (the fake core at 640x480): an image sent in an fd lands
# bottom-left over the game's picture (6 px in, 6 px up); TOAST_CLEAR takes it away; a bad image is dropped and the
# game goes on. The HUD's corner (top-right) stays free.
#   tests/toast.sh build/pixelado-core-fake
set -eu
BIN=${1:?the frontend built with the fake core}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
: > "$T/game.bin"
export PIXELADO_CORE_CONFIG="$T/conf"
python3 - "$BIN" "$T" <<'PY'
import os, socket, struct, subprocess, sys, tempfile, threading, time
BIN, T = sys.argv[1], sys.argv[2]
AR24 = 0x34325241
GREEN = (0x00, 0xFF, 0x00)
fails = []
def check(name, ok):
    print(("ok   " if ok else "FAIL ") + name)
    if not ok: fails.append(name)

def run(name, script):
    a, b = socket.socketpair(socket.AF_UNIX, socket.SOCK_STREAM)
    fd = b.fileno()
    ppm = os.path.join(T, name + ".ppm")
    logp = os.path.join(T, name + ".log")
    p = subprocess.Popen([BIN, "--video", "null", "--null-size", "640x480", "--audio", "null", "--input", "none",
                          "--party-fd", str(fd), "--frames", "110", "--dump-frame", "90:" + ppm,
                          "--log", logp, os.path.join(T, "game.bin")],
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
            script(a, buf)
        except Exception as e:
            print("party error", repr(e))
    th = threading.Thread(target=talk, daemon=True)
    th.start()
    rc = p.wait(timeout=20)
    th.join(2)
    a.close()
    log = open(logp, "rb").read().decode(errors="replace") if os.path.exists(logp) else ""
    return rc, ppm, log

def send(sock, line):
    sock.sendall((line + "\n").encode())

def send_img(sock, seq, w, h, ttl, hdr_seq=None):
    """a TOAST_IMG: an unlinked file with the header and w*h opaque green pixels, its fd on the line"""
    f = tempfile.TemporaryFile()
    px = struct.pack("<I", 0xFF00FF00) * (w * h)
    f.write(b"PXT1" + struct.pack("<7I", 32, seq if hdr_seq is None else hdr_seq, w, h, w * 4, AR24, 0) + px)
    f.flush()
    f.seek(0)
    line = ("TOAST_IMG seq=%d w=%d h=%d ttl_ms=%d\n" % (seq, w, h, ttl)).encode()
    socket.send_fds(sock, [line], [f.fileno()])
    f.close()

def pixel(ppm, x, y):
    d = open(ppm, "rb").read()
    parts = d.split(b"\n", 3)
    w, h = map(int, parts[1].split())
    o = (y * w + x) * 3
    return tuple(parts[3][o:o + 3])

def shown(a, buf):
    send_img(a, 1, 40, 12, 60000)

def cleared(a, buf):
    send_img(a, 1, 40, 12, 60000)
    time.sleep(0.3)
    send(a, "TOAST_CLEAR")

def rejected(a, buf):
    send_img(a, 2, 40, 12, 60000, hdr_seq=9)   # the header's seq is not the line's: dropped
    time.sleep(0.3)

rc, ppm, log = run("shown", shown)
check("shown: exit 0", rc == 0)
if rc == 0:
    check("shown: the toast lands bottom-left, 6 px in and 6 px up", pixel(ppm, 16, 470) == GREEN)
    check("shown: the toast's top edge is 12 px above the bottom margin", pixel(ppm, 16, 461) != GREEN)
    check("shown: nothing below the bottom margin", pixel(ppm, 16, 474) != GREEN)
    check("shown: the HUD corner stays free", pixel(ppm, 632, 8) != GREEN)

rc, ppm, log = run("cleared", cleared)
check("cleared: exit 0", rc == 0)
if rc == 0:
    check("cleared: TOAST_CLEAR took the toast away", pixel(ppm, 16, 470) != GREEN)

def expired(a, buf):
    send_img(a, 1, 40, 12, 700)

rc, ppm, log = run("expired", expired)
check("expired: exit 0", rc == 0)
if rc == 0:
    check("expired: nothing of the toast is left on the border under the game", pixel(ppm, 16, 470) == (0, 0, 0))
    check("expired: the frame times with and without it are logged once", log.count("[toast] with: frames=") == 1)

rc, ppm, log = run("rejected", rejected)
check("rejected: exit 0 (the game goes on)", rc == 0)
if rc == 0:
    check("rejected: no toast drawn", pixel(ppm, 16, 470) != GREEN)
    check("rejected: one log line says why", "[toast] dropped: seq does not match the line" in log)

print("toast: all passed" if not fails else "toast: %d FAILED" % len(fails))
sys.exit(1 if fails else 0)
PY
