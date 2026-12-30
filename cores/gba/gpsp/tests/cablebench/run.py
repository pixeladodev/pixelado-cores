#!/usr/bin/env python3
"""Cable bench runner: N pixelado-core-gpsp processes (one GBA each) over TCP through the delay proxy.

Env: BIN (the core), ROM (the bench ROM), FSROM (the Four Swords-like ROM), OUT (results dir), FRAMES (default 900).
Matrix: multiplayer at 2/3/4 players x 0,1,2,4,8 ms one-way; normal 8/32-bit at 2 players x the same
latencies; multiplayer 2 players with a 100 ms spike every 20 chunks. With FS=1: the Four Swords-like ROM only,
players/delays/jitter/spike from FS_PLAYERS/FS_DELAYS/FS_JITTER/FS_SPIKE/FS_SPIKE_EVERY (FS_FRAMES, default 1200).
Each run: guests first (they retry for 15 s), proxy, then the host. Prints one CSV line per run:
players,mode,delay_ms,spike_ms,fps,cpu_ms_per_frame,words,result,wall_s
fps = FRAMES / wall; cpu_ms_per_frame = (children user+sys over the run) / FRAMES, all processes.
words has per console n= (complete packets), wrong= (bad checksums), to= (missing/incomplete), r= (done),
h= (RAM hash) and fps= (mean of the frontend's one-second [stats] lines).
"""
import os, re, resource, subprocess, sys, time

BIN = os.environ["BIN"]
ROM = os.environ.get("ROM") or ""
OUT = os.environ.get("OUT") or "/tmp/cablebench"
FRAMES = int(os.environ.get("FRAMES") or "900")
EXACT = os.environ.get("FS_EXACT") == "1"
HERE = os.path.dirname(os.path.abspath(__file__))
PORT0 = 17670

def preset(path, role, players, mode):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    b = bytearray(256)
    b[0] = ord(role)
    b[3] = ord(str(players))
    b[4] = ord(mode)
    if EXACT:
        b[5] = ord("D")
    open(path, "wb").write(b)

def log_fps(path):
    try:
        s = open(path, "r", errors="ignore").read()
    except OSError:
        return 0.0
    v = [int(x) for x in re.findall(r"\[stats\] 1 s: (\d+) frames", s)]
    return sum(v) / len(v) if v else 0.0

