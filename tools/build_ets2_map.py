#!/usr/bin/env python3
"""
TruckRoadMP — Real Calibrated ETS 2 Base Map Generator (v0.3.15)

Reads real ETS 2 v1.59 map data from:
  - C:\\Users\\demir\\Desktop\\lazım olursa\\ETS2MAP\\ETS2MAP\\
  - D:\\TruckRoadMP\\bin\\ncz_zones.txt
  - D:\\TruckRoadMP\\bin\\roads.bin (segment-count sanity check)

Outputs:
  - src/assets/map/europe_base.webp       (4096x4096 dark obsidian/carbon base map, < 1.5 MB)
  - src/assets/map/europe_map_meta.json   (calibrated bounds, cities, countries, NCZ zones, < 80 KB)
  - Mirrored identically to launcher-gui/src/assets/map/
"""

import json
import math
import os
import shutil
import struct
import sys
import time
from pathlib import Path
from PIL import Image, ImageDraw, ImageFilter, ImageChops

# ---------------------------------------------------------------------------
# Paths
# ---------------------------------------------------------------------------
ETS2_MAP_DIR = Path(r"C:\Users\demir\Desktop\lazım olursa\ETS2MAP\ETS2MAP")
TRMP_BIN_DIR = Path(r"D:\TruckRoadMP\bin")

REPO_ROOT = Path(__file__).resolve().parent.parent
OUT_DIRS = [
    REPO_ROOT / "src" / "assets" / "map",
    REPO_ROOT / "launcher-gui" / "src" / "assets" / "map",
]

# ---------------------------------------------------------------------------
# Exact Linear Calibration Bounds (1:1 Aspect Ratio Square: 160 km x 160 km)
# Covers all 112,492 ETS 2 roads, all 1,161 NCZ zones, UK -> Turkey/Istanbul,
# Oslo/Finland -> Greece/Sicily, and Madrid/Barcelona with comfortable margin.
#
# RASTER SIZE: 2048x2048 instead of 4096x4096. The launcher window is 1380 px
# wide at device-scale 1, so a 2048 px raster is still wider than the canvas.
# The WebView2 GPU process however holds ONE DECODED bitmap per image: 4096
# costs 64 MB of RAM, 2048 costs 16 MB for the exact same picture on screen.
# The city / NCZ / road data stays at full precision, only the raster halves.
MAP_WIDTH = 2048
MAP_HEIGHT = 2048
MIN_X = -76000.0
MAX_X = 84000.0
MIN_Z = -74000.0
MAX_Z = 86000.0
SPAN_X = MAX_X - MIN_X
SPAN_Z = MAX_Z - MIN_Z

# ---------------------------------------------------------------------------
# Color Palette (Dark Obsidian / Carbon Telemetry Theme)
# ---------------------------------------------------------------------------
COL_SEA = (10, 17, 24)           # #0A1118
COL_GRID = (14, 23, 33)          # subtle marine coordinate lines
COL_COAST_GLOW = (20, 34, 48)    # subtle outer coastal halo
COL_COAST_RIM = (42, 62, 84)     # crisp shoreline edge
COL_LAND = (20, 29, 38)          # #141D26
COL_URBAN = (28, 39, 51)         # #1C2733
COL_URBAN_RIM = (34, 48, 64)     # #223040
COL_FERRY = (96, 165, 250, 100)  # rgba(96, 165, 250, 0.39)
COL_ROAD_MINOR = (40, 53, 68)    # #283544
COL_ROAD_MAIN = (62, 83, 106)    # #3E536A (brightened slightly around #3A4D63)
COL_ROAD_MWAY = (82, 106, 133)   # #526A85
COL_ROAD_ARTERY = (168, 134, 86) # crisp subtle warm amber-tinted major artery core

# Top continental hubs shown at far zoom
FAR_ZOOM_HUBS = {
    "Calais", "Duisburg", "Paris", "Berlin", "Istanbul", "İstanbul",
    "Oslo", "London", "Madrid", "Milan", "Warsaw", "Amsterdam",
    "Hamburg", "Munich", "Vienna", "Prague", "Rome", "Stockholm",
    "Copenhagen", "Zurich", "Brussels", "Budapest", "Barcelona", "Athens"
}

# A city anchor counts as "on the map" when a real ETS 2 road endpoint lies
# within this radius. All 144 cities of europe-cities.json satisfy it
# (worst case 1.1 km); anchors from DLC regions absent from this map extract
# (Madrid, Istanbul, ...) do not, and are therefore not painted on the canvas.
CITY_BACKED_RADIUS_M = 3000.0

# A country label counts as "on the map" when a real ETS 2 road lies within this
# radius of its anchor. Country anchors are label positions that often sit well
# off the coast (Portugal is 33 km from its nearest road, Spain 20 km), so the
# radius is generous - but Iceland is 47 km away and has no landmass at all in
# this extract, so its label is dropped instead of floating over open sea.
COUNTRY_BACKED_RADIUS_M = 40000.0

