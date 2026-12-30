#!/usr/bin/env python3
"""Link lifecycle bench: two gpSP cores (one GBA each) through a relay that forwards libretro netpacket messages.
Per mode (cable, rfu, poke, aw1, aw2):
  - solo: the game uses the link; link_in_use goes true after half a second, false again ten seconds after it stops;
  - 100 rounds of random frame counts: plug at a random frame as host and as guest, run linked, unplug, run solo,
    and plug again with the two roles swapped;
  - after everything: no stuck start bit, no lost or awaited interrupt, in_use correct in every phase.
Usage: run.py --mode MODE --harness PATH --rom PATH [--rounds 100] [--out DIR]
"""
import argparse, os, random, select, socket, struct, subprocess, sys, threading, time

MODES = {
    "cable": ("cable", "C"),
    "rfu": ("rfu", "R"),
    "poke": ("mul_poke", "P"),
    "aw1": ("mul_aw1", "1"),
    "aw2": ("mul_aw2", "2"),
}


class Relay:
    """TCP relay: each side opens a connection, says hello with its id (0 host, 1 guest), frames carry to/from."""
    def __init__(self):
        self.srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.srv.bind(("127.0.0.1", 0))
        self.srv.listen(8)
        self.port = self.srv.getsockname()[1]
        self.lock = threading.Lock()
        self.conns = {0: None, 1: None}
        self.stop = False
        self.t = threading.Thread(target=self._accept, daemon=True)
        self.t.start()

    def _recv_exact(self, s, n):
        b = b""
        while len(b) < n:
            try:
                x = s.recv(n - len(b))
            except (ConnectionResetError, OSError):
                return None
            if not x:
                return None
            b += x
        return b

    def _accept(self):
        while not self.stop:
            try:
                self.srv.settimeout(0.2)
                c, _ = self.srv.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            threading.Thread(target=self._conn, args=(c,), daemon=True).start()

    def _conn(self, c):
        c.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        h = self._recv_exact(c, 5)
        if not h or h[:4] != b"LBK1":
            c.close()
            return
        me = h[4] & 1
        with self.lock:
            old = self.conns[me]
            if old is not None:
                try: old.close()
                except OSError: pass
            self.conns[me] = c
        try:
            while not self.stop:
                hdr = self._recv_exact(c, 8)
                if not hdr:
                    break
                to, length = struct.unpack(">II", hdr)
                if length > 65536:
                    break
                payload = self._recv_exact(c, length) if length else b""
                if payload is None:
                    break
                with self.lock:
                    peer = self.conns[1 - me]
                    if peer is None or peer is c:
                        continue
                    if me == 1 and to not in (0, 0xFFFF):
                        continue      # a guest only speaks to the host / everyone
                    if me == 0 and to not in (1, 0xFFFF):
                        continue
                    out = struct.pack(">II", me, length) + payload
                    try:
                        peer.sendall(out)
                    except OSError:
                        pass
        finally:
            with self.lock:
                if self.conns[me] is c:
                    self.conns[me] = None
            try: c.close()
            except OSError: pass

    def close(self):
        self.stop = True
        for c in list(self.conns.values()):
            if c:
                try: c.close()
                except OSError: pass
        try: self.srv.close()
        except OSError: pass


class H:
    def __init__(self, argv, relay_port, log_path, outdir):
        env = dict(os.environ, LIFEBENCH_RELAY=f"127.0.0.1:{relay_port}")
        self.log = open(log_path, "wb")
        self.p = subprocess.Popen([argv[0]] + argv[1:], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=self.log, env=env)
        self.buf = b""
        self.lines = []

    def send(self, line):
        self.p.stdin.write((line + "\n").encode())
        self.p.stdin.flush()

    def feed(self):
        chunk = os.read(self.p.stdout.fileno(), 4096)
        if not chunk:
            raise EOFError("harness exited")
        self.buf += chunk
        while b"\n" in self.buf:
            line, self.buf = self.buf.split(b"\n", 1)
            self.lines.append(line.decode())

    def readline(self, timeout=20):
        end = time.time() + timeout
        while not self.lines:
            rem = end - time.time()
            if rem <= 0:
                raise TimeoutError("harness timeout")
            r, _, _ = select.select([self.p.stdout], [], [], min(rem, 0.5))
            if not r:
                continue
            self.feed()
        return self.lines.pop(0)

    def cmd(self, line, timeout=20):
        self.send(line)
        return self.readline(timeout)

    def status(self):
        line = self.cmd("STATUS")
        d = {}
        for kv in line.split()[1:]:
            k, v = kv.split("=")
            d[k] = int(v)
        return d

    def stats(self):
        line = self.cmd("STATS")
        d = {}
        for kv in line.split()[1:]:
            k, v = kv.split("=", 1)
            try:
                d[k] = int(v)
            except ValueError:
                d[k] = v
        return d


