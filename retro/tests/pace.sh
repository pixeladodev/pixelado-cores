#!/bin/sh
# The frame loop keeps the core's rate when the present blocks (PARTY-042): on muOS the pan returns at the panel's
# vsync, so the null video's present here sleeps 17 ms on the presenter's thread (--test-present-ms). 300 frames of
# the 59.73 Hz core take 5.02 s; the loop must deliver them in 4.9 to 5.2 s, and exit when done.
#   tests/pace.sh build/pixelado-core-fake
set -eu
BIN=${1:?the frontend built with the fake core}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
export PIXELADO_CORE_CONFIG="$T/conf"
: > "$T/game.bin"
fail=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fail=1; fi; }

# seconds for N frames with the given options
run() {
    s=$(date +%s.%N)
    "$BIN" --video null --audio null --input none --frames "$1" --save-dir "$T" --log "$T/pace.log" "$T/game.bin" \
        $2 > /dev/null 2>&1
    rc=$?
    e=$(date +%s.%N)
    RUN_RC=$rc
    RUN_S=$(python3 -c "import sys; print('%.3f' % (float(sys.argv[2]) - float(sys.argv[1])))" "$s" "$e")
}

run 300 "--test-present-ms 17"
check "the blocking present (17 ms) does not slow the frame loop: 300 frames in $RUN_S s (exit $RUN_RC)" \
    '[ "$RUN_RC" = 0 ] && python3 -c "import sys; sys.exit(0 if 4.9 <= float(sys.argv[1]) <= 5.2 else 1)" "$RUN_S"'
run 300 ""
check "without the present, the same 300 frames in $RUN_S s (exit $RUN_RC)" \
    '[ "$RUN_RC" = 0 ] && python3 -c "import sys; sys.exit(0 if 4.9 <= float(sys.argv[1]) <= 5.2 else 1)" "$RUN_S"'

[ $fail = 0 ] && echo "pace: all passed" || echo "pace: FAILED"
exit $fail
