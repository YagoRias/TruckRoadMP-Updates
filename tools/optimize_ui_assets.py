#!/usr/bin/env python3
"""
TruckRoadMP - launcher UI asset pipeline (v0.3.15)

Three jobs:

1. CINEMATIC GRADE  - the supplied truck renders become graded 4K-ready
                      WebP heroes for the ETS 2 / ATS selector.
2. MEMORY OPTIMISE  - every runtime image is re-encoded at the resolution it is
                      actually displayed at, because the WebView2 GPU process
                      holds one DECODED bitmap per image
                      (3840x2143 JPEG = 31.4 MB decoded, 1376x768 = 4.0 MB).
                      The launcher window is 1380 px wide at device-scale 1, so
                      shipping 4K sources is pure RAM waste.
3. DEAD ASSET SWEEP - remove duplicates and development leftovers that are
                      still shipped inside the packaged UI.

Usage:  python tools/optimize_ui_assets.py [--apply]
        (without --apply it only reports what would change)
"""

import argparse
import io
import os
import shutil
import sys

from PIL import Image, ImageEnhance, ImageFilter, ImageOps

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(REPO, "src")
# The UI ships twice: src/ is the runtime copy, launcher-gui/src/ is the source
# of truth that the packaging script copies from. Both must be processed.
ASSET_ROOTS = [
    os.path.join(REPO, "src", "assets"),
    os.path.join(REPO, "launcher-gui", "src", "assets"),
]

# Supplied by the user for the cinematic selector treatment.
NEW_IMAGES = {
    "ats": r"C:\Users\demir\.minimax\v2\assets\2026\11\23\02-01-32-597-asset_20261123-020132-597_a1ab0a4a155c_b20c2d6b-04.jpg",
    "ets2": r"C:\Users\demir\.minimax\v2\assets\2026\11\23\02-01-32-648-asset_20261123-020132-648_c1ddfa90a0f1_77b736f2-scania-super-v1.0-1.53-ets2-1.jpg",
}

# name -> (target width or None to keep, webp quality, keep png?)
# "target width" is the width the browser actually rasterises at.
REENCODE = {
    # Runtime hero art: displayed full-window (1380 px) and on the selector card.
    "truck_scania_branded.jpg": 1920,
    "truck_convoy.jpg": 1200,
    "truckroadmp_classic_trailer.jpg": 1200,
    # News thumbnails: small cards (~300 px wide).
    "cargo_servers.jpg": 900,
    "cargo_car_transporter.jpg": 900,
    "cargo_excavator.jpg": 900,
}
# PNG logos keep their alpha, so they stay PNG but get scaled down.
RESCALE_PNG = {
    "ets2_logo.png": 560,
}

# Unused / duplicate / development leftovers that must not ship in the UI.
DEAD = [
    "truck_scania_branded_4k.jpg",     # byte-identical duplicate of truck_scania_branded.jpg
    "cargo_adr_chemical.jpg",          # unused news art (only 3 of the 6 cargo images are referenced)
    "cargo_engine_parts.jpg",
    "cargo_refrigerated.jpg",
    "truck_halloween.jpg",
    "truckroadmp_app_icon.jpg",
    "truckroadmp_logo_banner.jpg",
    "truckroad_tr_monogram.jpg",
    "tr_monogram_cropped.png",
    "launcher_rendered.png",
    "logo.png",
    "logo.svg",
    "test_comp.png",
    "test_clean_comp.png",
    "test_icon_cab_32.png",
    "test_icon_tr_32.png",
    "header_logo_preview.png",
    "taskbar_preview.png",
    "ets2_btn_preview.png",
    "capture.py",
    "test_ctypes.py",
    "test_win32.py",
    # NOTE: app_icon.png / app_icon_tr.png / brand_lockup_tr.png /
    # brand_logo_modern.png / truckroad_signature_logo.png are deliberately KEPT.
    # They are the real brand marks (see the titlebar logo), they are tiny and
    # only decoded when actually referenced.
]


def cinematic_grade(im: Image.Image, width: int = 1920) -> Image.Image:
    """Cinematic colour grade: contrast, split toning, vignette, sharpen."""
    if im.mode != "RGB":
        im = im.convert("RGB")
    if im.width != width:
        h = round(im.height * width / im.width)
        im = im.resize((width, h), Image.LANCZOS)

    # Gentle contrast + saturation lift gives the render a filmic feel.
    im = ImageEnhance.Contrast(im).enhance(1.07)
    im = ImageEnhance.Color(im).enhance(1.10)
    im = ImageEnhance.Brightness(im).enhance(0.98)

    # Split tone: cool shadows, warm highlights - kept subtle so the truck
    # paint still reads as the real livery colour.
    lum = ImageOps.grayscale(im)
    shadows = lum.point(lambda v: int(max(0.0, (110 - v) / 110.0) * 70))
    highlights = lum.point(lambda v: int(max(0.0, (v - 150) / 105.0) * 70))

    r, g, b = im.split()
    # Shadows: pull red down, lift blue a touch.
    r_shadow = r.point(lambda v: int(v * 0.94))
    b_shadow = b.point(lambda v: int(min(255, v * 1.04 + 1)))
    r = Image.composite(r_shadow, r, shadows)
    b = Image.composite(b_shadow, b, shadows)
    # Highlights: warm them up slightly.
    r_high = r.point(lambda v: int(min(255, v * 1.06 + 1)))
    b_high = b.point(lambda v: int(v * 0.96))
    r = Image.composite(r_high, r, highlights)
    b = Image.composite(b_high, b, highlights)
    im = Image.merge("RGB", (r, g, b))

    # Vignette.
    w, h = im.size
    small = Image.new("L", (160, 90), 0)
    spx = small.load()
    scx, scy = 80.0, 45.0
    smax = (scx ** 2 + scy ** 2) ** 0.5
    for y in range(90):
        for x in range(160):
            d = ((x - scx) ** 2 + (y - scy) ** 2) ** 0.5 / smax
            v = 1.0 - 0.30 * max(0.0, (d - 0.50) / 0.50) ** 1.8
            spx[x, y] = int(max(0.0, min(1.0, v)) * 255)
    vig = small.resize((w, h), Image.BICUBIC)
    black = Image.new("RGB", (w, h), (6, 9, 13))
    im = Image.composite(im, black, vig)

    # Micro-sharpen so the 4K hero stays crisp after the grade.
    return im.filter(ImageFilter.UnsharpMask(radius=1.4, percent=90, threshold=3))