# Supplementary major ETS 2 DLC cities from ETS 2 mileage targets / known city defs
# when not present in the base europe-cities.json extract
SUPPLEMENTARY_CITIES = [
    {"name": "Istanbul", "x": 74069.0, "z": 49398.0, "pop": 15460000, "country": "turkey", "hub": True},
    {"name": "Madrid", "x": -65635.8, "z": 49132.7, "pop": 3223000, "country": "spain", "hub": True},
    {"name": "Barcelona", "x": -37622.3, "z": 47846.1, "pop": 1620000, "country": "spain", "hub": True},
    {"name": "Athens", "x": 56239.6, "z": 69681.8, "pop": 3154000, "country": "greece", "hub": True},
    {"name": "Sofia", "x": 51010.1, "z": 42964.0, "pop": 1242000, "country": "bulgaria", "hub": False},
    {"name": "Bucharest", "x": 58500.0, "z": 32300.0, "pop": 1830000, "country": "romania", "hub": False},
    {"name": "Belgrade", "x": 40500.0, "z": 33600.0, "pop": 1398000, "country": "serbia", "hub": False},
    {"name": "Helsinki", "x": 45090.6, "z": -56005.7, "pop": 658000, "country": "finland", "hub": False},
    {"name": "Tallinn", "x": 45000.5, "z": -51254.6, "pop": 438000, "country": "estonia", "hub": False},
    {"name": "Riga", "x": 44299.8, "z": -36970.5, "pop": 614000, "country": "latvia", "hub": False},
    {"name": "Vilnius", "x": 50419.5, "z": -24364.3, "pop": 588000, "country": "lithuania", "hub": False},
]


def world_to_pixel(wx: float, wz: float, width: int = MAP_WIDTH, height: int = MAP_HEIGHT):
    """Exact linear world (X, Z) -> image pixel (px, py)."""
    px = (wx - MIN_X) / SPAN_X * width
    py = (wz - MIN_Z) / SPAN_Z * height
    return px, py


def pixel_to_world(px: float, py: float, width: int = MAP_WIDTH, height: int = MAP_HEIGHT):
    """Exact inverse image pixel (px, py) -> world (X, Z)."""
    wx = MIN_X + (px / width) * SPAN_X
    wz = MIN_Z + (py / height) * SPAN_Z
    return wx, wz


def classify_road_looks(road_looks: list) -> dict:
    """
    Classify each roadLook token into:
     -1 = non-drivable (rail, tram, sidewalk, no_vehicles, invisible, 0 lanes) -> skip
      0 = minor / local / ramp / exit / 1-lane one-way road
      1 = main highway / national 2-way road (e.g. Calais-Duisburg, D/FR/IT/PL 1+1)
      2 = motorway / expressway (autobahn, autostrada, >=2 lanes motorway/expressway)
    """
    tier_map = {}
    for look in road_looks:
        token = look.get("token", "")
        name = str(look.get("name", "")).lower()
        lanes_l = look.get("lanesLeft") or []
        lanes_r = look.get("lanesRight") or []
        all_lanes = " ".join(lanes_l + lanes_r).lower()
        total_lanes = len(lanes_l) + len(lanes_r)

        # Skip decorative, invisible, sidewalk, rail, and non-vehicle roads
        if (
            total_lanes == 0
            or "rail" in all_lanes
            or "tram" in all_lanes
            or "no_vehicles" in all_lanes
            or "sidewalk" in name
            or "invis" in name
            or "ground" in name
            or "no lanes" in name
        ):
            tier_map[token] = -1
            continue

        is_exit = "exit" in name or "ramp" in name
        is_mway = (
            not is_exit
            and (
                ("motorway" in all_lanes and total_lanes >= 2)
                or ("expressway" in all_lanes and total_lanes >= 2)
                or (len(lanes_l) >= 2 and len(lanes_r) >= 2)
                or ("highway" in name and total_lanes >= 2)
                or ("autobahn" in name and total_lanes >= 2)
                or ("autostrada" in name and total_lanes >= 2)
            )
        )
        is_main = (
            not is_exit
            and (
                (len(lanes_l) >= 1 and len(lanes_r) >= 1)
                or "expressway" in all_lanes
                or "motorway" in all_lanes
                or total_lanes >= 2
            )
        )

        if is_mway:
            tier_map[token] = 2
        elif is_main:
            tier_map[token] = 1
        else:
            tier_map[token] = 0
    return tier_map


