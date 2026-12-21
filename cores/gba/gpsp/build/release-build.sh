#!/bin/bash
# Build pixelado-core-gpsp for the handhelds (aarch64, BananaOS): gpSP as a static libretro core (build/build-core.sh)
# linked into the frontend (retro/, with common/). Runs in Debian trixie (amd64): see build/build.sh, which starts it in
# Docker with this repository at /cores.
#
# gpSP's sources go to /tmp/vmac-gba/src (fetched there if they are not): that path, and /cores, are mapped away in
# the binary, and keeping them fixed is what makes the build reproducible. The binary is stripped and its sha256
# checked against binary_sha in cores/gba/gpsp/manifest; PIXELADO_CORE_DRAFT=1 keeps one whose sha differs (a change being tried).
# PIXELADO_CORE_TARGET=muos builds the muOS core for the H700 (RG34XXSP, RG40XXH; Cortex-A53, ARMv8.0): cortex-a53 with no
# LSE atomics, fbdev and no KMS, in bananads-build:arm64 (the DS core's arm64 image with the clang shim). It goes to
# dist/pixelado-core-gpsp-muos with its own sha file; its sha is not in ./manifest (the manifest pins BananaOS's).
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)      # cores/gba/gpsp/
REPO=$(CDPATH= cd -- "$ROOT/../../.." && pwd)           # the repository
man() { sed -n "s/^$1=//p" "$ROOT/manifest" | head -n 1 | tr -d '\r'; }
WANT=$(man binary_sha)
VER=$(man version)
SRC=/tmp/vmac-gba/src
B=/tmp/vmac-gba/build
_NCPU=$(getconf _NPROCESSORS_ONLN 2>/dev/null || nproc 2>/dev/null || echo 1)
JOBS=${PIXELADO_CORE_JOBS:-$(( _NCPU * 8 / 10 > 0 ? _NCPU * 8 / 10 : 1 ))}
DRAFT=${PIXELADO_CORE_DRAFT:-}
TARGET=${PIXELADO_CORE_TARGET:-}
case "$TARGET" in
    muos) CPU=cortex-a53; KMS=0; FBDEV=1; MUOS=1; OUT_NAME=pixelado-core-gpsp-muos; ATOMICS="-mno-outline-atomics" ;;
    "")   CPU=cortex-a55; KMS=1; FBDEV=0; MUOS=0; OUT_NAME=pixelado-core-gpsp;      ATOMICS="" ;;
    *) echo "release-build: PIXELADO_CORE_TARGET is muos or empty, not '$TARGET'" >&2; exit 1 ;;
esac

if ! command -v make >/dev/null 2>&1 || ! command -v patch >/dev/null 2>&1 || ! command -v curl >/dev/null 2>&1; then
    export DEBIAN_FRONTEND=noninteractive
    apt-get update
    apt-get install -y --no-install-recommends ca-certificates curl xz-utils tar git make patch python3 dpkg-dev
fi

# --- the toolchain: Bootlin aarch64 glibc stable-2025.08-1, the DS core's (cached in /opt when it is mounted) ---
BOOTLIN_NAME=aarch64--glibc--stable-2025.08-1
BOOTLIN_SHA256=dfb47eee874eef9e8a7fc042eee4e0a183f444b6bcde6a82fef8f009918389c9
TC=${PIXELADO_CORE_BOOTLIN:-/opt/$BOOTLIN_NAME}
SHIM=/usr/local/lib/aarch64-gcc-shim.sh
SHIM_TC=
if [ "$TARGET" = muos ] && [ -x "$SHIM" ]; then
    # The arm64 image (bananads-build:arm64): a Bootlin GCC doesn't run on an arm64 host, so the image's shim (clang and lld
    # against the same Bootlin sysroot, which the image carries) stands behind Bootlin's names in a folder of the cache. The
    # BananaOS build (x86_64 Bootlin GCC) never takes this branch. Binaries are not the same bytes as the GCC ones.
    IMG=/workspace/bananads-lan-test/$BOOTLIN_NAME
    TC=/opt/clang-shim-$BOOTLIN_NAME
    SHIM_TC=1
    mkdir -p "$TC/bin" "$TC/aarch64-buildroot-linux-gnu"
    ln -sfn "$IMG/aarch64-buildroot-linux-gnu/sysroot" "$TC/aarch64-buildroot-linux-gnu/sysroot"
    for t in gcc g++; do ln -sfn "$SHIM" "$TC/bin/aarch64-linux-$t.br_real"; ln -sfn "$SHIM" "$TC/bin/aarch64-linux-$t"; done
    ln -sfn /usr/bin/aarch64-linux-gnu-ar "$TC/bin/aarch64-linux-ar"
    ln -sfn /usr/bin/aarch64-linux-gnu-ar "$TC/bin/aarch64-linux-gcc-ar"
    ln -sfn /usr/bin/aarch64-linux-gnu-ranlib "$TC/bin/aarch64-linux-ranlib"
    ln -sfn /usr/bin/aarch64-linux-gnu-ranlib "$TC/bin/aarch64-linux-gcc-ranlib"
    ln -sfn /usr/bin/aarch64-linux-gnu-nm "$TC/bin/aarch64-linux-nm"
    ln -sfn /usr/bin/aarch64-linux-gnu-nm "$TC/bin/aarch64-linux-gcc-nm"
    ln -sfn /usr/bin/aarch64-linux-gnu-objdump "$TC/bin/aarch64-linux-objdump"
    ln -sfn /usr/bin/aarch64-linux-gnu-readelf "$TC/bin/aarch64-linux-readelf"
    ln -sfn /usr/bin/aarch64-linux-gnu-strip "$TC/bin/aarch64-linux-strip"
    ln -sfn /usr/bin/aarch64-linux-gnu-objcopy "$TC/bin/aarch64-linux-objcopy"
