#!/bin/sh
# cores/gba/gpsp/tests/run.sh's half inside the arm64 container (the repository at /cores, read-only; everything built in /tmp).
set -eu
R=/cores
T=/tmp/t
mkdir -p "$T"
fail=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fail=1; fi; }
J=$(nproc)

px() { python3 -c "
import sys
d=open(sys.argv[1],'rb').read(); h=d.split(b'\\n',3); w,hh=map(int,h[1].split()); px=h[3]
x,y=int(sys.argv[2]),int(sys.argv[3]); o=(y*w+x)*3; print('%02x%02x%02x'%(px[o],px[o+1],px[o+2]))" "$@"; }
green() { case $(px "$1" 320 200) in 00f[0-9a-f]00) return 0 ;; esac; return 1; }   # (gpSP's 555 to 565: 00fb00)
byte() { od -An -tu1 -j"$2" -N1 "$1" | tr -d ' '; }
chr() { od -An -c -j"$2" -N1 "$1" | tr -d ' '; }

# the ROM on one binary: alone, then two of it linked, the host opening its menu for 6 s once they are
rom_tests() {
    B=$1 D=$2 L=$3
    mkdir -p "$D/solo" "$D/h" "$D/g"
    echo "=== $L alone: the ROM boots and draws (the adapter answers, no host: it keeps looking)"
    printf C > "$D/solo/linktest.srm"
    "$B" --video null --audio null --input none --frames 120 --dump-frame "60:$D/solo.ppm" --option gpsp_serial=rfu \
        --save-dir "$D/solo" --log "$D/solo.log" "$T/linktest.gba" || true
    cat "$D/solo.log"
    check "$L: the picture, 2x and centred on a 640x480 panel: blue while looking ($(px "$D/solo.ppm" 320 200))" \
        '[ "$(px "$D/solo.ppm" 320 200)" = "0000ff" ]'
    check "$L: around it, the panel's black ($(px "$D/solo.ppm" 10 10))" '[ "$(px "$D/solo.ppm" 10 10)" = "000000" ]'
    check "$L: the guest went as far as reading broadcasts (step $(byte "$D/solo/linktest.srm" 2))" \
        '[ "$(byte "$D/solo/linktest.srm" 2)" = 3 ]'

    echo "=== $L linked: two cores over TCP, gpSP's wireless adapter on both; the host's menu open 6 s at frame 400"
    printf H > "$D/h/linktest.srm"
    printf C > "$D/g/linktest.srm"
    echo "400 menu" > "$D/host.script"
    "$B" --room join --room-addr 127.0.0.1 --player 1 --nickname Kira --video null --audio null --input none \
        --option gpsp_serial=rfu --frames 900 --dump-frame "880:$D/g.ppm" --save-dir "$D/g" --log "$D/g.log" \
        "$T/linktest.gba" &
    G=$!
    sleep 1
    "$B" --room host --room-players 2 --nickname Ana --video null --audio null --input "script:$D/host.script" \
        --test-pause-ms 6000 --option gpsp_serial=rfu --frames 900 --dump-frame "880:$D/h.ppm" --save-dir "$D/h" \
        --log "$D/h.log" "$T/linktest.gba" &
    H=$!
    wait $G || true
    wait $H || true
    echo "--- host"; cat "$D/h.log"; echo "--- guest"; cat "$D/g.log"; echo "---"
    check "$L: the host saw the guest connect (save: $(chr "$D/h/linktest.srm" 1), step $(byte "$D/h/linktest.srm" 2))" \
        '[ "$(chr "$D/h/linktest.srm" 1)" = K ]'
    check "$L: the guest found the host's broadcast and connected (save: $(chr "$D/g/linktest.srm" 1), step $(byte "$D/g/linktest.srm" 2))" \
        '[ "$(chr "$D/g/linktest.srm" 1)" = K ]'
    check "$L: both screens green ($(px "$D/h.ppm" 320 200) $(px "$D/g.ppm" 320 200))" 'green "$D/h.ppm" && green "$D/g.ppm"'
    check "$L: gpSP's link on the netpacket session" 'grep -q "link (netpacket)" "$D/h.log" && grep -q "Kira joined as client 1" "$D/h.log"'
    p0=$(sed -n 's/^\[ *\([0-9.]*\)\] \[pause\] the others. menu (frame \([0-9]*\)).*/\1 \2/p' "$D/g.log" | head -n 1)
    p1=$(sed -n 's/^\[ *\([0-9.]*\)\] \[pause\] over (frame \([0-9]*\)).*/\1 \2/p' "$D/g.log" | head -n 1)
    check "$L: the guest paused with the host's menu, no frame run meanwhile ($p0 -> $p1)" \
        '[ -n "$p0" ] && [ "${p0#* }" = "${p1#* }" ] && awk -v a="${p0% *}" -v b="${p1% *}" "BEGIN { exit !(b - a >= 5.5) }"'
    check "$L: the link stayed up through the 6 s pause (longer than gpSP's 4 s timeouts)" \
        '! grep -q "left: silent\|nothing from the host" "$D/g.log" "$D/h.log"'
}