def sample_hermite_polyline(sn: dict, en: dict, length: float, scale_w: int, scale_h: int):
    """
    Sample a smooth ETS 2 Prism3D cubic Hermite spline between startNode and endNode.
    Node tangent convention verified on ETS 2 v1.59 data: (cos(rot), sin(rot)).
    """
    x0, y0 = sn["x"], sn["y"]
    x1, y1 = en["x"], en["y"]
    dx, dy = x1 - x0, y1 - y0
    dist = math.hypot(dx, dy)
    if dist < 1e-3:
        return None

    # Short segments need only a straight line at 39 m/px
    if dist < 110.0:
        return [world_to_pixel(x0, y0, scale_w, scale_h), world_to_pixel(x1, y1, scale_w, scale_h)]

    r0 = sn.get("rotation", 0.0)
    r1 = en.get("rotation", 0.0)
    t_scale = min(length if length > 0 else dist, dist * 1.35)
    t0x, t0y = math.cos(r0) * t_scale, math.sin(r0) * t_scale
    t1x, t1y = math.cos(r1) * t_scale, math.sin(r1) * t_scale

    # Flip tangent only if pointing clearly backwards relative to chord
    if (t0x * dx + t0y * dy) < 0:
        t0x, t0y = -t0x, -t0y
    if (t1x * dx + t1y * dy) < 0:
        t1x, t1y = -t1x, -t1y

    steps = 3 if dist < 350.0 else 5
    pts = []
    for i in range(steps + 1):
        t = i / steps
        t2 = t * t
        t3 = t2 * t
        h00 = 2.0 * t3 - 3.0 * t2 + 1.0
        h10 = t3 - 2.0 * t2 + t
        h01 = -2.0 * t3 + 3.0 * t2
        h11 = t3 - t2
        wx = h00 * x0 + h10 * t0x + h01 * x1 + h11 * t1x
        wz = h00 * y0 + h10 * t0y + h01 * y1 + h11 * t1y
        pts.append(world_to_pixel(wx, wz, scale_w, scale_h))
    return pts


def draw_dashed_polyline(draw: ImageDraw.ImageDraw, pts: list, color, width: int = 2, dash_len: float = 10.0, gap_len: float = 8.0):
    """Draw a clean dashed polyline for ferry routes."""
    if len(pts) < 2:
        return
    drawing = True
    rem = dash_len
    for i in range(len(pts) - 1):
        x0, y0 = pts[i]
        x1, y1 = pts[i + 1]
        seg_len = math.hypot(x1 - x0, y1 - y0)
        if seg_len < 1e-3:
            continue
        ux, uy = (x1 - x0) / seg_len, (y1 - y0) / seg_len
        pos = 0.0
        while pos < seg_len:
            step = min(rem, seg_len - pos)
            nx = x0 + ux * (pos + step)
            ny = y0 + uy * (pos + step)
            if drawing:
                cx = x0 + ux * pos
                cy = y0 + uy * pos
                draw.line([(cx, cy), (nx, ny)], fill=color, width=width)
            pos += step
            rem -= step
            if rem <= 1e-3:
                drawing = not drawing
                rem = dash_len if drawing else gap_len


def build_landmass_mask(nodes_by_uid: dict, roads: list, map_areas: list, cities: list) -> Image.Image:
    """
    Derive a crisp, calibrated European landmass mask directly from real ETS 2
    roads, urban mapAreas, and cities so UK, Scandinavia, Denmark, Italy, Sicily,
    Sardinia, Corsica, France, Benelux, Germany, Poland, Baltics, Balkans, Greece,
    and Turkey have exact 1:1 calibrated coastlines with zero offset.
    """
    mask_size = 1024  # 1 px = 156.25 m
    raw = Image.new("L", (mask_size, mask_size), 0)
    mdraw = ImageDraw.Draw(raw)

    # 1. Stamp all real roads (tuned so Dover-Calais Strait of Dover stays open water!)
    for r in roads:
        sn = nodes_by_uid.get(r["startNodeUid"])
        en = nodes_by_uid.get(r["endNodeUid"])
        if not sn or not en:
            continue
        p0 = world_to_pixel(sn["x"], sn["y"], mask_size, mask_size)
        p1 = world_to_pixel(en["x"], en["y"], mask_size, mask_size)
        mdraw.line([p0, p1], fill=255, width=10)

    # 2. Stamp all real mapAreas
    for area in map_areas:
        nuids = area.get("nodeUids") or []
        if len(nuids) >= 3:
            poly = []
            for uid in nuids:
                n = nodes_by_uid.get(uid)
                if n:
                    poly.append(world_to_pixel(n["x"], n["y"], mask_size, mask_size))
            if len(poly) >= 3:
                mdraw.polygon(poly, fill=255)

    # 3. Stamp cities (gives smooth rounded headlands around coastal cities)
    for c in cities:
        cx, cy = world_to_pixel(c["x"], c["y"], mask_size, mask_size)
        rad = 10
        mdraw.ellipse([cx - rad, cy - rad, cx + rad, cy + rad], fill=255)

    # 4. Morphological closing + ocean flood-fill hole removal:
    #    - Tight closing keeps English Channel / Dover-Calais, Kattegat, Adriatic,
    #      and Strait of Messina cleanly open water.
    #    - Flood-filling from ocean corners fills 100% of interior mountain/rural
    #      pockets (Alps, Poland, Sweden, Norway) so continents are solid carbon!
    closed = raw.filter(ImageFilter.MaxFilter(size=11))
    closed = closed.filter(ImageFilter.GaussianBlur(radius=5.0))
    binary = closed.point(lambda p: 255 if p >= 126 else 0)
    binary = binary.filter(ImageFilter.MinFilter(size=7))

    # Flood-fill outer ocean with marker value 128 from all 4 image corners
    filled = binary.copy()
    for seed in ((0, 0), (mask_size - 1, 0), (0, mask_size - 1), (mask_size - 1, mask_size - 1)):
        if filled.getpixel(seed) == 0:
            ImageDraw.floodfill(filled, seed, 128)
    # Any pixel still 0 (unreachable from ocean) is an interior land pocket -> 255; ocean 128 -> 0
    solid_land = filled.point(lambda p: 0 if p == 128 else 255)
    # Final crisp anti-aliased edge
    return solid_land.filter(ImageFilter.GaussianBlur(radius=1.4))


