#!/usr/bin/env python3
"""Capture the real Windows preview UI at 1024x768 into store/screenshot-*.png.

The staged files in .capture/mrp/app240320 are empty placeholders, only so
the real library view has filenames to show.  They never enter the package.
"""
from __future__ import annotations

import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
import dev  # noqa: E402

SHOTS = [
    ("library", "screenshot-1-library.png"),
    ("menu", "screenshot-2-menu.png"),
    ("display", "screenshot-3-display.png"),
    ("mapping", "screenshot-4-mapping.png"),
    ("home", "screenshot-5-home.png"),
    ("picker", "screenshot-6-picker.png"),
    ("program_menu", "screenshot-7-program-menu.png"),
    ("text_edit", "screenshot-8-text-input.png"),
]
DEMO_FILES = {
    "2048.mrp": 96_256,
    "像素时钟.mrp": 184_320,
    "电子书.mrp": 1_245_184,
    "贪吃蛇.mrp": 327_680,
    "迷你计算器.mrp": 143_360,
}


def main() -> int:
    try:
        from PIL import Image
    except ImportError:
        print("Pillow is required to convert captures: python -m pip install Pillow", file=sys.stderr)
        return 1
    exe = dev.compile_preview()
    capture_root = ROOT / ".capture"
    mrp_dir = capture_root / "mrp"
    shots = capture_root / "shots"
    mrp_dir.mkdir(parents=True, exist_ok=True)
    shots.mkdir(parents=True, exist_ok=True)
    library_dir = mrp_dir / "app240320"
    library_dir.mkdir(parents=True, exist_ok=True)
    store = ROOT / "store"
    store.mkdir(exist_ok=True)
    for name, size in DEMO_FILES.items():
        path = library_dir / name
        with path.open("wb") as stream:
            stream.truncate(size)
    env = os.environ.copy()
    for scenario, target_name in SHOTS:
        command = [
            str(exe), "--size", "1024x768", "--root", str(mrp_dir),
            "--capture-dir", str(shots), "--scenario", scenario,
        ]
        print("+", " ".join(command), flush=True)
        result = subprocess.run(command, cwd=str(ROOT), env=env)
        if result.returncode != 0:
            return result.returncode
        bmp = shots / f"{scenario}.bmp"
        with Image.open(bmp) as image:
            if image.size != (1024, 768):
                raise SystemExit(f"Unexpected capture size {image.size} for {scenario}")
            image.convert("RGB").save(store / target_name, optimize=True)
        print(f"  -> {store / target_name}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
