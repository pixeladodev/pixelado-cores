#!/usr/bin/env python3
"""The game's picture is pixel-for-pixel what it was: fit, integer and stretch on 640x480, 720x480 and 1024x768,
without overlays, with the HUD, with a toast and with both. The golden sha256 are the PPMs of the renderer before the
presenter thread and the cached render (retro/README.md).
    python3 tests/pixels.py build/pixelado-core-fake
"""
import hashlib
import os
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

BIN = sys.argv[1]
FAILS = []

# sha256 of the PPM dumped at frame 20 (paced) / frame 10 (unpaced), from the old renderer
GOLDEN = {
    "640x480/fit/none": "60f4a1fd7d144f97985951bfebcef8eb5788015f8f151b050966c857a923cf16",
    "640x480/fit/hud": "0c0bd18633b3a174ae1e8b12c9de5932f7a1df74247727e4066708bacf93df5a",
    "640x480/fit/toast": "ee6cf23b2d7afa422fadfdc768c0952917cb5e1cc9428f98054bb5cab96672c1",
    "640x480/fit/both": "0942e1e97c7fb6d778f64124299a1ad0251306564826a856aa30ff5b7c05478e",
    "640x480/integer/none": "9f49d111c256f7389c3738dc326b9a690b4bf9aafb0e56d7127af083cfa84a53",
    "640x480/integer/hud": "0b5b8e82f5da8cb5ec292bb0a9e38713de27b3be3ff5c614dc17493e56169810",
    "640x480/integer/toast": "0a9a4c63f414120f87af1ef3194db0f4fcdf243b645f1bc74f3936f13a0ff6e6",
    "640x480/integer/both": "a300a0bca2bd05629e70094bc6b0200c3c478cc703ff67523cb6def39692dcfc",
    "640x480/stretch/none": "b74234c7619a220dd59935468f6928013c6c1176e42977865d638d6b1decb1f0",
    "640x480/stretch/hud": "bcc682b50e15a600a5a6cf0059fc5c9115c4a8cf4dbfca6e7068463b8176ece7",
    "640x480/stretch/toast": "6fa554d4787726539ab1de47c5d5d92d375f9ebc468944251beb11daf2be47d1",
    "640x480/stretch/both": "c3be42fdb4622c8e08dd04f84cc6be176559ffede5589d2c3c47f4c2ce0c117f",
    "720x480/fit/none": "6c88f7f7d86255cb2c2a7bffe5153ef67fc42351aebb487c90633d4964848449",
    "720x480/fit/hud": "f33070cb834f1fc66967532390a6a94bbb7889b8e831ecf620d460aed2a6c901",
    "720x480/fit/toast": "cbaa84cffdbea3378335990b9a68f99fa3bff767722c6733a689f3883f2ac18c",
    "720x480/fit/both": "a17f1d08d172aaa57ab95ac468badc66d0cd7218ef255743cd9e16c6ba0e1b19",
    "720x480/integer/none": "6c88f7f7d86255cb2c2a7bffe5153ef67fc42351aebb487c90633d4964848449",
    "720x480/integer/hud": "f33070cb834f1fc66967532390a6a94bbb7889b8e831ecf620d460aed2a6c901",
    "720x480/integer/toast": "cbaa84cffdbea3378335990b9a68f99fa3bff767722c6733a689f3883f2ac18c",
    "720x480/integer/both": "a17f1d08d172aaa57ab95ac468badc66d0cd7218ef255743cd9e16c6ba0e1b19",
    "720x480/stretch/none": "6c88f7f7d86255cb2c2a7bffe5153ef67fc42351aebb487c90633d4964848449",
    "720x480/stretch/hud": "f33070cb834f1fc66967532390a6a94bbb7889b8e831ecf620d460aed2a6c901",
    "720x480/stretch/toast": "cbaa84cffdbea3378335990b9a68f99fa3bff767722c6733a689f3883f2ac18c",
    "720x480/stretch/both": "a17f1d08d172aaa57ab95ac468badc66d0cd7218ef255743cd9e16c6ba0e1b19",
    "1024x768/fit/none": "217727f2e9cc06b8425852736f97d872067b75fe6cc55474d996d3594f95401b",
    "1024x768/fit/hud": "5feb0b9d4de62c09dd1c002bd7c58482294a97ac5221c6faf784224876fb3819",
    "1024x768/fit/toast": "a54573ea1777c869fcce625acbbef5b95f7e4ca6914fdc581308fc0ecb6bc7d3",
    "1024x768/fit/both": "2760fa932b9c28a37541791c297a690ec28363e95814c2c453c7baf8ba3d4f23",
    "1024x768/integer/none": "1b89b09c3f7fc57a1d73775ab278f7affbd838d654154e32ef4cebfd2086315f",
    "1024x768/integer/hud": "275dfc0575abf78ede693c387e5bad2379760c04f9a730c4001a16435b9d7ef4",
    "1024x768/integer/toast": "6897f19e356fd328eb0ab6db5ea6125ec48e57b1c3767712d193af7509bfc551",
    "1024x768/integer/both": "80bb131618612fa1546c55c8e88f73c1cc04c1b3d158f9077bcda22dafa6475f",
    "1024x768/stretch/none": "229ae1b6dc7d27a68b662fac46a3d6166b214ce30cc992c5c1947cb5c77b54c6",
    "1024x768/stretch/hud": "9a925576595d9261c26f8f04654bf8d5a34880f93915567ecfbd364fb9e728b8",
    "1024x768/stretch/toast": "e7b775e7d6465453ee6cc9d9df7528895d70eeb325394c7c54e2172d04dfdd2a",
    "1024x768/stretch/both": "d05e9a481eca1b696b6ced2338c4590bcb5700a5cd78080004eaad3a8f2a08e3",
}


