#!/usr/bin/env python3
"""Generate the original EasyMrp Store icon and 16:9 cover.

The screen inside the cover is the real, captured program menu screenshot.
Run scripts/capture_screenshots.py first.  A Gizlet Sans font directory can be
passed with --font-dir (defaults to the parent workspace's extracted Runtime 1).
"""
from __future__ import annotations

import argparse
import math
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = Path(__file__).resolve().parent.parent
STORE = ROOT / "store"
PARENT = ROOT.parent

COL_BG_TOP = (7, 16, 30)
COL_BG_BOTTOM = (15, 35, 60)
COL_AMBER = (255, 184, 77)
COL_AMBER_LIGHT = (255, 214, 128)
COL_MINT = (83, 216, 179)
COL_BLUE = (95, 168, 255)
COL_TEXT = (243, 240, 231)
COL_MUTED = (164, 183, 207)


def font(font_dir: Path, weight: str, size: int) -> ImageFont.FreeTypeFont:
    path = font_dir / f"GizletSans-{weight}.ttf"
    if not path.is_file():
        raise SystemExit(f"Missing font {path}; pass --font-dir pointing at GizletSans fonts")
    return ImageFont.truetype(str(path), size)


def gradient(size: tuple[int, int], start: tuple[int, int, int], end: tuple[int, int, int], diagonal: bool = False) -> Image.Image:
    w, h = size
    image = Image.new("RGB", size)
    pixels = image.load()
    for y in range(h):
        for x in range(w):
            if diagonal:
                t = (x / max(1, w - 1) * 0.65 + y / max(1, h - 1) * 0.35)
            else:
                t = y / max(1, h - 1)
            pixels[x, y] = (
                int(start[0] + (end[0] - start[0]) * t),
                int(start[1] + (end[1] - start[1]) * t),
                int(start[2] + (end[2] - start[2]) * t),
            )
    return image


def add_glow(canvas: Image.Image, center: tuple[int, int], radius: int, color: tuple[int, int, int], alpha: int) -> None:
    layer = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
    draw = ImageDraw.Draw(layer)
    cx, cy = center
    draw.ellipse((cx - radius, cy - radius, cx + radius, cy + radius), fill=(*color, alpha))
    layer = layer.filter(ImageFilter.GaussianBlur(radius * 0.42))
    canvas.alpha_composite(layer)


