"""Creates the trimmed brand mark used by the launcher chrome.

`app_icon_tr.png` is the full 256x256 canvas of the TR monogram; its rounded
square is inset by a transparent margin (alpha bbox 28,32 - 228,225). Placing
that file inside the amber plate leaves a visible gap and the corners do not
match the plate radius.

This script crops the canvas to a square that tightly contains the opaque
rounded square, so the mark fills its container edge to edge and its own
corners ARE the plate corners.
"""
import os
from PIL import Image

REPO = r"D:\TruckRoadMP"
SRC = os.path.join(REPO, "src", "assets", "app_icon_tr.png")
OUTS = [
    os.path.join(REPO, "src", "assets", "brand_mark.png"),
    os.path.join(REPO, "launcher-gui", "src", "assets", "brand_mark.png"),
]

im = Image.open(SRC).convert("RGBA")
alpha = im.split()[3]
bbox = alpha.getbbox()
x0, y0, x1, y1 = bbox
w, h = x1 - x0, y1 - y0
side = max(w, h)
cx, cy = (x0 + x1) // 2, (y0 + y1) // 2
half = side // 2
square = im.crop((cx - half, cy - half, cx - half + side, cy - half + side))

# Sample the plate colour behind the mark so the CSS plate can match it.
bg = square.convert("RGB").getpixel((4, 4))

for out in OUTS:
    square.save(out, "PNG", optimize=True)
    print(f"{out}: {square.size} {os.path.getsize(out)} bytes")

print(f"alpha bbox was {bbox} -> square {square.size}")
print(f"plate colour behind the mark: rgb{bg}")