def check(name, ok, detail=""):
    print(("ok   " if ok else "FAIL ") + name + ((" (" + detail + ")") if detail and not ok else ""))
    if not ok:
        FAILS.append(name)


AR24 = 0x34325241


def toast_image():
    """a 64x40 PXT1 image: opaque, transparent and 50% premultiplied pixels"""
    w, h = 64, 40
    body = bytearray()
    for y in range(h):
        for x in range(w):
            if x < 16:
                p = 0xFFFF0000
            elif x < 32:
                p = 0x00000000
            else:
                p = (128 << 24) | (0 << 16) | (128 << 8) | 0
            body += struct.pack("<I", p)
    return b"PXT1" + struct.pack("<7I", 32, 1, w, h, w * 4, AR24, 0) + bytes(body)


def run_pixels(name, w, h, scale, hud, toast, t):
    ppm = os.path.join(t, name + ".ppm")
    log = os.path.join(t, name + ".log")
    env = dict(os.environ, PIXELADO_CORE_CONFIG=os.path.join(t, "conf-" + name))
    args = [BIN, "--video", "null", "--null-size", "%dx%d" % (w, h), "--audio", "null", "--input", "none",
            "--scale", scale, "--frames", "24" if toast else "10", "--dump-frame",
            ("20" if toast else "8") + ":" + ppm]
    if hud:
        args.append("--hud")
    if not toast:
        args.append("--unpaced")
    args += ["--log", log, os.path.join(t, "game.bin")]
    fd = None
    sock = None
    if toast:
        a, b = socket.socketpair(socket.AF_UNIX, socket.SOCK_STREAM)
        fd = b.fileno()
        sock = a
        args += ["--party-fd", str(fd)]
    p = subprocess.Popen(args, env=env, pass_fds=[fd] if fd is not None else [],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if toast:
        b.close()

        def talk():
            try:
                buf = b""
                end = time.time() + 5
                while b"\n" not in buf and time.time() < end:
                    sock.settimeout(0.2)
                    try:
                        d = sock.recv(4096)
                    except socket.timeout:
                        continue
                    if not d:
                        return
                    buf += d
                if b"HELLO" not in buf:
                    return
                f = tempfile.TemporaryFile()
                f.write(toast_image())
                f.flush()
                f.seek(0)
                line = b"TOAST_IMG seq=1 w=64 h=40 ttl_ms=60000\n"
                socket.send_fds(sock, [line], [f.fileno()])
                f.close()
            except Exception as e:  # noqa
                print("party error %r" % (e,), file=sys.stderr)

        th = threading.Thread(target=talk, daemon=True)
        th.start()
    rc = p.wait(timeout=30)
    if toast:
        sock.close()
    data = open(ppm, "rb").read() if os.path.exists(ppm) else b""
    return rc, hashlib.sha256(data).hexdigest()


def main():
    with tempfile.TemporaryDirectory() as t:
        open(os.path.join(t, "game.bin"), "w").close()
        generate = os.environ.get("PIXELS_GENERATE") == "1"
        for res in ("640x480", "720x480", "1024x768"):
            w, h = map(int, res.split("x"))
            for scale in ("fit", "integer", "stretch"):
                for overlay, hud, toast in (("none", False, False), ("hud", True, False),
                                            ("toast", False, True), ("both", True, True)):
                    key = "%s/%s/%s" % (res, scale, overlay)
                    rc, sha = run_pixels(key.replace("/", "-"), w, h, scale, hud, toast, t)
                    if generate:
                        print('    "%s": "%s",' % (key, sha))
                        continue
                    want = GOLDEN.get(key)
                    check("%s: exit 0, same pixels as before" % key, rc == 0 and sha == want,
                          "got %s want %s" % (sha[:16], (want or "?")[:16]))
    if FAILS:
        print("pixels: %d FAILED" % len(FAILS))
        return 1
    if os.environ.get("PIXELS_GENERATE") != "1":
        print("pixels: all passed")
    return 0


sys.exit(main())