elif [ ! -x "$TC/bin/aarch64-linux-gcc" ]; then
    mkdir -p /opt
    curl -fsSLo /tmp/bootlin.tar.xz \
        "https://toolchains.bootlin.com/downloads/releases/toolchains/aarch64/tarballs/$BOOTLIN_NAME.tar.xz"
    echo "$BOOTLIN_SHA256  /tmp/bootlin.tar.xz" | sha256sum -c -
    tar -xJf /tmp/bootlin.tar.xz -C /opt
    rm -f /tmp/bootlin.tar.xz
fi
SYS=$TC/aarch64-buildroot-linux-gnu/sysroot
# (.br_real, not Buildroot's wrapper: the wrapper adds flags of its own; the DS build may have put a script there
# that pins -flto=auto, which only matters with LTO, unused here)
CC="$TC/bin/aarch64-linux-gcc.br_real --sysroot=$SYS"
CXX="$TC/bin/aarch64-linux-g++.br_real --sysroot=$SYS"
AR=$TC/bin/aarch64-linux-ar
STRIP=$TC/bin/aarch64-linux-strip
READELF=$TC/bin/aarch64-linux-readelf
OBJDUMP=$TC/bin/aarch64-linux-objdump

# libdrm and alsa: the console's shared libraries (Debian's arm64 headers and .so to link against), as the DS core
DRM_VER=2.4.124-2
ALSA_VER=1.2.14-1+deb13u1
if [ ! -f "$SYS/usr/include/alsa/asoundlib.h" ] || { [ "$KMS" = 1 ] && [ ! -f "$SYS/usr/include/xf86drm.h" ]; }; then
    dpkg --add-architecture arm64
    apt-get update
    debs=/tmp/pixelado-core-debs; rm -rf "$debs"; mkdir -p "$debs"
    (cd "$debs" && apt-get download "libdrm2:arm64=${DRM_VER}" "libdrm-dev:arm64=${DRM_VER}" \
        "libasound2t64:arm64=${ALSA_VER}" "libasound2-dev:arm64=${ALSA_VER}")
    for deb in "$debs"/*.deb; do dpkg-deb -x "$deb" "$SYS"; done
    for name in libdrm.so libasound.so; do ln -sfn "aarch64-linux-gnu/$name" "$SYS/usr/lib/$name"; done
fi

# --- gpSP ---
[ -f "$SRC/Makefile.common" ] || sh "$ROOT/build/fetch-sources.sh" "$SRC"
[ ! -e "$SRC/.pixelado-patched" ] || { echo "$SRC already has the layers: fetch the sources again" >&2; exit 1; }
rm -rf "$B"
mkdir -p "$B"
if [ "$TARGET" = muos ]; then
    CC="$CC" CXX="$CXX" AR="$AR" PIXELADO_CORE_JOBS=$JOBS EXTRA_CFLAGS="-mcpu=$CPU $ATOMICS" \
        sh "$ROOT/build/build-core.sh" "$SRC" "$B/core" > /dev/null
else
    CC="$CC" CXX="$CXX" AR="$AR" PIXELADO_CORE_JOBS=$JOBS EXTRA_CFLAGS="-mcpu=cortex-a55" \
        sh "$ROOT/build/build-core.sh" "$SRC" "$B/core" > /dev/null
fi

# --- the frontend, with gpSP in it ---
# (the build's option defaults: gpSP's sound at 32768 Hz, the GBA's own rate, which ALSA's plug converts)
if [ "$TARGET" = muos ]; then
    make -C "$REPO/retro" SYS=gba NAME=gpsp VERSION="$VER" OUT="$B/bin" CORE_LIB="$B/core/libgpsp.a" \
        CC="$CC" OPT="-O2 -mcpu=$CPU" DEFAULT_OPTIONS="gpsp_sound_rate=32768" \
        CFLAGS="-fPIE -D_FORTIFY_SOURCE=1 -fno-ident -Wno-format-truncation $ATOMICS" \
        LDFLAGS="-L$SYS/usr/lib -L$SYS/usr/lib/aarch64-linux-gnu -pie -Wl,-z,relro -Wl,--build-id=none -static-libgcc" \
        KMS=$KMS ALSA=1 EVDEV=1 FBDEV=$FBDEV MUOS=$MUOS
else
    make -C "$REPO/retro" SYS=gba NAME=gpsp VERSION="$VER" OUT="$B/bin" CORE_LIB="$B/core/libgpsp.a" \
        CC="$CC" OPT="-O2 -mcpu=cortex-a55" DEFAULT_OPTIONS="gpsp_sound_rate=32768" \
        DRM_CFLAGS="-I$SYS/usr/include/libdrm" DRM_LIBS="-ldrm" \
        CFLAGS="-fPIE -D_FORTIFY_SOURCE=1 -fno-ident -Wno-format-truncation" \
        LDFLAGS="-L$SYS/usr/lib -L$SYS/usr/lib/aarch64-linux-gnu -pie -Wl,-z,relro -Wl,--build-id=none -static-libgcc" \
        KMS=1 ALSA=1 EVDEV=1
fi
"$STRIP" --remove-section=.comment --remove-section=.note --strip-unneeded -o "$B/pixelado-core-gpsp" "$B/bin/pixelado-core-gpsp"
if "$READELF" -d "$B/pixelado-core-gpsp" | grep -q 'libstdc++\|libgcc_s'; then
    echo "stopped: libstdc++ or libgcc_s is a shared dependency" >&2; exit 1
fi
echo "needs: $("$READELF" -d "$B/pixelado-core-gpsp" | sed -n 's/.*Shared library: \[\(.*\)\]/\1/p' | tr '\n' ' ')"
got=$(sha256sum "$B/pixelado-core-gpsp" | awk '{print $1}')
mkdir -p "$ROOT/dist"
if [ "$TARGET" = muos ]; then
    # The H700 is a Cortex-A53: an LSE atomic (casal, ldaddal, swpal, ldapr...) is a SIGILL. Our code is built with
    # -mno-outline-atomics; LSE inside libgcc's __aarch64_* outline-atomics helpers is allowed (they check HWCAP at run time).
    LSE_RE='[[:space:]](cas[a-z]*|ldadd[a-z]*|ldclr[a-z]*|ldeor[a-z]*|ldset[a-z]*|swp[a-z]*|stadd[a-z]*|stclr[a-z]*|steor[a-z]*|stset[a-z]*|ldapr[a-z]*)[[:space:]]'
    FUNCS=$("$OBJDUMP" -d "$B/bin/pixelado-core-gpsp" | awk -v re="$LSE_RE" '/^[0-9a-f]+ </{f=$2} $0 ~ re {print f}' | sort | uniq -c)
    echo "lse functions (count, symbol):" >&2; printf '%s\n' "$FUNCS" >&2
    if printf '%s\n' "$FUNCS" | grep -v '<__aarch64_' | grep -q '<'; then
        echo "stopped: LSE atomics outside libgcc's helpers (the H700 is Cortex-A53)" >&2; exit 1
    fi
    cp "$B/pixelado-core-gpsp" "$ROOT/dist/$OUT_NAME"
    echo "$got  $OUT_NAME" > "$ROOT/dist/$OUT_NAME.sha256"
    echo "dist/$OUT_NAME  $got  (target muos: cortex-a53, FBDEV, no KMS; not in ./manifest)"
    exit 0
fi
if [ "$got" != "$WANT" ]; then
    echo "binary sha is $got" >&2
    echo "manifest wants $WANT" >&2
    if [ "$DRAFT" != 1 ]; then echo "stopped: this is not the binary in cores/gba/gpsp/manifest (PIXELADO_CORE_DRAFT=1 keeps it)" >&2; exit 1; fi
    echo "draft: kept anyway" >&2
fi
cp "$B/pixelado-core-gpsp" "$ROOT/dist/pixelado-core-gpsp"
echo "$got  pixelado-core-gpsp" > "$ROOT/dist/pixelado-core-gpsp.sha256"
echo "dist/pixelado-core-gpsp  $got"