# Independent builds and frontend tests, all at the same time.
(
    fail=0
    echo "=== common/ (the channel with Party, the room's socket)"
    make -s -C "$R/common" test OUT="$T/common" | grep -v '^  ' || fail=1
    exit $fail
) > "$T/common.log" 2>&1 &
p_common=$!

(
    fail=0
    echo "=== retro/ with the fake core (the link's loopback, the scale, Party and the room)"
    make -s -C "$R/retro" fake OUT="$T/retro" >/dev/null
    sh "$R/retro/tests/loopback.sh" "$T/retro/pixelado-core-fake" | grep -E '^(ok|FAIL|loopback)' || fail=1
    sh "$R/retro/tests/scale.sh" "$T/retro/pixelado-core-fake" | grep -E '^(ok|FAIL|scale)' || fail=1
    sh "$R/retro/tests/pace.sh" "$T/retro/pixelado-core-fake" | grep -E '^(ok|FAIL|pace)' || fail=1
    sh "$R/retro/tests/toast.sh" "$T/retro/pixelado-core-fake" | grep -E '^(ok|FAIL|toast)' || fail=1
    python3 "$R/retro/tests/party_room.py" "$T/retro/pixelado-core-fake" | grep -E '^(ok|FAIL|party_room)' || fail=1
    sh "$R/retro/tests/link_query.sh" "$T/retro/pixelado-core-fake" | grep -E '^(ok|FAIL|link_query)' || fail=1
    exit $fail
) > "$T/retro.log" 2>&1 &
p_retro=$!

(
    fail=0
    echo "=== gpSP, built as on the handhelds (arm64 recompiler), and pixelado-core-gpsp"
    sh "$R/cores/gba/gpsp/build/fetch-sources.sh" "$T/gpsp" >/dev/null
    CC=gcc CXX=g++ AR=ar PIXELADO_CORE_JOBS=$J sh "$R/cores/gba/gpsp/build/build-core.sh" "$T/gpsp" "$T/core" > /dev/null 2> "$T/core.log" ||
        { tail -30 "$T/core.log"; exit 1; }
    make -s -C "$R/retro" SYS=gba NAME=gpsp CORE_LIB="$T/core/libgpsp.a" VERSION=test OUT="$T/bin" \
        DEFAULT_OPTIONS="gpsp_sound_rate=32768" LDFLAGS="-static-libgcc" > "$T/bin.log" 2>&1 || { cat "$T/bin.log"; exit 1; }
    BIN=$T/bin/pixelado-core-gpsp
    echo "=== the menu key: short press, hold, combinations (PA-GAME-030)"
    for m in "" -DPX_MUOS; do
        gcc -Wall -DPX_HAVE_EVDEV $m -I"$R/retro/src" -I"$T/gpsp/libretro/libretro-common/include" "$R/retro/tests/input_menu_test.c" -o "$T/input_menu_test" && "$T/input_menu_test" || fail=1
    done
    check "pixelado-core-gpsp built (KMS, ALSA and evdev in)" '[ -x "$BIN" ]'
    "$BIN" --version
    exit $fail
) > "$T/gpsp.log" 2>&1 &
p_gpsp=$!

