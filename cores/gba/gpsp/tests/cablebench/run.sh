#!/bin/sh
# The real-time cable bench on a computer with Docker, in an arm64 Linux container (native on an arm64 Mac):
# gpSP built as on the handhelds (patch 0002 included), the frontend, the bench ROM, then 2/3/4 core
# processes over TCP through a delay proxy (cores/gba/gpsp/tests/cablebench/).
#   cores/gba/gpsp/tests/cablebench/run.sh
#   PIXELADO_CORE_GPSP_GIT=/path/to/gpsp/clone cores/gba/gpsp/tests/cablebench/run.sh   (no download of gpSP)
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)          # cores/gba/gpsp/
REPO=$(CDPATH= cd -- "$ROOT/../../.." && pwd)                  # the repository
IMAGE=pixelado-cores-gba-test:1
docker image inspect "$IMAGE" >/dev/null 2>&1 ||
    docker build --platform linux/arm64 -t "$IMAGE" -f "$ROOT/tests/Dockerfile" "$ROOT/tests"
set -- -v "$REPO:/cores:ro"
if [ -n "${PIXELADO_CORE_GPSP_GIT:-}" ]; then set -- "$@" -v "$PIXELADO_CORE_GPSP_GIT:/gpsp-git:ro" -e PIXELADO_CORE_GPSP_GIT=/gpsp-git; fi
docker run --rm --platform linux/arm64 -e FS="${FS:-}" -e FS_PLAYERS="${FS_PLAYERS:-}" -e FS_DELAYS="${FS_DELAYS:-}" \
    -e FS_JITTER="${FS_JITTER:-}" -e FS_SPIKE="${FS_SPIKE:-}" -e FS_SPIKE_EVERY="${FS_SPIKE_EVERY:-}" \
    -e FS_FRAMES="${FS_FRAMES:-}" -e FRAMES="${FRAMES:-}" -e PIXELADO_CABLE_TUNE="${PIXELADO_CABLE_TUNE:-}" "$@" "$IMAGE" \
    sh /cores/cores/gba/gpsp/tests/cablebench/in-container.sh