def draw_dot_grid(canvas: Image.Image, step: int, color: tuple[int, int, int, int], margin: int = 0) -> None:
    layer = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
    draw = ImageDraw.Draw(layer)
    w, h = canvas.size
    for y in range(margin + step // 2, h, step):
        for x in range(margin + step // 2, w, step):
            draw.ellipse((x - 2, y - 2, x + 2, y + 2), fill=color)
    canvas.alpha_composite(layer)


def rounded_gradient(size: tuple[int, int], radius: int, top: tuple[int, int, int], bottom: tuple[int, int, int]) -> Image.Image:
    w, h = size
    grad = gradient(size, top, bottom).convert("RGBA")
    mask = Image.new("L", size, 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, w - 1, h - 1), radius=radius, fill=255)
    grad.putalpha(mask)
    return grad


def multi_gradient(size: tuple[int, int], stops: list[tuple[float, tuple[int, int, int]]]) -> Image.Image:
    """Vertical gradient through colour stops (fast: one column scaled up)."""
    w, h = size
    strip = Image.new("RGB", (1, h))
    pixels = strip.load()
    for y in range(h):
        t = y / max(1, h - 1)
        left, right = stops[0], stops[-1]
        for i in range(len(stops) - 1):
            if stops[i][0] <= t <= stops[i + 1][0]:
                left, right = stops[i], stops[i + 1]
                break
        span = max(1e-9, right[0] - left[0])
        k = min(1.0, max(0.0, (t - left[0]) / span))
        pixels[0, y] = tuple(int(left[1][c] + (right[1][c] - left[1][c]) * k) for c in range(3))
    return strip.resize((w, h), Image.Resampling.BILINEAR)


def bezier_points(p0: tuple[float, float], p1: tuple[float, float],
                  p2: tuple[float, float], p3: tuple[float, float], n: int = 36) -> list[tuple[float, float]]:
    points = []
    for i in range(n + 1):
        t = i / n
        u = 1.0 - t
        points.append((
            u * u * u * p0[0] + 3 * u * u * t * p1[0] + 3 * u * t * t * p2[0] + t * t * t * p3[0],
            u * u * u * p0[1] + 3 * u * u * t * p1[1] + 3 * u * t * t * p2[1] + t * t * t * p3[1],
        ))
    return points


def draw_round_polyline(draw: ImageDraw.ImageDraw, points: list[tuple[float, float]], width: int, fill) -> None:
    if len(points) < 2:
        return
    draw.line(points, fill=fill, width=width, joint="curve")
    r = width / 2.0
    for x, y in (points[0], points[-1]):
        draw.ellipse((x - r, y - r, x + r, y + r), fill=fill)


def make_icon(font_dir: Path) -> None:
    """Draw one unified EasyMrp icon: a single amber rounded tile with a dark
    speech-bubble "m" and wordmark.  No nested tile or double border."""
    path = STORE / "icon.png"
    if path.is_file():
        # The Store artwork is the source of truth.  Keep it untouched and
        # refresh the in-app 96x96 RGBA copy from the exact same image.
        result = Image.open(path).convert("RGBA")
        if result.size != (512, 512):
            result = result.resize((512, 512), Image.Resampling.LANCZOS)
        (ROOT / "assets" / "app-icon.rgba").write_bytes(
            result.resize((96, 96), Image.Resampling.LANCZOS).convert("RGBA").tobytes())
        print(f"Icon -> {path} (current artwork, runtime copy refreshed)")
        return
    ss = 2
    size = 512 * ss
    backdrop = gradient((size, size), (255, 202, 108), (235, 126, 26), diagonal=True).convert("RGBA")
    mask = Image.new("L", (size, size), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, size - 1, size - 1), radius=106 * ss, fill=255)
    canvas = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    canvas.paste(backdrop, (0, 0), mask)
    draw = ImageDraw.Draw(canvas)
    # Single deep-navy speech bubble with its tail; deliberately no second
    # frame/tile outline around it.
    draw.rounded_rectangle((126 * ss, 122 * ss, 386 * ss, 348 * ss), radius=84 * ss,
                           fill=(18, 37, 61, 255))
    draw.polygon([(178 * ss, 332 * ss), (148 * ss, 412 * ss), (278 * ss, 348 * ss)],
                 fill=(18, 37, 61, 255))
    bubble_font = font(font_dir, "Bold", 210 * ss)
    draw.text((size // 2, 224 * ss), "m", font=bubble_font,
              fill=(250, 252, 255, 255), anchor="mm")
    word_font = font(font_dir, "Bold", 76 * ss)
    draw.text((size // 2, 438 * ss), "EasyMrp", font=word_font,
              fill=(22, 42, 68, 255), anchor="mm")
    result = canvas.resize((512, 512), Image.Resampling.LANCZOS)
    result.save(path, optimize=True)
    # The in-app header loads this exact redrawn artwork (RGBA, 96x96).
    (ROOT / "assets" / "app-icon.rgba").write_bytes(
        result.resize((96, 96), Image.Resampling.LANCZOS).convert("RGBA").tobytes())
    print(f"Icon -> {path} ({path.stat().st_size} bytes)")


def chip(draw: ImageDraw.ImageDraw, xy: tuple[int, int], text: str, fnt: ImageFont.FreeTypeFont,
         fill: tuple[int, int, int], text_fill: tuple[int, int, int], pad_x: int, height: int, radius: int) -> int:
    bbox = draw.textbbox((0, 0), text, font=fnt)
    width = bbox[2] - bbox[0] + pad_x * 2
    x, y = xy
    draw.rounded_rectangle((x, y, x + width, y + height), radius=radius, fill=fill)
    ty = y + (height - (bbox[3] - bbox[1])) / 2 - bbox[1]
    draw.text((x + pad_x, ty), text, font=fnt, fill=text_fill)
    return width


def make_cover(font_dir: Path) -> None:
    ss = 2
    W, H = 1920 * ss, 1080 * ss
    canvas = gradient((W, H), COL_BG_TOP, (15, 34, 57), diagonal=True).convert("RGBA")
    add_glow(canvas, (W - 180 * ss, 120 * ss), 520 * ss, COL_AMBER, 52)
    add_glow(canvas, (270 * ss, H - 30 * ss), 470 * ss, COL_MINT, 32)
    add_glow(canvas, (1500 * ss, 880 * ss), 320 * ss, COL_BLUE, 26)
    draw_dot_grid(canvas, 52 * ss, (115, 160, 210, 32), 0)
    draw = ImageDraw.Draw(canvas)

    # Thin decorative arcs behind the device.
    for radius, alpha, width in ((420, 34, 2), (500, 22, 2), (590, 14, 2)):
        cx, cy = 1520 * ss, 528 * ss
        draw.ellipse((cx - radius * ss, cy - radius * ss, cx + radius * ss, cy + radius * ss),
                     outline=(255, 184, 77, alpha), width=width * ss)

    # Brand row.
    logo = (116 * ss, 114 * ss, 180 * ss, 178 * ss)
    draw.rounded_rectangle(logo, radius=19 * ss, fill=(*COL_AMBER, 255))
    draw.rounded_rectangle((124 * ss, 122 * ss, 172 * ss, 170 * ss), radius=12 * ss, fill=(13, 27, 45, 255))
    draw.rounded_rectangle((143 * ss, 132 * ss, 153 * ss, 160 * ss), radius=3 * ss, fill=(*COL_AMBER, 255))
    draw.rounded_rectangle((129 * ss, 141 * ss, 167 * ss, 151 * ss), radius=3 * ss, fill=(*COL_AMBER, 255))
    draw.ellipse((158 * ss, 157 * ss, 168 * ss, 167 * ss), fill=(*COL_MINT, 255))
    brand_font = font(font_dir, "Bold", 35 * ss)
    draw.text((202 * ss, 116 * ss), "EasyMrp", font=brand_font, fill=COL_TEXT)
    sub_font = font(font_dir, "Regular", 24 * ss)
    draw.text((203 * ss, 159 * ss), "掌机 MRP 模拟器", font=sub_font, fill=COL_MUTED)

    # Main title.
    title_font = font(font_dir, "Bold", 166 * ss)
    draw.text((106 * ss, 226 * ss), "EasyMrp", font=title_font, fill=COL_TEXT)
    draw.rounded_rectangle((118 * ss, 439 * ss, 326 * ss, 452 * ss), radius=6 * ss, fill=(*COL_AMBER, 255))
    draw.rounded_rectangle((342 * ss, 439 * ss, 382 * ss, 452 * ss), radius=6 * ss, fill=(*COL_MINT, 255))

    tagline_font = font(font_dir, "Bold", 62 * ss)
    draw.text((116 * ss, 493 * ss), "把 MRP 装进掌机，", font=tagline_font, fill=COL_TEXT)
    draw.text((116 * ss, 574 * ss), "每个按键都听你的。", font=tagline_font, fill=(255, 213, 133))

    # Four feature rows with custom small icons.
    feat_font = font(font_dir, "Regular", 35 * ss)
    bold_feat = font(font_dir, "Bold", 35 * ss)
    rows = [
        (COL_AMBER, "SELECT", "随时打开程序菜单"),
        (COL_BLUE, "DISPLAY", "位置 · 模式 · 方向，一键调节"),
        (COL_MINT, "MAPPING", "22 项实体按键映射，只作用于 MRP"),
        (COL_AMBER_LIGHT, "START", "询问返回主页，安全退出 MRP"),
    ]
    y = 713 * ss
    for index, (accent, label, description) in enumerate(rows):
        # Round token icon with an inner dot/ring.
        cx, cy = 135 * ss, y + 25 * ss
        draw.ellipse((cx - 25 * ss, cy - 25 * ss, cx + 25 * ss, cy + 25 * ss), fill=(*accent, 255))
        draw.ellipse((cx - 11 * ss, cy - 11 * ss, cx + 11 * ss, cy + 11 * ss), fill=(10, 22, 39, 255))
        draw.ellipse((cx - 4 * ss, cy - 4 * ss, cx + 4 * ss, cy + 4 * ss), fill=(*accent, 255))
        # Label then description.
        lw = draw.textlength(label, font=bold_feat)
        draw.text((178 * ss, y + 4 * ss), label, font=bold_feat, fill=accent)
        draw.text((178 * ss + lw + 23 * ss, y + 4 * ss), description, font=feat_font, fill=COL_TEXT)
        y += 64 * ss

    footer_font = font(font_dir, "Regular", 23 * ss)
    draw.text((118 * ss, H - 52 * ss), "GIZLET OS  ·  R36S  ·  ARM64  ·  MRP", font=footer_font, fill=(133, 157, 190))

    # Device mock-up on the right, carrying the real program-menu capture.
    screenshot_path = STORE / "screenshot-2-menu.png"
    if not screenshot_path.is_file():
        raise SystemExit("Run scripts/capture_screenshots.py before make_art.py")
    dev_x, dev_y, dev_w, dev_h = 1198 * ss, 168 * ss, 676 * ss, 694 * ss
    body_shadow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    bd = ImageDraw.Draw(body_shadow)
    bd.rounded_rectangle((dev_x + 10 * ss, dev_y + 26 * ss, dev_x + dev_w + 10 * ss, dev_y + dev_h + 26 * ss),
                         radius=62 * ss, fill=(0, 0, 0, 180))
    canvas.alpha_composite(body_shadow.filter(ImageFilter.GaussianBlur(28 * ss)))

    # Body gradient.
    body = rounded_gradient((dev_w, dev_h), 58 * ss, (37, 58, 89), (16, 32, 53))
    canvas.alpha_composite(body, (dev_x, dev_y))
    draw = ImageDraw.Draw(canvas)
    draw.rounded_rectangle((dev_x, dev_y, dev_x + dev_w, dev_y + dev_h), radius=58 * ss,
                           outline=(99, 129, 168, 255), width=3 * ss)
    draw.rounded_rectangle((dev_x + 9 * ss, dev_y + 9 * ss, dev_x + dev_w - 9 * ss, dev_y + dev_h - 9 * ss),
                           radius=50 * ss, outline=(255, 255, 255, 18), width=2 * ss)

    # Screen with bezel and a subtle amber outline.
    scr_x, scr_y, scr_w, scr_h = dev_x + 38 * ss, dev_y + 38 * ss, dev_w - 76 * ss, 450 * ss
    draw.rounded_rectangle((scr_x - 7 * ss, scr_y - 7 * ss, scr_x + scr_w + 7 * ss, scr_y + scr_h + 7 * ss),
                           radius=28 * ss, fill=(7, 14, 26, 255))
    screen = Image.open(screenshot_path).convert("RGB").resize((scr_w, scr_h), Image.Resampling.LANCZOS)
    mask = Image.new("L", (scr_w, scr_h), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, scr_w - 1, scr_h - 1), radius=22 * ss, fill=255)
    canvas.paste(screen, (scr_x, scr_y), mask)

    # Controls under the screen.
    ctrl_y = scr_y + scr_h + 52 * ss
    # D-pad.
    dp_cx, dp_cy = scr_x + 88 * ss, ctrl_y + 46 * ss
    draw.rounded_rectangle((dp_cx - 18 * ss, dp_cy - 54 * ss, dp_cx + 18 * ss, dp_cy + 54 * ss), radius=9 * ss, fill=(10, 21, 37, 255))
    draw.rounded_rectangle((dp_cx - 54 * ss, dp_cy - 18 * ss, dp_cx + 54 * ss, dp_cy + 18 * ss), radius=9 * ss, fill=(10, 21, 37, 255))
    draw.ellipse((dp_cx - 8 * ss, dp_cy - 8 * ss, dp_cx + 8 * ss, dp_cy + 8 * ss), fill=(28, 48, 75, 255))
    small_font = font(font_dir, "Bold", 18 * ss)
    tiny_font = font(font_dir, "Regular", 17 * ss)

    # Face buttons ABXY.
    btn_cx, btn_cy = scr_x + scr_w - 98 * ss, ctrl_y + 48 * ss
    face = [("Y", -48, 0, (108, 153, 211)), ("X", 0, -48, (93, 122, 161)),
            ("B", 0, 48, (108, 153, 211)), ("A", 48, 0, (255, 184, 77))]
    for label, dx, dy, fill in face:
        bx, by = btn_cx + dx * ss, btn_cy + dy * ss
        draw.ellipse((bx - 24 * ss, by - 24 * ss, bx + 24 * ss, by + 24 * ss), fill=(*fill, 255))
        bbox = draw.textbbox((0, 0), label, font=small_font)
        draw.text((bx - (bbox[2] - bbox[0]) / 2, by - (bbox[3] - bbox[1]) / 2 - bbox[1]), label,
                  font=small_font, fill=(11, 24, 41) if label == "A" else COL_TEXT)

    # SELECT / START pills.
    pill_y = ctrl_y + 40 * ss
    for label, px, active in (("SELECT", scr_x + 192 * ss, True), ("START", scr_x + scr_w - 286 * ss, False)):
        pw, ph = 86 * ss, 30 * ss
        draw.rounded_rectangle((px, pill_y, px + pw, pill_y + ph), radius=15 * ss,
                               fill=(255, 184, 77, 255) if active else (33, 53, 81, 255),
                               outline=(255, 205, 124, 255) if active else (95, 124, 162, 255), width=2 * ss)
        bbox = draw.textbbox((0, 0), label, font=small_font)
        draw.text((px + (pw - (bbox[2] - bbox[0])) / 2, pill_y + (ph - (bbox[3] - bbox[1])) / 2 - bbox[1]),
                  label, font=small_font, fill=(23, 29, 35) if active else (223, 231, 242))
    # Tiny LEDs and label.
    draw.ellipse((scr_x + 172 * ss, ctrl_y + 50 * ss, scr_x + 184 * ss, ctrl_y + 62 * ss), fill=(*COL_MINT, 255))
    draw.ellipse((scr_x + 158 * ss, ctrl_y + 50 * ss, scr_x + 168 * ss, ctrl_y + 60 * ss), fill=(51, 77, 110, 255))
    for i in range(8):
        x0 = scr_x + 310 * ss + i * 10 * ss
        draw.ellipse((x0, ctrl_y + 51 * ss, x0 + 5 * ss, ctrl_y + 56 * ss), fill=(67, 93, 129, 255))

    # Shoulder hints on top of the device.
    for lx, rx, label in ((dev_x + 32 * ss, dev_x + 176 * ss, "L"), (dev_x + dev_w - 176 * ss, dev_x + dev_w - 32 * ss, "R")):
        draw.rounded_rectangle((lx, dev_y - 22 * ss, rx, dev_y + 16 * ss), radius=19 * ss, fill=(20, 39, 64, 255),
                               outline=(82, 112, 151, 255), width=2 * ss)
        bbox = draw.textbbox((0, 0), label, font=small_font)
        draw.text(((lx + rx) / 2 - (bbox[2] - bbox[0]) / 2, dev_y - 15 * ss), label, font=small_font, fill=(185, 203, 228))

    # A floating feature label outside the device, kept large enough for 640x360 cards.
    label_font = font(font_dir, "Bold", 28 * ss)
    label_text = "SELECT  ·  程序菜单"
    draw.rounded_rectangle((1230 * ss, 906 * ss, 1848 * ss, 966 * ss), radius=30 * ss,
                           fill=(12, 25, 43, 238), outline=(255, 184, 77, 190), width=2 * ss)
    lw = draw.textlength(label_text, font=label_font)
    draw.text((1230 * ss + (618 * ss - lw) / 2, 916 * ss), label_text, font=label_font, fill=(255, 214, 128))

    result = canvas.convert("RGB").resize((1920, 1080), Image.Resampling.LANCZOS)
    path = STORE / "cover.jpg"
    result.save(path, quality=93, optimize=True, subsampling=0)
    print(f"Cover -> {path} ({path.stat().st_size} bytes)")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--font-dir", type=Path,
                        default=PARENT / ".tools" / "runtime1" / "share" / "fonts")
    args = parser.parse_args()
    STORE.mkdir(exist_ok=True)
    make_icon(args.font_dir)
    make_cover(args.font_dir)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