(
    echo "=== the link test ROM (built from cores/gba/gpsp/tests/linkrom)"
    sh "$R/cores/gba/gpsp/tests/linkrom/build.sh" "$T/linktest.gba"
) > "$T/linkrom.log" 2>&1 &
p_linkrom=$!

(
    echo "=== cable bench ROMs"
    sh "$R/cores/gba/gpsp/tests/cablebench/build.sh" "$T/bench.gba" "$T/fsbench.gba" >/dev/null
) > "$T/cbenchbuild.log" 2>&1 &
p_cbench=$!

wait "$p_common" || fail=1
cat "$T/common.log"
wait "$p_retro" || fail=1
cat "$T/retro.log"
gpsp_ok=1
wait "$p_gpsp" || { gpsp_ok=0; fail=1; }
cat "$T/gpsp.log"
linkrom_ok=1
wait "$p_linkrom" || { linkrom_ok=0; fail=1; }
cat "$T/linkrom.log"
cbench_ok=1
wait "$p_cbench" || { cbench_ok=0; fail=1; }
cat "$T/cbenchbuild.log"
[ "$gpsp_ok" = 1 ] && [ "$linkrom_ok" = 1 ] && [ "$cbench_ok" = 1 ] || exit $fail

BIN=$T/bin/pixelado-core-gpsp

# Everything below needs only the built cores/ROMs and runs at the same time: the cable rate bench (60 s), the link
# lifecycle bench (five modes, 100 rounds each), the muOS build and link query, the link ROM tests and the speed check.
(
    fail=0
    echo "=== cable bench: samples per real second, host and guest, over 60 s"
    BIN="$BIN" FSROM="$T/fsbench.gba" OUT="$T/cable-rate" \
        python3 "$R/cores/gba/gpsp/tests/cablebench/rate.py" || fail=1
    exit $fail
) > "$T/cable-rate.log" 2>&1 &
p_rate=$!

(
    fail=0
    echo "=== cable regression: RAM translations dropped after the burst look-ahead (2861bc9)"
    BIN="$BIN" FSROM="$T/fsbench.gba" OUT="$T/cable-regress" \
        python3 "$R/cores/gba/gpsp/tests/cablebench/regress.py" || fail=1
    exit $fail
) > "$T/cable-regress.log" 2>&1 &
p_regress=$!

(
    fail=0
    echo "=== link lifecycle bench: 5 modes x 100 rounds (solo, plug, unplug, roles swapped)"
    sh "$R/cores/gba/gpsp/tests/lifecycle/build.sh" "$T/lifecycle" "$T/core/libgpsp.a" "$T/gpsp"
    for m in cable rfu poke aw1 aw2; do
        python3 "$R/cores/gba/gpsp/tests/lifecycle/run.py" --mode "$m" --harness "$T/lifecycle/harness" \
            --rom "$T/lifecycle/life.gba" --out "$T/life-$m" --rounds 100 > "$T/lifecycle-$m.log" 2>&1 &
        eval "lp_$m=\$!"
    done
    for m in cable rfu poke aw1 aw2; do
        eval "wait \$lp_$m" || fail=1
    done
    for m in cable rfu poke aw1 aw2; do
        echo "--- lifecycle $m"
        cat "$T/lifecycle-$m.log"
    done
    exit $fail
) > "$T/lifecycle.log" 2>&1 &
p_life=$!