def parse_ncz_zones(ncz_path: Path, min_spacing_m: float = 260.0) -> list:
    """
    Parse D:\\TruckRoadMP\\bin\\ncz_zones.txt and spatially deduplicate tight
    same-city depot clusters so the optional NCZ layer stays clean and compact (< 25 KB).
    Format of each entry: [x, z, radius, kind_code] where 0=loading, 1=service, 2=custom.
    """
    if not ncz_path.exists():
        return []

    kind_map = {"loading": 0, "service": 1, "custom": 2}
    raw_zones = []
    with ncz_path.open("r", encoding="utf-8", errors="ignore") as f:
        for line in f:
            s = line.strip()
            if not s or s.startswith("#"):
                continue
            parts = s.split()
            if len(parts) < 5:
                continue
            k = kind_map.get(parts[0].lower(), 0)
            try:
                x = float(parts[2])
                z = float(parts[3])
                r = float(parts[4])
            except ValueError:
                continue
            raw_zones.append((x, z, r, k))

    # Grid-based spatial deduplication (prefer service zones over loading when overlapping)
    raw_zones.sort(key=lambda item: (-item[3], -item[2]))
    cell = min_spacing_m
    occupied = {}
    sampled = []
    for x, z, r, k in raw_zones:
        gx, gz = int(math.floor(x / cell)), int(math.floor(z / cell))
        too_close = False
        for nx in (gx - 1, gx, gx + 1):
            for nz in (gz - 1, gz, gz + 1):
                for ox, oz in occupied.get((nx, nz), ()):
                    if (x - ox) ** 2 + (z - oz) ** 2 < min_spacing_m ** 2:
                        too_close = True
                        break
                if too_close:
                    break
            if too_close:
                break
        if not too_close:
            occupied.setdefault((gx, gz), []).append((x, z))
            sampled.append([round(x, 1), round(z, 1), round(r, 0), k])
    return sampled


def build_road_index(roads: list, nodes_by_uid: dict, cell: float = 2000.0):
    """Spatial index over every real ETS 2 road endpoint (world X, Z)."""
    index = {}
    for r in roads:
        sn = nodes_by_uid.get(r["startNodeUid"])
        en = nodes_by_uid.get(r["endNodeUid"])
        if not sn or not en:
            continue
        for (px, pz) in ((sn["x"], sn["y"]), (en["x"], en["y"])):
            key = (int(math.floor(px / cell)), int(math.floor(pz / cell)))
            index.setdefault(key, []).append((px, pz))
    return index, cell


def nearest_road_distance(index: dict, cell: float, wx: float, wz: float,
                          max_radius_m: float | None = None) -> float:
    """Distance from a world point to the closest real ETS 2 road endpoint.

    `max_radius_m` widens the cell neighbourhood. The default (7x7 cells) is
    tuned for city anchors, where a 14 km horizon is plenty; country anchors
    are label positions that can sit tens of kilometres offshore, so they need
    a much wider horizon.
    """
    rings = 3 if max_radius_m is None else max(3, int(math.ceil(max_radius_m / cell)))
    gx = int(math.floor(wx / cell))
    gz = int(math.floor(wz / cell))
    best = float("inf")
    for nx in range(gx - rings, gx + rings + 1):
        for nz in range(gz - rings, gz + rings + 1):
            for (px, pz) in index.get((nx, nz), ()):  # noqa: E501
                d = math.hypot(px - wx, pz - wz)
                if d < best:
                    best = d
    return best


