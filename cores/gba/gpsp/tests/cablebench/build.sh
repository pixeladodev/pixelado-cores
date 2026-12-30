#!/bin/sh
# Build the cable bench ROMs (needs arm-none-eabi-gcc; cores/gba/gpsp/tests/run.sh has it in its Docker image).
#   cores/gba/gpsp/tests/cablebench/build.sh OUT.gba [FSOUT.gba]
# OUT is the seq/echo bench (main.c); FSOUT, when given, is the Four Swords-like bench (fs_main.c).
set -eu
D=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
L=$(CDPATH= cd -- "$D/../linkrom" && pwd)
OUT=${1:?the ROM to write}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
CC=${ARM_CC:-arm-none-eabi-gcc}
F="-mcpu=arm7tdmi -mthumb-interwork -O2 -ffreestanding -fno-builtin -nostdlib -fno-tree-loop-distribute-patterns"
$CC $F -c -o "$T/crt0.o" "$L/crt0.s"

build_one() {
    $CC $F -mthumb -c -o "$T/main.o" "$1"
    $CC $F -T "${3:-$L/gba.ld}" -o "$T/rom.elf" "$T/crt0.o" "$T/main.o" -lgcc
    ${ARM_OBJCOPY:-arm-none-eabi-objcopy} -O binary "$T/rom.elf" "$T/rom.bin"
    python3 - "$T/rom.bin" "$2" << 'PY'
import sys
b = bytearray(open(sys.argv[1], "rb").read())
b[0xBD] = (-(sum(b[0xA0:0xBD]) + 0x19)) & 0xFF
b += b"\xff" * (-len(b) % 4096)
open(sys.argv[2], "wb").write(b)
PY
    echo "cablebench: $2 ($(wc -c < "$2") bytes)"
}

build_one "$D/main.c" "$OUT"
if [ $# -ge 2 ]; then
    build_one "$D/fs_main.c" "$2" "$D/fs.ld"
fi