(
    fail=0
    echo "=== pixelado-core-gpsp, the muOS build (FBDEV + MUOS: muOS-Keys order, no KMS)"
    make -s -C "$R/retro" SYS=gba NAME=gpsp-muos CORE_LIB="$T/core/libgpsp.a" VERSION=test OUT="$T/bin-muos" \
        DEFAULT_OPTIONS="gpsp_sound_rate=32768" LDFLAGS="-static-libgcc" KMS=0 ALSA=1 EVDEV=1 FBDEV=1 MUOS=1 PX_CORE=gpsp \
        > "$T/bin-muos.log" 2>&1 || { cat "$T/bin-muos.log"; exit 1; }
    MBIN=$T/bin-muos/pixelado-core-gpsp-muos
    check "pixelado-core-gpsp muOS build (FBDEV, MUOS, ALSA and evdev in)" '[ -x "$MBIN" ]'
    "$MBIN" --version
    mkdir -p "$T/muos"
    printf C > "$T/muos/linktest.srm"
    mrc=0
    "$MBIN" --video null --audio null --input none --frames 30 --dump-frame "20:$T/muos.ppm" --option gpsp_serial=rfu \
        --save-dir "$T/muos" --log "$T/muos.log" "$T/linktest.gba" || mrc=$?
    check "muOS build: the ROM boots, draws and exits 0 ($(px "$T/muos.ppm" 320 200))" \
        '[ "$mrc" = 0 ] && [ "$(px "$T/muos.ppm" 320 200)" = "0000ff" ]'

    # --link-query: the same answers from both builds, the table read from this gpSP source (gba_over.h's FLAGS_SERIAL
    # entries, the Pokemon codes, unknown and bad codes; tests/linkq.py checks the header, the lines, the exit status)
    echo "=== --link-query on the real binaries (both builds)"
    for LB in "$BIN" "$MBIN"; do
        echo "--- $(basename "$LB")"
        python3 -I "$R/cores/gba/gpsp/tests/linkq.py" "$LB" "$T/gpsp/gba_over.h" gpsp > "$T/linkq.log" 2>&1 || fail=1
        cat "$T/linkq.log"
    done

    echo "=== speed: unpaced and headless (the test ROM mostly waits for the vblank: an upper bound, not a game's speed)"
    s=$(date +%s.%N)
    "$BIN" --video null --audio null --input none --frames 3000 --unpaced --option gpsp_serial=disabled \
        --save-dir "$T/solo" --log "$T/speed.log" "$T/linktest.gba" || true
    e=$(date +%s.%N)
    python3 -c "import sys; print('3000 frames in %.2f s: %.0f fps' % (float(sys.argv[2]) - float(sys.argv[1]), 3000 / (float(sys.argv[2]) - float(sys.argv[1]))))" "$s" "$e"
    exit $fail
) > "$T/muos.log" 2>&1 &
p_muos=$!

(
    fail=0
    rom_tests "$BIN" "$T/test" "test build"
    if [ -x "$R/cores/gba/gpsp/dist/pixelado-core-gpsp" ]; then
        echo "=== the release binary (cores/gba/gpsp/dist, Bootlin's toolchain): $(sha256sum "$R/cores/gba/gpsp/dist/pixelado-core-gpsp" | cut -c1-16)"
        rom_tests "$R/cores/gba/gpsp/dist/pixelado-core-gpsp" "$T/dist" "release"
    fi
    exit $fail
) > "$T/rom-tests.log" 2>&1 &
p_rom=$!

wait "$p_rate" || fail=1
cat "$T/cable-rate.log"
wait "$p_regress" || fail=1
cat "$T/cable-regress.log"
wait "$p_life" || fail=1
cat "$T/lifecycle.log"
wait "$p_muos" || fail=1
cat "$T/muos.log"
wait "$p_rom" || fail=1
cat "$T/rom-tests.log"

[ $fail = 0 ] && echo "gba tests: all passed" || echo "gba tests: FAILED"
exit $fail
