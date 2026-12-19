#!/usr/bin/env python3
"""Per-font glyph coverage check for the voice UI Chinese font subset.

`tools/check_glyphs.py` checks the union of all bundled fonts and scans every
literal in `main/`. This check is stricter and narrower:

* Required code points are printable ASCII (0x20..0x7E) plus every non-ASCII
  code point in the fixed-copy block between `VOICE_UI_TEXT_BEGIN` and
  `VOICE_UI_TEXT_END` in `main/voice_ui.c`.
* Every generated font (`voice_font_14/16/20/28.c`) must contain every required
  code point, so a widget cannot pick a size that silently lacks a glyph.
* The same extraction drives `tools/gen_voice_fonts.sh` (`--emit-range` and
  `--emit-charset`), keeping the generated subset and the check in lockstep.

Exit status is 0 on PASS (or after emitting), 1 on missing glyphs / errors.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from check_glyphs import FontError, decode_literal, font_codepoints  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / "main" / "voice_ui.c"
FONT_DIR = ROOT / "assets" / "fonts"
FONT_SIZES = (14, 16, 20, 28)
TEXT_BEGIN = "// >>> VOICE_UI_TEXT_BEGIN"
TEXT_END = "// <<< VOICE_UI_TEXT_END"
STRING_LITERAL_RE = re.compile(r'"((?:\\.|[^"\\])*)"')


def fixed_literals(source_text: str) -> list[str]:
    """Return the string literal bodies inside the fixed-copy block."""
    lines = source_text.splitlines()
    start = None
    end = None
    for index, line in enumerate(lines):
        if TEXT_BEGIN in line:
            start = index + 1
        elif TEXT_END in line:
            end = index
            break
    if start is None or end is None or end <= start:
        raise ValueError(
            f"{SOURCE.relative_to(ROOT)}: fixed-copy block {TEXT_BEGIN!r}..{TEXT_END!r} not found"
        )
    literals: list[str] = []
    for line in lines[start:end]:
        literals.extend(STRING_LITERAL_RE.findall(line))
    if not literals:
        raise ValueError(f"{SOURCE.relative_to(ROOT)}: fixed-copy block has no string literals")
    return literals


def required_codepoints(source_text: str) -> list[int]:
    points: set[int] = set(range(0x20, 0x7F))
    for body in fixed_literals(source_text):
        points.update(decode_literal(body))
    return sorted(points)


def range_argument(points: list[int]) -> str:
    """Format code points as an `lv_font_conv --range` argument."""
    parts: list[str] = []
    ascii_points = [cp for cp in points if cp <= 0x7E]
    if ascii_points:
        # Printable ASCII is contiguous; fall back to singles if that changes.
        if ascii_points == list(range(0x20, 0x7F)):
            parts.append("0x20-0x7E")
        else:
            parts.extend(f"0x{cp:02X}" for cp in ascii_points)
    parts.extend(f"0x{cp:04X}" for cp in points if cp > 0x7E)
    return ",".join(parts)


def write_charset(path: Path, points: list[int]) -> None:
    lines = [
        "# Voice UI fixed-copy character inventory",
        "# Source: main/voice_ui.c block VOICE_UI_TEXT_BEGIN..VOICE_UI_TEXT_END",
        "# Printable ASCII U+0020..U+007E is always included.",
        "# Non-ASCII code points:",
    ]
    for cp in points:
        if cp > 0x7E:
            lines.append(f"U+{cp:04X}\t{chr(cp)}")
    lines.append("")
    lines.append(f"# Total required code points: {len(points)}")
    lines.append(f"# Non-ASCII code points: {sum(1 for cp in points if cp > 0x7E)}")
    lines.append("")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(lines), encoding="utf-8")


def check_fonts(points: list[int]) -> int:
    required = set(points)
    missing_any = False
    fonts_checked = 0
    for size in FONT_SIZES:
        path = FONT_DIR / f"voice_font_{size}.c"
        name = path.name
        if not path.is_file():
            print(f"ERROR: missing generated font {path.relative_to(ROOT)}", file=sys.stderr)
            return 1
        try:
            available = font_codepoints(path.read_text(encoding="utf-8"), name)
        except FontError as error:
            print(f"ERROR: {error}", file=sys.stderr)
            return 1
        if available is None:
            print(f"ERROR: {path.relative_to(ROOT)} does not define an LVGL font", file=sys.stderr)
            return 1
        fonts_checked += 1
        missing = sorted(required - available)
        if missing:
            missing_any = True
            print(f"FAIL voice_font_{size}: {len(missing)} missing code point(s)")
            for cp in missing:
                print(f"  U+{cp:04X} '{chr(cp)}'")
        else:
            print(f"PASS voice_font_{size}: {len(required)} required code points covered")
    if missing_any:
        print(f"Voice glyph coverage: FAIL ({fonts_checked} font file(s) checked)")
        return 1
    print(
        f"Voice glyph coverage: PASS ({len(required)} required code points, "
        f"{sum(1 for cp in required if cp > 0x7E)} non-ASCII, {fonts_checked} font files)"
    )
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--source", type=Path, default=SOURCE, help="C source with fixed-copy block")
    parser.add_argument("--emit-range", action="store_true",
                        help="print the lv_font_conv --range argument and exit")
    parser.add_argument("--emit-charset", type=Path, metavar="PATH",
                        help="write the character inventory file and exit")
    args = parser.parse_args()

    try:
        source_text = args.source.read_text(encoding="utf-8")
        points = required_codepoints(source_text)
    except (OSError, ValueError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        return 1

    if args.emit_range:
        print(range_argument(points))
        return 0
    if args.emit_charset is not None:
        try:
            write_charset(args.emit_charset, points)
        except OSError as error:
            print(f"ERROR: {error}", file=sys.stderr)
            return 1
        print(f"Wrote {args.emit_charset} ({len(points)} code points, "
              f"{sum(1 for cp in points if cp > 0x7E)} non-ASCII)")
        return 0
    return check_fonts(points)


if __name__ == "__main__":
    raise SystemExit(main())
