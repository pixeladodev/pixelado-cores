#!/bin/sh
# GBA autodiscovery between fake cores on this computer (PA-EMU-026): any start order, two pairs by key, a
# trio at max 2, a taken port, another core version, the peer killed and back, a pause that doesn't stop the
# other side, in_use switching the rules, and a room next to an auto pair. Each part runs its processes at
# once and stays well under a minute.
#   tests/auto.sh build/pixelado-core-fake
set -u
BIN=${1:?the frontend built with the fake core}
T=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null; rm -rf "$T"' EXIT INT TERM
: > "$T/game.bin"
fail=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fail=1; fi; }

# start <tag> <key> <max> <name> <script|none> <frames> [extra env assignments...]
start() {
    tag=$1; key=$2; max=$3; name=$4; script=$5; frames=$6; shift 6
    mkdir -p "$T/$tag"
    if [ "$script" = none ]; then inp=none; else inp="script:$T/$tag.script"; printf '%s\n' "$script" > "$T/$tag.script"; fi
    env "$@" "$BIN" --link auto --link-key "$key" --link-players "$max" --link-name "$name" \
        --video null --audio null --input "$inp" --frames "$frames" \
        --save-dir "$T/$tag" --log "$T/$tag.log" "$T/game.bin" > /dev/null 2> "$T/$tag.err" &
    spid=$!
}
waitany() { wait "$1" 2>/dev/null; }

echo "--- any start order (both ways)"
for order in 1 2; do
    if [ $order = 1 ]; then first=Ana; second=Kira; else first=Kira; second=Ana; fi
    start "s1$order-a" ORD$order 2 "$first" "10 a" 300; pa=$spid
    sleep 2
    start "s1$order-b" ORD$order 2 "$second" "10 a" 300; pb=$spid
    waitany $pa; waitany $pb
    check "s1.$order both linked and using" 'grep -q "using: on" "$T/s1'$order'-a.log" && grep -q "using: on" "$T/s1'$order'-b.log"'
    ra=$(sed -n 's/.*fake: id=[0-9] .*received=\([0-9]*\).*/\1/p' "$T/s1$order-a.err")
    rb=$(sed -n 's/.*fake: id=[0-9] .*received=\([0-9]*\).*/\1/p' "$T/s1$order-b.err")
    check "s1.$order packets both ways ($ra/$rb)" '[ "${ra:-0}" -gt 50 ] && [ "${rb:-0}" -gt 50 ]'
done

echo "--- two pairs, different keys"
start s2a KONE 2 Ana "10 a" 300; p1=$spid; start s2b KONE 2 Kira "10 a" 300; p2=$spid
start s2c KTWO 2 Ben "10 a" 300; p3=$spid; start s2d KTWO 2 Leo "10 a" 300; p4=$spid
waitany $p1; waitany $p2; waitany $p3; waitany $p4
check "s2 pair one linked" 'grep -q "using: on" "$T/s2a.log" && grep -q "using: on" "$T/s2b.log"'
check "s2 pair two linked" 'grep -q "using: on" "$T/s2c.log" && grep -q "using: on" "$T/s2d.log"'
check "s2 no cross-pair join" '! grep -q "Ben joined\|Leo joined" "$T/s2a.log" "$T/s2b.log" && ! grep -q "Ana joined\|Kira joined" "$T/s2c.log" "$T/s2d.log"'

echo "--- same key, max 2, three consoles: exactly one link"
start s3a TRIO 2 Ana "10 a" 300; p1=$spid; start s3b TRIO 2 Kira "10 a" 300; p2=$spid; start s3c TRIO 2 Leo "10 a" 300; p3=$spid
waitany $p1; waitany $p2; waitany $p3
nusing=$(grep -l "using: on" "$T"/s3*.log 2>/dev/null | wc -l | tr -d ' ')
check "s3 exactly two consoles using (got $nusing)" '[ "$nusing" = 2 ]'
nrecv=0
for x in a b c; do r=$(sed -n 's/.*fake: id=[0-9] .*received=\([0-9]*\).*/\1/p' "$T/s3$x.err"); [ "${r:-0}" -gt 50 ] && nrecv=$((nrecv+1)); done
check "s3 exactly two received packets (got $nrecv)" '[ "$nrecv" = 2 ]'

echo "--- port taken: the host takes the next free one"
python3 -c 'import socket,time; s=socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(("0.0.0.0",7067)); s.listen(1); time.sleep(25)' &
HOLD=$!
sleep 1
start s4a PORTK 2 Ana "10 a" 300; p1=$spid; start s4b PORTK 2 Kira "10 a" 300; p2=$spid
waitany $p1; waitany $p2; kill $HOLD 2>/dev/null
check "s4 linked on another port" 'grep -qE "hosting on port 70(6[89]|7[0-5])" "$T/s4a.log" "$T/s4b.log" && grep -q "using: on" "$T/s4a.log"'

