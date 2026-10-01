#!/usr/bin/env python3
"""Font glyph coverage contract for the mahjong page (task T6b).

Every non-ASCII codepoint in the MJT_* strings of main/mahjong_text.h must be
covered by the generated app_font_20; the big-number font app_font_40 must
cover minus, digits and the 亲/子/分 glyphs. Coverage is parsed from the
lv_font_conv output (cmaps: FORMAT0_TINY ranges + SPARSE_TINY unicode lists,
whose entries are offsets relative to range_start).
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]

TEXT_HEADER = "main/mahjong_text.h"
FONT_20 = "assets/fonts/app_font_20.c"
FONT_40 = "assets/fonts/app_font_40.c"
FONT_CJK = "assets/fonts/app_font_cjk_20.c"
GB2312_LIST = "assets/fonts/gb2312.txt"
FONT_40_REQUIRED = [0x2D, *range(0x30, 0x3A), 0x4EB2, 0x5B50, 0x5206]


def read(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(encoding="utf-8")


def text_codepoints(source: str) -> set[int]:
    """All codepoints appearing in string literals of mahjong_text.h."""
    literals = re.findall(r'"([^"]*)"', source)
    return {ord(char) for literal in literals for char in literal}


def font_coverage(source: str) -> set[int]:
    """Codepoints covered by an lv_font_conv --format lvgl output file."""
    covered: set[int] = set()
    lists: dict[str, list[int]] = {}
    for match in re.finditer(r"unicode_list_(\d+)\[\]\s*=\s*\{([^}]*)\}", source):
        name = f"unicode_list_{match.group(1)}"
        values = [int(token.strip(), 0) for token in match.group(2).split(",") if token.strip()]
        lists[name] = values
    for match in re.finditer(
        r"\.range_start\s*=\s*(\d+)\s*,\s*\.range_length\s*=\s*(\d+)\s*,"
        r".*?\.unicode_list\s*=\s*(NULL|unicode_list_\d+)",
        source,
        re.DOTALL,
    ):
        range_start = int(match.group(1))
        range_length = int(match.group(2))
        unicode_list = match.group(3)
        if unicode_list == "NULL":
            covered.update(range(range_start, range_start + range_length))
        else:
            covered.update(range_start + value for value in lists[unicode_list])
    if not covered:
        raise AssertionError(f"no cmaps parsed from {FONT_20!r}/{FONT_40!r} source")
    return covered


class MahjongFontCoverage(unittest.TestCase):
    def test_required_codepoints_covered_by_font_20(self):
        """页面必需集 = MJT_* 文案码点 + ASCII 可打印区 0x20-0x7E
        (页面用 ASCII 装饰符 <>+/ 与运行时数字/昵称,均为 app_font_20 渲染)。"""
        text = text_codepoints(read(TEXT_HEADER))
        required = text | set(range(0x20, 0x7F))
        missing = sorted(cp for cp in required if cp not in font_coverage(read(FONT_20)))
        self.assertEqual(
            missing, [], f"app_font_20 missing codepoints: "
            + ", ".join(f"0x{cp:04X}" for cp in missing)
        )

    def test_big_font_covers_minus_digits_and_units(self):
        covered = font_coverage(read(FONT_40))
        missing = [cp for cp in FONT_40_REQUIRED if cp not in covered]
        self.assertEqual(
            missing, [], f"app_font_40 missing codepoints: "
            + ", ".join(f"0x{cp:04X}" for cp in missing)
        )

    def gb2312_codepoints(self) -> set[int]:
        """assets/fonts/gb2312.txt:每行一个 GB2312 汉字(6763 字清单)。"""
        chars: set[int] = set()
        for line in read(GB2312_LIST).splitlines():
            if line:
                assert len(line) == 1, f"gb2312.txt 行非单字: {line!r}"
                chars.add(ord(line))
        return chars

    def test_cjk_font_covers_gb2312_and_ascii(self):
        """T4/D6:app_font_cjk_20 cmap ⊇ gb2312.txt ∪ ASCII 0x20-0x7E,
        且不含 CJK 区间/ASCII 之外的码点(生成管线无越界字形)。
        R3 的运行时判据是字体 cmap 本身:允许字体含 GB2312 之外、
        URO 区间之内的字形(源字体多对一 cmap 反查所致),两向夹逼。"""
        expected = self.gb2312_codepoints() | set(range(0x20, 0x7F))
        covered = font_coverage(read(FONT_CJK))
        missing = sorted(expected - covered)
        self.assertEqual(
            missing, [], f"app_font_cjk_20 missing codepoints: "
            + ", ".join(f"0x{cp:04X}" for cp in missing)
        )
        stray = sorted(cp for cp in covered
                       if cp >= 0x7F and not (0x4E00 <= cp <= 0x9FFF))
        self.assertEqual(
            stray, [], f"app_font_cjk_20 stray codepoints outside ASCII/CJK: "
            + ", ".join(f"0x{cp:04X}" for cp in stray)
        )


if __name__ == "__main__":
    unittest.main()
