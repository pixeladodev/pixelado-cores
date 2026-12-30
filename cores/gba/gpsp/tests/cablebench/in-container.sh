#!/bin/sh
# cablebench/run.sh's half inside the arm64 container (the repository at /cores, read-only; everything built in /tmp).
set -eu
R=/cores
T=/tmp/cablebench-build
mkdir -p "$T"
J=$(nproc)

sh "$R/cores/gba/gpsp/build/fetch-sources.sh" "$T/gpsp" >/dev/null
CC=gcc CXX=g++ AR=ar PIXELADO_CORE_JOBS=$J sh "$R/cores/gba/gpsp/build/build-core.sh" "$T/gpsp" "$T/core" > /dev/null 2> "$T/core.log" ||
    { tail -30 "$T/core.log"; exit 1; }
make -s -C "$R/retro" SYS=gba NAME=gpsp CORE_LIB="$T/core/libgpsp.a" VERSION=test OUT="$T/bin" \
    DEFAULT_OPTIONS="gpsp_sound_rate=32768" LDFLAGS="-static-libgcc" > "$T/bin.log" 2>&1 || { cat "$T/bin.log"; exit 1; }
sh "$R/cores/gba/gpsp/tests/cablebench/build.sh" "$T/bench.gba" "$T/fsbench.gba"

BIN="$T/bin/pixelado-core-gpsp" ROM="$T/bench.gba" FSROM="$T/fsbench.gba" OUT=/tmp/cablebench-out \
    python3 "$R/cores/gba/gpsp/tests/cablebench/run.py"
