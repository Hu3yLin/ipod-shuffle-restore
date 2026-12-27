#!/usr/bin/env python3
"""Generate the app icon (AppIcon.icns) with Pillow + iconutil.

The artwork depicts an iPod shuffle 4 (small square aluminium body, circular
control pad, VoiceOver button) rather than a classic screen iPod.

Usage: python3 scripts/make_icon.py
Requires Pillow (pip install pillow) and macOS iconutil.
"""
from __future__ import annotations

import pathlib
import shutil
import subprocess
import sys

try:
    from PIL import Image, ImageDraw, ImageFilter
except ImportError:
    sys.exit("Pillow is required: pip install pillow")

ROOT = pathlib.Path(__file__).resolve().parent.parent
ASSETS = ROOT / "assets"
ICONSET = ASSETS / "AppIcon.iconset"


def lerp(a, b, t):
    return int(round(a + (b - a) * t))


def vgradient(size: int, top, bottom) -> Image.Image:
    grad = Image.new("RGBA", (size, size))
    gd = ImageDraw.Draw(grad)
    for y in range(size):
        t = y / max(1, size - 1)
        gd.line([(0, y), (size, y)],
                fill=(lerp(top[0], bottom[0], t), lerp(top[1], bottom[1], t),
                      lerp(top[2], bottom[2], t), 255))
    return grad


def rounded_mask(size: int, rect, radius: int) -> Image.Image:
    mask = Image.new("L", (size, size), 0)
    ImageDraw.Draw(mask).rounded_rectangle(rect, radius=radius, fill=255)
    return mask