TIMES = {}
def run_both(hs, n, pace, label="", keep_alive=True):
    t0 = time.time()
    for h in hs:
        h.send(f"RUN {n} {pace}")
    initial = set(hs)
    extra = {h: 0 for h in hs}
    extras_sent = {h: 0 for h in hs}
    end = time.time() + 25
    while True:
        for h in hs:
            while h.lines:
                r = h.lines.pop(0)
                if not r.startswith("DONE"):
                    raise RuntimeError(f"RUN failed: {r}")
                if h in initial:
                    initial.remove(h)
                else:
                    extra[h] -= 1
        if not initial and not any(extra.values()):
            break
        if time.time() > end:
            raise TimeoutError(f"RUN {label} stuck: initial={len(initial)} extra={extra}")
        # keep a finished side alive when the other still has frames to run, or to unblock its pair
        if keep_alive:
            for h in hs:
                other = hs[1] if h is hs[0] else hs[0]
                if h in initial or extra[h] > 0 or extras_sent[h] >= 2000:
                    continue
                if other in initial or extra[other] > 0:
                    h.send("RUN 1 0")
                    extra[h] += 1
                    extras_sent[h] += 1
        fds = [h.p.stdout for h in hs]
        r, _, _ = select.select(fds, [], [], 0.01)
        for h in hs:
            if h.p.stdout in r:
                h.feed()
    TIMES[(label, n, pace)] = TIMES.get((label, n, pace), 0.0) + time.time() - t0
    if os.environ.get("LIFEBENCH_TRACE"):
        print(f"RUN {label} n={n} took {time.time()-t0:.3f} extras={extras_sent}", file=sys.stderr)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mode", required=True, choices=sorted(MODES))
    ap.add_argument("--harness", required=True)
    ap.add_argument("--rom", required=True)
    ap.add_argument("--rounds", type=int, default=100)
    ap.add_argument("--out", default="/tmp/lifecycle")
    args = ap.parse_args()

    opt, smode = MODES[args.mode]
    os.makedirs(args.out, exist_ok=True)
    rng = random.Random(int(os.environ.get("SEED", "20261227")))
    relay = Relay()
    fails = []
    hosts = []

    def fail(msg):
        fails.append(msg)
        print("FAIL " + msg)

    try:
        # two consoles; RFU games have fixed RFU game roles (one host, one guest), the rest follow SIOCNT
        roles = ["H", "H"]
        if args.mode == "rfu":
            roles = ["H", "C"]
        for i in range(2):
            h = H([args.harness, "relay", opt, args.rom, roles[i], smode],
                  relay.port, os.path.join(args.out, f"{args.mode}-{i}.log"), args.out)
            hosts.append(h)
            r = h.readline()
            if r != "READY":
                fail(f"harness {i} not ready: {r}")
                return
        h0, h1 = hosts

        # ---- solo, threshold: false before 0.5 s of use, true after; idle port bits never count ----
        run_both(hosts, 10, 0, "solo10", keep_alive=False)
        s = h0.status()
        if s["in_use"] != 0:
            fail(f"{args.mode}: in_use true after only 10 solo frames")
        run_both(hosts, 30, 0, "solo30", keep_alive=False)
        s0, s1 = h0.status(), h1.status()
        if s0["in_use"] != 1 or s1["in_use"] != 1:
            fail(f"{args.mode}: in_use not true after 0.5 s solo use: {s0['in_use']} {s1['in_use']}")

        # idle: same serial port configured, no transfers
        idle = H([args.harness, "relay", opt, args.rom, "H", "I"],
                 relay.port, os.path.join(args.out, f"{args.mode}-idle.log"), args.out)
        if idle.readline() != "READY":
            fail(f"{args.mode}: idle harness not ready")
        else:
            idle.cmd("RUN 90 0")
            si = idle.status()
            if si["in_use"] != 0:
                fail(f"{args.mode}: idle port bits made in_use true")
            idle.cmd("QUIT")
            idle.p.wait()

        # ---- 100 rounds: random frame counts, plug, unplug, plug with roles swapped ----
        cut_stops = 0
        linked_conn = [0, 0]
        for rnd in range(args.rounds):
            # solo before plugging
            run_both(hosts, rng.randint(1, 4), 1, "solo_before")
            for h in hosts:
                if h.status()["in_use"] != 1:
                    fail(f"{args.mode}: round {rnd} in_use false while solo and using link")
                    break
            net_host, net_guest = (hosts[0], hosts[1]) if rnd % 2 == 0 else (hosts[1], hosts[0])
            hi = 0 if net_host is hosts[0] else 1
            gi = 1 - hi
            # plug (order varied)
            seq = [(net_host, "START 0"), (net_guest, "START 1")]
            if rng.random() < 0.5:
                seq.reverse()
            for h, c in seq:
                r = h.cmd(c)
                if not r.startswith("STARTED"):
                    fail(f"{args.mode}: round {rnd} {c}: {r}")
            r = net_host.cmd("PEER 1")
            if r != "OK":
                fail(f"{args.mode}: round {rnd} PEER: {r}")
            # linked: random frames, real-time pacing
            run_both(hosts, rng.randint(4, 10), 1, "linked")
            for h in hosts:
                if h.status()["in_use"] != 1:
                    fail(f"{args.mode}: round {rnd} in_use false while linked")
                    break
            if rng.random() < 0.35:
                # try to unplug while a transfer is in flight (can_change false)
                s = [h.status() for h in hosts]
                if any(x["can_change"] == 0 for x in s):
                    cut_stops += 1
            # unplug (order varied)
            stop = [(net_host, "STOP"), (net_guest, "STOP")]
            if rng.random() < 0.5:
                stop.reverse()
            for h, c in stop:
                r = h.cmd(c)
                if r != "STOPPED":
                    fail(f"{args.mode}: round {rnd} STOP: {r}")
            # solo after unplug
            run_both(hosts, rng.randint(1, 4), 1, "solo_after")
            for h in hosts:
                if h.status()["in_use"] != 1:
                    fail(f"{args.mode}: round {rnd} in_use false after unplug while still using link")
                    break
            # connection counters (for RFU, both consoles count a connection)
            if args.mode == "rfu":
                for idx, h in enumerate(hosts):
                    st = h.stats()
                    linked_conn[idx] = st["conn"]
                if linked_conn[0] == 0 and linked_conn[1] == 0 and rnd > 12:
                    pass
            if rnd % 10 == 9:
                for h in hosts:
                    st = h.stats()
                    if st["stuck"] or st["lost"]:
                        fail(f"{args.mode}: round {rnd} stuck={st['stuck']} lost={st['lost']}")

        # ---- 10 s decay after the game stops using the link ----
        for h in hosts:
            h.cmd("SRAM 6 73")     # 'I'
        run_both(hosts, 45, 0, "decay45", keep_alive=False)
        for h in hosts:
            if h.status()["in_use"] != 1:
                fail(f"{args.mode}: in_use decayed in under 10 s")
                break
        run_both(hosts, 315, 0, "decay360", keep_alive=False)
        for h in hosts:
            if h.status()["in_use"] != 1:
                fail(f"{args.mode}: in_use decayed around 6 s (serial time counted twice?)")
                break
        run_both(hosts, 300, 0, "decay660", keep_alive=False)
        for h in hosts:
            s = h.status()
            if s["in_use"] != 0:
                fail(f"{args.mode}: in_use still true after 10 s without use")
                break
            if s["can_change"] != 1:
                fail(f"{args.mode}: can_change false with nothing in flight")
                break

        # ---- a single touch/frame after the decay must not make in_use true: it takes half a second ----
        for h in hosts:
            h.cmd("SRAM 6 0")
        run_both(hosts, 1, 0, "resume1", keep_alive=False)
        for h in hosts:
            if h.status()["in_use"] != 0:
                fail(f"{args.mode}: one touch after idle made in_use true at once")
                break
        run_both(hosts, 37, 0, "resume38", keep_alive=False)
        for h in hosts:
            if h.status()["in_use"] != 1:
                fail(f"{args.mode}: in_use not true after half a second of use")
                break
        for h in hosts:
            h.cmd("SRAM 6 73")     # stop using again so no transfer is left mid-flight
        run_both(hosts, 5, 0, "quiesce", keep_alive=False)

        # ---- cable: pending unplug IRQ keeps the same port mode, and is dropped if the game changes it ----
        if args.mode == "cable":
            h = hosts[0]
            h.cmd("SRAM 6 73")     # idle ROM: leave SIOCNT alone
            run_both(hosts, 1, 0, "pending-idle", keep_alive=False)
            r = h.cmd("START 0")
            if not r.startswith("STARTED"):
                fail(f"{args.mode}: pending: START: {r}")
            r = h.cmd("RESTART 0")   # start while active, without frontend stop
            if not r.startswith("STARTED"):
                fail(f"{args.mode}: pending: RESTART: {r}")
            h.cmd("SIOCNT 6083")     # multi, IRQ on, 115200, start bit
            r = h.cmd("STOP")
            if r != "STOPPED":
                fail(f"{args.mode}: pending: STOP: {r}")
            if h.status()["can_change"] != 0:
                fail(f"{args.mode}: pending IRQ did not hold can_change")
            h.cmd("SIOCNT 4000")     # the game changes to normal mode meanwhile
            st0 = h.stats()
            h.cmd("RUN 1 0")
            st1 = h.stats()
            if st1["irqs"] != st0["irqs"]:
                fail(f"{args.mode}: pending IRQ fired after the game changed port mode")
            if h.status()["can_change"] != 1:
                fail(f"{args.mode}: can_change stayed false after dropping pending IRQ")
            h.cmd("SIOCNT 6003")     # back to multi, no start
            r = h.cmd("START 0")
            if not r.startswith("STARTED"):
                fail(f"{args.mode}: pending-same: START: {r}")
            h.cmd("SIOCNT 6083")
            h.cmd("STOP")
            if h.status()["can_change"] != 0:
                fail(f"{args.mode}: pending IRQ lost can_change before the next update")
            st0 = h.stats()
            r = h.cmd("START 0")   # the pending IRQ must survive a new session too
            if not r.startswith("STARTED"):
                fail(f"{args.mode}: pending-same: restart: {r}")
            h.cmd("RUN 1 0")
            st1 = h.stats()
            if st1["irqs"] != st0["irqs"] + 1:
                fail(f"{args.mode}: pending IRQ lost when the port mode stayed the same")
            h.cmd("SRAM 6 0")

        # ---- final counters ----
        total_st = {}
        for i, h in enumerate(hosts):
            st = h.stats()
            total_st[i] = st
            if st["alive"] != "K":
                fail(f"{args.mode}: console {i} never ran the ROM ({st})")
            if st["stuck"] != 0:
                fail(f"{args.mode}: console {i} saw {st['stuck']} stuck start bit(s)")
            if st["lost"] != 0:
                fail(f"{args.mode}: console {i} lost {st['lost']} awaited interrupt(s)")
            if st["irqs"] < st["wait"]:
                fail(f"{args.mode}: console {i} irqs {st['irqs']} < awaited {st['wait']}")
            if args.mode == "rfu":
                if st["irqs"] == 0:
                    fail(f"{args.mode}: console {i} did no adapter transfers: {st}")
                if st["conn"] == 0:
                    fail(f"{args.mode}: console {i} never connected over the RFU adapter")
            else:
                if st["transfers"] == 0 or st["words"] == 0:
                    fail(f"{args.mode}: console {i} did not exercise the link: {st}")
                if st["roles"] == 0:
                    fail(f"{args.mode}: console {i} never saw a host/guest role change")
        if args.mode == "rfu":
            if total_st[0]["conn"] == 0 or total_st[1]["conn"] == 0:
                fail(f"{args.mode}: RFU connection not seen by both consoles: "
                     f"{total_st[0]['conn']} {total_st[1]['conn']}")
        if args.mode in ("cable", "poke", "aw1", "aw2"):
            print(f"info {args.mode}: cut stops tried when can_change=false: {cut_stops}")

        for h in hosts:
            h.cmd("QUIT")
        for h in hosts:
            h.p.wait(timeout=10)
    finally:
        relay.close()
        for h in hosts:
            if h.p.poll() is None:
                h.p.kill()

    if os.environ.get("LIFEBENCH_TRACE"):
        print("TRACE", sorted(TIMES.items(), key=lambda kv: -kv[1])[:10], file=sys.stderr)
    if fails:
        print(f"lifecycle {args.mode}: FAILED ({len(fails)} failures)")
        sys.exit(1)
    s0, s1 = total_st[0], total_st[1]
    print(f"ok   lifecycle {args.mode}: {args.rounds} rounds; c0 irqs={s0['irqs']} await={s0['wait']} "
          f"stuck={s0['stuck']} roles={s0['roles']} conn={s0['conn']}; "
          f"c1 irqs={s1['irqs']} await={s1['wait']} stuck={s1['stuck']} roles={s1['roles']} conn={s1['conn']}")
    print(f"lifecycle {args.mode}: all passed")


if __name__ == "__main__":
    main()
