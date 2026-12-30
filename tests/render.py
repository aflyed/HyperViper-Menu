"""Draws the .tsv files written by tests.cpp, as seen when looking at the menu."""
import re, sys
from PIL import Image, ImageDraw, ImageFont

S, W = 3000, 1440  # drawn at twice the size, then shrunk so edges look smooth
for path in sys.argv[1:]:
    rows = [l.rstrip("\n").split("\t") for l in open(path, encoding="utf8")]
    rows = [r for r in rows if abs(float(r[2])) < 0.5 and abs(float(r[3])) < 0.6]  # only what is on the menu
    top = max(0.26, max(float(r[3]) + float(r[6]) / 2 for r in rows if r[0] != "text") + 0.02)
    low = min(-0.26, min(float(r[3]) - float(r[6]) / 2 for r in rows if r[0] != "text") - 0.02)
    H = int((top - low) * S)
    img = Image.new("RGB", (W, H), (60, 75, 90))
    d = ImageDraw.Draw(img)
    # Furthest front face first, text last
    for r in sorted(rows, key=lambda r: (r[0] == "text", float(r[1]) + float(r[4]) / 2)):
        x, y, z, a, b, c = map(float, r[1:7])
        col = tuple(int(255 * float(v)) for v in r[7:10])
        cx, cy = W / 2 - y * S, (top - z) * S
        if r[0] != "text":
            shape = d.rectangle if r[0] == "cube" else d.ellipse
            shape([cx - b * S / 2, cy - c * S / 2, cx + b * S / 2, cy + c * S / 2], fill=col)
        else:
            text = re.sub("<[^>]*>", "", r[10])
            if "|" in text and len(text) > 12:  # a mod's page: lines from the top left
                step = b * S / (text.count("|") + 1)
                f = ImageFont.truetype("arial.ttf", int(step / 1.15))
                for i, part in enumerate(r[10].split("|")):
                    colored = re.search("<color=(#[0-9A-F]{6})>", part)
                    d.text((cx - a * S / 2, cy - b * S / 2 + i * step), re.sub("<[^>]*>", "", part), font=f, fill=colored[1] if colored else col)
                continue
            for size in range(160, 8, -1):
                f = ImageFont.truetype("arial.ttf", size)
                l, t, rr, bb = d.textbbox((0, 0), text, font=f)
                if rr - l <= a * S and size * 1.15 <= b * S: break
            d.text((cx, cy), text, font=f, fill=col, anchor="mm")
    img.resize((W // 2, H // 2), Image.LANCZOS).save(path[:-4] + ".png")
