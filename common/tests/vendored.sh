#!/bin/sh
# The DS core vendors byte copies of common's toast, fdq and hud sources (cores/nds/bananads/patches, src/pixelado/).
# This checks a patched DS tree against common: usage  sh tests/vendored.sh DIR  where DIR is the DS src/pixelado.
# Without DIR (make test VENDORED=...) nothing is checked and that is said.
if [ -z "$1" ]; then
    echo "vendored: not checked (no VENDORED=<DS src/pixelado> given)"
    exit 0
fi
here=$(cd "$(dirname "$0")/.." && pwd)
status=0
for f in toast.c fdq.c hud.c; do
    if ! cmp -s "$here/src/$f" "$1/$f"; then echo "FAIL vendored: $1/$f differs from common/src/$f"; status=1; fi
done
for f in toast.h fdq.h hud.h; do
    if ! cmp -s "$here/include/pixelado/$f" "$1/$f"; then echo "FAIL vendored: $1/$f differs from common/include/pixelado/$f"; status=1; fi
done
if [ -e "$1/toast_font.h" ]; then echo "FAIL vendored: $1/toast_font.h must be gone"; status=1; fi
[ $status = 0 ] && echo "vendored: the DS copies are identical to common"
exit $status
