"""Draws pkg/sce_sys/icon0.png, the 512 x 512 tile of the home screen:
the app's logo (the play disc of its start screen) over its background
colours, and its name.

    python tools/make_icon.py [FONT.ttf]

FONT defaults to Noto Sans Bold from the Windows fonts; the text is drawn
into the image, the font itself is not shipped.
"""
import os
import sys

from PIL import Image, ImageDraw, ImageFont

SIZE = 512
SCALE = 4  # drawn 4 times larger, then reduced: smooth edges
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "pkg", "sce_sys", "icon0.png")


def main():
    font_path = sys.argv[1] if len(sys.argv) > 1 else r"C:\Windows\Fonts\NotoSans-Bold.ttf"
    s = SIZE * SCALE
    img = Image.new("RGB", (s, s))
    top, bottom = (0x10, 0x1C, 0x38), (0x06, 0x0B, 0x18)
    px = img.load()
    for y in range(s):
        t = y / (s - 1)
        row = tuple(round(a + (b - a) * t) for a, b in zip(top, bottom))
        for x in range(s):
            px[x, y] = row
    d = ImageDraw.Draw(img)
    cx, cy, r = s // 2, int(s * 0.42), int(s * 0.25)
    for k, alpha in ((1.55, 40), (1.3, 70)):
        rr = int(r * k)
        ring = (0x3D * alpha // 255 + top[0], 0x8B * alpha // 255 + top[1], 0xFF * alpha // 255 + top[2])
        d.ellipse([cx - rr, cy - rr, cx + rr, cy + rr], outline=ring, width=int(s * 0.012))
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=(0x3D, 0x8B, 0xFF))
    tr = r * 0.78
    d.polygon([(cx - tr * 0.45 + r * 0.08, cy - tr * 0.6), (cx + tr * 0.62 + r * 0.08, cy),
               (cx - tr * 0.45 + r * 0.08, cy + tr * 0.6)], fill=(0xF2, 0xF5, 0xFB))
    font = ImageFont.truetype(font_path, int(s * 0.115))
    text = "BackSound"
    w = d.textlength(text, font=font)
    d.text(((s - w) / 2, int(s * 0.76)), text, font=font, fill=(0xF2, 0xF5, 0xFB))
    img.resize((SIZE, SIZE), Image.Resampling.LANCZOS).save(OUT, optimize=True)
    print(OUT)


if __name__ == "__main__":
    main()
