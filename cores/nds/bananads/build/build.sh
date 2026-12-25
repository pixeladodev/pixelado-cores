#!/bin/bash
# Build the DS core (pixelado-core-bananads) from a computer with Docker (macOS or Linux), then pack it.
#   build/build.sh                 # dist/pixelado-core-bananads, dist/pixelado-core-bananads-<version>.zip
#   PIXELADO_CORE_DRAFT=1 build/build.sh   # keep a binary whose sha is not ./manifest's (a change being tried)
#   PIXELADO_CORE_TARGET=muos build/build.sh   # the muOS build (Cortex-A53, fbdev, no KMS): dist/pixelado-core-bananads-muos
# Optional, to build without downloading what is already on this computer:
#   PIXELADO_CORE_SUPERDRASTIC_GIT  a SuperDrastic clone that has the pinned commit
#   PIXELADO_CORE_MELONDS_TREE      melonDS at the pinned commit
#   PIXELADO_CORE_TOOLCHAIN_CACHE   a folder kept between builds for /opt (the toolchain, libdrm, alsa, libenet);
#                             default .cache/toolchain in this repo
#   PIXELADO_CORE_IMAGE             the Docker image (default debian:trixie-slim; one with cmake, ninja and
#                             patch already in it skips apt)
#   PIXELADO_CORE_JOBS / PIXELADO_CORE_CPUS
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)          # cores/nds/bananads/
command -v docker >/dev/null 2>&1 || { echo "build: Docker is needed" >&2; exit 1; }
# Both targets (BananaOS and PIXELADO_CORE_TARGET=muos) build in a linux/amd64 container (debian:trixie-slim): the
# x86_64 Bootlin GCC runs there, so the bytes don't depend on the computer's architecture (see release-build.sh).
PLATFORM=linux/amd64; IMAGE_DEFAULT=debian:trixie-slim; CACHE_DEFAULT=$ROOT/.cache/toolchain
CACHE=${PIXELADO_CORE_TOOLCHAIN_CACHE:-$CACHE_DEFAULT}
SRC=$ROOT/.cache/src
IMAGE=${PIXELADO_CORE_IMAGE:-$IMAGE_DEFAULT}
NCPU=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)
JOBS=${PIXELADO_CORE_JOBS:-$(( NCPU * 8 / 10 > 0 ? NCPU * 8 / 10 : 1 ))}
CPUS=${PIXELADO_CORE_CPUS:-$JOBS}
mkdir -p "$CACHE"

# On Linux the container writes dist/ and the sources as root. Hand them back to this user, so package.sh can write the zip
# and the next build (the other target, or one after a failure) can replace the sources. Docker Desktop on a Mac maps
# ownership already: nothing to do there.
own() {
    for d in "$ROOT/dist" "$SRC"; do
        [ -d "$d" ] && [ -n "$(find "$d" ! -user "$(id -u)" -print -quit)" ] || continue
        docker run --rm --platform "$PLATFORM" -v "$d:/own" "$IMAGE" chown -R "$(id -u):$(id -g)" /own
    done
}
own
sh "$ROOT/build/fetch-sources.sh" "$SRC"
docker run --rm --platform "$PLATFORM" --cpus="$CPUS" \
    -e PIXELADO_CORE_JOBS="$JOBS" -e PIXELADO_CORE_DRAFT="${PIXELADO_CORE_DRAFT:-}" -e PIXELADO_CORE_UNSTRIPPED="${PIXELADO_CORE_UNSTRIPPED:-}" \
    -e PIXELADO_CORE_TARGET="${PIXELADO_CORE_TARGET:-}" \
    -v "$ROOT:/core" -v "$CACHE:/opt" -v "$SRC:/tmp/vmac/src" -w /core \
    "$IMAGE" bash build/release-build.sh
# the DS core carries copies of common's toast, fd and HUD sources: they must be common's own bytes
sh "$ROOT/../../../common/tests/vendored.sh" "$SRC/bananads/src/pixelado"
own
# PIXELADO_CORE_TARGET=muos: dist/pixelado-core-bananads-muos is the whole product (not packed; its sha is binary_sha_muos)
[ -z "${PIXELADO_CORE_TARGET:-}" ] || exit 0
"$ROOT/build/package.sh"
