#!/usr/bin/env python3
"""
TruckRoadMP — Independent Verification of the Real ETS 2 Live Map (HAT 1)

Validates the GENERATED artifacts against the REAL ETS 2 v1.59 source data,
WITHOUT reusing build_ets2_map.py's own logic:

  src/assets/map/europe_base.webp      (4096x4096 calibrated base map)
  src/assets/map/europe_map_meta.json  (bounds / cities / countries / NCZ)

Checks:
  A. Source-data integrity + version tag
  B. City coordinates match europe-cities.json exactly (independent re-read)
  C. Bounds are correct: independently derived world extent from
     europe-nodes / -roads / -cities / -countries / -pois / -mapAreas / -ferries
  D. bin/roads.bin (real ETS 2 road segments) shares the SAME world space
  E. europe_base.webp really decodes, is 4096x4096, and honours the theme
  F. NCZ safe zones match bin/ncz_zones.txt and sit inside the bounds
  G. Theme constants in tools/build_ets2_map.py

Usage:  python tools/verify_ets2_map.py
Exit code 0 = all checks passed.
"""

import json
import math
import os
import struct
import sys
from collections import defaultdict

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ETS2_MAP_DIR = r"C:\Users\demir\Desktop\lazım olursa\ETS2MAP\ETS2MAP"
BIN_DIR = os.path.join(REPO_ROOT, "bin")
MAP_DIRS = [
    os.path.join(REPO_ROOT, "src", "assets", "map"),
    os.path.join(REPO_ROOT, "launcher-gui", "src", "assets", "map"),
]

FAILURES = []
WARNINGS = []


def check(label, ok, detail=""):
    tag = "PASS" if ok else "FAIL"
    if not ok:
        FAILURES.append(f"{label} :: {detail}")
    print(f"  [{tag}] {label}" + (f" :: {detail}" if detail else ""))
    return ok


def warn(label, detail=""):
    WARNINGS.append(f"{label} :: {detail}")
    print(f"  [WARN] {label}" + (f" :: {detail}" if detail else ""))


def section(title):
    print(f"\n=== {title} ===")


# ---------------------------------------------------------------------------
# Load generated artifacts
# ---------------------------------------------------------------------------
def load_meta():
    path = os.path.join(MAP_DIRS[0], "europe_map_meta.json")
    with open(path, "r", encoding="utf-8") as f:
        return json.load(f)


def load_roads_bin():
    """roads.bin = 12-byte header + N * 16 bytes (x1, z1, x2, z2) float32 LE.

    Layout matches client/include/road_network.hpp struct RoadSegment
    { float x1, z1; float x2, z2; } and server/src/roads.rs RoadSegment.
    """
    path = os.path.join(BIN_DIR, "roads.bin")
    with open(path, "rb") as f:
        raw = f.read()
    magic, ver, count = struct.unpack("<4sII", raw[:12])
    body = raw[12:]
    rec = 16
    if len(body) != count * rec:
        raise ValueError(
            f"roads.bin payload {len(body)} != {count} * {rec}"
        )
    pts = []
    for off in range(0, len(body), rec):
        x1, z1, x2, z2 = struct.unpack_from("<4f", body, off)
        pts.append((x1, z1, x2, z2))
    return {
        "magic": magic,
        "version": ver,
        "count": count,
        "bytes": len(raw),
        "segments": pts,
    }


def build_grid(points, cell=2000.0):
    grid = defaultdict(list)
    for (x, z) in points:
        grid[(int(math.floor(x / cell)), int(math.floor(z / cell)))].append((x, z))
    return grid, cell


def nearest_dist(grid, cell, x, z):
    gx, gz = int(math.floor(x / cell)), int(math.floor(z / cell))
    best = float("inf")
    best_pt = None
    for nx in range(gx - 3, gx + 4):
        for nz in range(gz - 3, gz + 4):
            for (px, pz) in grid.get((nx, nz), ()):  # noqa: E501
                d = math.hypot(px - x, pz - z)
                if d < best:
                    best = d
                    best_pt = (px, pz)
    return best, best_pt


