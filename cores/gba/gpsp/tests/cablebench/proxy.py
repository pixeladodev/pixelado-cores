#!/usr/bin/env python3
"""Delay proxy for the cable bench: guests connect here, the proxy connects to the host core.

Usage: proxy.py LISTEN_PORT HOST_PORT DELAY_MS [SPIKE_MS SPIKE_EVERY [JITTER_MS]]
Every chunk read in either direction is held DELAY_MS (plus SPIKE_MS on every SPIKE_EVERY-th chunk
of a direction); TCP_NODELAY on both ends. This stands in for a network's one-way latency:
a guest<->host round trip crosses the proxy twice, so it costs 2*DELAY_MS plus the host relay's hop.
"""
import random, socket, sys, threading, time

def pump(src, dst, delay_s, spike_s, spike_every, jitter_s, counter):
    n = 0
    try:
        while True:
            data = src.recv(65536)
            if not data:
                print(f"proxy: eof after {n} chunks", flush=True)
                break
            n += 1
            d = delay_s
            if spike_every and n % spike_every == 0:
                d += spike_s
            if jitter_s > 0:
                d += random.uniform(0, jitter_s)
            if d > 0:
                time.sleep(d)
            dst.sendall(data)
    except OSError as e:
        print(f"proxy: pump error after {n} chunks: {e}", flush=True)
    finally:
        try:
            dst.shutdown(socket.SHUT_WR)
        except OSError:
            pass

def handle(client, host_port, delay_s, spike_s, spike_every, jitter_s=0.0):
    upstream = None
    for _ in range(100):   # (the host core may not be listening yet: the guests connect first)
        try:
            upstream = socket.create_connection(("127.0.0.1", host_port), timeout=0.2)
            break
        except OSError:
            time.sleep(0.1)
    if upstream is None:
        client.close()
        return
    upstream.settimeout(None)   # (create_connection leaves the connect timeout on the socket)
    for s in (client, upstream):
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    threading.Thread(target=pump, args=(client, upstream, delay_s, spike_s, spike_every, jitter_s, 0), daemon=True).start()
    threading.Thread(target=pump, args=(upstream, client, delay_s, spike_s, spike_every, jitter_s, 0), daemon=True).start()

def main():
    listen_port, host_port = int(sys.argv[1]), int(sys.argv[2])
    delay_s = float(sys.argv[3]) / 1000.0
    spike_s = float(sys.argv[4]) / 1000.0 if len(sys.argv) > 4 else 0.0
    spike_every = int(sys.argv[5]) if len(sys.argv) > 5 else 0
    jitter_s = float(sys.argv[6]) / 1000.0 if len(sys.argv) > 6 else 0.0
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", listen_port))
    srv.listen(8)
    print(f"proxy: {listen_port} -> {host_port}, delay {delay_s*1000:.1f} ms, spike {spike_s*1000:.0f} ms every {spike_every}, jitter {jitter_s*1000:.1f} ms", flush=True)
    while True:
        client, _ = srv.accept()
        threading.Thread(target=handle, args=(client, host_port, delay_s, spike_s, spike_every, jitter_s), daemon=True).start()

if __name__ == "__main__":
    main()
