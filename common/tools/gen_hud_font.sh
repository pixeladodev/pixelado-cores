#!/bin/sh
# Regenerates src/hud_font.h from the brand's Geist Pixel Square (needs freetype: freetype-config).
#   sh common/tools/gen_hud_font.sh [FONT.ttf] [ROWS]   (default font: ../pixelado-brand/fonts/GeistPixel-Square.ttf;
#   ROWS: the cap height of the baked glyphs, 19 = the design's own grid, the HUD's current size is 13)
set -e
here=$(cd "$(dirname "$0")" && pwd)
common=$(cd "$here/.." && pwd)
font=${1:-$common/../../pixelado-brand/fonts/GeistPixel-Square.ttf}
rows=${2:-13}
tmp=$(mktemp -d "${TMPDIR:-/tmp}/gen-hud-font.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
cc $(freetype-config --cflags) -O1 -Wall -o "$tmp/gen_hud_font" "$here/gen_hud_font.c" $(freetype-config --libs)
"$tmp/gen_hud_font" "$font" "$rows" > "$tmp/hud_font.h"
mv "$tmp/hud_font.h" "$common/src/hud_font.h"
echo "wrote $common/src/hud_font.h ($rows rows)"