echo "--- another core version: no link"
start s5a VERK 2 Ana "10 a" 240 FAKE_CORE_VERSION=2; p1=$spid
start s5b VERK 2 Kira "10 a" 240; p2=$spid
waitany $p1; waitany $p2
check "s5 no using either side" '! grep -q "using: on" "$T/s5a.log" "$T/s5b.log"'

echo "--- the peer killed and back"
start s6a BACK 2 Ana "10 a" 100000; pk1=$spid
start s6b BACK 2 Kira "10 a" 100000; pk2=$spid
sleep 6
kill -9 $pk2 2>/dev/null; waitany $pk2 2>/dev/null
gone=0
for i in $(seq 1 24); do
    if grep -q "left:" "$T/s6a.log" || grep -q "not heard for 5" "$T/s6a.log" || grep -q "lone again" "$T/s6a.log"; then gone=1; break; fi
    sleep 0.5
done
check "s6 host saw the guest go" '[ $gone = 1 ]'
start s6b BACK 2 Kira "10 a" 100000; pk2=$spid
sleep 6
check "s6 linked again after it came back" 'grep -q "using: on" "$T/s6b.log"'
kill $pk1 $pk2 2>/dev/null; waitany $pk1 2>/dev/null; waitany $pk2 2>/dev/null

echo "--- a pause on one does not stop the other's frames"
printf '120 menu\n' > "$T/s7a.script"
mkdir -p "$T/s7a" "$T/s7b"
"$BIN" --link auto --link-key PAUSEK --link-players 2 --link-name Ana --video null --audio null \
    --input "script:$T/s7a.script" --test-pause-ms 1500 --frames 300 --save-dir "$T/s7a" --log "$T/s7a.log" \
    "$T/game.bin" > /dev/null 2> "$T/s7a.err" &
p1=$!
start s7b PAUSEK 2 Kira "10 a" 300; p2=$spid
waitany $p1; waitany $p2
gf=$(sed -n 's/.*frames=\([0-9]*\).*/\1/p' "$T/s7b.err")
check "s7 the other side ran all its frames ($gf)" '[ "${gf:-0}" = 300 ]'
check "s7 away went out and the pause happened" 'grep -q "away on sent\|unplugged (away)" "$T/s7b.log" && grep -q "\[pause\] our menu" "$T/s7a.log"'

echo "--- in_use switches the rules: fast-forward free until the game uses the link"
printf '100 r2\n200 a\n' > "$T/s8a.script"; printf '200 a\n' > "$T/s8b.script"
mkdir -p "$T/s8a" "$T/s8b"
env PIXELADO_FF_BUTTON=r2 "$BIN" --link auto --link-key FFK --link-players 2 --link-name Ana --video null --audio null \
    --input "script:$T/s8a.script" --frames 360 --save-dir "$T/s8a" --log "$T/s8a.log" "$T/game.bin" > /dev/null 2> "$T/s8a.err" &
p1=$!
env PIXELADO_FF_BUTTON=r2 "$BIN" --link auto --link-key FFK --link-players 2 --link-name Kira --video null --audio null \
    --input "script:$T/s8b.script" --frames 360 --save-dir "$T/s8b" --log "$T/s8b.log" "$T/game.bin" > /dev/null 2> "$T/s8b.err" &
p2=$!
waitany $p1; waitany $p2
check "s8 fast-forward allowed before in_use, off once using" 'grep -q "\[ff\] on" "$T/s8a.log" && grep -q "using: on" "$T/s8a.log" && grep -A3 "using: on" "$T/s8a.log" | grep -q "\[ff\] off" || grep -q "\[ff\] off" "$T/s8a.log"'

echo "--- a room next to an auto pair (unchanged room behaviour)"
RPORT=$((21000 + $$ % 5000))
mkdir -p "$T/s9h" "$T/s9g"
"$BIN" --room host --room-players 2 --room-port $RPORT --nickname RoomHost --video null --audio null \
    --input none --frames 300 --save-dir "$T/s9h" --log "$T/s9h.log" "$T/game.bin" > /dev/null 2> "$T/s9h.err" &
p1=$!
"$BIN" --room join --room-addr 127.0.0.1 --room-port $RPORT --player 1 --nickname RoomGuest --video null --audio null \
    --input none --frames 300 --save-dir "$T/s9g" --log "$T/s9g.log" "$T/game.bin" > /dev/null 2> "$T/s9g.err" &
p2=$!
start s9a ROOMK 2 Ana "10 a" 300; p3=$spid; start s9b ROOMK 2 Kira "10 a" 300; p4=$spid
waitany $p1; waitany $p2; waitany $p3; waitany $p4
check "s9 room pair linked as today" 'grep -q "RoomGuest joined as client 1" "$T/s9h.log"'
check "s9 auto pair linked beside it" 'grep -q "using: on" "$T/s9a.log" && grep -q "using: on" "$T/s9b.log"'
check "s9 no cross talk" '! grep -q "RoomGuest joined\|RoomHost" "$T/s9a.log" "$T/s9b.log" && ! grep -q "Ana joined\|Kira joined" "$T/s9h.log" "$T/s9g.log"'

