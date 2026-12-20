#!/usr/bin/env bash
# 生成麻将记分页面的按需子集字体(OFL 许可,Noto Sans CJK / 思源黑体同源)。
# 用法: FONT_SRC=/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc ./gen-fonts.sh
# 依赖: bun(bunx lv_font_conv@1.5.3)、python3、fonttools(ttc 抽脸用)。
# 同步目标: 新增/变更字体资产时须同步更新 assets/README.md 与
#           assets/fonts/mahjong-font-inventory.txt(清单文档)。
set -euo pipefail
cd "$(dirname "$0")/../.."

VER=1.5.3   # lv_font_conv 固定版本;变更须更新 assets/README.md 与 inventory
FONT_SRC="${FONT_SRC:-/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc}"

SC_OTF=""
if [[ "$FONT_SRC" == *.ttc ]]; then
    mkdir -p /tmp/opencode
    SC_OTF="$(mktemp /tmp/opencode/notosanssc-XXXXXX.otf)"
    python3 - "$FONT_SRC" "$SC_OTF" <<'EOF'
import sys
from fontTools.ttLib import TTFont
src, dst = sys.argv[1], sys.argv[2]
for i in range(8):
    try:
        f = TTFont(src, fontNumber=i, lazy=True)
    except Exception:
        break
    name = f["name"].getDebugName(4) or ""
    if "SC" in name:
        f.save(dst)
        print(f"extracted subfont #{i}: {name}", file=sys.stderr)
        sys.exit(0)
    f.close()
sys.exit("no SC subfont found")
EOF
    FONT_SRC="$SC_OTF"
fi

RANGE_20="$(python3 - <<'EOF'
# 从 main/mahjong_text.h 抽取全部唯一非 ASCII 码点,输出 0xXXXX,0xXXXX...
import re, io
src = io.open('main/mahjong_text.h', encoding='utf-8').read()
text = ''.join(re.findall(r'"([^"]*)"', src))
print(','.join(f'0x{ord(c):04X}' for c in sorted(set(text)) if ord(c) > 0x7F))
EOF
)"
echo "CJK inventory: $RANGE_20" | tee /tmp/opencode/mj-range20.txt

bunx "lv_font_conv@${VER}" --font "$FONT_SRC" \
  --range "0x20-0x7E,0xB1,${RANGE_20}" --size 20 --bpp 4 --format lvgl --no-compress \
  --lv-font-name app_font_20 --lv-include lvgl.h --output assets/fonts/app_font_20.c
bunx "lv_font_conv@${VER}" --font "$FONT_SRC" \
  --range "0x2D,0x30-0x39,0x4EB2,0x5B50,0x5206" --size 40 --bpp 4 --format lvgl --no-compress \
  --lv-font-name app_font_40 --lv-include lvgl.h --output assets/fonts/app_font_40.c

# T4/D6:全量 GB2312 昵称字体(assets/fonts/gb2312.txt = 6763 字清单)
# + ASCII 可打印区;20px,bpp 与 app_font_20 一致。昵称体积预算 ≤1.5 MB,
# 超预算时把 BPP_CJK 降为 2 重跑并在 T4 报告记录最终 bpp 与体积。
BPP_CJK=4
bunx "lv_font_conv@${VER}" --font "$FONT_SRC" \
  --range "0x20-0x7E" --symbols "$(cat assets/fonts/gb2312.txt)" \
  --size 20 --bpp "${BPP_CJK}" --format lvgl --no-compress \
  --lv-font-name app_font_cjk_20 --lv-include lvgl.h --output assets/fonts/app_font_cjk_20.c

[[ -n "$SC_OTF" ]] && rm -f "$SC_OTF"
echo "fonts generated: assets/fonts/app_font_20.c assets/fonts/app_font_40.c assets/fonts/app_font_cjk_20.c"
