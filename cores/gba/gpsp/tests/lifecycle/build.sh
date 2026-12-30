#!/bin/sh
# Build the lifecycle bench ROM and harness (needs arm-none-eabi-gcc and the gpSP libgpsp.a).
#   lifecycle/build.sh OUTDIR LIBCORE GPSSRC
set -eu
D=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
OUT=${1:?the output folder}
CORE=${2:?libgpsp.a}
SRC=${3:?the patched gpSP source tree}
mkdir -p "$OUT"
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
L=$(CDPATH= cd -- "$D/../linkrom" && pwd)
CC=${ARM_CC:-arm-none-eabi-gcc}
F="-mcpu=arm7tdmi -mthumb-interwork -O2 -ffreestanding -fno-builtin -nostdlib -fno-tree-loop-distribute-patterns"
$CC $F -c -o "$T/crt0.o" "$L/crt0.s"
$CC $F -mthumb -c -o "$T/life.o" "$D/life_main.c"
$CC $F -T "$L/gba.ld" -o "$T/life.elf" "$T/crt0.o" "$T/life.o" -lgcc
${ARM_OBJCOPY:-arm-none-eabi-objcopy} -O binary "$T/life.elf" "$T/life.bin"
python3 - "$T/life.bin" "$OUT/life.gba" << 'PY'
import sys
b = bytearray(open(sys.argv[1], "rb").read())
b[0xBD] = (-(sum(b[0xA0:0xBD]) + 0x19)) & 0xFF
b += b"\xff" * (-len(b) % 4096)
open(sys.argv[2], "wb").write(b)
PY
gcc -O2 -Wall -I"$SRC/libretro/libretro-common/include" -o "$OUT/harness" "$D/harness.c" "$CORE" -lstdc++ -lm
echo "lifecycle: $OUT/life.gba $OUT/harness"
