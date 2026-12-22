#!/bin/sh
# Regenerates src/toast_font.h from the brand's Geist Sans (needs freetype: freetype-config).
#   sh common/tools/gen_toast_font.sh [FONT.ttf]   (default: ../../../../pixelado-brand/fonts/Geist-Regular.ttf)
set -e
here=$(cd "$(dirname "$0")" && pwd)
common=$(cd "$here/.." && pwd)
font=${1:-$common/../../../../pixelado-brand/fonts/Geist-Regular.ttf}
tmp=$(mktemp -d "${TMPDIR:-/tmp}/gen-toast-font.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
cc $(freetype-config --cflags) -O1 -Wall -o "$tmp/gen_toast_font" "$here/gen_toast_font.c" $(freetype-config --libs)
"$tmp/gen_toast_font" "$font" > "$tmp/toast_font.h"
mv "$tmp/toast_font.h" "$common/src/toast_font.h"
echo "wrote $common/src/toast_font.h"