def run_one(players, mode, delay_ms, spike_ms=0, spike_every=0, rom=None, jitter_ms=0):
    tag = f"p{players}-m{mode}-d{delay_ms}" + (f"-s{spike_ms}" if spike_ms else "") + (f"-j{jitter_ms}" if jitter_ms else "")
    rom = rom or ROM
    savename = os.path.splitext(os.path.basename(rom))[0] + ".srm"   # (the frontend names the save after the ROM)
    work = os.path.join(OUT, tag)
    os.makedirs(work, exist_ok=True)
    port = PORT0 + (hash(tag) % 500)
    host_port = port + 1000
    procs, logs = [], []
    def launch(name, args):
        f = open(os.path.join(work, name + ".log"), "wb")
        logs.append(f)
        p = subprocess.Popen(args, stdout=f, stderr=subprocess.STDOUT)
        procs.append(p)
        return p
    proxy = subprocess.Popen([sys.executable, os.path.join(HERE, "proxy.py"), str(port), str(host_port),
                              str(delay_ms), str(spike_ms), str(spike_every), str(jitter_ms)],
                             stdout=open(os.path.join(work, "proxy.log"), "wb"), stderr=subprocess.STDOUT)
    time.sleep(0.3)
    for i in range(1, players):
        d = os.path.join(work, f"g{i}")
        preset(os.path.join(d, savename), "C", players, mode)
        launch(f"g{i}", [BIN, "--room", "join", "--room-addr", "127.0.0.1", "--room-port", str(port),
                         "--player", str(i), "--nickname", f"C{i}", "--video", "null", "--audio", "null",
                         "--input", "none", "--option", "gpsp_serial=cable",
                         "--frames", str(FRAMES + (60 if mode == "F" else 0)), "--stats",
                         "--save-dir", d, "--log", os.path.join(d, "core.log"), rom])
    time.sleep(0.5)
    d = os.path.join(work, "h")
    preset(os.path.join(d, savename), "H", players, mode)
    ru0 = resource.getrusage(resource.RUSAGE_CHILDREN)
    t0 = time.time()
    t_host = time.time()
    hp = launch("h", [BIN, "--room", "host", "--room-players", str(players), "--room-port", str(host_port),
                 "--nickname", "H", "--video", "null", "--audio", "null", "--input", "none",
                 "--option", "gpsp_serial=cable", "--frames", str(FRAMES), "--stats",
                 "--save-dir", d, "--log", os.path.join(d, "core.log"), rom])
    deadline = t0 + 180
    host_wall = 0.0
    for p in [hp] + [q for q in procs if q is not hp]:
        try:
            p.wait(timeout=max(1, deadline - time.time()))
        except subprocess.TimeoutExpired:
            p.kill()
            p.wait()
        if p is hp:
            host_wall = time.time() - t_host
    wall = time.time() - t0
    proxy.kill()
    proxy.wait()
    for f in logs:
        f.close()
    ru1 = resource.getrusage(resource.RUSAGE_CHILDREN)
    cpu_s = (ru1.ru_utime + ru1.ru_stime) - (ru0.ru_utime + ru0.ru_stime)
    words, res = [], ""
    for name in ["h"] + [f"g{i}" for i in range(1, players)]:
        srm = open(os.path.join(work, name, savename), "rb").read()
        counted = srm[8] | srm[9] << 8
        wrong = srm[10] | srm[11] << 8
        timeouts = srm[12] | srm[13] << 8
        h = srm[16] | srm[17] << 8 | srm[18] << 16 | srm[19] << 24
        fps_c = log_fps(os.path.join(work, name, "core.log"))
        words.append(f"{name}:n={counted},wrong={wrong},to={timeouts},r={chr(srm[1]) if 32 <= srm[1] < 127 else '?'}"
                     f",h={h:08x},fps={fps_c:.1f}")
        if chr(srm[1]) == "K":
            res = "K"
    fps = FRAMES / host_wall if host_wall > 0 else 0
    print(f"{players},{mode},{delay_ms},{spike_ms},{fps:.1f},{cpu_s*1000/FRAMES:.2f},{';'.join(words)},{res},{wall:.1f}", flush=True)
    return words

def fsbench():
    # the Four Swords-like ROM (fs_main.c, mode 'F'): 13 timer-paced transfers per frame, one 0xFEFE packet.
    # The SRAM counts read back as n=complete packets, wrong=bad checksums, to=missing/incomplete packets.
    global FRAMES
    FRAMES = int(os.environ.get("FS_FRAMES") or "1200")
    os.makedirs(OUT, exist_ok=True)
    print("players,mode,delay_ms,spike_ms,fps,cpu_ms_per_frame,words,result,wall_s", flush=True)
    fsrom = os.environ["FSROM"]
    players_l = [int(x) for x in (os.environ.get("FS_PLAYERS") or "2").split(",")]
    delays = [float(x) for x in (os.environ.get("FS_DELAYS") or "0,1.2,3.3").split(",")]
    jitter = float(os.environ.get("FS_JITTER") or "0")
    spike = float(os.environ.get("FS_SPIKE") or "0")
    spike_every = int(os.environ.get("FS_SPIKE_EVERY") or "25")
    for players in players_l:
        for delay in delays:
            run_one(players, "F", delay, rom=fsrom, jitter_ms=jitter, spike_ms=spike, spike_every=spike_every)

def main():
    if os.environ.get("FS"):
        fsbench()
        return
    os.makedirs(OUT, exist_ok=True)
    print("players,mode,delay_ms,spike_ms,fps,cpu_ms_per_frame,words,result,wall_s", flush=True)
    for players in (2, 3, 4):
        for delay in (0, 1, 2, 4, 8):
            run_one(players, "M", delay)
    for mode in ("8", "3"):
        for delay in (0, 1, 2, 4, 8):
            run_one(2, mode, delay)
    run_one(2, "M", 2, spike_ms=100, spike_every=20)
    run_one(2, "M", 8, spike_ms=100, spike_every=20)

if __name__ == "__main__":
    main()