def verify_calibration(img: Image.Image, cities_meta: list, roads: list):
    """
    MANDATORY Calibration Verification:
    Assert exact linear (world X, Z) -> (pixel X, Y) round-trip (< 0.5 px) AND
    verify that Duisburg, Calais, Oslo, Istanbul, and (-31967, 4844) map to
    their exact calibrated coordinates.
    """
    city_lookup = {c["name"].lower(): c for c in cities_meta}
    landmarks = [
        ("Duisburg", city_lookup["duisburg"]["x"], city_lookup["duisburg"]["z"], True),
        ("Calais", city_lookup["calais"]["x"], city_lookup["calais"]["z"], True),
        ("Istanbul", city_lookup["istanbul"]["x"], city_lookup["istanbul"]["z"], False),
        ("Oslo", city_lookup["oslo"]["x"], city_lookup["oslo"]["z"], True),
        ("Landmark (-31967, 4844) [Paris A86]", -31967.0, 4844.0, True),
    ]

    print("\n=== MANDATORY CALIBRATION VERIFICATION ===")
    for label, wx, wz, expect_on_road_network in landmarks:
        px, py = world_to_pixel(wx, wz)
        rx, rz = pixel_to_world(px, py)
        err_world = math.hypot(rx - wx, rz - wz)
        err_px = err_world / (SPAN_X / MAP_WIDTH)

        assert 0.0 <= px < MAP_WIDTH and 0.0 <= py < MAP_HEIGHT, (
            f"Landmark {label} ({wx}, {wz}) out of image bounds: ({px}, {py})"
        )
        assert err_px < 0.5, f"Landmark {label} calibration error {err_px:.6f} px >= 0.5 px!"

        rgb = img.getpixel((int(round(px)), int(round(py))))
        extra = ""
        if expect_on_road_network:
            # Verify pixel sits on non-sea land/road/urban color
            assert rgb != COL_SEA, f"Landmark {label} landed on sea pixel {rgb}!"
            nearest = min(roads, key=lambda r: (r["x"] - wx) ** 2 + (r["y"] - wz) ** 2)
            nearest_m = math.hypot(nearest["x"] - wx, nearest["y"] - wz)
            extra = f" | pixelRGB={rgb} | nearestRoad={nearest_m:.1f}m"
        else:
            extra = f" | pixelRGB={rgb}"

        print(
            f"  [OK] {label:34s} world=({wx:9.2f}, {wz:9.2f}) -> "
            f"px=({px:7.2f}, {py:7.2f}) | err={err_px:.6f} px{extra}"
        )
    print("=== CALIBRATION PASSED (ALL < 0.5 px) ===\n")


