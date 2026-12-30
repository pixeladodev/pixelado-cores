#!/usr/bin/env python3
"""Mario Kart: Super Circuit cable bench: two core processes with a real ROM over TCP through
proxy.py and scripted input (mksc-input.txt reaches a two-player race: title -> Multi-Pak Link
-> Mario GP, then A held with steering pulses). The most important check is the per-second
[stats] lines in host.log during the race (the last frames): frames/s and samples/s.

Env: BIN, ROM (the game ROM, not in this repository), OUT, FRAMES (host frames; guest gets
FRAMES*2+3600 unless GFRAMES set), SCRIPT_H / SCRIPT_C (input script paths inside the
container, empty = none), DUMP_H / DUMP_C ("frame:path" extra args), DELAY (one-way ms),
SPIKE_MS, SPIKE_EVERY (proxy arguments).
Prints one CSV line: tag,delay,spike,host_wall_s,fps(host frames/wall),cpu_s,guest_rc,host_rc
and leaves host.log/guest.log and core logs under OUT/<tag>/.
"""
import os, re, resource, subprocess, sys, time

BIN = os.environ["BIN"]
ROM = os.environ["ROM"]
OUT = os.environ.get("OUT") or "/tmp/mksc-out"
FRAMES = int(os.environ.get("FRAMES") or "3600")
GFRAMES = int(os.environ.get("GFRAMES") or str(FRAMES * 2 + 3600))
HERE = os.path.dirname(os.path.abspath(__file__))
PORT0 = 18670


def launch(tag, name, args, env_extra):
    work = os.path.join(OUT, tag)
    os.makedirs(work, exist_ok=True)
    f = open(os.path.join(work, name + ".log"), "wb")
    env = dict(os.environ)
    env.update(env_extra)
    p = subprocess.Popen(args, stdout=f, stderr=subprocess.STDOUT, env=env)
    return p, f


def run_one(tag, delay_ms, spike_ms=0.0, spike_every=0):
    work = os.path.join(OUT, tag)
    os.makedirs(work, exist_ok=True)
    port = PORT0 + (abs(hash(tag)) % 500)
    host_port = port + 1000
    proxy = subprocess.Popen([sys.executable, os.path.join(HERE, "proxy.py"), str(port), str(host_port),
                              str(delay_ms), str(spike_ms), str(spike_every), "0"],
                             stdout=open(os.path.join(work, "proxy.log"), "wb"), stderr=subprocess.STDOUT)
    time.sleep(0.3)
    logs = []
    envc = {}
    cin = os.environ.get("SCRIPT_C") or "none"
    if cin != "none":
        cin = "script:" + cin
    cargs = [BIN, "--room", "join", "--room-addr", "127.0.0.1", "--room-port", str(port),
             "--player", "1", "--nickname", "C1", "--video", "null", "--audio", "null",
             "--input", cin, "--option", "gpsp_serial=cable",
             "--frames", str(GFRAMES), "--stats",
             "--save-dir", os.path.join(work, "g"), "--log", os.path.join(work, "g", "core.log")]
    if os.environ.get("DUMP_C"):
        cargs += ["--dump-frame", os.environ["DUMP_C"]]
    if os.environ.get("DUMP2_C"):
        cargs += ["--dump-second-frame", os.environ["DUMP2_C"]]
    cargs.append(ROM)
    gp, f = launch(tag, "guest", cargs, envc)
    logs.append(f)
    time.sleep(0.5)
    envh = {}
    hin = os.environ.get("SCRIPT_H") or "none"
    if hin != "none":
        hin = "script:" + hin
    hargs = [BIN, "--room", "host", "--room-players", "2", "--room-port", str(host_port),
             "--nickname", "H", "--video", "null", "--audio", "null",
             "--input", hin, "--option", "gpsp_serial=cable",
             "--frames", str(FRAMES), "--stats",
             "--save-dir", os.path.join(work, "h"), "--log", os.path.join(work, "h", "core.log")]
    if os.environ.get("DUMP_H"):
        hargs += ["--dump-frame", os.environ["DUMP_H"]]
    if os.environ.get("DUMP2_H"):
        hargs += ["--dump-second-frame", os.environ["DUMP2_H"]]
    hargs.append(ROM)
    ru0 = resource.getrusage(resource.RUSAGE_CHILDREN)
    t0 = time.time()
    hp, f = launch(tag, "host", hargs, envh)
    logs.append(f)
    hp.wait(timeout=600)
    host_wall = time.time() - t0
    try:
        gp.wait(timeout=20)
        guest_done = gp.returncode
    except subprocess.TimeoutExpired:
        gp.kill()
        gp.wait()
        guest_done = "killed"
    proxy.kill()
    proxy.wait()
    for f in logs:
        f.close()
    ru1 = resource.getrusage(resource.RUSAGE_CHILDREN)
    cpu_s = (ru1.ru_utime + ru1.ru_stime) - (ru0.ru_utime + ru0.ru_stime)
    print(f"{tag},{delay_ms},{spike_ms},{host_wall:.2f},{FRAMES / host_wall:.2f},{cpu_s:.2f},"
          f"guest_rc={guest_done},host_rc={hp.returncode}", flush=True)


def main():
    os.makedirs(OUT, exist_ok=True)
    delay = float(os.environ.get("DELAY") or "0")
    spike = float(os.environ.get("SPIKE_MS") or "0")
    every = int(os.environ.get("SPIKE_EVERY") or "0")
    tag = os.environ.get("TAG") or f"d{delay:g}" + (f"-s{spike:g}e{every}" if spike else "")
    run_one(tag, delay, spike, every)


if __name__ == "__main__":
    main()
