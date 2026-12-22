#!/bin/sh
# Regenerates src/hud_font.h from the brand's Geist Pixel Square (needs freetype: freetype-config).
#   sh common/tools/gen_hud_font.sh [FONT.ttf]      (default: ../pixelado-brand/fonts/GeistPixel-Square.ttf)
set -e
here=$(cd "$(dirname "$0")" && pwd)
common=$(cd "$here/.." && pwd)
font=${1:-$common/../../pixelado-brand/fonts/GeistPixel-Square.ttf}
tmp=$(mktemp -d "${TMPDIR:-/tmp}/gen-hud-font.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
cc $(freetype-config --cflags) -O1 -Wall -o "$tmp/gen_hud_font" "$here/gen_hud_font.c" $(freetype-config --libs)
"$tmp/gen_hud_font" "$font" > "$tmp/hud_font.h"
mv "$tmp/hud_font.h" "$common/src/hud_font.h"
echo "wrote $common/src/hud_font.h"