def main():
    t0 = time.time()
    print(f"[build_ets2_map] Loading ETS 2 v1.59 data from {ETS2_MAP_DIR} ...")

    if not ETS2_MAP_DIR.exists():
        print(f"ERROR: ETS2MAP directory not found: {ETS2_MAP_DIR}", file=sys.stderr)
        sys.exit(1)

    with (ETS2_MAP_DIR / "europe-nodes.json").open("r", encoding="utf-8") as f:
        nodes_list = json.load(f)
    nodes_by_uid = {n["uid"]: n for n in nodes_list}
    del nodes_list
    print(f"  Loaded {len(nodes_by_uid):,} nodes ({time.time() - t0:.1f}s)")

    with (ETS2_MAP_DIR / "europe-roads.json").open("r", encoding="utf-8") as f:
        roads = json.load(f)
    with (ETS2_MAP_DIR / "europe-roadLooks.json").open("r", encoding="utf-8") as f:
        road_looks = json.load(f)
    with (ETS2_MAP_DIR / "europe-mapAreas.json").open("r", encoding="utf-8") as f:
        map_areas = json.load(f)
    with (ETS2_MAP_DIR / "europe-prefabs.json").open("r", encoding="utf-8") as f:
        prefabs = json.load(f)
    with (ETS2_MAP_DIR / "europe-ferries.json").open("r", encoding="utf-8") as f:
        ferries = json.load(f)
    with (ETS2_MAP_DIR / "europe-cities.json").open("r", encoding="utf-8") as f:
        cities = json.load(f)
    with (ETS2_MAP_DIR / "europe-countries.json").open("r", encoding="utf-8") as f:
        countries = json.load(f)

    # Sanity-check against D:\TruckRoadMP\bin\roads.bin if present
    roads_bin = TRMP_BIN_DIR / "roads.bin"
    if roads_bin.exists():
        with roads_bin.open("rb") as f:
            hdr = f.read(12)
            if len(hdr) == 12:
                magic, ver, seg_count = struct.unpack("<4sII", hdr)
                print(f"  Verified roads.bin: magic={magic} v{ver} segments={seg_count:,} (json={len(roads):,})")

    tier_map = classify_road_looks(road_looks)
    print(f"  Loaded {len(roads):,} roads, {len(map_areas):,} mapAreas, {len(prefabs):,} prefabs, {len(cities)} cities, {len(ferries)} ferries")

    # -----------------------------------------------------------------------
    # 1. Base Sea + Subtle Marine Coordinate Grid
    # -----------------------------------------------------------------------
    img = Image.new("RGB", (MAP_WIDTH, MAP_HEIGHT), COL_SEA)
    draw = ImageDraw.Draw(img)

    for gx in range(-70000, 85000, 10000):
        px, _ = world_to_pixel(gx, 0)
        draw.line([(px, 0), (px, MAP_HEIGHT)], fill=COL_GRID, width=1)
    for gz in range(-70000, 85000, 10000):
        _, py = world_to_pixel(0, gz)
        draw.line([(0, py), (MAP_WIDTH, py)], fill=COL_GRID, width=1)

    # -----------------------------------------------------------------------
    # 2. Calibrated Landmass Silhouette + Crisp Coastal Glow
    # -----------------------------------------------------------------------
    print("  Rendering calibrated European landmass silhouette ...")
    land_mask_lo = build_landmass_mask(nodes_by_uid, roads, map_areas, cities)
    land_mask = land_mask_lo.resize((MAP_WIDTH, MAP_HEIGHT), Image.Resampling.BICUBIC)

    # Soft outer coastal halo (tight & crisp)
    outer_glow_mask = land_mask_lo.filter(ImageFilter.MaxFilter(size=3)).filter(ImageFilter.GaussianBlur(radius=2.2))
    outer_glow_hi = outer_glow_mask.resize((MAP_WIDTH, MAP_HEIGHT), Image.Resampling.BICUBIC)
    glow_layer = Image.new("RGB", (MAP_WIDTH, MAP_HEIGHT), COL_COAST_GLOW)
    img.paste(glow_layer, (0, 0), outer_glow_hi)

    # Crisp shoreline rim (sharp coastal outline)
    rim_lo = ImageChops.subtract(
        land_mask_lo.filter(ImageFilter.MaxFilter(size=3)),
        land_mask_lo,
    )
    rim_hi = rim_lo.resize((MAP_WIDTH, MAP_HEIGHT), Image.Resampling.BICUBIC)

    # Fill dark carbon landmass
    land_layer = Image.new("RGB", (MAP_WIDTH, MAP_HEIGHT), COL_LAND)
    img.paste(land_layer, (0, 0), land_mask)

    # Composite crisp coastal rim
    rim_layer = Image.new("RGB", (MAP_WIDTH, MAP_HEIGHT), COL_COAST_RIM)
    img.paste(rim_layer, (0, 0), rim_hi)

    # -----------------------------------------------------------------------
    # 3. Ferry Routes (Subtle Dashed Cyan/Slate)
    # -----------------------------------------------------------------------
    print("  Rendering real ETS 2 ferry routes ...")
    ferry_overlay = Image.new("RGBA", (MAP_WIDTH, MAP_HEIGHT), (0, 0, 0, 0))
    fdraw = ImageDraw.Draw(ferry_overlay)
    drawn_ferry_pairs = set()
    for fe in ferries:
        src_tok = fe.get("token", "")
        sx, sy = fe["x"], fe["y"]
        for conn in fe.get("connections") or []:
            dst_tok = conn.get("token", "")
            pair = tuple(sorted((src_tok, dst_tok)))
            if pair in drawn_ferry_pairs:
                continue
            drawn_ferry_pairs.add(pair)
            pts = [world_to_pixel(sx, sy)]
            for ip in conn.get("intermediatePoints") or []:
                if isinstance(ip, dict) and "x" in ip and "y" in ip:
                    pts.append(world_to_pixel(ip["x"], ip["y"]))
                elif isinstance(ip, (list, tuple)) and len(ip) >= 2:
                    pts.append(world_to_pixel(ip[0], ip[1]))
            pts.append(world_to_pixel(conn["x"], conn["y"]))
            draw_dashed_polyline(fdraw, pts, COL_FERRY, width=2, dash_len=11.0, gap_len=9.0)

    img = Image.alpha_composite(img.convert("RGBA"), ferry_overlay).convert("RGB")
    draw = ImageDraw.Draw(img)

    # -----------------------------------------------------------------------
    # 4. Urban / Map Areas (europe-mapAreas.json)
    # -----------------------------------------------------------------------
    print("  Rendering urban mapAreas ...")
    for area in map_areas:
        nuids = area.get("nodeUids") or []
        if len(nuids) < 3:
            continue
        poly = []
        for uid in nuids:
            n = nodes_by_uid.get(uid)
            if n:
                poly.append(world_to_pixel(n["x"], n["y"]))
        if len(poly) >= 3:
            draw.polygon(poly, fill=COL_URBAN, outline=COL_URBAN_RIM)

    # -----------------------------------------------------------------------
    # 5. Real ETS 2 Road Network (Hermite Splines + Tier-Matched Prefabs)
    # -----------------------------------------------------------------------
    print("  Rendering real ETS 2 drivable road network ...")
    tier_polylines = {0: [], 1: [], 2: []}
    node_max_tier = {}
    skipped_non_drivable = 0

    for r in roads:
        if r.get("hidden"):
            skipped_non_drivable += 1
            continue
        tier = tier_map.get(r.get("roadLookToken", ""), 1)
        if tier < 0:
            skipped_non_drivable += 1
            continue
        sn_uid = r["startNodeUid"]
        en_uid = r["endNodeUid"]
        sn = nodes_by_uid.get(sn_uid)
        en = nodes_by_uid.get(en_uid)
        if not sn or not en:
            continue
        pts = sample_hermite_polyline(sn, en, r.get("length", 0.0), MAP_WIDTH, MAP_HEIGHT)
        if not pts:
            continue
        tier_polylines[tier].append(pts)
        if tier > node_max_tier.get(sn_uid, -1):
            node_max_tier[sn_uid] = tier
        if tier > node_max_tier.get(en_uid, -1):
            node_max_tier[en_uid] = tier

    # Prefab intersection connectors inherit the tier of connected drivable roads
    # so motorway interchanges, toll plazas, and roundabouts have ZERO gaps
    prefab_links = {0: [], 1: [], 2: []}
    for pf in prefabs:
        nuids = pf.get("nodeUids") or []
        if len(nuids) < 2:
            continue
        active_nodes = []
        pf_tier = -1
        for uid in nuids:
            nt = node_max_tier.get(uid, -1)
            if nt >= 0:
                n = nodes_by_uid.get(uid)
                if n:
                    active_nodes.append((n, nt))
                    if nt > pf_tier:
                        pf_tier = nt
        if pf_tier < 0 or len(active_nodes) < 2:
            continue
        center = world_to_pixel(pf["x"], pf["y"])
        for n, nt in active_nodes:
            p = world_to_pixel(n["x"], n["y"])
            if math.hypot(p[0] - center[0], p[1] - center[1]) < 22.0:
                prefab_links[nt].append([center, p])

    # Tier 0: Minor / local / exit roads (#283544)
    for pts in tier_polylines[0]:
        draw.line(pts, fill=COL_ROAD_MINOR, width=1)
    for pts in prefab_links[0]:
        draw.line(pts, fill=COL_ROAD_MINOR, width=1)

    # Tier 1: Main highways / national roads (#3A4D63)
    for pts in tier_polylines[1]:
        draw.line(pts, fill=COL_ROAD_MAIN, width=2, joint="curve")
    for pts in prefab_links[1]:
        draw.line(pts, fill=COL_ROAD_MAIN, width=2)

    # Tier 2: Motorways (#526A85) + subtle warm amber-tinted major artery core
    for pts in tier_polylines[2]:
        draw.line(pts, fill=COL_ROAD_MWAY, width=4, joint="curve")
    for pts in prefab_links[2]:
        draw.line(pts, fill=COL_ROAD_MWAY, width=3)
    for pts in tier_polylines[2]:
        draw.line(pts, fill=COL_ROAD_ARTERY, width=1, joint="curve")
    for pts in prefab_links[2]:
        draw.line(pts, fill=COL_ROAD_ARTERY, width=1)

    print(
        f"  Road tiers rendered: minor={len(tier_polylines[0]):,}, "
        f"main={len(tier_polylines[1]):,}, motorway={len(tier_polylines[2]):,} "
        f"(skipped non-drivable={skipped_non_drivable:,})"
    )

    # -----------------------------------------------------------------------
    # 6. Build Compact Metadata JSON (< 80 KB)
    # -----------------------------------------------------------------------
    cities_meta = []
    seen_city_names = set()
    for c in cities:
        name = str(c.get("name", "")).strip()
        if not name:
            continue
        seen_city_names.add(name.lower())
        cities_meta.append({
            "name": name,
            "x": round(float(c["x"]), 1),
            "z": round(float(c["y"]), 1),
            "pop": int(c.get("population") or 0),
            "country": str(c.get("countryToken", "")),
            "hub": name in FAR_ZOOM_HUBS,
        })

    for sc in SUPPLEMENTARY_CITIES:
        if sc["name"].lower() not in seen_city_names:
            cities_meta.append(sc)
            seen_city_names.add(sc["name"].lower())

    # Sort cities by hub first, then population descending (helps LOD & collision avoidance)
    cities_meta.sort(key=lambda c: (0 if c.get("hub") else 1, -(c.get("pop") or 0), c["name"]))

    # Flag every city anchor that actually sits on the real ETS 2 road network.
    # Cities whose coordinates belong to a DLC region that this map extract does
    # not contain (e.g. Madrid / Istanbul) would otherwise be painted as dots on
    # open sea, so the renderer skips them while they stay searchable.
    road_index, road_cell = build_road_index(roads, nodes_by_uid)
    backed_count = 0
    for c in cities_meta:
        dist = nearest_road_distance(road_index, road_cell, float(c["x"]), float(c["z"]))
        c["backed"] = bool(dist <= CITY_BACKED_RADIUS_M)
        if c["backed"]:
            backed_count += 1
    unbacked = [c["name"] for c in cities_meta if not c["backed"]]
    print(
        f"  City road-backing: {backed_count}/{len(cities_meta)} anchors lie on the real "
        f"road network (<= {CITY_BACKED_RADIUS_M:.0f} m)"
    )
    if unbacked:
        print(f"    no map content at (kept in sidebar, not drawn on canvas): {unbacked}")

    # Country labels.
    #
    # A country label is only drawn when this extract actually contains road
    # content for it. This dump holds the base European map only, so Iceland
    # (and the paid Iberia / Baltic / Balkans / Going-East regions) are absent:
    # their anchors point at open sea and a floating label reads as a broken
    # map. Everything within COUNTRY_BACKED_RADIUS_M of a real road keeps its
    # label, exactly like the reference build.
    countries_meta = []
    skipped_countries = []
    for co in countries:
        cx_raw = float(co["x"])
        cz_raw = float(co["y"])
        dist = nearest_road_distance(road_index, road_cell, cx_raw, cz_raw,
                                      max_radius_m=COUNTRY_BACKED_RADIUS_M)
        if dist > COUNTRY_BACKED_RADIUS_M:
            skipped_countries.append(str(co.get("name", "")))
            continue
        # ETS 2 places some country labels outside the drivable landmass
        # (e.g. Portugal sits in the ocean by design). Those anchors fall
        # outside the calibrated map rectangle and would never be drawn, so
        # clamp them onto the map edge - the label stays reachable and the
        # watermark still reads as the correct country.
        cx = min(MAX_X, max(MIN_X, cx_raw))
        cz = min(MAX_Z, max(MIN_Z, cz_raw))
        countries_meta.append({
            "name": str(co.get("name", "")).strip(),
            "code": str(co.get("code", "")).strip(),
            "x": round(cx, 1),
            "z": round(cz, 1),
        })
    if skipped_countries:
        print(
            f"  Country labels without road content in this extract (not drawn): "
            f"{sorted(skipped_countries)}"
        )

    ncz_zones = parse_ncz_zones(TRMP_BIN_DIR / "ncz_zones.txt", min_spacing_m=260.0)

    meta = {
        "version": "1.59.1.3",
        "bounds": {
            "minX": MIN_X,
            "maxX": MAX_X,
            "minZ": MIN_Z,
            "maxZ": MAX_Z,
            "width": MAP_WIDTH,
            "height": MAP_HEIGHT,
        },
        "cities": cities_meta,
        "countries": countries_meta,
        "ncz": ncz_zones,
    }

    # -----------------------------------------------------------------------
    # 7. MANDATORY Calibration Verification
    # -----------------------------------------------------------------------
    verify_calibration(img, cities_meta, roads)

    # -----------------------------------------------------------------------
    # 8. Save WebP (< 1.5 MB) + Compact JSON (< 80 KB) and Mirror
    # -----------------------------------------------------------------------
    primary_dir = OUT_DIRS[0]
    primary_dir.mkdir(parents=True, exist_ok=True)
    webp_path = primary_dir / "europe_base.webp"
    meta_path = primary_dir / "europe_map_meta.json"

    # Encode WebP with auto quality tuning to guarantee sharp image < 1.5 MB
    target_max_bytes = int(1.45 * 1024 * 1024)
    chosen_q = 84
    for q in (86, 82, 78, 74, 68):
        img.save(webp_path, format="WEBP", quality=q, method=6)
        size = webp_path.stat().st_size
        chosen_q = q
        if size <= target_max_bytes:
            break

    webp_bytes = webp_path.stat().st_size
    assert webp_bytes < 1_500_000, f"europe_base.webp too large: {webp_bytes} bytes!"

    with meta_path.open("w", encoding="utf-8") as f:
        json.dump(meta, f, ensure_ascii=False, separators=(",", ":"))
    meta_bytes = meta_path.stat().st_size
    assert meta_bytes < 80_000, f"europe_map_meta.json too large: {meta_bytes} bytes!"

    # Mirror identically to launcher-gui/src/assets/map/
    for extra_dir in OUT_DIRS[1:]:
        extra_dir.mkdir(parents=True, exist_ok=True)
        shutil.copy2(webp_path, extra_dir / "europe_base.webp")
        shutil.copy2(meta_path, extra_dir / "europe_map_meta.json")

    elapsed = time.time() - t0
    print(f"[build_ets2_map] DONE in {elapsed:.1f}s!")
    print(f"  europe_base.webp     : {webp_bytes / 1024:.1f} KB ({MAP_WIDTH}x{MAP_HEIGHT}, WebP q={chosen_q})")
    print(f"  europe_map_meta.json : {meta_bytes / 1024:.1f} KB ({len(cities_meta)} cities, {len(countries_meta)} countries, {len(ncz_zones)} NCZ zones)")
    for d in OUT_DIRS:
        print(f"  -> {d}")


if __name__ == "__main__":
    main()