def make_base(size: int = 1024) -> Image.Image:
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    S = size / 1024.0

    # ---- rounded-square background with vertical gradient ----
    margin = int(62 * S)
    rect = (margin, margin, size - margin, size - margin)
    radius = int(226 * S)
    grad = vgradient(size, (50, 128, 248), (13, 71, 178))
    mask = rounded_mask(size, rect, radius)
    img.paste(grad, (0, 0), mask)

    # soft top-left highlight
    hi = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    ImageDraw.Draw(hi).ellipse([int(-260 * S), int(-640 * S), int(1300 * S), int(360 * S)],
                               fill=(255, 255, 255, 26))
    img.alpha_composite(Image.composite(hi, Image.new("RGBA", (size, size), (0, 0, 0, 0)), mask))

    # ---- iPod shuffle 4 device layer ----
    dev = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    dd = ImageDraw.Draw(dev)

    # back clip peeking above the body
    dd.rounded_rectangle([int(360 * S), int(150 * S), int(664 * S), int(260 * S)],
                         radius=int(48 * S), fill=(208, 216, 230, 255))
    dd.rounded_rectangle([int(372 * S), int(160 * S), int(652 * S), int(244 * S)],
                         radius=int(40 * S), fill=(228, 233, 242, 255))

    # shuffle 4 body: small, nearly square (slightly taller than wide)
    body = [int(262 * S), int(192 * S), int(762 * S), int(748 * S)]
    dd.rounded_rectangle(body, radius=int(128 * S), fill=(247, 249, 252, 255))
    dd.rounded_rectangle(body, radius=int(128 * S), outline=(196, 205, 220, 255),
                         width=int(6 * S))
    # inner bevel
    dd.rounded_rectangle([int(276 * S), int(206 * S), int(748 * S), int(734 * S)],
                         radius=int(116 * S), outline=(255, 255, 255, 220),
                         width=int(4 * S))

    # VoiceOver button near the top
    vo = [int(496 * S), int(232 * S), int(528 * S), int(264 * S)]
    dd.ellipse(vo, fill=(226, 232, 242, 255), outline=(176, 186, 202, 255),
               width=int(4 * S))

    # circular control pad
    cx, cy = int(512 * S), int(472 * S)
    r_out = int(172 * S)
    dd.ellipse([cx - r_out, cy - r_out, cx + r_out, cy + r_out],
               fill=(233, 237, 244, 255), outline=(160, 171, 190, 255),
               width=int(8 * S))
    r_in = int(118 * S)
    dd.ellipse([cx - r_in, cy - r_in, cx + r_in, cy + r_in],
               fill=(246, 248, 251, 255), outline=(186, 195, 210, 255),
               width=int(5 * S))

    # center play button
    r_play = int(74 * S)
    dd.ellipse([cx - r_play, cy - r_play, cx + r_play, cy + r_play],
               fill=(252, 253, 255, 255), outline=(178, 188, 204, 255),
               width=int(5 * S))
    tri_w = int(46 * S)
    tri_h = int(58 * S)
    dd.polygon([(cx - tri_w // 2 + int(8 * S), cy - tri_h // 2),
                (cx - tri_w // 2 + int(8 * S), cy + tri_h // 2),
                (cx + tri_w // 2 + int(8 * S), cy)],
               fill=(20, 84, 200, 255))

    # volume minus (left) and plus (right) on the ring
    mx = cx - int(145 * S)
    dd.line([(mx - int(14 * S), cy), (mx + int(14 * S), cy)],
            fill=(140, 152, 172, 255), width=int(8 * S))
    px = cx + int(145 * S)
    dd.line([(px - int(14 * S), cy), (px + int(14 * S), cy)],
            fill=(140, 152, 172, 255), width=int(8 * S))
    dd.line([(px, cy - int(14 * S)), (px, cy + int(14 * S))],
            fill=(140, 152, 172, 255), width=int(8 * S))

    # soft drop shadow behind device
    shadow = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    ImageDraw.Draw(shadow).rounded_rectangle(
        [int(284 * S), int(222 * S), int(788 * S), int(778 * S)],
        radius=int(130 * S), fill=(0, 0, 0, 80))
    shadow = shadow.filter(ImageFilter.GaussianBlur(int(22 * S)))
    img.alpha_composite(shadow)
    img.alpha_composite(dev)

    # ---- success badge (bottom-right) ----
    draw = ImageDraw.Draw(img)
    badge_r = int(132 * S)
    bcx, bcy = int(742 * S), int(716 * S)
    # badge shadow
    bs = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    ImageDraw.Draw(bs).ellipse([bcx - badge_r, bcy - badge_r + int(10 * S),
                                bcx + badge_r, bcy + badge_r + int(10 * S)],
                               fill=(0, 0, 0, 70))
    bs = bs.filter(ImageFilter.GaussianBlur(int(14 * S)))
    img.alpha_composite(bs)
    draw = ImageDraw.Draw(img)
    draw.ellipse([bcx - badge_r, bcy - badge_r, bcx + badge_r, bcy + badge_r],
                 fill=(52, 199, 89, 255), outline=(255, 255, 255, 255),
                 width=int(20 * S))
    w = int(badge_r * 0.95)
    h = int(badge_r * 0.85)
    draw.line([(bcx - w // 2, bcy + int(2 * S)),
               (bcx - w // 8, bcy + h // 3),
               (bcx + w // 2, bcy - h // 3)],
              fill=(255, 255, 255, 255), width=int(30 * S), joint="curve")
    return img


def main() -> None:
    ASSETS.mkdir(exist_ok=True)
    if ICONSET.exists():
        shutil.rmtree(ICONSET)
    ICONSET.mkdir()
    base = make_base(1024)
    base.save(ASSETS / "AppIcon-1024.png")

    sizes = [16, 32, 128, 256, 512]
    for s in sizes:
        base.resize((s, s), Image.LANCZOS).save(ICONSET / f"icon_{s}x{s}.png")
        base.resize((s * 2, s * 2), Image.LANCZOS).save(ICONSET / f"icon_{s}x{s}@2x.png")

    subprocess.run(["iconutil", "-c", "icns", str(ICONSET), "-o", str(ASSETS / "AppIcon.icns")],
                   check=True)
    print("wrote", ASSETS / "AppIcon.icns")


if __name__ == "__main__":
    main()
