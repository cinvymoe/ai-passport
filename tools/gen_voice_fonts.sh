#!/usr/bin/env bash
# Regenerate the voice UI Chinese font subsets under assets/fonts/.
#
# Source font: Noto Sans CJK SC Regular (SIL Open Font License 1.1), extracted
# from the system TTC at NOTO_CJK_TTC (default below). The source TTC/OTF is
# never committed; only the generated LVGL C fonts, character inventory,
# license, and this script are versioned.
#
# Requirements (verified in the repository development environment):
#   * python3 with fontTools (4.63.0)
#   * npx with network access for lv_font_conv@1.5.3
#
# Fixed copy is read from the VOICE_UI_TEXT_BEGIN..VOICE_UI_TEXT_END block in
# main/voice_ui.c via tools/check_voice_glyphs.py, which also verifies every
# generated size afterwards.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

SRC_TTC="${NOTO_CJK_TTC:-/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc}"
LV_FONT_CONV_VERSION="${LV_FONT_CONV_VERSION:-1.5.3}"
TMP_DIR="/tmp/voice-fonts"
OTF="$TMP_DIR/NotoSansCJKsc-Regular.otf"
OUT_DIR="assets/fonts"
SIZES=(14 16 20 28)

if [[ ! -f "$SRC_TTC" ]]; then
    echo "ERROR: Noto Sans CJK TTC not found: $SRC_TTC" >&2
    echo "Set NOTO_CJK_TTC to a NotoSansCJK-Regular.ttc path." >&2
    exit 1
fi
if ! command -v npx >/dev/null 2>&1; then
    echo "ERROR: npx is required to run lv_font_conv@${LV_FONT_CONV_VERSION}" >&2
    exit 1
fi

mkdir -p "$TMP_DIR" "$OUT_DIR"
trap 'rm -f "$OTF"' EXIT

echo "==> Extracting Noto Sans CJK SC subfont from $SRC_TTC"
python3 - "$SRC_TTC" "$OTF" <<'PY'
import sys
from fontTools.ttLib import TTCollection

src, dst = sys.argv[1], sys.argv[2]
collection = TTCollection(src)
target = None
for font in collection.fonts:
    name = font["name"]
    if name.getDebugName(1) == "Noto Sans CJK SC":
        target = font
        break
if target is None:
    raise SystemExit("ERROR: Noto Sans CJK SC subfont not found in collection")
name = target["name"]
print(f"    family={name.getDebugName(1)} style={name.getDebugName(2)}")
print(f"    version={name.getDebugName(5)}")
print(f"    copyright={name.getDebugName(0)}")
print(f"    glyphs={target['maxp'].numGlyphs}")
target.save(dst)
PY

echo "==> Extracting fixed-copy character inventory from main/voice_ui.c"
RANGES="$(python3 tools/check_voice_glyphs.py --emit-range)"
python3 tools/check_voice_glyphs.py --emit-charset "$OUT_DIR/voice_ui_charset.txt"
echo "    --range $RANGES"

for size in "${SIZES[@]}"; do
    out="$OUT_DIR/voice_font_${size}.c"
    echo "==> Generating $out (${size}px, 4bpp, uncompressed, no kerning)"
    npx --yes "lv_font_conv@${LV_FONT_CONV_VERSION}" \
        --font "$OTF" \
        --range "$RANGES" \
        --size "$size" \
        --bpp 4 \
        --format lvgl \
        --no-compress \
        --no-kerning \
        --lv-font-name "voice_font_${size}" \
        --lv-include lvgl.h \
        --output "$out"
done

echo "==> Verifying per-font glyph coverage"
python3 tools/check_voice_glyphs.py

echo "==> Generated files:"
wc -c "$OUT_DIR"/voice_font_*.c "$OUT_DIR/voice_ui_charset.txt"