def decode_mb(path: str) -> float:
    try:
        with Image.open(path) as im:
            return im.width * im.height * 4 / 1024 / 1024
    except Exception:
        return 0.0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--apply", action="store_true", help="write the changes")
    args = ap.parse_args()

    total_bytes = 0
    total_decode = 0.0
    print("=" * 74)
    print("TruckRoadMP UI asset pipeline" + ("  (APPLY)" if args.apply else "  (DRY RUN)"))
    print("=" * 74)

    for assets in ASSET_ROOTS:
        print(f"\n### {os.path.relpath(assets, REPO)}")
        saved_bytes, saved_decode = process_tree(assets, args.apply)
        total_bytes += saved_bytes
        total_decode += saved_decode

    print("\n" + "=" * 74)
    print(f"  package size saved : {total_bytes/1024:8.1f} KB")
    print(f"  decoded RAM saved   : {total_decode:8.1f} MB")
    print("=" * 74)
    return 0


def process_tree(assets: str, apply_changes: bool):
    saved_bytes = 0
    saved_decode = 0.0

    # ---------------------------------------------------------------- 1. cinematic
    print("\n[1] Cinematic hero renders")
    for key, src_path in NEW_IMAGES.items():
        out_name = f"cinematic_{key}.webp"
        out_path = os.path.join(assets, out_name)
        if not os.path.isfile(src_path):
            print(f"    [SKIP] {key}: source not found -> {src_path}")
            continue
        with Image.open(src_path) as raw:
            graded = cinematic_grade(raw, 1920)
            buf = io.BytesIO()
            graded.save(buf, "WEBP", quality=84, method=6)
            data = buf.getvalue()
        if apply_changes:
            with open(out_path, "wb") as fh:
                fh.write(data)
        print(f"    {out_name:34s} {graded.width}x{graded.height}  "
              f"{len(data)/1024:7.1f} KB  decoded {graded.width*graded.height*4/1024/1024:5.1f} MB")

    # ---------------------------------------------------------------- 2. re-encode
    print("\n[2] Runtime image re-encode (WebP, display resolution)")
    for rel, width in REENCODE.items():
        src = os.path.join(assets, rel.replace("/", os.sep))
        if not os.path.isfile(src):
            print(f"    [MISSING] {rel}")
            continue
        with Image.open(src) as raw:
            if raw.mode not in ("RGB", "L"):
                raw = raw.convert("RGB")
            if raw.width != width:
                h = round(raw.height * width / raw.width)
                out = raw.resize((width, h), Image.LANCZOS)
            else:
                out = raw.copy()
            buf = io.BytesIO()
            out.save(buf, "WEBP", quality=82, method=6)
            data = buf.getvalue()
        dst = os.path.splitext(src)[0] + ".webp"
        before_bytes = os.path.getsize(src)
        before_decode = decode_mb(src)
        after_decode = out.width * out.height * 4 / 1024 / 1024
        saved_bytes += before_bytes - len(data)
        saved_decode += before_decode - after_decode
        if apply_changes:
            with open(dst, "wb") as fh:
                fh.write(data)
            os.remove(src)
        print(f"    {rel:38s} {before_bytes/1024:7.1f} KB -> {len(data)/1024:6.1f} KB  "
              f"decoded {before_decode:5.1f} MB -> {after_decode:5.1f} MB  "
              f"=> {os.path.basename(dst)}")

    print("\n[2b] PNG logo rescale")
    for rel, width in RESCALE_PNG.items():
        src = os.path.join(assets, rel)
        if not os.path.isfile(src):
            print(f"    [MISSING] {rel}")
            continue
        with Image.open(src) as raw:
            h = round(raw.height * width / raw.width)
            out = raw.resize((width, h), Image.LANCZOS)
            buf = io.BytesIO()
            out.save(buf, "PNG", optimize=True)
            data = buf.getvalue()
        before_bytes = os.path.getsize(src)
        before_decode = decode_mb(src)
        after_decode = out.width * out.height * 4 / 1024 / 1024
        saved_bytes += before_bytes - len(data)
        saved_decode += before_decode - after_decode
        if apply_changes:
            with open(src, "wb") as fh:
                fh.write(data)
        print(f"    {rel:38s} {before_bytes/1024:7.1f} KB -> {len(data)/1024:6.1f} KB  "
              f"decoded {before_decode:5.1f} MB -> {after_decode:5.1f} MB")

    # ---------------------------------------------------------------- 3. dead sweep
    print("\n[3] Dead asset sweep")
    for rel in DEAD:
        p = os.path.join(assets, rel)
        if not os.path.isfile(p):
            continue
        size = os.path.getsize(p)
        dec = decode_mb(p)
        saved_bytes += size
        saved_decode += dec
        if apply_changes:
            os.remove(p)
        print(f"    - {rel:38s} {size/1024:7.1f} KB  decoded {dec:5.1f} MB")

    return saved_bytes, saved_decode


if __name__ == "__main__":
    sys.exit(main())
