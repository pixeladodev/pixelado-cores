#!/bin/sh
# Regenerates src/hud_font.h from Pixelify Sans Medium (SIL OFL 1.1; needs freetype: freetype-config). The font is not
# in this repository: give its path.
#   sh common/tools/gen_hud_font.sh FONT.ttf [ROWS]   (ROWS: the cap height of the baked glyphs, 13 is the HUD's size)
set -e
font=${1:?usage: gen_hud_font.sh FONT.ttf [ROWS]}
rows=${2:-13}
here=$(cd "$(dirname "$0")" && pwd)
common=$(cd "$here/.." && pwd)
sha=$(shasum -a 256 "$font" | cut -d' ' -f1)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/gen-hud-font.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
cc $(freetype-config --cflags) -O1 -Wall -o "$tmp/gen_hud_font" "$here/gen_hud_font.c" $(freetype-config --libs)
"$tmp/gen_hud_font" "$font" "$rows" "$sha" > "$tmp/hud_font.h"
mv "$tmp/hud_font.h" "$common/src/hud_font.h"
echo "wrote $common/src/hud_font.h ($rows rows, font sha256 $sha)"
