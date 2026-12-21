#!/usr/bin/env python3
"""Build the small bundled UI font from Gizlet Runtime 1's GizletSans.

Usage: python scripts/subset_font.py SOURCE_GizletSans-Regular.ttf OUTPUT.ttf

The subset contains printable ASCII, the symbols used by the UI, and every
non-ASCII character that occurs in the application's own sources.
"""
from __future__ import annotations

import sys
from pathlib import Path


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    try:
        from fontTools import subset
    except ImportError:
        print("fontTools is required: python -m pip install fonttools", file=sys.stderr)
        return 1

    root = Path(__file__).resolve().parent.parent
    source = Path(sys.argv[1])
    destination = Path(sys.argv[2])
    if not source.is_file():
        print(f"Source font not found: {source}", file=sys.stderr)
        return 1
    characters = {chr(code) for code in range(0x20, 0x7F)}
    characters.update("×°–—·…‹›→←↑↓≤≥")
    # Characters used in the staged screenshot library names.  A retail
    # handheld uses the full GizletSans font from GIZLET_FONT_DIR; this keeps
    # the small fallback complete for the listing captures as well.
    characters.update("像素时钟电子书贪吃蛇迷你计算器")
    for path in sorted((root / "src").glob("*.c")):
        if path.name == "stb_truetype.h":
            continue
        characters.update(path.read_text(encoding="utf-8"))
    characters = {ch for ch in characters if ord(ch) >= 0x20}
    text = "".join(sorted(characters))
    options = subset.Options()
    options.layout_features = ["*"]
    options.name_IDs = ["*"]
    options.name_legacy = True
    options.name_languages = ["*"]
    options.notdef_outline = True
    options.recalc_bounds = True
    options.recalc_timestamp = False
    options.hinting = True
    options.desubroutinize = False
    font = subset.load_font(str(source), options)
    subsetter = subset.Subsetter(options=options)
    subsetter.populate(text=text)
    subsetter.subset(font)
    destination.parent.mkdir(parents=True, exist_ok=True)
    subset.save_font(font, str(destination), options)
    print(f"{destination}: {destination.stat().st_size} bytes, {len(characters)} source characters")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