echo "--- the host killed while the guest stays in its game, then back"
start s6ha BACKH 2 Ana "10 a" 100000; pk1=$spid
start s6hb BACKH 2 Kira "10 a" 100000; pk2=$spid
sleep 5
if grep -q "hosting on port" "$T/s6ha.log"; then HPID=$pk1; HOK=s6ha; else HPID=$pk2; HOK=s6hb; fi
kill -9 $HPID 2>/dev/null; waitany $HPID 2>/dev/null
back=0
for i in $(seq 1 24); do
    if grep -q "lone again\|using: off" "$T"/s6h*.log 2>/dev/null; then back=1; break; fi
    sleep 0.5
done
check "s6h the guest left the dead host and went lone" '[ $back = 1 ]'
if [ "$HOK" = s6ha ]; then start s6ha BACKH 2 Ana "10 a" 100000; NH=$spid; else start s6hb BACKH 2 Kira "10 a" 100000; NH=$spid; fi
sleep 6
check "s6h linked again when the host came back" 'grep -q "using: on" "$T/s6ha.log" && grep -q "using: on" "$T/s6hb.log"'
kill $pk1 $pk2 $NH 2>/dev/null; waitany $pk1 2>/dev/null; waitany $pk2 2>/dev/null; waitany $NH 2>/dev/null

echo "--- a third console joins a linked pair with room (max 4)"
start s3ba FOUR 4 Ana "10 a" 300; p1=$spid
start s3bb FOUR 4 Kira "10 a" 300; p2=$spid
sleep 3
start s3bc FOUR 4 Leo "10 a" 300; p3=$spid
waitany $p1; waitany $p2; waitany $p3
nusing=$(grep -l "using: on" "$T/s3ba.log" "$T/s3bb.log" "$T/s3bc.log" 2>/dev/null | wc -l | tr -d ' ')
check "s3b all three using in one session (got $nusing)" '[ "$nusing" = 3 ]'

echo "--- hostile beacons do not stop a link"
python3 - <<'PY' &
import socket, time
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
bad = [
 b"PXGBA1 id=0000000000000000 key=HOSTK mode=none ver=1 proto=fake%20v1 name=Evil n=1 max=4 state=host port=7067",
 b"PXGBA1 id=00000000000000aa key=HOSTK mode=none ver=1 proto=fake%20v1 name=Evil n=1 max=4 state=host port=99999",
 b"PXGBA1 id=00000000000000bb key=HOSTK mode=none ver=1 proto=fake%20v1 name=Evil n=-5 max=4 state=lone port=0",
 b"PXGBA1 id=00000000000000cc key=HOSTK mode=none ver=1 proto=fake%20v1 name=Evil n=0 max=999999999 state=lone port=0",
]
end = time.time() + 12
while time.time() < end:
    for b in bad:
        s.sendto(b, ("255.255.255.255", 7061))
    for i in range(200):   # a flood in one burst
        s.sendto(bad[i % len(bad)], ("255.255.255.255", 7061))
    time.sleep(0.2)
PY
EVIL=$!
start s7ha HOSTK 2 Ana "10 a" 300; p1=$spid
start s7hb HOSTK 2 Kira "10 a" 300; p2=$spid
waitany $p1; waitany $p2; kill $EVIL 2>/dev/null
check "s7 hostile beacons: the pair still linked and used" 'grep -q "using: on" "$T/s7ha.log" && grep -q "using: on" "$T/s7hb.log"'

echo "--- a room sends no LINK line (LINKST waiting instead)"
python3 - "$BIN" "$T" <<'PY'
import os, socket, subprocess, sys, time
BIN, T = sys.argv[1], sys.argv[2]
a, b = socket.socketpair(socket.AF_UNIX, socket.SOCK_STREAM)
fd = b.fileno()
p = subprocess.Popen([BIN, "--room", "host", "--room-port", "7198", "--video", "null", "--audio", "null",
                      "--input", "none", "--frames", "240", "--party-fd", str(fd),
                      "--log", os.path.join(T, "roomlink.log"), os.path.join(T, "game.bin")],
                     pass_fds=[fd], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
b.close()
a.settimeout(0.5)
lines, buf = [], b""
end = time.time() + 6
while time.time() < end and p.poll() is None:
    try: d = a.recv(4096)
    except socket.timeout: continue
    if not d: break
    buf += d
    while b"\n" in buf:
        l, buf = buf.split(b"\n", 1); lines.append(l.decode())
p.wait(timeout=30)
open(os.path.join(T, "roomlink.lines"), "w").write("\n".join(lines))
print("room LINK lines:", [l for l in lines if l.startswith("LINK ")])
print("room LINKST lines:", [l for l in lines if l.startswith("LINKST ")])
PY
check "s10 no LINK state line from a room host" '! grep -q "^LINK " "$T/roomlink.lines"'
check "s10 LINKST waiting still said" 'grep -q "LINKST state=waiting" "$T/roomlink.lines"'

[ $fail = 0 ] && echo "auto: all passed" || echo "auto: FAILED"
exit $fail