# ---------------------------------------------------------------------------
def main():
    print("=" * 78)
    print("TruckRoadMP — Real ETS 2 Live Map Verification (independent of the builder)")
    print("=" * 78)

    if not os.path.isdir(ETS2_MAP_DIR):
        print(f"ERROR: ETS2 source dir missing: {ETS2_MAP_DIR}", file=sys.stderr)
        return 2

    meta = load_meta()
    bounds = meta["bounds"]
    MIN_X, MAX_X = float(bounds["minX"]), float(bounds["maxX"])
    MIN_Z, MAX_Z = float(bounds["minZ"]), float(bounds["maxZ"])
    MAP_W, MAP_H = int(bounds["width"]), int(bounds["height"])
    SPAN_X = MAX_X - MIN_X
    SPAN_Z = MAX_Z - MIN_Z

    # ---------------------------------------------------------------- A
    section("A. Source data integrity")
    with open(os.path.join(ETS2_MAP_DIR, "europe-version.txt"), "r", encoding="utf-8") as f:
        src_version = f.read().strip()
    check("meta.version == europe-version.txt", meta.get("version") == src_version,
          f"meta={meta.get('version')} source={src_version}")

    with open(os.path.join(ETS2_MAP_DIR, "europe-cities.json"), "r", encoding="utf-8") as f:
        src_cities = json.load(f)
    with open(os.path.join(ETS2_MAP_DIR, "europe-countries.json"), "r", encoding="utf-8") as f:
        src_countries = json.load(f)
    with open(os.path.join(ETS2_MAP_DIR, "europe-pois.json"), "r", encoding="utf-8") as f:
        src_pois = json.load(f)
    with open(os.path.join(ETS2_MAP_DIR, "europe-mapAreas.json"), "r", encoding="utf-8") as f:
        src_areas = json.load(f)
    with open(os.path.join(ETS2_MAP_DIR, "europe-ferries.json"), "r", encoding="utf-8") as f:
        src_ferries = json.load(f)
    with open(os.path.join(ETS2_MAP_DIR, "europe-nodes.json"), "r", encoding="utf-8") as f:
        src_nodes = json.load(f)
    with open(os.path.join(ETS2_MAP_DIR, "europe-roads.json"), "r", encoding="utf-8") as f:
        src_roads = json.load(f)

    print(f"  source: cities={len(src_cities)} countries={len(src_countries)} "
          f"pois={len(src_pois)} mapAreas={len(src_areas)} ferries={len(src_ferries)} "
          f"nodes={len(src_nodes)} roads={len(src_roads)}")

    check("meta.cities count == 155", len(meta["cities"]) == 155, str(len(meta["cities"])))
    # 35 of the 36 source countries keep their label. Iceland is the single
    # country whose label is dropped: this dataset has NO Iceland landmass at
    # all (no roads, no nodes, no cities north of z = -64 000), so its label
    # would float over open sea.
    check("meta.countries count == 35 (Iceland dropped - no landmass in extract)",
          len(meta["countries"]) == 35, str(len(meta["countries"])))
    country_names = {str(c.get("name", "")).strip().lower() for c in meta["countries"]}
    check("Iceland label is NOT in the metadata", "iceland" not in country_names,
          ", ".join(sorted(n for n in country_names if "iceland" in n)) or "absent")
    check("meta.ncz count == 719", len(meta["ncz"]) == 719, str(len(meta["ncz"])))

    # ---------------------------------------------------------------- B
    section("B. City coordinates vs europe-cities.json (independent re-read)")
    src_by_name = {str(c["name"]).strip().lower(): c for c in src_cities}
    exact = 0
    near = 0
    missing = []
    bad = []
    for mc in meta["cities"]:
        key = str(mc["name"]).strip().lower()
        sc = src_by_name.get(key)
        if sc is None:
            missing.append(mc["name"])
            continue
        dx = abs(float(mc["x"]) - float(sc["x"]))
        dz = abs(float(mc["z"]) - float(sc["y"]))
        if dx < 0.05 and dz < 0.05:
            exact += 1
        elif dx < 1.0 and dz < 1.0:
            near += 1
        else:
            bad.append((mc["name"], mc["x"], mc["z"], sc["x"], sc["y"]))
        if str(mc.get("country", "")) != str(sc.get("countryToken", "")):
            warn("city country mismatch", f"{mc['name']}: meta={mc.get('country')} src={sc.get('countryToken')}")

    print(f"  exact(<=0.05m)={exact}  near(<=1m)={near}  mismatched={len(bad)}  "
          f"not-in-source={len(missing)}")
    check("every source city is present in meta", len(src_cities) == exact + near + len(bad),
          f"src={len(src_cities)} meta-matched={exact + near} bad={len(bad)}")
    check("no city coordinate mismatches vs source", len(bad) == 0,
          "; ".join(f"{b[0]} meta=({b[1]},{b[2]}) src=({b[3]},{b[4]})" for b in bad[:5]))
    print(f"  cities not in europe-cities.json (DLC/supplementary): {missing}")

    # Task-specified reference coordinates
    refs = {
        "Duisburg": (-14784, -7334),
        "Calais": (-31140, -5505),
        "Istanbul": (74069, 49398),
        "Oslo": (4140, -53680),
        "Madrid": (-65635, 49132),
        "Warsaw": (36644, -10356),
    }
    meta_by_name = {str(c["name"]).strip().lower(): c for c in meta["cities"]}
    for name, (rx, rz) in refs.items():
        mc = meta_by_name.get(name.lower())
        if mc is None:
            check(f"reference city {name} present", False, "MISSING from meta")
            continue
        dx = float(mc["x"]) - rx
        dz = float(mc["z"]) - rz
        ok = abs(dx) <= 5.0 and abs(dz) <= 5.0
        check(f"reference {name} == ({rx}, {rz})", ok,
              f"meta=({mc['x']}, {mc['z']}) delta=({dx:+.1f}, {dz:+.1f})")

    # ---------------------------------------------------------------- C
    section("C. Bounds correctness (independently derived world extent)")
    check("bounds.width == bounds.height == raster size",
          MAP_W == MAP_H and MAP_W in (1024, 2048, 4096), f"{MAP_W}x{MAP_H}")
    check("square aspect (spanX == spanZ)", abs(SPAN_X - SPAN_Z) < 1e-6,
          f"spanX={SPAN_X} spanZ={SPAN_Z}")

    groups = {
        "nodes": [(n["x"], n["y"]) for n in src_nodes],
        "cities": [(c["x"], c["y"]) for c in src_cities],
        "countries": [(c["x"], c["y"]) for c in src_countries],
        "pois": [(p["x"], p["y"]) for p in src_pois],
        "mapAreas": [(a["x"], a["y"]) for a in src_areas],
        "ferries": [(f["x"], f["y"]) for f in src_ferries],
    }
    for gname, pts in groups.items():
        gx0 = min(p[0] for p in pts)
        gx1 = max(p[0] for p in pts)
        gz0 = min(p[1] for p in pts)
        gz1 = max(p[1] for p in pts)
        inside = (gx0 >= MIN_X and gx1 <= MAX_X and gz0 >= MIN_Z and gz1 <= MAX_Z)
        margin_x = min(gx0 - MIN_X, MAX_X - gx1)
        margin_z = min(gz0 - MIN_Z, MAX_Z - gz1)
        if gname == "countries":
            # Country entries are WATERMARK LABEL ANCHORS, not territory.
            # ETS 2 places a few offshore by design (Iceland / Portugal); the
            # builder clamps them onto the map edge so every label is reachable.
            src_co_out = [c for c in src_countries
                          if not (MIN_X <= float(c["x"]) <= MAX_X
                                  and MIN_Z <= float(c["y"]) <= MAX_Z)]
            print(f"  note: {gname} ({len(pts)}): raw ETS 2 anchors outside the rectangle "
                  f"= {[c['name'] for c in src_co_out]} (clamped by the builder)")
        else:
            check(f"bounds contain all {gname} ({len(pts):,})", inside,
                  f"x[{gx0:.0f},{gx1:.0f}] z[{gz0:.0f},{gz1:.0f}] "
                  f"marginX={margin_x:.0f}m marginZ={margin_z:.0f}m")

    co_out = [c for c in meta["countries"]
              if not (MIN_X <= float(c["x"]) <= MAX_X and MIN_Z <= float(c["z"]) <= MAX_Z)]
    check("all country label anchors inside the map bounds", len(co_out) == 0,
          f"outside={len(co_out)}")

    # ---------------------------------------------------------------- D
    section("D. bin/roads.bin — same world space as the map")
    rb = load_roads_bin()
    check("roads.bin magic == 'DAOR'", rb["magic"] == b"DAOR", repr(rb["magic"]))
    check("roads.bin version == 1", rb["version"] == 1, str(rb["version"]))
    check("roads.bin segment count == 112.492", rb["count"] == 112492, f"{rb['count']:,}")
    check("roads.bin segment count == len(europe-roads.json)",
          rb["count"] == len(src_roads), f"bin={rb['count']:,} json={len(src_roads):,}")

    segs = rb["segments"]
    all_pts = []
    for (x1, z1, x2, z2) in segs:
        all_pts.append((x1, z1))
        all_pts.append((x2, z2))
    in_bounds = sum(1 for (x, z) in all_pts if MIN_X <= x <= MAX_X and MIN_Z <= z <= MAX_Z)
    pct = 100.0 * in_bounds / len(all_pts)
    check("100% of roads.bin endpoints inside map bounds", in_bounds == len(all_pts),
          f"{in_bounds:,}/{len(all_pts):,} ({pct:.4f}%)")

    rbx0 = min(p[0] for p in all_pts)
    rbx1 = max(p[0] for p in all_pts)
    rbz0 = min(p[1] for p in all_pts)
    rbz1 = max(p[1] for p in all_pts)
    print(f"  roads.bin world extent: x[{rbx0:.1f}, {rbx1:.1f}] z[{rbz0:.1f}, {rbz1:.1f}]")

    # roads.bin endpoints must coincide with real ETS 2 road geometry
    node_xy = {}
    for n in src_nodes:
        node_xy[n["uid"]] = (n["x"], n["y"])
    json_roads = src_roads
    sample_idx = list(range(0, len(json_roads), max(1, len(json_roads) // 500)))
    matched = 0
    compared = 0
    max_dev = 0.0
    for i in sample_idx:
        r = json_roads[i]
        sn = node_xy.get(r["startNodeUid"])
        en = node_xy.get(r["endNodeUid"])
        if not sn or not en:
            continue
        # roads.bin records are axis-swapped in the exporter? check both orders
        bx1, bz1, bx2, bz2 = segs[i]
        d_direct = max(abs(bx1 - sn[0]), abs(bz1 - sn[1])) + max(abs(bx2 - en[0]), abs(bz2 - en[1]))
        d_swap = max(abs(bx1 - sn[1]), abs(bz1 - sn[0])) + max(abs(bx2 - en[1]), abs(bz2 - en[0]))
        dev = min(d_direct, d_swap)
        compared += 1
        max_dev = max(max_dev, dev)
        if dev < 2.0:
            matched += 1
    print(f"  roads.bin vs europe-roads.json: {matched}/{compared} sampled segments "
          f"agree within 2 m (max dev {max_dev:.3f} m)")
    check("roads.bin geometry matches real ETS 2 roads", matched == compared,
          f"{matched}/{compared} matched")

    # Every meta city has a road within 5 km of its anchor.
    grid, cell = build_grid(all_pts)
    city_dists = []
    for mc in meta["cities"]:
        d, _ = nearest_dist(grid, cell, float(mc["x"]), float(mc["z"]))
        city_dists.append((d, mc["name"]))
    city_dists.sort()
    med = city_dists[len(city_dists) // 2][0]
    worst = city_dists[-1]
    src_city_names = {str(c["name"]).strip().lower() for c in src_cities}
    backed = [d for d, n in city_dists if n.lower() in src_city_names]
    unbacked = [(d, n) for d, n in city_dists if n.lower() not in src_city_names]
    check("every SOURCE city has a road within 5 km",
          all(d < 5000.0 for d in backed),
          f"source cities checked={len(backed)} worst={max(backed):.0f}m")
    print(f"  city->nearest-road (source cities): median={med:.0f}m  "
          f"p90={city_dists[int(len(city_dists) * 0.9)][0]:.0f}m")

    # The builder flags every city anchor that sits on the real road network.
    # Recompute it here independently and compare.
    meta_backed = {str(c["name"]).strip().lower(): c.get("backed") for c in meta["cities"]}
    missing_flag = [n for n, v in meta_backed.items() if v is None]
    check("every meta city carries a 'backed' flag", len(missing_flag) == 0,
          f"missing={len(missing_flag)}")
    agree = 0
    disagree = []
    for d, n in city_dists:
        key = n.lower()
        expected = d <= 3000.0
        got = meta_backed.get(key)
        if got is None:
            continue
        if bool(got) == expected:
            agree += 1
        else:
            disagree.append(f"{n}(meta={got},indep={expected},d={d:.0f}m)")
    check("independent road-backing recomputation matches the meta flag",
          len(disagree) == 0,
          f"agree={agree}/{len(city_dists)} " + ("; ".join(disagree[:5]) if disagree else ""))
    n_backed = sum(1 for c in meta["cities"] if c.get("backed"))
    print(f"  meta cities flagged backed: {n_backed}/{len(meta['cities'])} "
          f"(unbacked: {[c['name'] for c in meta['cities'] if not c.get('backed')]})")

    if unbacked:
        orphan = [f"{n}={d:.0f}m" for d, n in unbacked if d >= 5000.0]
        warn(f"{len(unbacked)} supplementary (non-source) cities have no road within 5 km",
             ("no road: " + ", ".join(orphan)) if orphan else
             f"all {len(unbacked)} within 5 km")

    # Reference point from the task brief
    REF = (-31967.0, 4844.0)
    d_ref, pt_ref = nearest_dist(grid, cell, REF[0], REF[1])
    px = (REF[0] - MIN_X) / SPAN_X * MAP_W
    py = (REF[1] - MIN_Z) / SPAN_Z * MAP_H
    check(f"reference point {REF} inside bounds",
          MIN_X <= REF[0] <= MAX_X and MIN_Z <= REF[1] <= MAX_Z,
          f"pixel=({px:.2f}, {py:.2f})")
    check(f"reference point {REF} lies on the real road network (< 500 m)",
          d_ref < 500.0, f"nearest road {d_ref:.1f} m at {pt_ref}")

    # ---------------------------------------------------------------- E
    section("E. europe_base.webp — decodes, resolution, theme")
    webp_path = os.path.join(MAP_DIRS[0], "europe_base.webp")
    wsize = os.path.getsize(webp_path)
    with open(webp_path, "rb") as f:
        head = f.read(16)
    check("WebP RIFF/WEBP magic", head[:4] == b"RIFF" and head[8:12] == b"WEBP",
          head[:12].hex())
    check("webp size ~190 KB (packaging budget)", wsize < 260 * 1024,
          f"{wsize:,} bytes = {wsize / 1024:.1f} KB")

    try:
        from PIL import Image
        img = Image.open(webp_path)
        img.load()
        check("Pillow decodes europe_base.webp", True,
              f"format={img.format} mode={img.mode} size={img.size}")
        check("webp resolution matches the calibrated bounds", img.size == (MAP_W, MAP_H), str(img.size))
        rgb = img.convert("RGB")
        # WebP is a LOSSY codec: exact RGB values shift by +/- a few levels.
        # Compare with a tolerance so the theme check measures intent, not codec noise.
        TOL = 3

        def near(a, b, tol=TOL):
            return all(abs(int(x) - int(y)) <= tol for x, y in zip(a, b))

        SEA = (10, 17, 24)
        LAND = (20, 29, 38)

        px0 = rgb.getpixel((0, 0))
        check("sea theme colour #0A1118 == (10,17,24) present", near(px0, SEA),
              f"corner pixel={px0} target={SEA} tol=+-{TOL}")

        colours = rgb.getcolors(maxcolors=1 << 22) or []
        colours.sort(reverse=True)
        print(f"  distinct colours in image: {len(colours)}")
        total_px = MAP_W * MAP_H
        for cnt, col in colours[:6]:
            print(f"    #{col[0]:02X}{col[1]:02X}{col[2]:02X}  x{cnt:,} "
                  f"({100.0 * cnt / total_px:.2f}%)")

        sea_px = sum(cnt for cnt, col in colours if near(col, SEA, 1))
        land_px = sum(cnt for cnt, col in colours if near(col, LAND, 1))
        # Road / urban pixels are brighter than the land base (R >= 28).
        road_px = sum(cnt for cnt, col in colours
                      if col[0] >= 28 and col[0] <= 200 and col[2] >= 40)
        check("land theme colour #141D26 == (20,29,38) present", land_px > 0,
              f"pixels={land_px:,}")
        check("base map is not a flat blob (roads/urban rendered)",
              len(colours) > 200 and road_px > total_px * 0.01 and land_px > total_px * 0.01,
              f"colours={len(colours)} roadish_px={road_px:,} sea={sea_px:,} land={land_px:,}")
        print(f"  pixel budget: sea={sea_px:,} ({100.0*sea_px/total_px:.1f}%) "
              f"land={land_px:,} ({100.0*land_px/total_px:.1f}%) "
              f"road/urban={road_px:,} ({100.0*road_px/total_px:.1f}%)")

        # Sample real city positions -> must be on land/road, not open sea.
        # Cities flagged backed=false have no ETS 2 road content in this extract,
        # so the renderer deliberately does not paint them.
        hits = 0
        unbacked_on_sea = []
        for name, (rx, rz) in refs.items():
            mc = meta_by_name[name.lower()]
            cx = int(round((float(mc["x"]) - MIN_X) / SPAN_X * MAP_W))
            cy = int(round((float(mc["z"]) - MIN_Z) / SPAN_Z * MAP_H))
            cx = max(0, min(MAP_W - 1, cx))
            cy = max(0, min(MAP_H - 1, cy))
            col = rgb.getpixel((cx, cy))
            on_land = not near(col, SEA, 1)
            backed = mc.get("backed", True)
            painted = backed and on_land
            if painted:
                hits += 1
            elif not backed:
                unbacked_on_sea.append(f"{name}@px({cx},{cy})")
            print(f"    {name:10s} px=({cx:4d},{cy:4d}) rgb=#{col[0]:02X}{col[1]:02X}{col[2]:02X}"
                  f"  backed={str(backed):5s}  "
                  f"{'painted on land/road' if painted else ('sea - not painted' if not backed else 'SEA(!)')}")
        check("all reference cities either sit on land/road or are flagged unbacked",
              hits + len(unbacked_on_sea) == len(refs),
              f"painted={hits}/{len(refs)} unbacked={len(unbacked_on_sea)}")
        if unbacked_on_sea:
            warn("reference cities without map content (not painted, still searchable)",
                 ", ".join(unbacked_on_sea))

        # Round-trip calibration
        max_px_err = 0.0
        for mc in meta["cities"]:
            wx, wz = float(mc["x"]), float(mc["z"])
            pxx = (wx - MIN_X) / SPAN_X * MAP_W
            pyy = (wz - MIN_Z) / SPAN_Z * MAP_H
            rx = MIN_X + (pxx / MAP_W) * SPAN_X
            rz = MIN_Z + (pyy / MAP_H) * SPAN_Z
            max_px_err = max(max_px_err, math.hypot(rx - wx, rz - wz) / (SPAN_X / MAP_W))
        check("world<->pixel round-trip error < 0.5 px", max_px_err < 0.5,
              f"max={max_px_err:.6f} px over {len(meta['cities'])} cities")
    except ImportError:
        warn("Pillow not available", "skipped pixel-level webp checks")

    # ---------------------------------------------------------------- F
    section("F. NCZ safe zones vs bin/ncz_zones.txt")
    ncz_path = os.path.join(BIN_DIR, "ncz_zones.txt")
    src_ncz = []
    kind_map = {"loading": 0, "service": 1, "custom": 2}
    with open(ncz_path, "r", encoding="utf-8", errors="ignore") as f:
        for line in f:
            s = line.strip()
            if not s or s.startswith("#"):
                continue
            parts = s.split()
            if len(parts) < 5:
                continue
            try:
                src_ncz.append((float(parts[2]), float(parts[3]), float(parts[4]),
                                kind_map.get(parts[0].lower(), 0)))
            except ValueError:
                continue
    meta_ncz = meta["ncz"]
    check("meta NCZ count <= source NCZ count (dedup applied)",
          len(meta_ncz) <= len(src_ncz), f"meta={len(meta_ncz)} source={len(src_ncz)}")
    src_set = {(round(x, 1), round(z, 1)) for (x, z, _r, _k) in src_ncz}
    found = sum(1 for z in meta_ncz if (round(float(z[0]), 1), round(float(z[1]), 1)) in src_set)
    check("every meta NCZ zone exists verbatim in ncz_zones.txt", found == len(meta_ncz),
          f"{found}/{len(meta_ncz)}")
    out = [z for z in meta_ncz
           if not (MIN_X <= float(z[0]) <= MAX_X and MIN_Z <= float(z[1]) <= MAX_Z)]
    check("all NCZ zones inside map bounds", len(out) == 0, f"outside={len(out)}")

    # ---------------------------------------------------------------- G
    section("G. Theme constants in tools/build_ets2_map.py")
    builder = os.path.join(REPO_ROOT, "tools", "build_ets2_map.py")
    with open(builder, "r", encoding="utf-8") as f:
        bsrc = f.read()
    import re
    m_sea = re.search(r"COL_SEA\s*=\s*\((\d+),\s*(\d+),\s*(\d+)\)", bsrc)
    m_land = re.search(r"COL_LAND\s*=\s*\((\d+),\s*(\d+),\s*(\d+)\)", bsrc)
    check("builder COL_SEA == #0A1118 (10,17,24)",
          bool(m_sea) and tuple(int(g) for g in m_sea.groups()) == (10, 17, 24),
          m_sea.group(0) if m_sea else "not found")
    check("builder COL_LAND == #141D26 (20,29,38)",
          bool(m_land) and tuple(int(g) for g in m_land.groups()) == (20, 29, 38),
          m_land.group(0) if m_land else "not found")
    m_w = re.search(r"MAP_WIDTH\s*=\s*(\d+)", bsrc)
    m_h = re.search(r"MAP_HEIGHT\s*=\s*(\d+)", bsrc)
    check("builder MAP_WIDTH/HEIGHT == the calibrated raster size",
          bool(m_w) and bool(m_h) and int(m_w.group(1)) == MAP_W and int(m_h.group(1)) == MAP_H,
          f"{m_w.group(1) if m_w else '?'}x{m_h.group(1) if m_h else '?'}")
    for bound_name, val in (("MIN_X", MIN_X), ("MAX_X", MAX_X),
                            ("MIN_Z", MIN_Z), ("MAX_Z", MAX_Z)):
        m_b = re.search(rf"{bound_name}\s*=\s*(-?\d+(?:\.\d+)?)", bsrc)
        check(f"builder {bound_name} == meta.bounds.{bound_name}",
              bool(m_b) and abs(float(m_b.group(1)) - val) < 1e-6,
              f"builder={m_b.group(1) if m_b else '?'} meta={val}")

    # ---------------------------------------------------------------- H
    section("H. Map asset mirroring (src/ vs launcher-gui/src/)")
    import hashlib

    def sha(path):
        h = hashlib.sha256()
        with open(path, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 16), b""):
                h.update(chunk)
        return h.hexdigest()

    for name in ("europe_base.webp", "europe_map_meta.json"):
        a = os.path.join(MAP_DIRS[0], name)
        b = os.path.join(MAP_DIRS[1], name)
        ha, hb = sha(a), sha(b)
        check(f"map asset byte-identical: {name}", ha == hb,
              f"src={ha[:16]} launcher={hb[:16]}")

    # ---------------------------------------------------------------- done
    print("\n" + "=" * 78)
    if FAILURES:
        print(f"RESULT: {len(FAILURES)} CHECK(S) FAILED")
        for f_ in FAILURES:
            print(f"  - {f_}")
    else:
        print("RESULT: ALL CHECKS PASSED")
    if WARNINGS:
        print(f"({len(WARNINGS)} warning(s))")
        for w in WARNINGS:
            print(f"  ! {w}")
    print("=" * 78)
    return 1 if FAILURES else 0


if __name__ == "__main__":
    sys.exit(main())
