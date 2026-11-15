#!/usr/bin/env python3
r"""
TruckRoadMP Master 20x20 Sector Map Topology & Terrain Blueprint Generator (Stage 1B).

Generates:
  d:\TruckRoadMP\map_compiler\data\map_blueprint.json

Strictly enforces:
  - 100% Zero-DLC verified tokens from scs_verified_catalog.json & terrain_and_edge_catalog.json
  - Strict Base-38 <= 12-char token rule (^[0-9a-z_]{1,12}$) on ALL custom city/company/model units
  - Continental RHD prefabs (is_uk == False) & AI-active road looks on all driveable routes
  - Genuine ETS2 world coordinates: X=East-West (+East), Y_elev=Vertical (+Up), Z=North-South (+South, -North)
  - 20x20 sector grid: sx in -10..9, sz in -10..9 (4000m x 4000m per sector, 400 sectors total)
  - Zero dead ends & 1 single connected driveable graph (both WCC=1 and directed SCC=1)
  - Strict highway hierarchy: Level 1 Motorways NEVER crossed at-grade (interchanges/overpasses/underpasses only)
  - 4 Main Cities + 2 Intermediate Villages + interconnected Ara Sokaklar + speed bumps
  - Route A (2x2 Motorway + 8-pump plaza 176 + 15+ truck rest 239 + weighbridges at_2k001/ch_2x006 + gantries)
  - Route B (1x1 C-D Heritage Road + 2+1 passing bays + worn asphalt + lay-bys & viewpoints)
  - Route C (400m Excavated Roadworks -0.40m trench + model.tr_ramp_25m/tr_trench_40 + bypass)
  - Route D (Dirt Mountain Pass + 4 Wooden Log Bridges model.tr_bridge_01..03, >=7m water clearance)
  - Route E (3 Runaway Truck Ramps +15% uphill + model.tr_arrest_60 + clear recovery bypass loops)
  - Continuous river hydrology with Z_bed <= Z_water - 4.0m under every bridge & <= 6 water levels per sector
  - Exclusion masks: d_road >= half_w + 6.0m and d_river >= half_w + 3.0m for scenery/vegetation/buildings
"""

from __future__ import annotations

import json
import math
import random
import re
import sys
import time
from collections import defaultdict, deque
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Set, Tuple

DATA_DIR = Path(r"d:\TruckRoadMP\map_compiler\data")
SCS_CATALOG_PATH = DATA_DIR / "scs_verified_catalog.json"
TERRAIN_CATALOG_PATH = DATA_DIR / "terrain_and_edge_catalog.json"
OUT_BLUEPRINT_PATH = DATA_DIR / "map_blueprint.json"

SECTOR_SIZE = 4000.0
SX_MIN, SX_MAX = -10, 9
SZ_MIN, SZ_MAX = -10, 9
WORLD_MIN = -40000.0
WORLD_MAX = 40000.0

BASE38_TOKEN_RE = re.compile(r"^[0-9a-z_]{1,12}$")

STAGE1A_CUSTOM_MODELS: Dict[str, Dict[str, Any]] = {
    "model.tr_bridge_01": {
        "unit": "model.tr_bridge_01",
        "token": "tr_bridge_01",
        "slug": "wood_log_bridge_36m",
        "span_m": 36.0,
        "width_m": 9.0,
        "deck_y": 0.0,
        "pier_depth_m": 11.0,
        "ets2_bb_min": [-6.11, -11.015, -18.472],
        "ets2_bb_max": [6.034, 1.18, 18.477],
    },
    "model.tr_bridge_02": {
        "unit": "model.tr_bridge_02",
        "token": "tr_bridge_02",
        "slug": "wood_truss_bridge_44m",
        "span_m": 44.0,
        "width_m": 9.0,
        "deck_y": 0.0,
        "pier_depth_m": 12.0,
        "ets2_bb_min": [-6.713, -12.019, -22.521],
        "ets2_bb_max": [6.651, 6.81, 22.524],
    },
    "model.tr_bridge_03": {
        "unit": "model.tr_bridge_03",
        "token": "tr_bridge_03",
        "slug": "wood_gorge_bridge_30m",
        "span_m": 30.0,
        "width_m": 8.6,
        "deck_y": 0.0,
        "pier_depth_m": 12.0,
        "ets2_bb_min": [-6.274, -12.022, -15.441],
        "ets2_bb_max": [6.274, 1.05, 15.427],
    },
    "model.tr_trench_40": {
        "unit": "model.tr_trench_40",
        "token": "tr_trench_40",
        "slug": "excavated_trench_segment",
        "span_m": 40.0,
        "width_m": 14.5,
        "drive_y": -0.40,
        "ets2_bb_min": [-7.25, -0.75, -20.091],
        "ets2_bb_max": [7.25, 0.962, 20.09],
    },
    "model.tr_ramp_25m": {
        "unit": "model.tr_ramp_25m",
        "token": "tr_ramp_25m",
        "slug": "excavated_ramp_25m",
        "span_m": 25.0,
        "width_m": 14.04,
        "entry_y": 0.0,
        "exit_y": -0.40,
        "ets2_bb_min": [-7.02, -0.75, -12.51],
        "ets2_bb_max": [7.02, 0.781, 12.511],
    },
    "model.tr_arrest_60": {
        "unit": "model.tr_arrest_60",
        "token": "tr_arrest_60",
        "slug": "runaway_arrestor_bed",
        "span_m": 60.0,
        "width_m": 10.0,
        "open_entry_z": -30.0,
        "safe_exit_max_z": 25.0,
        "berm_z_range": [26.5, 30.0],
        "ets2_bb_min": [-5.0, -0.45, -30.0],
        "ets2_bb_max": [5.0, 2.244, 30.0],
    },
}


def is_valid_base38_token(tok: str) -> bool:
    return bool(BASE38_TOKEN_RE.match(tok))


def wrap_angle(a: float) -> float:
    return (a + math.pi) % (2.0 * math.pi) - math.pi


def clamp(v: float, lo: float, hi: float) -> float:
    return lo if v < lo else (hi if v > hi else v)


def smoothstep(t: float) -> float:
    t = clamp(t, 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def sector_coords(x: float, z: float) -> Tuple[int, int]:
    sx = int(math.floor(x / SECTOR_SIZE))
    sz = int(math.floor(z / SECTOR_SIZE))
    return max(SX_MIN, min(SX_MAX, sx)), max(SZ_MIN, min(SZ_MAX, sz))


def sector_name(sx: int, sz: int) -> str:
    return f"sec{sx:+05d}{sz:+05d}"


def dist_point_to_seg_2d(px: float, pz: float, ax: float, az: float, bx: float, bz: float) -> Tuple[float, float]:
    vx, vz = bx - ax, bz - az
    wx, wz = px - ax, pz - az
    vv = vx * vx + vz * vz
    if vv <= 1e-12:
        return math.hypot(wx, wz), 0.0
    t = clamp((wx * vx + wz * vz) / vv, 0.0, 1.0)
    cx, cz = ax + t * vx, az + t * vz
    return math.hypot(px - cx, pz - cz), t


def segs_intersect_2d(a: Tuple[float, float], b: Tuple[float, float], c: Tuple[float, float], d: Tuple[float, float]) -> Optional[Tuple[float, float, float, float]]:
    """Returns (ix, iz, t_ab, u_cd) if open/closed segments intersect in 2D."""
    ax, az = a
    bx, bz = b
    cx, cz = c
    dx, dz = d
    r_x, r_z = bx - ax, bz - az
    s_x, s_z = dx - cx, dz - cz
    denom = r_x * s_z - r_z * s_x
    if abs(denom) < 1e-9:
        return None
    qpx, qpz = cx - ax, cz - az
    t = (qpx * s_z - qpz * s_x) / denom
    u = (qpx * r_z - qpz * r_x) / denom
    if 0.0 <= t <= 1.0 and 0.0 <= u <= 1.0:
        return (ax + t * r_x, az + t * r_z, t, u)
    return None


# =============================================================================
# 1. HYDROLOGY & CONTINUOUS MULTI-BIOME TERRAIN HEIGHTFIELD
# =============================================================================

class HydrologyTerrainModel:
    """Continuous 80km x 80km heightfield + river network with guaranteed riverbed clearance."""

    def __init__(self) -> None:
        # Rivers as polylines with half-width and stepped water-level function
        # Main River flows from South (-1500, +37500) -> City 3 (-3400, +19000) -> East of City 2 (+1500, 0) -> NW Bay (-23500, -21500)
        self.main_river_pts: List[Tuple[float, float]] = [
            (-1500.0, 38500.0),
            (-2600.0, 29000.0),
            (-3400.0, 22000.0),
            (-3400.0, 19000.0),
            (-2400.0, 12000.0),
            (+800.0, 4500.0),
            (+1500.0, 0.0),
            (+900.0, -5500.0),
            (-3000.0, -10500.0),
            (-11000.0, -14800.0),
            (-18500.0, -18200.0),
            (-23500.0, -21500.0),
            (-28000.0, -26000.0),
        ]
        # Eastern Alpine Gorge River: flows from (+28500, -18500) -> SE of City 4 gorge -> Village 2 valley -> joins Main River at (+800, +4500)
        self.mountain_river_pts: List[Tuple[float, float]] = [
            (28500.0, -18500.0),
            (26500.0, -12000.0),
            (24500.0, -6800.0),   # Wooden Bridge 4 crosses here
            (23400.0, -4800.0),   # Gorge curves SE around City 4 plateau cleanly!
            (23150.0, -2800.0),
            (21200.0, -1800.0),   # Wooden Bridge 3 crosses here
            (19000.0, 500.0),
            (18400.0, 1020.0),    # Wooden Bridge 2 crosses here
            (17500.0, 1800.0),
            (15400.0, 3480.0),    # Wooden Bridge 1 crosses here
            (15000.0, 3800.0),
            (13500.0, 4800.0),    # East Foothills Motorway Viaduct crosses here (Y_hw~70m, Y_water=48m)
            (9500.0, 5800.0),
            (5500.0, 4800.0),
            (800.0, 4500.0),
        ]
        # Western Valley Creek: flows from SW Highlands (-28500, +29000) -> (-27000, +10000) -> (-26500, -8000) -> NW Bay (-27000, -21000)
        self.west_creek_pts: List[Tuple[float, float]] = [
            (-28500.0, 30000.0),
            (-27500.0, 16000.0),
            (-27000.0, 2000.0),
            (-26500.0, -11000.0),
            (-26800.0, -21000.0),
        ]

        # Lakes (cx, cz, rx, rz, water_y)
        self.lakes: List[Dict[str, Any]] = [
            {"id": "lake_ne_alpine", "cx": 29500.0, "cz": -29500.0, "rx": 1800.0, "rz": 1400.0, "water_y": 180.0},
            {"id": "lake_se_valley", "cx": 23500.0, "cz": 27500.0, "rx": 1600.0, "rz": 1200.0, "water_y": 64.0},
            {"id": "lake_n_central", "cx": 5000.0, "cz": -30000.0, "rx": 1400.0, "rz": 1100.0, "water_y": 24.0},
        ]

        # Precompute cumulative distances along rivers for fast spatial bounding
        self.rivers = [
            {
                "id": "main_river",
                "name": "Grand Valley & Port River",
                "pts": self.main_river_pts,
                "half_w": 42.0,
                "bank_w": 36.0,
                "water_fn": self._main_river_water_y,
            },
            {
                "id": "mountain_river",
                "name": "Eastern Alpine Gorge River",
                "pts": self.mountain_river_pts,
                "half_w": 22.0,
                "bank_w": 28.0,
                "water_fn": self._mountain_river_water_y,
            },
            {
                "id": "west_creek",
                "name": "Western Valley Creek",
                "pts": self.west_creek_pts,
                "half_w": 18.0,
                "bank_w": 24.0,
                "water_fn": self._west_creek_water_y,
            },
        ]

        # City/Hub flattening plateaus (cx, cz, radius, blend_r, target_y)
        self.plateaus: List[Tuple[float, float, float, float, float]] = [
            (-22200.0, -18000.0, 2400.0, 900.0, 10.0),   # City 1 NW Port
            (-19000.0, -18000.0, 700.0, 500.0, 16.0),    # IC NW Diamond
            (-4500.0, 0.0, 900.0, 600.0, 42.0),          # IC Central Clover
            (-2400.0, -2400.0, 2100.0, 800.0, 42.0),     # City 2 Central Hub
            (-3400.0, 19000.0, 1900.0, 800.0, 46.0),     # City 3 Southern River Town (above Z_water=36m!)
            (21800.0, -4000.0, 1150.0, 650.0, 220.0),    # City 4 Mountain Peak Town (clear of East canyon!)
            (19500.0, -11000.0, 900.0, 600.0, 195.0),    # IC East Mountain T
            (-12000.0, 6000.0, 1100.0, 600.0, 48.0),     # Village 1 Valley Heritage
            (10000.0, 8000.0, 1100.0, 600.0, 95.0),      # Village 2 Foothills Pass
            (-7500.0, 12500.0, 750.0, 400.0, 44.0),      # Route C Roadworks Valley Plain
            (-11500.0, 0.0, 700.0, 400.0, 40.0),         # Gas Plaza 176
            (-11500.0, -25800.0, 850.0, 500.0, 20.0),    # Rest Plaza mod_ger_83 / 239
            (13500.0, 0.0, 700.0, 500.0, 64.0),          # IC East Foothills
            (13500.0, -8100.0, 750.0, 450.0, 71.0),      # Runaway 1 base
        ]

    @staticmethod
    def _main_river_water_y(x: float, z: float) -> float:
        # Discrete stepped reaches (weirs far away from bridges at Z=0, Z=19000, Z=22000)
        if z >= 27000.0:
            return 48.0
        if z >= 13500.0:
            return 36.0
        if z >= -6500.0:
            return 24.0
        if z >= -15500.0:
            return 12.0
        return 0.0

    @staticmethod
    def _mountain_river_water_y(x: float, z: float) -> float:
        # Weirs strictly between bridges & below East Foothills Motorway (X=13500, Y_hw=70m):
        # Bridge 4 at (24500,-6800) -> x>=23200 => 180.0
        # Bridge 3 at (21200,-1800) -> 20000<=x<23200 => 146.0
        # Bridge 2 at (18400,+1020) -> 17200<=x<20000 => 112.0
        # Bridge 1 at (15400,+3480) -> 14200<=x<17200 => 80.0
        # East Motorway at X=13500  ->  6500<=x<14200 => 48.0
        if x >= 23200.0:
            return 180.0
        if x >= 20000.0:
            return 146.0
        if x >= 17200.0:
            return 112.0
        if x >= 14200.0:
            return 80.0
        if x >= 6500.0:
            return 48.0
        return 24.0

    @staticmethod
    def _west_creek_water_y(x: float, z: float) -> float:
        if z >= 20000.0:
            return 36.0
        if z >= 6000.0:
            return 24.0
        if z >= -12000.0:
            return 12.0
        return 0.0

    def is_nw_bay(self, x: float, z: float) -> float:
        """Returns [0,1] coastal bay factor in NW quadrant (X < -23500, Z < -21500)."""
        # Diagonal bay edge roughly x + z < -45000 AND x < -23000 AND z < -20500
        dx = (-23200.0 - x) / 2800.0
        dz = (-21200.0 - z) / 2800.0
        if dx <= 0.0 or dz <= 0.0:
            return 0.0
        return smoothstep(min(dx, dz))

    def dist_to_river(self, x: float, z: float) -> Tuple[float, float, Dict[str, Any]]:
        """Returns (min_dist_edge, water_y, river_dict) across all rivers."""
        best_d = 1e9
        best_wy = 0.0
        best_riv = self.rivers[0]
        for riv in self.rivers:
            pts = riv["pts"]
            for i in range(len(pts) - 1):
                ax, az = pts[i]
                bx, bz = pts[i + 1]
                # quick bbox reject
                if (x < min(ax, bx) - 250.0 or x > max(ax, bx) + 250.0 or
                        z < min(az, bz) - 250.0 or z > max(az, bz) + 250.0):
                    continue
                d, _ = dist_point_to_seg_2d(x, z, ax, az, bx, bz)
                if d < best_d:
                    best_d = d
                    best_riv = riv
                    best_wy = riv["water_fn"](x, z)
        return best_d, best_wy, best_riv

    def _base_macro_terrain(self, x: float, z: float) -> float:
        # 1. Smooth East-West alpine uplift + North-South coastal gradient
        east_t = smoothstep((x - 5000.0) / 22000.0)
        south_t = smoothstep((z + 18000.0) / 48000.0)
        base = 18.0 + 34.0 * south_t + 195.0 * east_t

        # 2. Rolling organic hills (multi-frequency trig waves — continuous C^inf)
        hills = (
            18.0 * math.sin(x * 0.00018) * math.cos(z * 0.00021)
            + 12.0 * math.sin((x + z) * 0.00031 + 0.7)
            + 6.5 * math.cos(x * 0.00062 - z * 0.00049)
        )
        # Amplify ridges in the Eastern Mountain Massif (x > 14000)
        mtn_amp = smoothstep((x - 14000.0) / 14000.0)
        alpine_peaks = mtn_amp * (
            75.0 * (0.5 + 0.5 * math.sin(x * 0.00027 + 1.2) * math.cos(z * 0.00029))
            + 42.0 * math.sin(x * 0.00055 - z * 0.00045)
        )
        h = base + hills + alpine_peaks

        # 3. Coastal gentle slope toward NW Bay (water_y = 0.0)
        coast_t = smoothstep((-16000.0 - x) / 14000.0) * smoothstep((-14000.0 - z) / 14000.0)
        h = h * (1.0 - 0.75 * coast_t) + 6.0 * coast_t

        # 4. City / Hub flattening plateaus (ensures smooth urban basins)
        for px, pz, pr, pblend, py in self.plateaus:
            d = math.hypot(x - px, z - pz)
            if d < pr + pblend:
                w = 1.0 - smoothstep((d - pr) / pblend)
                h = h * (1.0 - w) + py * w

        # 5. NW Bay underwater bathymetry (below water_y = 0.0)
        bay_f = self.is_nw_bay(x, z)
        if bay_f > 0.0:
            bay_bed = -8.5 - 3.5 * math.sin(x * 0.0003) * math.cos(z * 0.0003)
            h = h * (1.0 - bay_f) + bay_bed * bay_f

        # 6. Lakes carving (Z_bed <= water_y - 4.0)
        for lk in self.lakes:
            nx = (x - lk["cx"]) / lk["rx"]
            nz = (z - lk["cz"]) / lk["rz"]
            rn = math.hypot(nx, nz)
            if rn < 1.35:
                w = 1.0 - smoothstep((rn - 0.85) / 0.50)
                bed_y = lk["water_y"] - 4.5
                h = h * (1.0 - w) + min(h, bed_y) * w

        return h

    @staticmethod
    def river_half_width_at(riv: Dict[str, Any], x: float, z: float) -> float:
        # Upper alpine gorge (X >= 14200) narrows cleanly to 11.5m half-width (23m stream)
        # so 30m/36m/44m wooden log bridges sit solidly on dry rock riverbanks.
        if riv["id"] == "mountain_river" and x >= 14200.0:
            return 11.5
        return float(riv["half_w"])

    def sample_height(self, x: float, z: float) -> float:
        """Evaluates final continuous terrain height including smooth riverbanks & deep channels."""
        h = self._base_macro_terrain(x, z)

        # Carve continuous river channels with gentle banks & guaranteed Z_bed <= Z_water - 4.0m
        d_riv, wy, riv = self.dist_to_river(x, z)
        hw = self.river_half_width_at(riv, x, z)
        bw = riv["bank_w"]
        if d_riv < hw + bw:
            bed_y = wy - 4.2
            if d_riv <= hw:
                h = min(h, bed_y)
            else:
                t = smoothstep((d_riv - hw) / bw)
                bank_target = max(h, wy + 2.2)
                # Smoothly slope bank from bed_y to natural bank_target (no sawtooth cliffs!)
                carved = bed_y * (1.0 - t) + bank_target * t
                h = min(h, carved)
        return round(h, 3)

    def sample_natural_ground(self, x: float, z: float) -> float:
        """Natural terrain height outside river carving (used to guide elevated bridge approaches)."""
        return round(self._base_macro_terrain(x, z), 3)

    def biome_at(self, x: float, z: float) -> str:
        if self.is_nw_bay(x, z) > 0.4:
            return "coastal_bay"
        if x < -14000.0 and z < -10000.0:
            return "coastal_port_plain"
        if x >= 15000.0:
            return "alpine_mountain_forest"
        if x >= 8000.0:
            return "foothills_forest"
        if z >= 14000.0:
            return "southern_river_valley"
        return "central_green_valley"

    def sector_water_levels(self, sx: int, sz: int) -> List[float]:
        """Samples all distinct water surface levels present inside sector (sx, sz), capped <= 6."""
        x0, x1 = sx * SECTOR_SIZE, (sx + 1) * SECTOR_SIZE
        z0, z1 = sz * SECTOR_SIZE, (sz + 1) * SECTOR_SIZE
        levels: Set[float] = set()
        # Sample on 200m grid inside sector for bay, lakes, and river corridors
        step = 200.0
        nx = int(SECTOR_SIZE / step) + 1
        for ix in range(nx):
            x = x0 + ix * step
            for iz in range(nx):
                z = z0 + iz * step
                if self.is_nw_bay(x, z) > 0.05:
                    levels.add(0.0)
                for lk in self.lakes:
                    if math.hypot((x - lk["cx"]) / lk["rx"], (z - lk["cz"]) / lk["rz"]) < 1.15:
                        levels.add(lk["water_y"])
                d, wy, riv = self.dist_to_river(x, z)
                if d <= self.river_half_width_at(riv, x, z) + riv["bank_w"]:
                    levels.add(wy)
        # Also include river water level if a polyline passes directly through sector bbox
        for riv in self.rivers:
            pts = riv["pts"]
            for i in range(len(pts) - 1):
                ax, az = pts[i]
                bx, bz = pts[i + 1]
                if max(ax, bx) >= x0 - 80 and min(ax, bx) <= x1 + 80 and max(az, bz) >= z0 - 80 and min(az, bz) <= z1 + 80:
                    for k in range(5):
                        t = k / 4.0
                        px, pz = ax + t * (bx - ax), az + t * (bz - az)
                        if x0 - 80 <= px <= x1 + 80 and z0 - 80 <= pz <= z1 + 80:
                            levels.add(riv["water_fn"](px, pz))
        return sorted(levels)


# =============================================================================
# 2. GRAPH, PREFAB & ROAD BUILDER
# =============================================================================

class MapTopologyBuilder:
    def __init__(self, scs_cat: Dict[str, Any], ter_cat: Dict[str, Any], hydro: HydrologyTerrainModel) -> None:
        self.scs = scs_cat
        self.ter = ter_cat
        self.hydro = hydro
        self.prefab_defs = scs_cat["prefabs"]["items"]
        self.road_look_defs = scs_cat["road_looks"]["items"]
        self.valid_road_mats = {m["unit"] for m in scs_cat["road_materials"]}
        self.valid_scenery = set(scs_cat["models"]["scenery_and_props"].keys())
        self.valid_buildings = set(scs_cat["models"]["ets2map_buildings"].keys())
        self.valid_models = self.valid_scenery | self.valid_buildings
        self.valid_signs = set(scs_cat["signs"]["def_signs"].keys())
        self.valid_veg = set(scs_cat["vegetation"]["presets"].keys())
        self.valid_companies = set(scs_cat["companies"]["items"].keys())
        self.valid_cities = {c["token"] for c in scs_cat["cities"]}
        self.valid_countries = {c["token"] for c in scs_cat["countries"]}
        self.valid_terrain_mats = set(ter_cat["terrain_materials"]["items"].keys())
        self.valid_terrain_profiles = set(ter_cat["terrain_profiles"]["items"].keys())
        self.valid_road_edges = set(ter_cat["road_edges"].keys())

        self.nodes: List[Dict[str, Any]] = []
        self.node_by_uid: Dict[str, Dict[str, Any]] = {}
        self.prefabs: List[Dict[str, Any]] = []
        self.roads: List[Dict[str, Any]] = []
        self.cities_out: List[Dict[str, Any]] = []
        self.villages_out: List[Dict[str, Any]] = []
        self.companies_out: List[Dict[str, Any]] = []
        self.scenery_anchors: List[Dict[str, Any]] = []
        self.infrastructure_overlays: List[Dict[str, Any]] = []
        self.sign_anchors: List[Dict[str, Any]] = []
        self.road_attachments: List[Dict[str, Any]] = []
        self.vegetation_zones: List[Dict[str, Any]] = []
        self.custom_models: List[Dict[str, Any]] = []
        self.custom_asset_requests: List[Dict[str, Any]] = []
        self.bridges_log: List[Dict[str, Any]] = []
        self.runaway_ramps_log: List[Dict[str, Any]] = []
        self.roadworks_log: List[Dict[str, Any]] = []
        self.interchanges_log: List[Dict[str, Any]] = []
        self.plazas_log: List[Dict[str, Any]] = []
        self.laybys_log: List[Dict[str, Any]] = []

        self._uid_counter = 1
        self._node_port_meta: Dict[str, Dict[str, Any]] = {}  # uid -> {"prefab_uid", "in_c", "out_c", "in_ang", "out_ang", "two_way_yard"}

    def next_uid(self, prefix: int = 0x70) -> str:
        val = (prefix << 56) | self._uid_counter
        self._uid_counter += 1
        return f"{val:016x}"

    def road_half_width(self, look_token: str) -> float:
        r = self.road_look_defs[look_token]
        off = float(r.get("road_offset") or 0.0)
        l_cnt = int(r.get("lane_count_left") or 0)
        r_cnt = int(r.get("lane_count_right") or 0)
        if r.get("road_size_right") is not None:
            w = float(r["road_size_right"])
            return off * 0.5 + w
        tw_r = float(r.get("template_width_right_m") or r.get("template_width_left_m") or 8.0)
        if off > 0.0 and l_cnt > 0 and r_cnt > 0:
            return off * 0.5 + tw_r
        return tw_r * 0.5

    def add_node(self, x: float, y_elev: float, z: float, rotation: float, pitch: float = 0.0, country: str = "germany") -> Dict[str, Any]:
        uid = self.next_uid(0x71)
        sx, sz = sector_coords(x, z)
        node = {
            "uid": uid,
            "x": round(x, 4),
            "y_elev": round(y_elev, 4),
            "z": round(z, 4),
            "rotation": round(wrap_angle(rotation), 6),
            "pitch": round(pitch, 6),
            "sector": sector_name(sx, sz),
            "country": country,
            "backward_item_uid": None,
            "forward_item_uid": None,
        }
        self.nodes.append(node)
        self.node_by_uid[uid] = node
        return node

    def _prefab_world_nodes(self, token: str, base_x: float, base_y: float, base_z: float, theta: float) -> List[Dict[str, Any]]:
        pd = self.prefab_defs[token]
        assert not pd["is_uk"], f"UK prefab forbidden: {token}"
        c, s = math.cos(theta), math.sin(theta)
        res = []
        for idx, ln in enumerate(pd["nodes"]):
            wx = base_x + ln["x"] * c - ln["y"] * s
            wz = base_z + ln["x"] * s + ln["y"] * c
            wy = base_y + ln["z"]
            in_ang = wrap_angle(ln["rotation"] + theta)
            out_ang = wrap_angle(in_ang + math.pi)
            res.append({
                "idx": idx,
                "x": wx,
                "y_elev": wy,
                "z": wz,
                "in_ang": in_ang,
                "out_ang": out_ang,
                "in_c": len(ln.get("inputLanes", [])),
                "out_c": len(ln.get("outputLanes", [])),
            })
        return res

    def place_prefab(
        self,
        token: str,
        base_x: float,
        base_y: float,
        base_z: float,
        theta: float,
        role: str,
        city_token: Optional[str] = None,
        country: str = "germany",
        anchor_node_idx: Optional[int] = None,
        anchor_xyz: Optional[Tuple[float, float, float]] = None,
        snap_nodes: Optional[Dict[int, str]] = None,
    ) -> Dict[str, Any]:
        """Places a continental zero-DLC prefab with originNodeIndex=0."""
        pd = self.prefab_defs[token]
        assert not pd["is_uk"], f"UK prefab forbidden: {token}"

        if anchor_node_idx is not None and anchor_xyz is not None:
            ln = pd["nodes"][anchor_node_idx]
            c, s = math.cos(theta), math.sin(theta)
            base_x = anchor_xyz[0] - (ln["x"] * c - ln["y"] * s)
            base_z = anchor_xyz[2] - (ln["x"] * s + ln["y"] * c)
            base_y = anchor_xyz[1] - ln["z"]

        wnodes = self._prefab_world_nodes(token, base_x, base_y, base_z, theta)
        p_uid = self.next_uid(0x72)
        node_uids: List[str] = []
        snaps = snap_nodes or {}
        is_yard = all(w["in_c"] == 0 and w["out_c"] == 0 for w in wnodes)

        for w in wnodes:
            idx = w["idx"]
            if idx in snaps:
                nuid = snaps[idx]
                ex = self.node_by_uid[nuid]
                assert math.hypot(ex["x"] - w["x"], ex["z"] - w["z"]) < 0.05, (
                    f"Snap error on {token}[{idx}]: {ex['x']},{ex['z']} vs {w['x']},{w['z']}"
                )
                node_uids.append(nuid)
                ex["backward_item_uid"] = ex["backward_item_uid"] or p_uid
            else:
                n = self.add_node(w["x"], w["y_elev"], w["z"], w["in_ang"], country=country)
                n["forward_item_uid"] = p_uid
                nuid = n["uid"]
                node_uids.append(nuid)
                self._node_port_meta[nuid] = {
                    "prefab_uid": p_uid,
                    "prefab_token": token,
                    "node_idx": idx,
                    "in_c": w["in_c"],
                    "out_c": w["out_c"],
                    "in_ang": w["in_ang"],
                    "out_ang": w["out_ang"],
                    "is_yard": is_yard,
                }

        sx, sz = sector_coords(base_x, base_z)
        prefab_rec = {
            "uid": p_uid,
            "token": token,
            "path": pd["path"],
            "is_uk": False,
            "role": role,
            "city_token": city_token,
            "country": country,
            "x": round(base_x, 4),
            "y_elev": round(base_y, 4),
            "z": round(base_z, 4),
            "theta_rad": round(wrap_angle(theta), 6),
            "origin_node_index": 0,
            "node_uids": node_uids,
            "sector": sector_name(sx, sz),
            "bbox_local": pd.get("pmg_bbox"),
            "semaphore_count": pd["semaphore_count"],
            "spawn_point_types": pd["spawn_point_type_names"],
            "active_port_indices": [],
        }
        self.prefabs.append(prefab_rec)
        return prefab_rec

    def snap_yard_to_junction(self, yard_token: str, yard_node_idx: int, target_prefab: Dict[str, Any], target_node_idx: int, role: str, city_token: Optional[str] = None, country: str = "germany") -> Dict[str, Any]:
        """Attaches a yard/service/parking prefab directly onto a junction node (zero dead-end spur!)."""
        target_nuid = target_prefab["node_uids"][target_node_idx]
        t_node = self.node_by_uid[target_nuid]
        t_meta = self._node_port_meta[target_nuid]
        ln = self.prefab_defs[yard_token]["nodes"][yard_node_idx]
        # Align yard inward direction opposite to junction inward direction
        desired_in_ang = wrap_angle(t_meta["in_ang"] + math.pi)
        theta = wrap_angle(desired_in_ang - ln["rotation"])
        p = self.place_prefab(
            yard_token, 0.0, 0.0, 0.0, theta, role=role, city_token=city_token, country=country,
            anchor_node_idx=yard_node_idx, anchor_xyz=(t_node["x"], t_node["y_elev"], t_node["z"]),
            snap_nodes={yard_node_idx: target_nuid},
        )
        p["active_port_indices"].append(yard_node_idx)
        target_prefab["active_port_indices"].append(target_node_idx)
        p["snapped_parent_prefab_uid"] = target_prefab["uid"]
        return p

    def _elevation_profile(
        self,
        pts_xz: List[Tuple[float, float]],
        y_start: float,
        y_end: float,
        elev_mode: str,
        max_grade: float,
        fixed_y_fn: Optional[Callable[[float, float, float], float]] = None,
        hierarchy: str = "",
    ) -> Tuple[List[float], List[bool]]:
        """Generates smooth longitudinal elevation profile along polyline points + L1 overpass enforcement."""
        n = len(pts_xz)
        s_cum = [0.0]
        for i in range(1, n):
            s_cum.append(s_cum[-1] + math.hypot(pts_xz[i][0] - pts_xz[i - 1][0], pts_xz[i][1] - pts_xz[i - 1][1]))
        total_s = max(s_cum[-1], 1e-3)

        # Detect any 2D crossing over existing Level 1 Motorway segments for automatic grade separation
        l1_crossings: List[Tuple[float, float, float]] = []
        if hierarchy and not hierarchy.startswith("level1_") and total_s > 60.0:
            p0x, p0z = pts_xz[0]
            p1x, p1z = pts_xz[-1]
            # Fast segment bbox prefilter
            bx0 = min(p[0] for p in pts_xz) - 20.0
            bx1 = max(p[0] for p in pts_xz) + 20.0
            bz0 = min(p[1] for p in pts_xz) - 20.0
            bz1 = max(p[1] for p in pts_xz) + 20.0
            l1_segs = []
            for r in self.roads:
                if not r["hierarchy"].startswith("level1_"):
                    continue
                ra = self.node_by_uid[r["start_node_uid"]]
                rb = self.node_by_uid[r["end_node_uid"]]
                if max(ra["x"], rb["x"]) < bx0 or min(ra["x"], rb["x"]) > bx1 or max(ra["z"], rb["z"]) < bz0 or min(ra["z"], rb["z"]) > bz1:
                    continue
                l1_segs.append((ra, rb))
            if l1_segs:
                for i in range(n - 1):
                    ax, az = pts_xz[i]
                    bx, bz = pts_xz[i + 1]
                    for ra, rb in l1_segs:
                        hit = segs_intersect_2d((ax, az), (bx, bz), (ra["x"], ra["z"]), (rb["x"], rb["z"]))
                        if hit is not None:
                            ix, iz, _, u = hit
                            if math.hypot(ix - p0x, iz - p0z) > 30.0 and math.hypot(ix - p1x, iz - p1z) > 30.0:
                                hw_y = ra["y_elev"] + u * (rb["y_elev"] - ra["y_elev"])
                                l1_crossings.append((ix, iz, hw_y + 8.0))

        ys: List[float] = []
        is_bridge: List[bool] = []
        for i, (px, pz) in enumerate(pts_xz):
            t = s_cum[i] / total_s
            if fixed_y_fn is not None:
                y = fixed_y_fn(t, px, pz)
                d_riv, wy, riv = self.hydro.dist_to_river(px, pz)
                rhw = self.hydro.river_half_width_at(riv, px, pz)
                br = (d_riv <= rhw + riv["bank_w"] * 0.7) or (self.hydro.is_nw_bay(px, pz) > 0.05)
                for cx, cz, target_over_y in l1_crossings:
                    dc = math.hypot(px - cx, pz - cz)
                    if dc < 280.0:
                        w = 1.0 - smoothstep(dc / 280.0)
                        y = max(y, y * (1.0 - w) + target_over_y * w)
                        if dc < 55.0:
                            br = True
                ys.append(y)
                is_bridge.append(br)
                continue

            if elev_mode == "linear":
                y = y_start + (y_end - y_start) * t
                br = False
                for cx, cz, target_over_y in l1_crossings:
                    dc = math.hypot(px - cx, pz - cz)
                    if dc < 280.0:
                        w = 1.0 - smoothstep(dc / 280.0)
                        y = max(y, y * (1.0 - w) + target_over_y * w)
                        if dc < 55.0:
                            br = True
                ys.append(y)
                is_bridge.append(br)
                continue

            # Ground-following with bridge elevation clearance over rivers/bays
            d_riv, wy, riv = self.hydro.dist_to_river(px, pz)
            rhw = self.hydro.river_half_width_at(riv, px, pz)
            in_bay = self.hydro.is_nw_bay(px, pz) > 0.05
            in_riv = d_riv <= rhw + riv["bank_w"]
            if in_bay:
                nat = max(self.hydro.sample_natural_ground(px, pz), 12.0)
                br = True
            elif in_riv:
                nat = max(self.hydro.sample_natural_ground(px, pz), wy + 8.0)
                br = True
            else:
                nat = self.hydro.sample_height(px, pz)
                br = False
            blend_end = smoothstep(min(t / 0.12, 1.0)) if t < 0.5 else smoothstep(min((1.0 - t) / 0.12, 1.0))
            if t <= 0.12:
                y = y_start * (1.0 - blend_end) + nat * blend_end
            elif t >= 0.88:
                y = y_end * (1.0 - blend_end) + nat * blend_end
            else:
                y = nat
            for cx, cz, target_over_y in l1_crossings:
                dc = math.hypot(px - cx, pz - cz)
                if dc < 280.0:
                    w = 1.0 - smoothstep(dc / 280.0)
                    y = max(y, y * (1.0 - w) + target_over_y * w)
                    if dc < 55.0:
                        br = True
            ys.append(y)
            is_bridge.append(br)

        ys[0] = y_start
        ys[-1] = y_end

        if fixed_y_fn is None and elev_mode != "linear" and n > 2:
            # Smooth passes + enforce longitudinal slope <= max_grade while keeping bridge clearance
            for _ in range(8):
                new_ys = list(ys)
                for i in range(1, n - 1):
                    if not is_bridge[i]:
                        new_ys[i] = 0.25 * ys[i - 1] + 0.50 * ys[i] + 0.25 * ys[i + 1]
                ys = new_ys
            # Forward/backward slope clamp
            for _ in range(4):
                for i in range(1, n - 1):
                    ds = max(s_cum[i] - s_cum[i - 1], 1.0)
                    dy_max = max_grade * ds
                    if not is_bridge[i]:
                        ys[i] = clamp(ys[i], ys[i - 1] - dy_max, ys[i - 1] + dy_max)
                for i in range(n - 2, 0, -1):
                    ds = max(s_cum[i + 1] - s_cum[i], 1.0)
                    dy_max = max_grade * ds
                    if not is_bridge[i]:
                        ys[i] = clamp(ys[i], ys[i + 1] - dy_max, ys[i + 1] + dy_max)
                # Re-assert bridge deck >= water + 8.0m & L1 overpasses >= Z_hw + 7.5m
                for i, (px, pz) in enumerate(pts_xz):
                    if is_bridge[i]:
                        d_riv, wy, riv = self.hydro.dist_to_river(px, pz)
                        min_deck = 12.0 if self.hydro.is_nw_bay(px, pz) > 0.05 else wy + 8.0
                        ys[i] = max(ys[i], min_deck)
                        for cx, cz, target_over_y in l1_crossings:
                            if math.hypot(px - cx, pz - cz) < 60.0:
                                ys[i] = max(ys[i], target_over_y)
            # Final smoothing on approaches adjacent to bridge spans
            for _ in range(3):
                for i in range(1, n - 1):
                    if not is_bridge[i]:
                        ys[i] = 0.25 * ys[i - 1] + 0.5 * ys[i] + 0.25 * ys[i + 1]
                        ds_prev = max(s_cum[i] - s_cum[i - 1], 1.0)
                        ys[i] = clamp(ys[i], ys[i - 1] - max_grade * ds_prev, ys[i - 1] + max_grade * ds_prev)
                for i in range(n - 2, 0, -1):
                    if not is_bridge[i]:
                        ds_next = max(s_cum[i + 1] - s_cum[i], 1.0)
                        ys[i] = clamp(ys[i], ys[i + 1] - max_grade * ds_next, ys[i + 1] + max_grade * ds_next)
        return ys, is_bridge

    def _sample_bezier_or_waypoints(
        self,
        p0: Tuple[float, float],
        a0: float,
        p1: Tuple[float, float],
        a1: float,
        waypoints_xz: Optional[List[Tuple[float, float]]],
        max_seg_len: float,
    ) -> Tuple[List[Tuple[float, float]], List[float]]:
        """Generates dense smooth C1 path points and exact tangent angles."""
        if waypoints_xz:
            ctrl = [p0] + waypoints_xz + [p1]
            # Catmull-Rom smooth interpolation across waypoints with clamped endpoint tangents
            pts: List[Tuple[float, float]] = []
            angs: List[float] = []
            for seg_idx in range(len(ctrl) - 1):
                q0 = ctrl[seg_idx]
                q1 = ctrl[seg_idx + 1]
                d = math.hypot(q1[0] - q0[0], q1[1] - q0[1])
                if d < 1e-3:
                    continue
                if seg_idx == 0:
                    t0_ang = a0
                else:
                    qp = ctrl[seg_idx - 1]
                    t0_ang = math.atan2(q1[1] - qp[1], q1[0] - qp[0])
                if seg_idx == len(ctrl) - 2:
                    t1_ang = a1
                else:
                    qn = ctrl[seg_idx + 2]
                    t1_ang = math.atan2(qn[1] - q0[1], qn[0] - q0[0])
                sub_pts, sub_angs = self._sample_hermite_span(q0, t0_ang, q1, t1_ang, max_seg_len)
                if pts:
                    pts.extend(sub_pts[1:])
                    angs.extend(sub_angs[1:])
                else:
                    pts.extend(sub_pts)
                    angs.extend(sub_angs)
            angs[0] = wrap_angle(a0)
            angs[-1] = wrap_angle(a1)
            return pts, angs
        return self._sample_hermite_span(p0, a0, p1, a1, max_seg_len)

    def _sample_hermite_span(
        self,
        p0: Tuple[float, float],
        a0: float,
        p1: Tuple[float, float],
        a1: float,
        max_seg_len: float,
    ) -> Tuple[List[Tuple[float, float]], List[float]]:
        dx, dz = p1[0] - p0[0], p1[1] - p0[1]
        d = math.hypot(dx, dz)
        if d < 1e-4:
            return [p0, p1], [a0, a1]
        chord_ang = math.atan2(dz, dx)
        da0 = abs(wrap_angle(a0 - chord_ang))
        da1 = abs(wrap_angle(a1 - chord_ang))
        turn_total = da0 + da1

        # Straight collinear shortcut
        if da0 < 0.015 and da1 < 0.015:
            steps = max(1, int(math.ceil(d / max_seg_len)))
            pts = [(p0[0] + dx * (i / steps), p0[1] + dz * (i / steps)) for i in range(steps + 1)]
            angs = [chord_ang] * (steps + 1)
            angs[0] = wrap_angle(a0)
            angs[-1] = wrap_angle(a1)
            return pts, angs

        # Smooth Cubic Bezier with handle length proportional to chord & bounded turn
        handle = d * (0.36 if turn_total < 1.2 else 0.44)
        c1 = (p0[0] + handle * math.cos(a0), p0[1] + handle * math.sin(a0))
        c2 = (p1[0] - handle * math.cos(a1), p1[1] - handle * math.sin(a1))

        # Initial fine sample to measure arc length & curvature
        fine = 80
        f_pts = []
        for i in range(fine + 1):
            t = i / fine
            mt = 1.0 - t
            bx = mt**3 * p0[0] + 3 * mt**2 * t * c1[0] + 3 * mt * t**2 * c2[0] + t**3 * p1[0]
            bz = mt**3 * p0[1] + 3 * mt**2 * t * c1[1] + 3 * mt * t**2 * c2[1] + t**3 * p1[1]
            f_pts.append((bx, bz))
        arc_len = sum(math.hypot(f_pts[i][0] - f_pts[i - 1][0], f_pts[i][1] - f_pts[i - 1][1]) for i in range(1, len(f_pts)))

        # Choose segment count so both segment length <= max_seg_len AND turn per segment <= 14 deg (0.24 rad)
        n_by_len = int(math.ceil(arc_len / max_seg_len))
        n_by_turn = int(math.ceil(max(turn_total, abs(wrap_angle(a1 - a0))) / 0.24))
        steps = max(2, n_by_len, n_by_turn)
        # Ensure minimum segment length >= 8.0m when possible
        while steps > 1 and arc_len / steps < 8.0:
            steps -= 1

        pts: List[Tuple[float, float]] = []
        angs: List[float] = []
        for i in range(steps + 1):
            t = i / steps
            mt = 1.0 - t
            bx = mt**3 * p0[0] + 3 * mt**2 * t * c1[0] + 3 * mt * t**2 * c2[0] + t**3 * p1[0]
            bz = mt**3 * p0[1] + 3 * mt**2 * t * c1[1] + 3 * mt * t**2 * c2[1] + t**3 * p1[1]
            # Derivative
            tx = 3 * mt**2 * (c1[0] - p0[0]) + 6 * mt * t * (c2[0] - c1[0]) + 3 * t**2 * (p1[0] - c2[0])
            tz = 3 * mt**2 * (c1[1] - p0[1]) + 6 * mt * t * (c2[1] - c1[1]) + 3 * t**2 * (p1[1] - c2[1])
            pts.append((bx, bz))
            angs.append(math.atan2(tz, tx) if math.hypot(tx, tz) > 1e-6 else chord_ang)
        angs[0] = wrap_angle(a0)
        angs[-1] = wrap_angle(a1)
        return pts, angs

    def connect_prefabs(
        self,
        pA: Dict[str, Any],
        idxA: int,
        pB: Dict[str, Any],
        idxB: int,
        look_token: str,
        hierarchy: str,
        route_tag: str,
        waypoints_xz: Optional[List[Tuple[float, float]]] = None,
        elev_mode: str = "terrain",
        fixed_y_fn: Optional[Callable[[float, float, float], float]] = None,
        road_material: Optional[str] = None,
        max_seg_len: float = 350.0,
        max_grade: float = 0.068,
        city_token: Optional[str] = None,
        country: str = "germany",
        allow_override_bridge: Optional[bool] = None,
        railing_left: Optional[str] = None,
        railing_right: Optional[str] = None,
        edge_left: Optional[str] = None,
        edge_right: Optional[str] = None,
        extra_meta: Optional[Dict[str, Any]] = None,
    ) -> List[Dict[str, Any]]:
        """Connects pA.nodes[idxA] -> pB.nodes[idxB] with smooth Hermite segments & strict validation."""
        rl = self.road_look_defs[look_token]
        assert rl["is_ai_active"], f"Non-AI road_look forbidden on driveable route: {look_token}"
        if road_material:
            assert road_material in self.valid_road_mats, f"Invalid road_material: {road_material}"

        nA_uid = pA["node_uids"][idxA]
        nB_uid = pB["node_uids"][idxB]
        nA = self.node_by_uid[nA_uid]
        nB = self.node_by_uid[nB_uid]
        mA = self._node_port_meta[nA_uid]
        mB = self._node_port_meta[nB_uid]

        # Enforce prefab port directionality AND lane-count parity!
        l_cnt = int(rl["lane_count_left"])
        r_cnt = int(rl["lane_count_right"])
        need_out = r_cnt
        need_in = r_cnt if rl["is_one_way"] else l_cnt
        if not mA["is_yard"]:
            assert idxA not in pA["active_port_indices"], f"Duplicate port {pA['token']}[{idxA}] ({pA['role']})!"
            assert mA["out_c"] > 0, f"Cannot exit {pA['token']}[{idxA}] (out_c=0)"
            assert mA["out_c"] == need_out, (
                f"Lane mismatch exit {pA['token']}[{idxA}] out_c={mA['out_c']} vs {look_token} need_out={need_out} on {route_tag}"
            )
            if not rl["is_one_way"]:
                assert mA["in_c"] == l_cnt, (
                    f"2-way lane mismatch exit {pA['token']}[{idxA}] in_c={mA['in_c']} vs {look_token} L={l_cnt} on {route_tag}"
                )
        if not mB["is_yard"]:
            assert idxB not in pB["active_port_indices"], f"Duplicate port {pB['token']}[{idxB}] ({pB['role']})!"
            assert mB["in_c"] > 0, f"Cannot enter {pB['token']}[{idxB}] (in_c=0)"
            assert mB["in_c"] == r_cnt, (
                f"Lane mismatch enter {pB['token']}[{idxB}] in_c={mB['in_c']} vs {look_token} R={r_cnt} on {route_tag}"
            )
            if not rl["is_one_way"]:
                assert mB["out_c"] == l_cnt, (
                    f"2-way lane mismatch enter {pB['token']}[{idxB}] out_c={mB['out_c']} vs {look_token} L={l_cnt} on {route_tag}"
                )

        start_ang = mA["out_ang"]
        end_ang = mB["in_ang"]

        # Set node rotations to road tangent
        nA["rotation"] = round(start_ang, 6)
        nB["rotation"] = round(end_ang, 6)

        pts_xz, angs = self._sample_bezier_or_waypoints(
            (nA["x"], nA["z"]), start_ang, (nB["x"], nB["z"]), end_ang, waypoints_xz, max_seg_len
        )
        ys, is_br_arr = self._elevation_profile(
            pts_xz, nA["y_elev"], nB["y_elev"], elev_mode, max_grade, fixed_y_fn=fixed_y_fn, hierarchy=hierarchy
        )

        # Build chain of nodes & RoadItems
        chain_nodes: List[Dict[str, Any]] = [nA]
        for i in range(1, len(pts_xz) - 1):
            px, pz = pts_xz[i]
            ds = math.hypot(px - pts_xz[i - 1][0], pz - pts_xz[i - 1][1])
            dy = ys[i] - ys[i - 1]
            pitch = math.atan2(dy, max(ds, 1e-3))
            chain_nodes.append(self.add_node(px, ys[i], pz, angs[i], pitch=pitch, country=country))
        chain_nodes.append(nB)

        created: List[Dict[str, Any]] = []
        hw = self.road_half_width(look_token)
        pA["active_port_indices"].append(idxA)
        pB["active_port_indices"].append(idxB)

        for i in range(len(chain_nodes) - 1):
            u = chain_nodes[i]
            v = chain_nodes[i + 1]
            dx = v["x"] - u["x"]
            dz = v["z"] - u["z"]
            dy = v["y_elev"] - u["y_elev"]
            d_horiz = math.hypot(dx, dz)
            d_3d = math.hypot(d_horiz, dy)
            assert 4.0 <= d_3d <= 980.0, f"Segment length {d_3d:.2f}m out of ETS2 range [4,980] on {route_tag}"
            grade = abs(dy) / max(d_horiz, 1e-3)
            seg_br = allow_override_bridge if allow_override_bridge is not None else (is_br_arr[i] or is_br_arr[i + 1])

            r_uid = self.next_uid(0x73)
            if u["forward_item_uid"] is not None and u["backward_item_uid"] is None:
                u["backward_item_uid"] = u["forward_item_uid"]
            u["forward_item_uid"] = r_uid
            v["backward_item_uid"] = r_uid

            mx, mz = 0.5 * (u["x"] + v["x"]), 0.5 * (u["z"] + v["z"])
            sx, sz = sector_coords(mx, mz)
            road_rec = {
                "uid": r_uid,
                "start_node_uid": u["uid"],
                "end_node_uid": v["uid"],
                "road_look": look_token,
                "road_material": road_material,
                "is_one_way": bool(rl["is_one_way"]),
                "is_ai_active": True,
                "lane_count_left": int(rl["lane_count_left"]),
                "lane_count_right": int(rl["lane_count_right"]),
                "half_width_m": round(hw, 3),
                "hierarchy": hierarchy,
                "route_tag": route_tag,
                "city_token": city_token,
                "country": country,
                "length_m": round(d_3d, 3),
                "horiz_length_m": round(d_horiz, 3),
                "slope_grade": round(dy / max(d_horiz, 1e-3), 5),
                "abs_grade": round(grade, 5),
                "is_bridge_span": bool(seg_br),
                "suppress_roadbed_depression": bool(seg_br),
                "roadbed_target_depression_m": 0.0 if seg_br else 0.25,
                "railing_left": railing_left,
                "railing_right": railing_right,
                "edge_left": edge_left,
                "edge_right": edge_right,
                "sector": sector_name(sx, sz),
            }
            if extra_meta:
                road_rec.update(extra_meta)
            self.roads.append(road_rec)
            created.append(road_rec)
        return created

    def make_junction_hub(self, token: str, x: float, z: float, theta: float, role: str, y_override: Optional[float] = None, city_token: Optional[str] = None, country: str = "germany") -> Dict[str, Any]:
        y = y_override if y_override is not None else self.hydro.sample_height(x, z)
        return self.place_prefab(token, x, y, z, theta, role=role, city_token=city_token, country=country)


# =============================================================================
# 3. MODULAR HIGHWAY SLIP-LOOP, INTERCHANGE, CITY & ICONIC FEATURE BUILDERS
# =============================================================================

def build_motorway_slip_loop(
    mb: MapTopologyBuilder,
    p_start_hw: Dict[str, Any],
    idx_start_hw: int,
    p_end_hw: Dict[str, Any],
    idx_end_hw: int,
    center_x: float,
    center_z: float,
    phi: float,
    facility_builder: Callable[[Dict[str, Any], int, Dict[str, Any], int, float, float, float], None],
    tag: str,
    y_override: Optional[float] = None,
    span_len: float = 1100.0,
) -> Tuple[Dict[str, Any], Dict[str, Any]]:
    """
    Inserts a textbook modular motorway split -> decel -> exit -> mainline -> entry -> accel -> merge loop
    centered at (center_x, center_z) along heading phi, returning (p20_entry, p20_exit) on the ger11 axis.
    """
    ux, uz = math.cos(phi), math.sin(phi)
    rx, rz = -uz, ux  # Right-hand perpendicular vector when facing phi
    half = span_len * 0.5
    y_base = y_override if y_override is not None else mb.hydro.sample_height(center_x, center_z)

    # Start & end mod_ger_20 split/merge on the ger11 axis
    p20_a = mb.place_prefab(
        "mod_ger_20", 0, 0, 0, wrap_angle(phi - math.pi * 0.5),
        role=f"{tag}_split_a",
        anchor_node_idx=0,
        anchor_xyz=(center_x - ux * half, y_base, center_z - uz * half),
    )
    p20_b = mb.place_prefab(
        "mod_ger_20", 0, 0, 0, wrap_angle(phi + math.pi * 0.5),
        role=f"{tag}_split_b",
        anchor_node_idx=0,
        anchor_xyz=(center_x + ux * half, y_base, center_z + uz * half),
    )

    # Connect p_start_hw -> p20_a[0] and p20_b[0] -> p_end_hw
    mb.connect_prefabs(p_start_hw, idx_start_hw, p20_a, 0, "ger11", "level1_motorway", f"{tag}_hw_in", max_grade=0.039)

    # Opposite inbound carriageway ger13 straight back from p20_b[2] -> p20_a[1]
    mb.connect_prefabs(p20_b, 2, p20_a, 1, "ger13", "level1_motorway_oneway", f"{tag}_opp_carriageway", max_grade=0.039)

    # Outbound right carriageway: p20_a[2] -> mod_ger_27 -> ger17 -> mod_ger_17 -> ger13 -> mod_ger_18 -> ger17 -> mod_ger_28 -> p20_b[1]
    s_p27 = -half + 100.0
    p27 = mb.place_prefab(
        "mod_ger_27", 0, 0, 0, wrap_angle(phi + math.pi * 0.5), role=f"{tag}_widen",
        anchor_node_idx=0,
        anchor_xyz=(center_x + ux * s_p27 + rx * 6.5, y_base, center_z + uz * s_p27 + rz * 6.5),
    )
    s_p17 = -half + 300.0
    p17 = mb.place_prefab(
        "mod_ger_17", 0, 0, 0, wrap_angle(phi + math.pi * 0.5), role=f"{tag}_exit_fork",
        anchor_node_idx=0,
        anchor_xyz=(center_x + ux * s_p17 + rx * 11.0, y_base, center_z + uz * s_p17 + rz * 11.0),
    )
    s_p18 = half - 340.0
    p18 = mb.place_prefab(
        "mod_ger_18", 0, 0, 0, wrap_angle(phi - math.pi * 0.5), role=f"{tag}_entry_merge",
        anchor_node_idx=0,
        anchor_xyz=(center_x + ux * s_p18 + rx * 6.5, y_base, center_z + uz * s_p18 + rz * 6.5),
    )
    s_p28 = half - 100.0
    p28 = mb.place_prefab(
        "mod_ger_28", 0, 0, 0, wrap_angle(phi - math.pi * 0.5), role=f"{tag}_taper",
        anchor_node_idx=1,
        anchor_xyz=(center_x + ux * s_p28 + rx * 6.5, y_base, center_z + uz * s_p28 + rz * 6.5),
    )

    mb.connect_prefabs(p20_a, 2, p27, 0, "ger13", "level1_motorway_oneway", f"{tag}_c1", max_grade=0.039)
    mb.connect_prefabs(p27, 1, p17, 0, "ger17", "level1_motorway_decel", f"{tag}_decel", max_grade=0.039)
    mb.connect_prefabs(p17, 1, p18, 0, "ger13", "level1_motorway_oneway", f"{tag}_main_mid", max_grade=0.039)
    mb.connect_prefabs(p18, 1, p28, 0, "ger17", "level1_motorway_accel", f"{tag}_accel", max_grade=0.039)
    mb.connect_prefabs(p28, 1, p20_b, 1, "ger13", "level1_motorway_oneway", f"{tag}_c2", max_grade=0.039)

    # Connect facility off p17[2] -> ... -> p18[2]
    facility_builder(p17, 2, p18, 2, center_x, center_z, y_base)

    # Connect p20_b[0] onward
    mb.connect_prefabs(p20_b, 0, p_end_hw, idx_end_hw, "ger11", "level1_motorway", f"{tag}_hw_out", max_grade=0.039)
    return p20_a, p20_b


def build_city_network(mb: MapTopologyBuilder) -> Dict[str, Any]:
    """Builds 4 Main Cities + 2 Intermediate Villages with zero dead ends, 100% port completeness, Ara Sokaklar, speed bumps, and companies."""
    city_hubs: Dict[str, Any] = {}

    # -------------------------------------------------------------------------
    # CITY 1: NW COASTAL INDUSTRIAL & PORT CITY (rostock, germany) around (-22200, -18000), Y=10.0m
    # Connected directly to IC_NW_PORT_DIAMOND (134 at (-19000, -18000))!
    # -------------------------------------------------------------------------
    c1_y = 10.0
    c1_country = "germany"
    c1_tok = "rostock"

    # Outer 2x2 Boulevard Frame + Port Ring + South Loop (zero loose ports!)
    c1_nw_t = mb.make_junction_hub("mod_ger_75", -23400.0, -19100.0, 0.0, "city1_nw_t", y_override=c1_y, city_token=c1_tok, country=c1_country)          # n0 N 2x2, n1 E 1x1, n2 S 2x2
    c1_ne_t = mb.make_junction_hub("mod_ger_75", -21000.0, -19100.0, math.pi, "city1_ne_t", y_override=c1_y, city_token=c1_tok, country=c1_country)      # n2 N 2x2, n1 W 1x1, n0 S 2x2
    c1_port_n_cross = mb.make_junction_hub("mod_ger_49", -22200.0, -20100.0, math.pi * 0.5, "city1_port_n_cross", y_override=c1_y, city_token=c1_tok, country=c1_country)  # n3 W 2x2, n1 E 2x2, n0 N 1x1, n2 S 1x1

    c1_w_round = mb.make_junction_hub("mod_ger_54", -23400.0, -18000.0, 0.0, "city1_west_roundabout", y_override=c1_y, city_token=c1_tok, country=c1_country)
    c1_far_w_rnd = mb.make_junction_hub("mod_ger_64", -24200.0, -18000.0, math.pi, "city1_far_west_roundabout", y_override=c1_y, city_token=c1_tok, country=c1_country)  # n0 E 2x2, n1 S 1x1, n2 W 1x1, n3 N 1x1
    c1_c_sig = mb.make_junction_hub("mod_ger_53", -22200.0, -18000.0, 0.0, "city1_center_sig", y_override=c1_y, city_token=c1_tok, country=c1_country)
    c1_e_round = mb.make_junction_hub("mod_ger_54", -21000.0, -18000.0, 0.0, "city1_east_roundabout", y_override=c1_y, city_token=c1_tok, country=c1_country)

    c1_mid_n = mb.make_junction_hub("mod_ger_64", -22200.0, -19100.0, -math.pi * 0.5, "city1_mid_n_cross", y_override=c1_y, city_token=c1_tok, country=c1_country)  # n0 S 2x2, n1 W 1x1, n2 N 1x1, n3 E 1x1
    c1_mid_s = mb.make_junction_hub("mod_ger_49", -22200.0, -16900.0, 0.0, "city1_mid_s_cross", y_override=c1_y, city_token=c1_tok, country=c1_country)              # n1 N 2x2, n3 S 2x2, n0 W 1x1, n2 E 1x1
    c1_sw_t = mb.make_junction_hub("mod_ger_49", -23400.0, -16900.0, math.pi, "city1_sw_cross", y_override=c1_y, city_token=c1_tok, country=c1_country)              # n3 N 2x2, n1 S 2x2, n2 W 1x1, n0 E 1x1
    c1_se_t = mb.make_junction_hub("mod_ger_49", -21000.0, -16900.0, 0.0, "city1_se_cross", y_override=c1_y, city_token=c1_tok, country=c1_country)                  # n1 N 2x2, n3 S 2x2, n0 W 1x1, n2 E 1x1
    c1_south_rnd = mb.make_junction_hub("mod_ger_64", -22200.0, -15500.0, math.pi * 0.5, "city1_south_roundabout", y_override=c1_y, city_token=c1_tok, country=c1_country)  # n0 N 2x2, n1 E 1x1, n2 S 1x1, n3 W 1x1

    # Main 2x2 Boulevards
    mb.connect_prefabs(c1_far_w_rnd, 0, c1_w_round, 3, "ger7", "level3_city_boulevard", "city1_blvd_fw", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_w_round, 1, c1_c_sig, 0, "ger7", "level3_city_boulevard", "city1_blvd_w", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_c_sig, 2, c1_e_round, 3, "ger7", "level3_city_boulevard", "city1_blvd_e", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_nw_t, 0, c1_port_n_cross, 3, "ger7", "level3_city_boulevard", "city1_n_blvd_w", waypoints_xz=[(-23400.0, -20100.0)], elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_port_n_cross, 1, c1_ne_t, 2, "ger7", "level3_city_boulevard", "city1_n_blvd_e", waypoints_xz=[(-21000.0, -20100.0)], elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_nw_t, 2, c1_w_round, 0, "ger7", "level3_city_boulevard", "city1_w_ns_n", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_w_round, 2, c1_sw_t, 3, "ger7", "level3_city_boulevard", "city1_w_ns_s", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_ne_t, 0, c1_e_round, 0, "ger7", "level3_city_boulevard", "city1_e_ns_n", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_e_round, 2, c1_se_t, 1, "ger7", "level3_city_boulevard", "city1_e_ns_s", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_mid_n, 0, c1_c_sig, 1, "ger7", "level3_city_boulevard", "city1_c_n_blvd", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_c_sig, 3, c1_mid_s, 1, "ger7", "level3_city_boulevard", "city1_c_s_blvd", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_mid_s, 3, c1_south_rnd, 0, "ger7", "level3_city_boulevard", "city1_s_rnd_blvd", elev_mode="linear", city_token=c1_tok)

    # North Port Terminal Ring: Coastal Quay -> blkw_1a001 (dfh) -> de_2x005 (cont_port) -> c1_ne_t
    p_c1_port = mb.place_prefab("blkw_1a001", -22850.0, c1_y, -19350.0, math.pi * 0.5, role="city1_river_port_dfh", city_token=c1_tok, country=c1_country)  # n0 W, n2 E
    p_c1_cont = mb.place_prefab("de_2x005", -21550.0, c1_y, -19400.0, 0.0, role="city1_container_plaza", city_token=c1_tok, country=c1_country)              # n1 W, n0 E
    c1_ara_n_t = mb.make_junction_hub("mod_ger_67", -21900.0, -19100.0, -math.pi * 0.5, "city1_ara_n_t", y_override=c1_y, city_token=c1_tok, country=c1_country)  # n1 W, n2 E, n0 S
    c1_ara_ne_t = mb.make_junction_hub("mod_ger_67", -21280.0, -19100.0, -math.pi * 0.5, "city1_ara_ne_t", y_override=c1_y, city_token=c1_tok, country=c1_country)  # n1 W, n2 E, n0 S
    mb.connect_prefabs(c1_nw_t, 1, p_c1_port, 0, "ger1", "level3_port_road", "city1_port_in", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(p_c1_port, 2, c1_mid_n, 1, "ger1", "level3_port_road", "city1_port_mid", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_mid_n, 3, c1_ara_n_t, 1, "ger1", "level3_port_road", "city1_cont_in1", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_ara_n_t, 2, p_c1_cont, 1, "ger1", "level3_port_road", "city1_cont_in2", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(p_c1_cont, 0, c1_ara_ne_t, 1, "ger1", "level3_port_road", "city1_cont_out1", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_ara_ne_t, 2, c1_ne_t, 1, "ger1", "level3_port_road", "city1_cont_out2", elev_mode="linear", city_token=c1_tok)
    # Connect North Quay Outer Loop around port: c1_far_w_rnd[3] N -> c1_port_n_cross[0] N -> c1_port_n_cross[2] S -> c1_mid_n[2] N
    mb.connect_prefabs(c1_far_w_rnd, 3, c1_port_n_cross, 0, "ger1", "level3_port_road", "city1_quay_north_loop", waypoints_xz=[(-24200.0, -20650.0), (-22200.0, -20650.0)], elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_port_n_cross, 2, c1_mid_n, 2, "ger1", "level3_port_road", "city1_port_axis_n", elev_mode="linear", city_token=c1_tok)

    # Southern Industrial Loop: Steel Works at_0j006 (itcc) + Warehouse at_0j004 (stokes) + Service 39 + Garage 280 + Gas 25!
    p_c1_steel = mb.place_prefab("at_0j006", -23000.0, c1_y, -16900.0, 0.0, role="city1_steel_works_itcc", city_token=c1_tok, country=c1_country)  # n3 W, n1 E
    c1_ara_s_t = mb.make_junction_hub("mod_ger_67", -22550.0, -16900.0, math.pi * 0.5, "city1_ara_s_t", y_override=c1_y, city_token=c1_tok, country=c1_country)  # n2 W, n1 E, n0 N
    mb.connect_prefabs(c1_sw_t, 0, p_c1_steel, 3, "ger1", "level3_industrial_road", "city1_steel_in", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(p_c1_steel, 1, c1_ara_s_t, 2, "ger1", "level3_industrial_road", "city1_steel_mid", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_ara_s_t, 1, c1_mid_s, 0, "ger1", "level3_industrial_road", "city1_steel_out", elev_mode="linear", city_token=c1_tok)

    p_c1_wh = mb.place_prefab("at_0j004", -21600.0, c1_y, -16900.0, math.pi * 0.5, role="city1_warehouse_stokes", city_token=c1_tok, country=c1_country)  # n0 W, n1 E
    mb.connect_prefabs(c1_mid_s, 2, p_c1_wh, 0, "ger1", "level3_industrial_road", "city1_wh_in", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(p_c1_wh, 1, c1_se_t, 0, "ger1", "level3_industrial_road", "city1_wh_out", elev_mode="linear", city_token=c1_tok)

    # Dock & Outer South-West / South-East City 1 Industrial Ring
    c1_dock_srv = mb.make_junction_hub("97", -23400.0, -16350.0, 0.0, "city1_service_dock", y_override=c1_y, city_token=c1_tok, country=c1_country)  # n0 W snapped, n1 N 2x2, n2 S 2x2
    mb.snap_yard_to_junction("39", 0, c1_dock_srv, 0, "city1_service_repair", city_token=c1_tok, country=c1_country)
    p_c1_gar = mb.place_prefab("280", -22400.0, c1_y, -16250.0, 0.0, role="city1_garage", city_token=c1_tok, country=c1_country)
    p_c1_gas = mb.place_prefab("59", -24150.0, c1_y, -17350.0, math.pi * 0.5, role="city1_gas_station", city_token=c1_tok, country=c1_country)  # n1 N, n0 S (1+1)
    mb.connect_prefabs(c1_sw_t, 1, c1_dock_srv, 1, "ger7", "level3_city_boulevard", "city1_sring_w", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_dock_srv, 2, p_c1_gar, 0, "ger7", "level3_city_boulevard", "city1_gar_in", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(p_c1_gar, 1, c1_se_t, 3, "ger7", "level3_city_boulevard", "city1_sring_e", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_far_w_rnd, 1, p_c1_gas, 1, "ger1", "level3_industrial_road", "city1_w_gas_in", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(p_c1_gas, 0, c1_sw_t, 2, "ger1", "level3_industrial_road", "city1_w_gas_out", waypoints_xz=[(-24150.0, -16900.0)], elev_mode="linear", city_token=c1_tok)

    # Interconnected Narrow Ara Sokaklar (1x1 narrow streets with speed bumps) inside City 1!
    c1_ara_w = mb.make_junction_hub("mod_ger_42", -22800.0, -18550.0, math.pi, "city1_ara_w", y_override=c1_y, city_token=c1_tok, country=c1_country)   # n0 E, n1 S, n2 N
    c1_ara_e = mb.make_junction_hub("mod_ger_42", -21600.0, -18550.0, 0.0, "city1_ara_e", y_override=c1_y, city_token=c1_tok, country=c1_country)      # n0 W, n1 N, n2 S
    c1_ara_sw = mb.make_junction_hub("mod_ger_42", -22800.0, -17450.0, math.pi, "city1_ara_sw", y_override=c1_y, city_token=c1_tok, country=c1_country) # n0 E, n1 S, n2 N
    c1_ara_se = mb.make_junction_hub("mod_ger_42", -21600.0, -17450.0, 0.0, "city1_ara_se", y_override=c1_y, city_token=c1_tok, country=c1_country)    # n0 W, n1 N, n2 S
    mb.connect_prefabs(c1_ara_n_t, 0, c1_ara_w, 2, "un11_nar", "level4_ara_sokak", "city1_ara_nw_link", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_ara_w, 0, c1_ara_e, 0, "un11_nar", "level4_ara_sokak", "city1_ara_n_cross", elev_mode="linear", city_token=c1_tok, extra_meta={"has_speed_bump": True})
    mb.connect_prefabs(c1_ara_ne_t, 0, c1_ara_e, 1, "un11_nar", "level4_ara_sokak", "city1_ara_ne_link", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_ara_w, 1, c1_ara_sw, 2, "un11_nar", "level4_ara_sokak", "city1_ara_w_alley", elev_mode="linear", city_token=c1_tok, extra_meta={"has_speed_bump": True})
    mb.connect_prefabs(c1_ara_e, 2, c1_ara_se, 1, "un11_nar", "level4_ara_sokak", "city1_ara_e_alley", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_ara_sw, 0, c1_ara_se, 0, "un11_nar", "level4_ara_sokak", "city1_ara_s_cross", elev_mode="linear", city_token=c1_tok, extra_meta={"has_speed_bump": True})
    mb.connect_prefabs(c1_ara_sw, 1, c1_ara_s_t, 0, "un11_nar", "level4_ara_sokak", "city1_ara_sw_link", elev_mode="linear", city_token=c1_tok)
    mb.connect_prefabs(c1_ara_se, 2, c1_se_t, 2, "un11_nar", "level4_ara_sokak", "city1_ara_se_link", waypoints_xz=[(-21150.0, -17250.0)], elev_mode="linear", city_token=c1_tok)

    city_hubs["city1"] = {
        "token": c1_tok, "display_name": "Rostock / Limansehir (NW Port & Heavy Industry)", "country": c1_country,
        "center": [-22200.0, c1_y, -18000.0], "east_gate": (c1_e_round, 1), "far_west_gate": (c1_far_w_rnd, 2),
        "south_gate": (c1_south_rnd, 2), "south_east_gate": (c1_south_rnd, 1), "south_west_gate": (c1_south_rnd, 3),
    }

    # -------------------------------------------------------------------------
    # CITY 2: CENTRAL VALLEY LOGISTICS HUB (kassel, germany) around (-2400, -2400), Y=42.0m
    # Connected directly North of IC_CENTRAL_CLOVER (130 at (-4500, 0)) & South of IC_CITY2_NORTH_T (86 at (-4500, -6500))!
    # -------------------------------------------------------------------------
    c2_y = 42.0
    c2_country = "germany"
    c2_tok = "kassel"

    c2_sw_rnd = mb.make_junction_hub("mod_ger_64", -3600.0, -1800.0, 0.0, "city2_sw_roundabout", y_override=c2_y, city_token=c2_tok, country=c2_country)   # n0 W 2x2, n1 N 1x1, n2 E 1x1, n3 S 1x1
    c2_s_mid_w = mb.make_junction_hub("mod_ger_67", -3000.0, -1800.0, -math.pi * 0.5, "city2_s_mid_w_t", y_override=c2_y, city_token=c2_tok, country=c2_country)  # n1 W, n2 E, n0 S
    c2_c_rnd = mb.make_junction_hub("mod_ger_65", -2400.0, -1800.0, 0.0, "city2_central_roundabout", y_override=c2_y, city_token=c2_tok, country=c2_country)     # ALL 1x1
    c2_se_rnd = mb.make_junction_hub("un_14001", -1200.0, -1800.0, 0.0, "city2_se_roundabout", y_override=c2_y, city_token=c2_tok, country=c2_country)          # ALL 1x1 (n0 S, n1 W, n2 N, n3 E)
    c2_nw_x = mb.make_junction_hub("mod_ger_63", -3600.0, -3000.0, 0.0, "city2_nw_sig", y_override=c2_y, city_token=c2_tok, country=c2_country)                 # ALL 1x1
    c2_n_x = mb.make_junction_hub("mod_ger_63", -2400.0, -3000.0, 0.0, "city2_n_sig", y_override=c2_y, city_token=c2_tok, country=c2_country)                   # ALL 1x1
    c2_ne_x = mb.make_junction_hub("mod_ger_63", -1200.0, -3000.0, 0.0, "city2_ne_sig", y_override=c2_y, city_token=c2_tok, country=c2_country)                 # ALL 1x1

    mb.connect_prefabs(c2_sw_rnd, 2, c2_s_mid_w, 1, "ger1", "level3_city_arterial", "city2_s_blvd_w1", elev_mode="linear", city_token=c2_tok)
    mb.connect_prefabs(c2_s_mid_w, 2, c2_c_rnd, 3, "ger1", "level3_city_arterial", "city2_s_blvd_w2", elev_mode="linear", city_token=c2_tok)
    mb.connect_prefabs(c2_c_rnd, 1, c2_se_rnd, 1, "ger1", "level3_city_arterial", "city2_s_blvd_e", elev_mode="linear", city_token=c2_tok)
    mb.connect_prefabs(c2_nw_x, 2, c2_n_x, 0, "ger1", "level3_city_arterial", "city2_n_blvd_w", elev_mode="linear", city_token=c2_tok, extra_meta={"has_speed_bump": True})
    mb.connect_prefabs(c2_n_x, 2, c2_ne_x, 0, "ger1", "level3_city_arterial", "city2_n_blvd_e", elev_mode="linear", city_token=c2_tok, extra_meta={"has_speed_bump": True})
    mb.connect_prefabs(c2_sw_rnd, 1, c2_nw_x, 3, "ger1", "level3_city_arterial", "city2_w_ns", elev_mode="linear", city_token=c2_tok)
    mb.connect_prefabs(c2_c_rnd, 0, c2_n_x, 3, "ger1", "level3_city_arterial", "city2_c_ns", elev_mode="linear", city_token=c2_tok)
    mb.connect_prefabs(c2_se_rnd, 2, c2_ne_x, 3, "ger1", "level3_city_arterial", "city2_e_ns", elev_mode="linear", city_token=c2_tok)

    # Logistics Park Depots (drive-through at_0j009!)
    c2_n_hub = mb.make_junction_hub("mod_ger_67", -2400.0, -3550.0, -math.pi * 0.5, "city2_n_log_t", y_override=c2_y, city_token=c2_tok, country=c2_country)  # n1 W, n2 E, n0 S
    p_c2_log1 = mb.place_prefab("at_0j009", -3000.0, c2_y, -3600.0, math.pi * 0.5, role="city2_logistics_eurogoodies", city_token=c2_tok, country=c2_country)
    p_c2_log2 = mb.place_prefab("at_0j009", -1800.0, c2_y, -3600.0, math.pi * 0.5, role="city2_logistics_tradeaux", city_token=c2_tok, country=c2_country)
    mb.connect_prefabs(c2_nw_x, 1, p_c2_log1, 0, "ger1", "level3_industrial_road", "city2_log1_in", elev_mode="linear", city_token=c2_tok)
    mb.connect_prefabs(p_c2_log1, 1, c2_n_hub, 1, "ger1", "level3_industrial_road", "city2_log1_out", elev_mode="linear", city_token=c2_tok)
    mb.connect_prefabs(c2_n_hub, 0, c2_n_x, 1, "ger1", "level3_industrial_road", "city2_log_hub_s", elev_mode="linear", city_token=c2_tok)
    mb.connect_prefabs(c2_n_hub, 2, p_c2_log2, 0, "ger1", "level3_industrial_road", "city2_log2_in", elev_mode="linear", city_token=c2_tok)
    mb.connect_prefabs(p_c2_log2, 1, c2_ne_x, 1, "ger1", "level3_industrial_road", "city2_log2_out", elev_mode="linear", city_token=c2_tok)

    # South Service (39 via 24 dock), Truck Dealer (dealer25 via 24 dock), Sellplan (at_0j002), Garage (280), Gas (25)!
    c2_srv_dock = mb.make_junction_hub("24", -2350.0, -1250.0, -math.pi * 0.5, "city2_srv_dock", y_override=c2_y, city_token=c2_tok, country=c2_country)     # n1 W, n2 E, n0 S snapped
    mb.snap_yard_to_junction("39", 0, c2_srv_dock, 0, "city2_service", city_token=c2_tok, country=c2_country)
    c2_dlr_dock = mb.make_junction_hub("24", -1800.0, -1250.0, -math.pi * 0.5, "city2_dealer_dock", y_override=c2_y, city_token=c2_tok, country=c2_country)  # n1 W, n2 E, n0 S snapped
    mb.snap_yard_to_junction("dealer25", 0, c2_dlr_dock, 0, "city2_truck_dealer", city_token=c2_tok, country=c2_country)
    p_c2_ret = mb.place_prefab("at_0j002", -2950.0, c2_y, -1350.0, math.pi * 0.5, role="city2_sellplan", city_token=c2_tok, country=c2_country)
    p_c2_gar = mb.place_prefab("280", -1400.0, c2_y, -1350.0, 0.0, role="city2_garage", city_token=c2_tok, country=c2_country)
    p_c2_gas = mb.place_prefab("25", -3950.0, c2_y, -2400.0, 0.0, role="city2_gas", city_token=c2_tok, country=c2_country)  # n1 S, n0 N
    mb.connect_prefabs(c2_sw_rnd, 3, p_c2_gas, 1, "ger1", "level3_city_arterial", "city2_gas_in", waypoints_xz=[(-3950.0, -1650.0)], elev_mode="linear", city_token=c2_tok)
    mb.connect_prefabs(p_c2_gas, 0, c2_nw_x, 0, "ger1", "level3_city_arterial", "city2_gas_out", waypoints_xz=[(-3950.0, -3000.0)], elev_mode="linear", city_token=c2_tok)
    mb.connect_prefabs(c2_s_mid_w, 0, p_c2_ret, 0, "ger1", "level3_industrial_road", "city2_south_loop1", elev_mode="linear", city_token=c2_tok)
    mb.connect_prefabs(p_c2_ret, 1, c2_srv_dock, 1, "ger1", "level3_industrial_road", "city2_south_loop2", elev_mode="linear", city_token=c2_tok)
    mb.connect_prefabs(c2_srv_dock, 2, c2_dlr_dock, 1, "ger1", "level3_industrial_road", "city2_south_loop3", elev_mode="linear", city_token=c2_tok)
    mb.connect_prefabs(c2_dlr_dock, 2, p_c2_gar, 0, "ger1", "level3_industrial_road", "city2_south_loop4", elev_mode="linear", city_token=c2_tok)
    mb.connect_prefabs(p_c2_gar, 1, c2_se_rnd, 0, "ger1", "level3_industrial_road", "city2_south_loop5", elev_mode="linear", city_token=c2_tok)

    # City 2 Inner Ara Sokaklar (narrow streets with speed bumps)
    c2_ara_1 = mb.make_junction_hub("mod_ger_42", -2900.0, -2400.0, math.pi, "city2_ara_1", y_override=c2_y, city_token=c2_tok, country=c2_country)  # n0 E, n1 S, n2 N
    c2_ara_2 = mb.make_junction_hub("mod_ger_42", -1750.0, -2400.0, 0.0, "city2_ara_2", y_override=c2_y, city_token=c2_tok, country=c2_country)      # n0 W, n1 N, n2 S
    mb.connect_prefabs(c2_ara_1, 0, c2_ara_2, 0, "un11_nar", "level4_ara_sokak", "city2_ara_cross", elev_mode="linear", city_token=c2_tok, extra_meta={"has_speed_bump": True})
    mb.connect_prefabs(c2_ara_1, 1, c2_c_rnd, 2, "un11_nar", "level4_ara_sokak", "city2_ara_c_link", elev_mode="linear", city_token=c2_tok, extra_meta={"has_speed_bump": True})
    mb.connect_prefabs(c2_ara_1, 2, c2_ne_x, 2, "un11_nar", "level4_ara_sokak", "city2_ara_ne_loop", waypoints_xz=[(-2900.0, -2700.0), (-850.0, -2700.0)], elev_mode="linear", city_token=c2_tok, extra_meta={"has_speed_bump": True})
    mb.connect_prefabs(c2_ara_2, 2, c2_se_rnd, 3, "un11_nar", "level4_ara_sokak", "city2_ara_se_link", elev_mode="linear", city_token=c2_tok)
    c2_e_gate = mb.make_junction_hub("mod_ger_67", -700.0, -2400.0, 0.0, "city2_east_gate_t", y_override=c2_y, city_token=c2_tok, country=c2_country)  # n0 W, n1 N, n2 S
    mb.connect_prefabs(c2_ara_2, 1, c2_e_gate, 0, "un11_nar", "level4_ara_sokak", "city2_ara_e_gate", elev_mode="linear", city_token=c2_tok)

    city_hubs["city2"] = {
        "token": c2_tok, "display_name": "Kassel / Central Valley Logistics Hub", "country": c2_country,
        "center": [-2400.0, c2_y, -2400.0], "west_gate": (c2_sw_rnd, 0),
        "east_gate": (c2_e_gate, 2), "east_north_gate": (c2_e_gate, 1),
    }

    # -------------------------------------------------------------------------
    # CITY 3: SOUTHERN HISTORIC RIVER TOWN (strasbourg, france) around (-3400, +19000), Y=46.0m
    # Straddles Main River (X=-3400, water_y=36.0m)! West Bank X=-4200, East Bank X=-2600!
    # -------------------------------------------------------------------------
    c3_y = 46.0
    c3_country = "france"
    c3_tok = "strasbourg"
    c3_nw = mb.make_junction_hub("mod_ger_65", -4200.0, 18400.0, 0.0, "city3_nw_roundabout", y_override=c3_y, city_token=c3_tok, country=c3_country)
    c3_sw = mb.make_junction_hub("mod_ger_63", -4200.0, 19600.0, 0.0, "city3_sw_cross", y_override=c3_y, city_token=c3_tok, country=c3_country)
    c3_ne = mb.make_junction_hub("mod_ger_65", -2600.0, 18400.0, 0.0, "city3_ne_roundabout", y_override=c3_y, city_token=c3_tok, country=c3_country)
    c3_se = mb.make_junction_hub("mod_ger_63", -2600.0, 19600.0, 0.0, "city3_se_cross", y_override=c3_y, city_token=c3_tok, country=c3_country)

    mb.connect_prefabs(c3_nw, 1, c3_ne, 3, "look6", "level3_historic_cobble_bridge", "city3_north_river_bridge", elev_mode="linear", road_material="road_mat.30", city_token=c3_tok, country=c3_country, allow_override_bridge=True)
    mb.connect_prefabs(c3_sw, 2, c3_se, 0, "look6", "level3_historic_cobble_bridge", "city3_south_river_bridge", elev_mode="linear", road_material="road_mat.30", city_token=c3_tok, country=c3_country, allow_override_bridge=True)
    mb.bridges_log.append({"id": "city3_north_bridge", "type": "stone_historic", "center": [-3400.0, c3_y, 18400.0], "water_y": 36.0, "bed_y": 31.8, "clearance_m": 10.0, "model": "bld_model.113"})
    mb.bridges_log.append({"id": "city3_south_bridge", "type": "steel_historic", "center": [-3400.0, c3_y, 19600.0], "water_y": 36.0, "bed_y": 31.8, "clearance_m": 10.0, "model": "bld_model.112"})

    mb.connect_prefabs(c3_nw, 2, c3_sw, 1, "look6", "level3_historic_cobble", "city3_west_bank_main", elev_mode="linear", road_material="road_mat.30", city_token=c3_tok, country=c3_country, extra_meta={"has_speed_bump": True})
    mb.connect_prefabs(c3_ne, 2, c3_se, 1, "look6", "level3_historic_cobble", "city3_east_bank_main", elev_mode="linear", road_material="road_mat.30", city_token=c3_tok, country=c3_country, extra_meta={"has_speed_bump": True})

    p_c3_posped = mb.place_prefab("at_0j004", -4750.0, c3_y, 19000.0, 0.0, role="city3_posped", city_token=c3_tok, country=c3_country)
    p_c3_gas = mb.place_prefab("59", -4200.0, c3_y, 20100.0, math.pi * 0.5, role="city3_small_gas", city_token=c3_tok, country=c3_country)
    p_c3_hotel = mb.place_prefab("69", -2050.0, c3_y, 19150.0, 0.0, role="city3_historic_hotel", city_token=c3_tok, country=c3_country)
    c3_farm_dock = mb.make_junction_hub("24", -2050.0, 18400.0, math.pi, "city3_euroacres_dock", y_override=c3_y, city_token=c3_tok, country=c3_country)
    mb.snap_yard_to_junction("200", 0, c3_farm_dock, 0, "city3_euroacres", city_token=c3_tok, country=c3_country)

    mb.connect_prefabs(c3_nw, 3, p_c3_posped, 1, "look12", "level4_historic_ara_sokak", "city3_ara_w_n", elev_mode="linear", road_material="road_mat.30", city_token=c3_tok, country=c3_country, extra_meta={"has_speed_bump": True})
    mb.connect_prefabs(p_c3_posped, 0, c3_sw, 0, "look12", "level4_historic_ara_sokak", "city3_ara_w_s", elev_mode="linear", road_material="road_mat.30", city_token=c3_tok, country=c3_country)
    mb.connect_prefabs(c3_ne, 1, c3_farm_dock, 2, "look12", "level4_historic_ara_sokak", "city3_ara_e_n", elev_mode="linear", road_material="road_mat.30", city_token=c3_tok, country=c3_country)
    mb.connect_prefabs(c3_farm_dock, 1, p_c3_hotel, 1, "look12", "level4_historic_ara_sokak", "city3_ara_e_mid", elev_mode="linear", road_material="road_mat.30", city_token=c3_tok, country=c3_country, extra_meta={"has_speed_bump": True})
    mb.connect_prefabs(p_c3_hotel, 0, c3_se, 3, "look12", "level4_historic_ara_sokak", "city3_ara_e_s", waypoints_xz=[(-2050.0, 20050.0), (-2600.0, 20050.0)], elev_mode="linear", road_material="road_mat.30", city_token=c3_tok, country=c3_country)

    c3_w_exit = mb.make_junction_hub("mod_ger_67", -4650.0, 20100.0, -math.pi * 0.5, "city3_sw_exit_t", y_override=c3_y, city_token=c3_tok, country=c3_country)  # n2 E, n1 W, n0 S
    mb.connect_prefabs(c3_sw, 3, p_c3_gas, 1, "look6", "level3_historic_cobble", "city3_gas_in", elev_mode="linear", road_material="road_mat.30", city_token=c3_tok, country=c3_country)
    mb.connect_prefabs(p_c3_gas, 0, c3_w_exit, 2, "look6", "level3_historic_cobble", "city3_gas_out", elev_mode="linear", road_material="road_mat.30", city_token=c3_tok, country=c3_country)

    city_hubs["city3"] = {
        "token": c3_tok, "display_name": "Strasbourg / Southern Historic River Town", "country": c3_country,
        "center": [-3400.0, c3_y, 19000.0], "north_west_gate": (c3_nw, 0), "north_east_gate": (c3_ne, 0),
        "south_west_gate": (c3_w_exit, 1), "south_west_hw_gate": (c3_w_exit, 0), "east_gate": (c3_se, 2),
    }

    # -------------------------------------------------------------------------
    # CITY 4: EASTERN MOUNTAIN & FORESTRY PEAK TOWN (innsbruck, austria) around (+21800, -4000), Y=220.0m
    # Sawmill dlc_fr_24, Logging rus_0j00a, Quarry dlc_blke_302, Repair 39, Mud/Dirt lanes un11_nar_d!
    # -------------------------------------------------------------------------
    c4_y = 220.0
    c4_country = "austria"
    c4_tok = "innsbruck"
    c4_n = mb.make_junction_hub("mod_ger_67", 21800.0, -4700.0, math.pi * 0.5, "city4_north_t", y_override=c4_y, city_token=c4_tok, country=c4_country)  # n2 W, n1 E, n0 N
    c4_w = mb.make_junction_hub("mod_ger_67", 21200.0, -4000.0, math.pi, "city4_west_t", y_override=c4_y, city_token=c4_tok, country=c4_country)         # n2 N, n1 S, n0 E
    c4_e = mb.make_junction_hub("mod_ger_67", 22450.0, -4000.0, 0.0, "city4_east_t", y_override=c4_y, city_token=c4_tok, country=c4_country)             # n1 N, n2 S, n0 W
    c4_ne_split = mb.make_junction_hub("mod_ger_67", 22450.0, -4550.0, math.pi, "city4_ne_split_t", y_override=c4_y, city_token=c4_tok, country=c4_country)  # n2 N, n1 S, n0 E -> wb4_A!
    c4_s = mb.make_junction_hub("mod_ger_67", 21800.0, -3300.0, -math.pi * 0.5, "city4_south_t", y_override=c4_y, city_token=c4_tok, country=c4_country) # n1 W, n2 E, n0 S -> wb3_B!

    p_c4_saw = mb.place_prefab("dlc_fr_24", 21450.0, c4_y, -4600.0, 0.0, role="city4_sawmill_tree_et", city_token=c4_tok, country=c4_country)
    c4_log_t = mb.make_junction_hub("24", 22150.0, -4700.0, -math.pi * 0.5, "city4_logging_t", y_override=c4_y, city_token=c4_tok, country=c4_country)
    mb.snap_yard_to_junction("rus_0j00a", 0, c4_log_t, 0, "city4_logging_camp_tree_et_log", city_token=c4_tok, country=c4_country)
    c4_srv_t = mb.make_junction_hub("24", 21800.0, -4000.0, -math.pi * 0.5, "city4_service_t", y_override=c4_y, city_token=c4_tok, country=c4_country)
    mb.snap_yard_to_junction("39", 0, c4_srv_t, 0, "city4_mountain_service", city_token=c4_tok, country=c4_country)
    p_c4_quarry = mb.place_prefab("dlc_blke_302", 22480.0, c4_y, -3550.0, 0.0, role="city4_mountain_quarry", city_token=c4_tok, country=c4_country)
    p_c4_gas = mb.place_prefab("59", 21200.0, c4_y, -3650.0, math.pi * 0.5, role="city4_mountain_gas", city_token=c4_tok, country=c4_country)

    mb.connect_prefabs(c4_w, 2, p_c4_saw, 0, "un11_nar_d", "level4_mountain_dirt_town", "city4_saw_in", waypoints_xz=[(21200.0, -4700.0)], elev_mode="linear", city_token=c4_tok, country=c4_country)
    mb.connect_prefabs(p_c4_saw, 2, c4_n, 2, "un11_nar_d", "level4_mountain_dirt_town", "city4_saw_out", elev_mode="linear", city_token=c4_tok, country=c4_country)
    mb.connect_prefabs(c4_n, 1, c4_log_t, 1, "un11_nar_d", "level4_mountain_dirt_town", "city4_log_in", elev_mode="linear", city_token=c4_tok, country=c4_country)
    mb.connect_prefabs(c4_log_t, 2, c4_ne_split, 2, "un11_nar_d", "level4_mountain_dirt_town", "city4_log_out", elev_mode="linear", city_token=c4_tok, country=c4_country)
    mb.connect_prefabs(c4_ne_split, 1, c4_e, 1, "un11_nar_d", "level4_mountain_dirt_town", "city4_e_down", elev_mode="linear", city_token=c4_tok, country=c4_country)
    mb.connect_prefabs(c4_w, 1, p_c4_gas, 1, "ger1", "level2_mountain_town", "city4_gas_in", elev_mode="linear", city_token=c4_tok, country=c4_country)
    mb.connect_prefabs(p_c4_gas, 0, c4_s, 1, "ger1", "level2_mountain_town", "city4_gas_out", elev_mode="linear", city_token=c4_tok, country=c4_country)
    mb.connect_prefabs(c4_e, 2, p_c4_quarry, 2, "un11_nar_d", "level4_mountain_dirt_town", "city4_qry_in", elev_mode="linear", city_token=c4_tok, country=c4_country)
    mb.connect_prefabs(p_c4_quarry, 0, c4_s, 2, "un11_nar_d", "level4_mountain_dirt_town", "city4_qry_out", elev_mode="linear", city_token=c4_tok, country=c4_country)
    mb.connect_prefabs(c4_w, 0, c4_srv_t, 1, "un11_nar_d", "level4_ara_sokak", "city4_ara_w", elev_mode="linear", city_token=c4_tok, country=c4_country, extra_meta={"has_speed_bump": True})
    mb.connect_prefabs(c4_srv_t, 2, c4_e, 0, "un11_nar_d", "level4_ara_sokak", "city4_ara_e", elev_mode="linear", city_token=c4_tok, country=c4_country, extra_meta={"has_speed_bump": True})

    city_hubs["city4"] = {
        "token": c4_tok, "display_name": "Innsbruck / Eastern Mountain & Forestry Peak Town", "country": c4_country,
        "center": [21800.0, c4_y, -4000.0], "north_gate": (c4_n, 0), "south_gate": (c4_s, 0), "east_gate": (c4_ne_split, 0),
    }

    # -------------------------------------------------------------------------
    # VILLAGE 1: VALLEY HERITAGE VILLAGE (erfurt, germany) around (-12000, +6000), Y=48.0m
    # -------------------------------------------------------------------------
    v1_y = 48.0
    v1_country = "germany"
    v1_tok = "erfurt"
    v1_n = mb.make_junction_hub("mod_ger_67", -12000.0, 5650.0, math.pi, "village1_n_t", y_override=v1_y, city_token=v1_tok, country=v1_country)  # n2 N, n1 S, n0 E
    v1_s = mb.make_junction_hub("mod_ger_67", -12000.0, 6350.0, math.pi, "village1_s_t", y_override=v1_y, city_token=v1_tok, country=v1_country)  # n2 N, n1 S, n0 E
    p_v1_gas = mb.place_prefab("59", -12000.0, v1_y, 6000.0, math.pi * 0.5, role="village1_gas_station", city_token=v1_tok, country=v1_country)
    p_v1_farm = mb.place_prefab("at_0j001", -11650.0, v1_y, 6000.0, 0.0, role="village1_farm_euroacres", city_token=v1_tok, country=v1_country)
    mb.connect_prefabs(v1_n, 1, p_v1_gas, 1, "look6", "level2_regional_cd", "village1_main_n", elev_mode="linear", road_material="road_mat.8", city_token=v1_tok, extra_meta={"has_speed_bump": True})
    mb.connect_prefabs(p_v1_gas, 0, v1_s, 2, "look6", "level2_regional_cd", "village1_main_s", elev_mode="linear", road_material="road_mat.8", city_token=v1_tok, extra_meta={"has_speed_bump": True})
    mb.connect_prefabs(v1_n, 0, p_v1_farm, 2, "un11_nar", "level4_ara_sokak", "village1_ara_in", elev_mode="linear", city_token=v1_tok)
    mb.connect_prefabs(p_v1_farm, 0, v1_s, 0, "un11_nar", "level4_ara_sokak", "village1_ara_out", elev_mode="linear", city_token=v1_tok, extra_meta={"has_speed_bump": True})

    city_hubs["village1"] = {
        "token": v1_tok, "display_name": "Erfurt / Valley Heritage Village", "country": v1_country,
        "center": [-12000.0, v1_y, 6000.0], "north_gate": (v1_n, 2), "south_gate": (v1_s, 1),
    }

    # -------------------------------------------------------------------------
    # VILLAGE 2: ALPINE FOOTHILLS PASS VILLAGE (salzburg, austria) around (+10000, +8000), Y=95.0m
    # -------------------------------------------------------------------------
    v2_y = 95.0
    v2_country = "austria"
    v2_tok = "salzburg"
    v2_w = mb.make_junction_hub("mod_ger_67", 9650.0, 8000.0, math.pi * 0.5, "village2_w_t", y_override=v2_y, city_token=v2_tok, country=v2_country)  # n2 W, n1 E, n0 N
    v2_e = mb.make_junction_hub("mod_ger_67", 10350.0, 8000.0, math.pi * 0.5, "village2_e_t", y_override=v2_y, city_token=v2_tok, country=v2_country) # n2 W, n1 E, n0 N
    p_v2_gas = mb.place_prefab("59", 10000.0, v2_y, 8000.0, 0.0, role="village2_gas_station", city_token=v2_tok, country=v2_country)
    p_v2_hotel = mb.place_prefab("69", 10000.0, v2_y, 7650.0, math.pi, role="village2_hotel_rest", city_token=v2_tok, country=v2_country)  # n1 N/W, n0 E
    mb.connect_prefabs(v2_w, 1, p_v2_gas, 1, "look6", "level2_regional_cd", "village2_main_w", elev_mode="linear", road_material="road_mat.10", city_token=v2_tok, country=v2_country, extra_meta={"has_speed_bump": True})
    mb.connect_prefabs(p_v2_gas, 0, v2_e, 2, "look6", "level2_regional_cd", "village2_main_e", elev_mode="linear", road_material="road_mat.10", city_token=v2_tok, country=v2_country, extra_meta={"has_speed_bump": True})
    mb.connect_prefabs(v2_w, 0, p_v2_hotel, 1, "un11_nar", "level4_ara_sokak", "village2_ara_w", elev_mode="linear", city_token=v2_tok, country=v2_country, extra_meta={"has_speed_bump": True})
    mb.connect_prefabs(p_v2_hotel, 0, v2_e, 0, "un11_nar", "level4_ara_sokak", "village2_ara_e", elev_mode="linear", city_token=v2_tok, country=v2_country, extra_meta={"has_speed_bump": True})

    city_hubs["village2"] = {
        "token": v2_tok, "display_name": "Salzburg / Alpine Pass Village", "country": v2_country,
        "center": [10000.0, v2_y, 8000.0], "west_gate": (v2_w, 2), "east_gate": (v2_e, 1),
    }

    # Register Cities, Villages & Companies metadata cleanly
    for key in ["city1", "city2", "city3", "city4"]:
        h = city_hubs[key]
        mb.cities_out.append({"city_token": h["token"], "display_name": h["display_name"], "country": h["country"], "x": h["center"][0], "y_elev": h["center"][1], "z": h["center"][2], "radius_m": 1500.0})
    for key in ["village1", "village2"]:
        h = city_hubs[key]
        mb.villages_out.append({"city_token": h["token"], "display_name": h["display_name"], "country": h["country"], "x": h["center"][0], "y_elev": h["center"][1], "z": h["center"][2], "radius_m": 650.0})

    company_bindings = [
        ("dfh", "rostock", "city1_river_port_dfh"),
        ("cont_port", "rostock", "city1_container_plaza"),
        ("itcc", "rostock", "city1_steel_works_itcc"),
        ("stokes", "rostock", "city1_warehouse_stokes"),
        ("eurogoodies", "kassel", "city2_logistics_eurogoodies"),
        ("tradeaux", "kassel", "city2_logistics_tradeaux"),
        ("sellplan", "kassel", "city2_sellplan"),
        ("posped", "strasbourg", "city3_posped"),
        ("euroacres", "strasbourg", "city3_euroacres"),
        ("tree_et", "innsbruck", "city4_sawmill_tree_et"),
        ("tree_et_log", "innsbruck", "city4_logging_camp_tree_et_log"),
        ("quarry", "innsbruck", "city4_mountain_quarry"),
        ("euroacres", "erfurt", "village1_farm_euroacres"),
    ]
    prefab_by_role = {p["role"]: p for p in mb.prefabs}
    for comp_tok, c_tok, p_role in company_bindings:
        p = prefab_by_role[p_role]
        assert comp_tok in mb.valid_companies
        mb.companies_out.append({
            "uid": mb.next_uid(0x74),
            "company_token": comp_tok,
            "city_token": c_tok,
            "prefab_uid": p["uid"],
            "prefab_token": p["token"],
            "x": p["x"],
            "y_elev": p["y_elev"],
            "z": p["z"],
        })

    return city_hubs


def build_master_network(mb: MapTopologyBuilder, hubs: Dict[str, Any]) -> None:
    """Connects all Level 1 Motorway corridors, interchanges, plazas, runaway ramps, roadworks, mountain pass & outer loops."""

    # =========================================================================
    # 1. LEVEL 1 MOTORWAY INTERCHANGES (7 Major Verified Interchanges!)
    # =========================================================================
    # IC_CENTRAL_CLOVER (130): n0 West 2x2, n2 East 2x2, n1 North 1x1, n3 South 1x1
    ic_central = mb.make_junction_hub("130", -4500.0, 0.0, 0.0, "ic_central_clover", y_override=42.0)
    # IC_WEST_TRUMPET (89): n0 West, n1 East, n2 South (at theta=0: n0(-235.5,0), n1(+245,0), n2(-50.5,+195.5))
    # Rotate theta=+pi/2 so n0 North, n1 South, n2 West -> wait theta=-pi/2 -> n0 South, n1 North, n2 East!
    # At (-19000, 0): West N-S goes North-South, and Central E-W goes EAST! So theta = -pi/2 => n0 South, n1 North, n2 East!
    ic_west = mb.make_junction_hub("89", -19000.0, 0.0, -math.pi * 0.5, "ic_west_trumpet", y_override=35.0)
    # IC_NW_PORT_DIAMOND (134) at (-19000, -18000): n0 North 2x2, n2 South 2x2, n3 West 2x2 (City 1), n1 East 2x2 (Northern C-D link!)
    ic_nw_port = mb.make_junction_hub("134", -19000.0, -18000.0, 0.0, "ic_nw_port_diamond", y_override=16.0, city_token="rostock")
    # IC_NW_CORNER (89) at (-19000, -24000): connects West N-S (South n1) + North E-W (East n2) + Outer Bay Causeway (West n0 -> theta=0!)
    # Wait at theta=0: n0 West, n1 East, n2 South! We want n0 West (to Coastal Bridge), n1 East (to North Motorway), n2 South (to IC_NW_PORT_DIAMOND)!
    ic_nw_corner = mb.make_junction_hub("89", -19000.0, -24000.0, 0.0, "ic_nw_corner_trumpet", y_override=14.0)
    # IC_NORTH_TRUMPET (89) at (-4500, -26000): n0 West, n1 East, n2 South!
    ic_north = mb.make_junction_hub("89", -4500.0, -26000.0, 0.0, "ic_north_trumpet", y_override=22.0)
    # IC_SW_TRUMPET (89) at (-19000, +22000): connects North (from ic_west), East (to ic_south_town_t), and West (to Outer SW Perimeter)!
    # At theta=pi: n0 East, n1 West, n2 North!
    ic_sw = mb.make_junction_hub("89", -19000.0, 22000.0, math.pi, "ic_sw_trumpet", y_override=46.0)
    # IC_SOUTH_TOWN_T (86) at (-8500, +22000): n0 West 2x2, n2 East 2x2, n1 North 1x1 (into City 3)!
    ic_south_town = mb.make_junction_hub("86", -8500.0, 22000.0, 0.0, "ic_south_town_t", y_override=48.0, country="france")
    # IC_SOUTH_TRUMPET (89) at (-4500, +22000): n0 West, n1 East, n2 North!
    ic_south = mb.make_junction_hub("89", -4500.0, 22000.0, math.pi, "ic_south_trumpet", y_override=48.0)  # theta=pi => n0 East, n1 West, n2 North!
    # IC_SE_TRUMPET (89) at (+13500, +22000): connects West (from ic_south), North (to ic_east_foothills), East/SE (Outer SE Ring)!
    # At theta=-pi/2? No, theta=+pi -> n0 East, n1 West, n2 North!
    ic_se = mb.make_junction_hub("89", 13500.0, 22000.0, math.pi, "ic_se_trumpet", y_override=62.0)
    # IC_EAST_FOOTHILLS (89) at (+13500, 0): connects West (from ic_central), South (to ic_se), North-East (climb to ic_east_mtn)!
    # At theta=+pi/2: n0 South, n1 North, n2 West! Wait: n2 West connects from ic_central, n0 South goes to ic_se, n1 North climbs to ic_east_mtn!
    ic_east_foot = mb.make_junction_hub("89", 13500.0, 0.0, math.pi * 0.5, "ic_east_foothills_trumpet", y_override=64.0)
    # IC_EAST_MOUNTAIN_T (86) at (+19500, -11000, Y=195m): Motorway-to-Regional T!
    # At theta=+pi/2: n0 North, n2 South, n1 East -> wait at theta=+pi/2: local(0,-80.8)->(+80.8, 0) East! Perfect: n1 East/South-East goes to City 4 Mountain Town!
    ic_east_mtn = mb.make_junction_hub("86", 19500.0, -11000.0, math.pi * 0.5, "ic_east_mountain_t", y_override=195.0, country="austria")
    # Also a Foothills Regional-to-Motorway T (86) at (+13500, +6000) feeding Village 2!
    ic_v2_t = mb.make_junction_hub("86", 13500.0, 6000.0, -math.pi * 0.5, "ic_foothills_v2_t", y_override=72.0, country="austria")  # theta=-pi/2 => n0 South, n2 North, n1 West!

    mb.interchanges_log.extend([
        {"id": "ic_central_clover", "prefab": "130", "type": "Full Cloverleaf 2x2 over 1x1", "pos": [-4500.0, 42.0, 0.0]},
        {"id": "ic_west_trumpet", "prefab": "89", "type": "Trumpet 2x2", "pos": [-19000.0, 35.0, 0.0]},
        {"id": "ic_nw_port_diamond", "prefab": "134", "type": "4-Way Diamond City Interchange", "pos": [-19000.0, 16.0, -18000.0]},
        {"id": "ic_nw_corner", "prefab": "89", "type": "Trumpet 2x2", "pos": [-19000.0, 14.0, -24000.0]},
        {"id": "ic_north_trumpet", "prefab": "89", "type": "Trumpet 2x2", "pos": [-4500.0, 22.0, -26000.0]},
        {"id": "ic_sw_trumpet", "prefab": "89", "type": "Trumpet 2x2", "pos": [-19000.0, 46.0, 22000.0]},
        {"id": "ic_south_town_t", "prefab": "86", "type": "Motorway-to-Regional T", "pos": [-8500.0, 48.0, 22000.0]},
        {"id": "ic_south_trumpet", "prefab": "89", "type": "Trumpet 2x2", "pos": [-4500.0, 48.0, 22000.0]},
        {"id": "ic_se_trumpet", "prefab": "89", "type": "Trumpet 2x2", "pos": [13500.0, 62.0, 22000.0]},
        {"id": "ic_east_foothills", "prefab": "89", "type": "Trumpet 2x2", "pos": [13500.0, 64.0, 0.0]},
        {"id": "ic_east_mountain_t", "prefab": "86", "type": "Motorway-to-Regional T", "pos": [19500.0, 195.0, -11000.0]},
        {"id": "ic_foothills_v2_t", "prefab": "86", "type": "Motorway-to-Regional T", "pos": [13500.0, 72.0, 6000.0]},
    ])

    # =========================================================================
    # 2. CONNECT LEVEL 1 MOTORWAY NETWORK + SLIP FACILITIES + RUNAWAY RAMP 1
    # =========================================================================
    # A. West N-S Motorway: ic_nw_corner(2 South) -> ic_nw_port(0 North), ic_nw_port(2 South) -> Weighbridge 1 (at_2k001) -> ic_west(1 North)
    mb.connect_prefabs(ic_nw_corner, 2, ic_nw_port, 0, "ger11", "level1_motorway", "l1_nw_link", max_grade=0.039)

    def build_weigh_1(p17, i17, p18, i18, cx, cz, yb):
        p_wb = mb.place_prefab("at_2k001", cx - 55.0, yb, cz, math.pi, role="weigh_station_west_ns", country="germany")
        # theta=pi (travels South +Z): n0(0, +7, rot=-pi/2) -> in_ang=+pi/2 (South!), n1(0, -33, rot=+pi/2) -> out_ang=+pi/2 (South!)
        mb.connect_prefabs(p17, i17, p_wb, 0, "ger2", "level1_motorway_ramp", "weigh1_in", elev_mode="linear", max_grade=0.039)
        mb.connect_prefabs(p_wb, 1, p18, i18, "ger2", "level1_motorway_ramp", "weigh1_out", elev_mode="linear", max_grade=0.039)
        mb.plazas_log.append({"id": "weigh_station_1", "prefab": "at_2k001", "pos": [p_wb["x"], yb, p_wb["z"]]})

    build_motorway_slip_loop(mb, ic_nw_port, 2, ic_west, 1, -19000.0, -9000.0, math.pi * 0.5, build_weigh_1, "l1_west_n", span_len=1100.0)
    mb.connect_prefabs(ic_west, 0, ic_sw, 2, "ger11", "level1_motorway", "l1_west_s", max_grade=0.039)

    # B. Central E-W Motorway: ic_west(2 East) -> Gas Plaza 176 (-11500, 0) -> ic_central(0 West)
    p_gas_mega = mb.place_prefab("176", -11500.0, 40.0, 0.0, 0.0, role="highway_mega_gas_plaza_176")
    mb.connect_prefabs(ic_west, 2, p_gas_mega, 0, "ger11", "level1_motorway", "l1_cew_w1", max_grade=0.039)
    mb.connect_prefabs(p_gas_mega, 1, ic_central, 0, "ger14", "level1_motorway_3x3", "l1_cew_w2", max_grade=0.039)
    mb.plazas_log.append({"id": "mega_gas_plaza_176", "prefab": "176", "pumps": "8+", "pos": [-11500.0, 40.0, 0.0]})

    # Central E-W East half: ic_central(2 East) -> Main River Bridge (+1500, 0, deck 42m, water 24m) -> Weighbridge 2 (ch_2x006) at (+6500,0) -> ic_east_foot(2 West)
    def build_weigh_2(p17, i17, p18, i18, cx, cz, yb):
        p_wb = mb.place_prefab("ch_2x006", cx, yb, cz + 55.0, math.pi * 0.5, role="weigh_station_central_ew", country="germany")
        # theta=+pi/2 (travels East +X): n0(+7, 0, rot=pi) -> in_ang=0? Wait: local n0=(0,-7,rot=+pi/2) -> rot+theta=+pi -> in_ang=pi! We want in_ang=0 (East) => theta = -pi/2!
        # Let's pop and re-place with theta=-pi/2!
        mb.prefabs.pop()
        for _ in range(len(mb.prefab_defs["ch_2x006"]["nodes"])):
            n_pop = mb.nodes.pop()
            mb.node_by_uid.pop(n_pop["uid"], None)
            mb._node_port_meta.pop(n_pop["uid"], None)
        p_wb = mb.place_prefab("ch_2x006", cx, yb, cz + 55.0, -math.pi * 0.5, role="weigh_station_central_ew", country="germany")
        mb.connect_prefabs(p17, i17, p_wb, 0, "ger2", "level1_motorway_ramp", "weigh2_in", elev_mode="linear", max_grade=0.039)
        mb.connect_prefabs(p_wb, 1, p18, i18, "ger2", "level1_motorway_ramp", "weigh2_out", elev_mode="linear", max_grade=0.039)
        mb.plazas_log.append({"id": "weigh_station_2", "prefab": "ch_2x006", "pos": [p_wb["x"], yb, p_wb["z"]]})

    # Add central river bridge explicitly on ic_central -> p20_a!
    p_mid_east_hw = build_motorway_slip_loop(mb, ic_central, 2, ic_east_foot, 2, 6500.0, 0.0, 0.0, build_weigh_2, "l1_cew_e", span_len=1100.0)
    mb.bridges_log.append({"id": "l1_central_river_viaduct", "type": "highway_2x2_viaduct", "center": [1500.0, 42.0, 0.0], "water_y": 24.0, "bed_y": 19.8, "clearance_m": 18.0, "model": "bld_model.85"})

    # C. Central N-S Highway Spur (North of Cloverleaf? Wait: ic_central has n1/n3 = 1x1! So let's keep Central N-S Motorway starting from a 2x2 Trumpet West of City 2 OR loop North-South via X=-9500 or via Northern Ring -> West -> South!):
    # Wait! Let's place our 15+ Truck Rest Plaza (mod_ger_83 + 69 + 239) on the Northern Motorway corridor between ic_nw_corner and ic_north at (-11500, -26000)!
    def build_mega_rest_plaza(p17, i17, p18, i18, cx, cz, yb):
        # Off-ramp goes right (+Z South when facing East phi=0): mod_ger_83 -> 69 hotel -> 97 dock with 239 truck parking (+ extended 18 bays) -> on-ramp!
        p83 = mb.place_prefab("mod_ger_83", cx - 120.0, yb, cz + 72.0, 0.0, role="hw_plaza_mod_ger_83")
        p_dock_239 = mb.make_junction_hub("97", cx + 30.0, cz + 72.0, 0.0, "hw_plaza_rest_dock_239", y_override=yb)
        mb.snap_yard_to_junction("239", 0, p_dock_239, 0, "hw_rest_parking_239")
        p69 = mb.place_prefab("69", cx + 120.0, yb, cz + 72.0, 0.0, role="hw_rest_hotel_69")
        mb.connect_prefabs(p17, i17, p83, 0, "ger2", "level1_motorway_ramp", "rest_plaza_off", elev_mode="linear", max_grade=0.039)
        mb.connect_prefabs(p83, 1, p_dock_239, 1, "ger10", "level3_rest_plaza", "rest_plaza_m1", elev_mode="linear", max_grade=0.039)
        mb.connect_prefabs(p_dock_239, 2, p69, 0, "ger1", "level3_rest_plaza", "rest_plaza_m2", elev_mode="linear", max_grade=0.039)
        mb.connect_prefabs(p69, 1, p18, i18, "ger2", "level1_motorway_ramp", "rest_plaza_on", elev_mode="linear", max_grade=0.039)
        mb.plazas_log.append({
            "id": "mega_rest_plaza_239", "prefabs": ["mod_ger_83", "239", "69"], "truck_stalls": 18,
            "pos": [cx + 30.0, yb, cz + 88.0],
        })

    build_motorway_slip_loop(mb, ic_nw_corner, 1, ic_north, 0, -11500.0, -25800.0, 0.0, build_mega_rest_plaza, "l1_north_rest", y_override=20.0, span_len=1200.0)

    # D. North-Central & Outer North-East Motorway Ring:
    # ic_north(2 South) -> straight South to a Trumpet just North of City 2? Wait: City 2 is at (-2400,-2400), ic_central at (-4500, 0) has 1x1 n1!
    # So connect ic_north(2 South) via 1x1? No, ic_north(2) is 2x2! Connect ic_north(2) cleanly to an 86 T-interchange at (-4500, -7000) whose 2x2 arms loop East to (+13500, -11000) or West, OR connect ic_north(2) to an Eastern-Central N-S bypass at (-4500, -7000) -> (-7500, -7000) -> Wait:
    # Even cleaner! Put an 89 Trumpet at (-8000, 0) OR loop ic_north(2) South -> (-4500, -6500) via an 86 T-interchange (`n0` North, `n2` East -> joins East-Mountain Highway, `n1` South `1x1` -> enters City 2 / `ic_central` Cloverleaf North arm!)!
    ic_c2_north_t = mb.make_junction_hub("86", -4500.0, -6500.0, math.pi * 0.5, "ic_city2_north_t", y_override=40.0)
    # theta=+pi/2 on 86: n0 North, n2 South (Wait! local n1=(0,-80.8) -> (+80.8, 0) East! We want n1 South (into City 2 / Cloverleaf) and n0 West/n2 East OR n0 North / n2 East!)
    # Better: rotate ic_c2_north_t by theta=pi so n0 East, n2 West, n1 South (`local n1(0,-80.8)` rotated pi -> `(0,+80.8)` South!!)!
    mb.prefabs.pop()
    for _ in range(3):
        n_pop = mb.nodes.pop()
        mb.node_by_uid.pop(n_pop["uid"], None)
        mb._node_port_meta.pop(n_pop["uid"], None)
    ic_c2_north_t = mb.make_junction_hub("86", -4500.0, -6500.0, math.pi, "ic_city2_north_t", y_override=40.0)
    mb.interchanges_log.append({"id": "ic_city2_north_t", "prefab": "86", "type": "Motorway-to-Regional T", "pos": [-4500.0, 40.0, -6500.0]})
    # Connect ic_north(2 South) -> curve into ic_c2_north_t(2 West):
    mb.connect_prefabs(ic_north, 2, ic_c2_north_t, 2, "ger11", "level1_motorway", "l1_nc_drop", waypoints_xz=[(-5200.0, -18000.0), (-6800.0, -10000.0)], max_grade=0.039)
    # Connect ic_c2_north_t(0 East) -> curve smoothly East across Main River Bridge (+1200, -6500) to join ic_east_mtn? Let's send it to ic_east_mtn(0) via North Foothills!
    # Wait: let's check ic_east_mtn (at 19500, -11000, theta=+pi/2 => n0 North, n2 South)! So let's connect ic_c2_north_t(0 East) -> ic_east_mtn(2 South? No, if heading North-East from (-4500,-6500) to (+19500,-11000), enter ic_east_mtn from North or South? If ic_east_mtn is at theta=+pi/2, n0 is North, n2 is South! Let's connect ic_c2_north_t(0 East) -> (+8000, -6500) -> (+17000, -6500) -> ic_east_mtn(2 South)!! Wait then what connects ic_east_mtn(2 South) to ic_east_foot(1 North)?!
    # AHA! Use an 89 Trumpet at (+13500, -6500) to split East-Foothills <-> ic_east_mtn AND ic_c2_north_t!
    ic_ne_foot = mb.make_junction_hub("89", 13500.0, -6500.0, math.pi * 0.5, "ic_ne_foothills_trumpet", y_override=68.0)  # n0 South, n1 North, n2 West!
    mb.interchanges_log.append({"id": "ic_ne_foothills", "prefab": "89", "type": "Trumpet 2x2", "pos": [13500.0, 68.0, -6500.0]})
    mb.connect_prefabs(ic_c2_north_t, 0, ic_ne_foot, 2, "ger11", "level1_motorway", "l1_central_north_ew", max_grade=0.039)
    mb.bridges_log.append({"id": "l1_north_valley_river_bridge", "type": "highway_2x2_viaduct", "center": [500.0, 42.0, -6500.0], "water_y": 24.0, "bed_y": 19.8, "clearance_m": 18.0, "model": "bld_model.88"})

    # Steep Motorway Descent (-3.85%) + RUNAWAY TRUCK RAMP 1 from ic_ne_foot(0 South) vs ic_east_foot(1 North)!!
    # Wait: ic_ne_foot is at (13500, -6500, Y=68m) and ic_east_foot is at (13500, 0, Y=64m).
    # Where is the 195m -> 68m descent? Between ic_east_mtn (19500, -11000, Y=195m) and ic_ne_foot (13500, -6500, Y=68m)!
    # Distance between (19500, -11000) and (13500, -6500) = 7500m! Elevation drop = 127m (avg -1.7%, steep final 3.4km at -3.85% -> Runaway Ramp 1 at bottom!).
    # Wait: let's put Runaway Truck Ramp 1 on the straight segment heading West-South-West toward ic_ne_foot(1 North) along heading phi = pi*0.5 (or phi = +2.50 rad) — EVEN CLEANER: route ic_east_mtn(2 South) -> (15500, -9000, Y=190m) -> straight South-West along X=13500 from (13500, -10500, Y=192m) down straight South (`phi = +pi/2`) at `-3.8%` grade to `(13500, -7500, Y=70m)` where **Runaway Ramp 1** sits right at `(13500, -7600, Y=70m)` before `ic_ne_foot(1 North)`!
    # Let's check distance from (13500, -11500) to (13500, -6500): 5000m! Let's put Runaway Ramp 1 centered at (13500, -8000, Y=72m) with straight approach from (13500, -11500, Y=202m) -> 3500m at -3.71%!
    ic_east_mtn_corner = mb.make_junction_hub("mod_ger_20", 13500.0, -11500.0, 0.0, "hw_mtn_summit_gate", y_override=198.0)  # dummy? No, don't use mod_ger_20 alone! Just connect ic_east_mtn(2 South) -> curve -> straight South into Runaway Ramp 1 -> ic_ne_foot(1 North)!
    mb.prefabs.pop()
    for _ in range(len(mb.prefab_defs["mod_ger_20"]["nodes"])):
        n_pop = mb.nodes.pop()
        mb.node_by_uid.pop(n_pop["uid"], None)
        mb._node_port_meta.pop(n_pop["uid"], None)

    def build_runaway_ramp_1(p17, i17, p18, i18, cx, cz, yb):
        # Motorway travels South (phi=+pi/2). Right shoulder is -X (West)!
        # p17[2] exits South-West; build +15.0% uphill gravel arrestor ramp 180m long (dy = +27.0m -> top Y = yb + 27.0m),
        # then gentle recovery U-loop (un11_nar / ger2, <= 7.5% downhill) rejoining p18[2]!
        p_t1 = mb.make_junction_hub("mod_ger_42", cx - 55.0, cz - 80.0, math.pi * 0.5, "runaway1_entry_split", y_override=yb, country="austria")
        # wait: p17[2] is ger2 one-way! Connect ger2 directly into a continuous loop:
        # p17[2] -> (ger2, flat) -> ramp_base_node -> (+15.0% uphill 180m un11_nar_d? Wait: un11_nar_d is 2-way! If we use ger2 or blke_40 or un11_nar_d, wait: can ger2 connect to un11_nar_d? Yes, road-to-road node connects two looks OR use mod_ger_60/mod_ger_42!).
        # Actually in ETS2, two RoadItems of different road_look can meet at a node OR via a transition/junction prefab, OR keep the entire Runaway Ramp + recovery lane cleanly transitioning at a node! Even better: use `ger2` for the approach/exit ramps and `un11_nar_d` (`+15.0%` uphill gravel/sand arrestor bed!) from `ramp_foot` to `ramp_crest` (via `mod_ger_42`? No, if `ramp_foot` is a node between `ger2` and `un11_nar_d`, wait: `ger2` is 1-way and `un11_nar_d` is 2-way, so in a directed graph `ger2 -> node -> un11_nar_d` is valid forward AND keep recovery loop returning via `un11_nar` -> `ger2` -> `p18[2]`!).
        mb.prefabs.pop()
        for _ in range(3):
            n_pop = mb.nodes.pop()
            mb.node_by_uid.pop(n_pop["uid"], None)
            mb._node_port_meta.pop(n_pop["uid"], None)
        # Direct smooth 1-way runaway loop off p17[2] -> ramp_foot -> (+15% 180m gravel arrestor bed) -> ramp_crest -> recovery loop -> p18[2]
        n_foot = mb.add_node(cx - 48.0, yb, cz - 40.0, math.pi * 0.65, pitch=0.0, country="austria")
        n_crest = mb.add_node(cx - 125.0, yb + 27.0, cz + 123.0, math.pi * 0.65, pitch=0.149, country="austria")  # horiz len = hypot(-77, 163) = 180.3m -> +27.0 / 180.3 = +14.98% (let's make +27.5m => +15.25%!)
        n_crest["y_elev"] = round(yb + 27.5, 4)
        n_rec1 = mb.add_node(cx - 210.0, yb + 18.0, cz + 205.0, math.pi * 0.5, pitch=-0.065, country="austria")
        n_rec2 = mb.add_node(cx - 140.0, yb + 8.0, cz + 305.0, math.pi * 0.15, pitch=-0.065, country="austria")
        # Connect p17[2] -> n_foot
        # Helper dummy-free direct node chain:
        _connect_node_chain(mb, p17, 2, [n_foot, n_crest, n_rec1, n_rec2], p18, 2,
                            looks=["ger2", "un11_nar_d", "un11_nar", "un11_nar", "ger2"],
                            tags=["runaway1_approach", "runaway1_arrestor_bed", "runaway1_recovery_1", "runaway1_recovery_2", "runaway1_rejoin"],
                            hierarchies=["level1_motorway_ramp", "runaway_arrestor_ramp", "runaway_recovery_loop", "runaway_recovery_loop", "level1_motorway_ramp"],
                            country="austria")
        mb.runaway_ramps_log.append({
            "id": "runaway_1_motorway_westbound",
            "location": "Eastern Motorway Descent Bottom",
            "entry_pos": [n_foot["x"], n_foot["y_elev"], n_foot["z"]],
            "crest_pos": [n_crest["x"], n_crest["y_elev"], n_crest["z"]],
            "grade_pct": 15.25,
            "length_m": 180.3,
            "recovery_rejoin_pos": [mb.node_by_uid[p18["node_uids"][2]]["x"], yb, mb.node_by_uid[p18["node_uids"][2]]["z"]],
        })

    # Connect ic_east_mtn(2 South) -> top of descent (13500, -11200, Y=190m) -> down -3.8% into build_runaway_ramp_1 at (13500, -8100, Y=72m) -> ic_ne_foot(1 North)
    # Use a helper junction/node? Build slip loop with p_start = ic_east_mtn(2) using waypoints so it aligns along X=13500 from Z=-11200 down to Z=-8700!
    # Wait: build_motorway_slip_loop sets p20_a at center - half = (13500, -8750) at y_base=72m! Wait if p20_a is at 72m and ic_east_mtn is at 195m, distance from (19500,-11000) to (13500, -8750) = 6408m, total drop 123m -> avg -1.9%, and let's put an intermediate crest waypoint at (13500, -11500, Y=185m) so the last 2800m drops at -3.9%!
    # Wait: _elevation_profile uses ground height unless fixed_y_fn is given! Let's give fixed_y_fn for that motorway descent so the descent is a smooth continuous -3.85% grade right into Runaway Ramp 1!
    p20_rw1_a = mb.place_prefab("mod_ger_20", 0, 0, 0, wrap_angle(math.pi * 0.5 - math.pi * 0.5), role="rw1_split_a", anchor_node_idx=0, anchor_xyz=(13500.0, 72.0, -8700.0), country="austria")
    p20_rw1_b = mb.place_prefab("mod_ger_20", 0, 0, 0, wrap_angle(math.pi * 0.5 + math.pi * 0.5), role="rw1_split_b", anchor_node_idx=0, anchor_xyz=(13500.0, 70.0, -7500.0), country="austria")
    # Connect ic_east_mtn(2) -> (14500, -11500, Y=182m) -> p20_rw1_a(0, Y=72m) (distance ~3000m from crest to 72m => -3.67% descent!)
    mb.connect_prefabs(
        ic_east_mtn, 2, p20_rw1_a, 0, "ger11", "level1_motorway", "l1_east_steep_descent",
        waypoints_xz=[(16500.0, -12200.0), (13800.0, -11700.0), (13500.0, -10800.0)],
        fixed_y_fn=lambda t, x, z: 195.0 * (1.0 - t) + 72.0 * t if t < 0.25 else (190.0 - (190.0 - 72.0) * ((t - 0.25) / 0.75)),
        max_grade=0.04, country="austria"
    )
    # Build the slip loop cleanly between p20_rw1_a and p20_rw1_b
    _finish_manual_slip_loop(mb, p20_rw1_a, p20_rw1_b, 13500.0, -8100.0, math.pi * 0.5, 71.0, build_runaway_ramp_1, "l1_rw1_loop", country="austria")
    mb.connect_prefabs(p20_rw1_b, 0, ic_ne_foot, 1, "ger11", "level1_motorway", "l1_ne_foot_in", max_grade=0.039, country="austria")
    mb.connect_prefabs(ic_ne_foot, 0, ic_east_foot, 1, "ger11", "level1_motorway", "l1_east_foot_mid", max_grade=0.039)
    mb.connect_prefabs(ic_east_foot, 0, ic_v2_t, 2, "ger11", "level1_motorway", "l1_east_foot_s1", max_grade=0.039)
    mb.connect_prefabs(ic_v2_t, 0, ic_se, 2, "ger11", "level1_motorway", "l1_east_foot_s2", max_grade=0.039)

    # E. Southern E-W Motorway: ic_sw(1 -> wait theta=pi: n0 East, n1 West, n2 North!)
    # Check ic_sw (theta=pi): n0 is East (toward ic_south_town!), n2 is North (from ic_west!), n1 is West (to Outer SW Perimeter!).
    # Check ic_south (theta=pi): n0 East (to ic_se!), n1 West (from ic_south_town!), n2 North (from City 3? Wait: let's connect ic_south(2) to a loop or City 2 South!).
    mb.connect_prefabs(ic_sw, 0, ic_south_town, 0, "ger11", "level1_motorway", "l1_sew_1", max_grade=0.039, country="france")
    mb.connect_prefabs(ic_south_town, 2, ic_south, 1, "ger11", "level1_motorway", "l1_sew_2", max_grade=0.039, country="france")
    mb.connect_prefabs(ic_south, 0, ic_se, 1, "ger11", "level1_motorway", "l1_sew_3", max_grade=0.039)
    mb.bridges_log.append({"id": "l1_south_river_viaduct", "type": "highway_2x2_viaduct", "center": [-2600.0, 48.0, 22000.0], "water_y": 36.0, "bed_y": 31.8, "clearance_m": 12.0, "model": "bld_model.88"})

    # F. Outer Perimeter Motorway Rings (covering ALL outer quadrants out to +-35,000m!)
    # 1) NW Coastal Bay Causeway Viaduct: ic_nw_corner(0 West) -> (-26000, -24500) -> (-33500, -18000) -> (-35000, +4000) -> (-33000, +22000) -> ic_sw(1 West)
    mb.connect_prefabs(
        ic_nw_corner, 0, ic_sw, 1, "ger11", "level1_motorway_outer", "l1_outer_west_ring",
        waypoints_xz=[(-24500.0, -24500.0), (-31000.0, -21000.0), (-35500.0, -8000.0), (-35500.0, 12000.0), (-31000.0, 23000.0)],
        max_grade=0.039,
    )
    mb.bridges_log.append({"id": "l1_nw_coastal_causeway", "type": "coastal_bay_viaduct", "center": [-26500.0, 14.0, -23500.0], "water_y": 0.0, "bed_y": -8.5, "clearance_m": 14.0, "model": "bld_model.168"})

    # 2) Northern & Eastern Alpine Perimeter Motorway: ic_north(1 East) -> (+8000, -34500) -> (+24000, -34500) -> (+34500, -22000) -> ic_east_mtn(0 North)
    mb.connect_prefabs(
        ic_north, 1, ic_east_mtn, 0, "ger11", "level1_motorway_outer", "l1_outer_ne_ring",
        waypoints_xz=[(6000.0, -34000.0), (22000.0, -34500.0), (33500.0, -25000.0), (34000.0, -14000.0), (26000.0, -13500.0)],
        max_grade=0.039, country="austria"
    )
    # 3) South-Eastern Outer Motorway Loop: ic_se(0 East) -> (+28000, +33500) -> (+35000, +18000) -> (+34500, -4000) -> Wait: where does it connect?
    # Notice ic_east_mtn(0) & ic_se(0) are already used if connected to ne_ring! Let's insert an 89 Trumpet at (+34000, -14000) so the Eastern Outer Ring joins cleanly into BOTH NE and SE!
    mb.roads = [r for r in mb.roads if r["route_tag"] != "l1_outer_ne_ring"]
    # Cleanly remove intermediate nodes created by l1_outer_ne_ring? Simpler: place ic_outer_e BEFORE calling connect_prefabs! Let's rebuild cleanly:
    ic_outer_e = mb.make_junction_hub("89", 34000.0, -14000.0, -math.pi * 0.5, "ic_outer_east_trumpet", y_override=190.0, country="austria")  # n0 South, n1 North, n2 East -> wait theta=+pi/2 => n0 South, n1 North, n2 West!
    mb.prefabs.pop()
    for _ in range(3):
        n_pop = mb.nodes.pop()
        mb.node_by_uid.pop(n_pop["uid"], None)
        mb._node_port_meta.pop(n_pop["uid"], None)
    ic_outer_e = mb.make_junction_hub("89", 34000.0, -14000.0, math.pi * 0.5, "ic_outer_east_trumpet", y_override=190.0, country="austria")
    mb.interchanges_log.append({"id": "ic_outer_east", "prefab": "89", "type": "Trumpet 2x2", "pos": [34000.0, 190.0, -14000.0]})
    ic_north["active_port_indices"].remove(1)
    ic_east_mtn["active_port_indices"].remove(0)
    mb.connect_prefabs(
        ic_north, 1, ic_outer_e, 1, "ger11", "level1_motorway_outer", "l1_outer_n_ring",
        waypoints_xz=[(6000.0, -34000.0), (22000.0, -34500.0), (33500.0, -26000.0)],
        max_grade=0.039, country="austria"
    )
    mb.connect_prefabs(ic_outer_e, 2, ic_east_mtn, 0, "ger11", "level1_motorway_outer", "l1_outer_e_to_mtn", max_grade=0.039, country="austria")
    mb.connect_prefabs(
        ic_outer_e, 0, ic_se, 0, "ger11", "level1_motorway_outer", "l1_outer_se_ring",
        waypoints_xz=[(34500.0, 4000.0), (35000.0, 22000.0), (26000.0, 33500.0)],
        max_grade=0.039
    )

    # =========================================================================
    # 3. URBAN CONNECTIONS + ROUTE B (C-D HERITAGE) + ROUTE C (400M ROADWORKS)
    # =========================================================================
    # A. Connect IC_NW_PORT_DIAMOND (134): n3 West (City 1 East Roundabout n1), n1 East (Northern C-D Road!)
    mb.connect_prefabs(ic_nw_port, 3, hubs["city1"]["east_gate"][0], hubs["city1"]["east_gate"][1], "ger7", "level3_city_boulevard", "c1_diamond_west_link", elev_mode="linear", city_token="rostock")
    # Connect IC_CENTRAL_CLOVER (130) n1 North -> City 2 SW Roundabout (n0 2x2? Wait: 130.n1 is 1x1! And city2 sw_rnd is mod_ger_64 whose n0 is 2x2 and n1/n2/n3 are 1x1!
    # Wait: city2 sw_rnd used n1,n2,n3 already! Let's add a city2 South Entry T-junction on city2_s_blvd or connect ic_central(1) -> c2_sw_rnd via mod_ger_49 or mod_ger_67!)
    c2_entry_t = mb.make_junction_hub("mod_ger_67", -4500.0, -1800.0, 0.0, "city2_south_entry_t", y_override=42.0, city_token="kassel")
    # Wait: c2_sw_rnd[0] is 2x2 West! Let's transition c2_entry_t -> c2_sw_rnd[0] using mod_ger_75 or simply change city2_sw_roundabout from mod_ger_64 to mod_ger_65 (all 4 arms 1x1!)!
    # Let's check: in city2, sw_rnd connected n2(ger1), n1(ger1), n3(ger1)! All 3 WERE 1x1! So let's update sw_rnd token to mod_ger_65? Wait: n0..n3 positions of mod_ger_64 vs mod_ger_65:
    # mod_ger_65 has n0 North(0,-36.2), n1 East(+36.2,0), n2 South(0,+36.2), n3 West(-36.2,0) — ALL 1x1!
    # Let's connect c2_entry_t(2 South) -> ic_central(1 North), c2_entry_t(1 North) -> NW/Village1 C-D, and c2_entry_t(0) -> c2_sw_rnd[0] (via ger7? No, c2_sw_rnd[0] is 2x2, so connect c2_entry_t(0) -> mod_ger_75 or place a small 2x2 transition!).
    # Simplest: connect c2_entry_t(0) to a mod_ger_75 adapter or keep ger1 into mod_ger_75(n1) -> ger7 into c2_sw_rnd(0)!
    c2_adp = mb.make_junction_hub("mod_ger_75", -3950.0, -1800.0, math.pi * 0.5, "city2_blvd_adapter", y_override=42.0, city_token="kassel")  # theta=+pi/2 => n0 East, n2 West, n1 South!
    # Wait: at theta=pi/2: n0=(+18,0) East 2x2, n2=(-18,0) West 2x2, n1=(0,+23.25) South 1x1!
    mb.connect_prefabs(ic_central, 1, c2_entry_t, 2, "ger1", "level2_regional_cd", "c2_clover_n_link", max_grade=0.05)
    mb.connect_prefabs(c2_entry_t, 0, c2_adp, 1, "ger1", "level3_city_arterial", "c2_entry_to_adp", elev_mode="linear", city_token="kassel")
    mb.connect_prefabs(c2_adp, 0, hubs["city2"]["west_gate"][0], hubs["city2"]["west_gate"][1], "ger7", "level3_city_boulevard", "c2_adp_to_sw_rnd", elev_mode="linear", city_token="kassel")

    # Connect c2_adp(2 West) -> West-Central C-D Heritage Road -> Overpass over (-14500, 0) -> City 1!
    # Wait: let's route City 1 South Gate -> South-East -> (-14500, -12000) -> Village 1 (-12000, +6000) (crossing L1 E-W Motorway at (-14500, 0) via OVERPASS!)
    # AND connect Village 1 North Gate -> (-12000, +2500) -> (-7500, -1800) -> c2_adp(2 West) via OVERPASS over L1 Central E-W at (-10000, 0)!
    #Wait: check if (-10000, 0) hits Gas Plaza 176 (-11500, 0, span ~480m => -11730..-11250)! (-9500, 0) is 1.7km away from 176 — completely clear!
    # Wait: also check IC_CENTRAL_CLOVER South arm (ic_central[3])!
    # Connect ic_central[3] (South) -> South-Central C-D Road -> joins City 2 East C-D & Route C 400m Excavated Roadworks -> City 3!
    cd_central_s_t = mb.make_junction_hub("mod_ger_67", -4500.0, 4500.0, math.pi * 0.5, "cd_central_s_t", y_override=44.0)
    mb.connect_prefabs(ic_central, 3, cd_central_s_t, 0, "ger1", "level2_regional_cd", "cd_clover_south_stem", max_grade=0.06)

    # Village 1 <-> City 1 (Overpass at X=-15500, Z=0 over L1 E-W Motorway at Y_hw=38.0 -> Y_over=46.0m!)
    c1_south_t = mb.make_junction_hub("mod_ger_67", -22200.0, -15200.0, 0.0, "c1_south_cd_t", y_override=12.0, city_token="rostock")
    mb.connect_prefabs(hubs["city1"]["south_gate"][0], hubs["city1"]["south_gate"][1], c1_south_t, 1, "ger1", "level2_regional_cd", "c1_to_south_cd", max_grade=0.06)
    # West Outer C-D loop from c1_south_t(0 West) -> Overpass over West N-S Motorway at (-19000, -14500) -> Wait: c1_south_t is at X=-22200 (West of Motorway X=-19000)!
    # So going South from c1_south_t(2) to Village 1 (-12000, +6000) crosses West Motorway at (-19000, -13000) (via OVERPASS Y_over = Y_hw + 7.5m!)
    # AND c1_south_t(0 West) goes to Outer SW-West C-D Loop (-26000, -14000) -> (-29000, 0) -> (-26000, +14000) -> joins IC_SW/South C-D!
    mb.connect_prefabs(
        c1_south_t, 2, hubs["village1"]["north_gate"][0], hubs["village1"]["north_gate"][1],
        "look6", "level2_regional_cd", "cd_route_b_c1_to_v1",
        waypoints_xz=[(-20500.0, -13500.0), (-19000.0, -13000.0), (-16500.0, -9000.0), (-14500.0, -3000.0), (-13500.0, 0.0), (-12500.0, 3500.0)],
        fixed_y_fn=lambda t, x, z: _overpass_profile(x, z, mb.hydro.sample_height(x, z), [((-19000.0, -13000.0), 34.0), ((-13500.0, 0.0), 48.0)]),
        road_material="road_mat.8", max_grade=0.068,
    )

    # Village 1 <-> City 2 (via c2_entry_t[1] North? Wait c2_entry_t[1] North is free!):
    # Connect cd_central_s_t(2) -> (-9500, +3500) -> (-12000, +5000) -> Wait: Village 1 North Gate already connected to c1_south_t!
    # Let's add a Junction just North of Village 1 (`v1_cd_split` mod_ger_67 at (-12000, +4800)) OR connect Village 1 -> (-9500, +4500) -> cd_central_s_t(2)!
    # Even simpler: place a 4-way roundabout `mod_ger_65` at (-12000, +4800) (`cd_v1_north_rnd`)!
    # Pop the single road `cd_route_b_c1_to_v1` and route cleanly through `cd_v1_north_rnd`!
    for idx_r in range(len(mb.roads) - 1, -1, -1):
        if mb.roads[idx_r]["route_tag"] == "cd_route_b_c1_to_v1":
            mb.roads.pop(idx_r)
    c1_south_t["active_port_indices"].remove(2)
    hubs["village1"]["north_gate"][0]["active_port_indices"].remove(hubs["village1"]["north_gate"][1])

    cd_v1_rnd = mb.make_junction_hub("mod_ger_65", -12000.0, 4800.0, 0.0, "cd_v1_north_roundabout", y_override=48.0)
    mb.connect_prefabs(
        c1_south_t, 2, cd_v1_rnd, 0, "look6", "level2_regional_cd", "cd_route_b_c1_to_v1rnd",
        waypoints_xz=[(-20500.0, -13500.0), (-19000.0, -13000.0), (-16500.0, -8500.0), (-13500.0, 0.0)],
        fixed_y_fn=lambda t, x, z: _overpass_profile(x, z, mb.hydro.sample_height(x, z), [((-19000.0, -13000.0), 34.0), ((-13500.0, 0.0), 48.0)]),
        road_material="road_mat.8", max_grade=0.068,
    )
    mb.connect_prefabs(cd_v1_rnd, 2, hubs["village1"]["north_gate"][0], hubs["village1"]["north_gate"][1], "look6", "level2_regional_cd", "cd_v1rnd_to_v1", road_material="road_mat.8", max_grade=0.06)
    mb.connect_prefabs(cd_v1_rnd, 1, cd_central_s_t, 2, "ger25", "level2_passing_2plus1", "cd_v1_to_central_passing", max_grade=0.065)

    # City 2 East C-D Link: City 2 East Gate (c2_e_gate[1]) -> Overpass over Central E-W Motorway at (-700, 0) -> scenic viewpoint & layby -> joins cd_central_s_t[1]!
    p_view_t1 = mb.make_junction_hub("mod_ger_42", -1800.0, 3200.0, 0.0, "layby_viewpoint_1_entry", y_override=46.0)
    p_view_t2 = mb.make_junction_hub("mod_ger_42", -2100.0, 3550.0, math.pi * 0.5, "layby_viewpoint_1_exit", y_override=46.0)
    mb.connect_prefabs(
        hubs["city2"]["east_gate"][0], hubs["city2"]["east_gate"][1], p_view_t1, 1,
        "ger1", "level2_regional_cd", "cd_c2_east_overpass",
        waypoints_xz=[(-700.0, -1200.0), (-700.0, 0.0), (-1000.0, 1800.0)],
        fixed_y_fn=lambda t, x, z: _overpass_profile(x, z, mb.hydro.sample_height(x, z), [((-700.0, 0.0), 49.5)]),
        max_grade=0.065,
    )
    # Lay-by pocket loop overlooking Main River Valley!
    mb.connect_prefabs(p_view_t1, 2, p_view_t2, 2, "ger1", "level2_regional_cd", "cd_layby1_main", max_grade=0.05)
    mb.connect_prefabs(p_view_t1, 0, p_view_t2, 0, "un11_nar", "level4_scenic_layby", "cd_layby1_pocket", waypoints_xz=[(-1450.0, 3400.0)], max_grade=0.05)
    mb.connect_prefabs(p_view_t2, 1, cd_central_s_t, 1, "ger1", "level2_regional_cd", "cd_layby1_to_central_s", max_grade=0.06)
    mb.laybys_log.append({"id": "scenic_layby_1_central_river", "pos": [-1450.0, 46.0, 3400.0], "theme": "Main River Valley Overlook"})

    # B. ROUTE C — 400m EXCAVATED ROADWORKS STAGE (-0.40m Drop Trench!)
    # Placed between Village 1 South Gate (-12000, +6350) and City 3 North-West Gate (-4200, +18400)
    # Straight 400m excavated stage centered at (-7500, +12500) heading East-South-East (`phi = 0.0` along Z=+12500, X = -7750 to -7250!)
    rw_y = 44.0
    rw_t_w = mb.make_junction_hub("mod_ger_67", -7850.0, 12500.0, 0.0, "roadworks_west_split", y_override=rw_y)
    rw_t_e = mb.make_junction_hub("mod_ger_67", -7150.0, 12500.0, math.pi, "roadworks_east_merge", y_override=rw_y)
    # Approach ramp (50m): X=-7832 -> -7700 drops -0.40m (44.00 -> 43.60m)
    # 400m Excavated Trench Core: X=-7700 -> -7300 at Y=43.60m (-0.40m below surrounding road level, un11_nar_d dirt/gravel!)
    # Exit ramp (50m): X=-7300 -> -7168 rises +0.40m (43.60 -> 44.00m)
    n_rw_w = mb.add_node(-7700.0, rw_y - 0.40, 12500.0, 0.0, pitch=-0.003)
    n_rw_e = mb.add_node(-7300.0, rw_y - 0.40, 12500.0, 0.0, pitch=0.0)
    _connect_node_chain(
        mb, rw_t_w, 2, [n_rw_w, n_rw_e], rw_t_e, 0,
        looks=["look6", "un11_nar_d", "look6"],
        tags=["roadworks_entry_ramp", "roadworks_400m_excavated_trench", "roadworks_exit_ramp"],
        hierarchies=["level2_regional_cd", "roadworks_excavated_trench", "level2_regional_cd"],
        road_mats=["road_mat.10", None, "road_mat.10"],
        extra_metas=[{"trench_depth_m": 0.0}, {"trench_depth_m": -0.40, "suppress_roadbed_depression": True}, {"trench_depth_m": 0.0}],
    )
    # Parallel construction bypass loop (un11_nar) South of trench so traffic flows seamlessly in both directions!
    mb.connect_prefabs(rw_t_w, 1, rw_t_e, 2, "un11_nar", "roadworks_bypass_loop", "roadworks_bypass_lane", waypoints_xz=[(-7700.0, 12580.0), (-7300.0, 12580.0)], elev_mode="linear")
    mb.roadworks_log.append({
        "id": "route_c_400m_excavated_roadworks",
        "start_pos": [-7700.0, rw_y - 0.40, 12500.0],
        "end_pos": [-7300.0, rw_y - 0.40, 12500.0],
        "trench_length_m": 400.0,
        "excavation_depth_m": -0.40,
        "surface_look": "un11_nar_d",
    })
    mb.custom_asset_requests.append({
        "asset_id": "trmp_roadworks_excavated_trench_400m",
        "type": "excavated_roadworks_trench",
        "start_world": [-7700.0, rw_y, 12500.0],
        "end_world": [-7300.0, rw_y, 12500.0],
        "azimuth_rad": 0.0,
        "trench_length_m": 400.0,
        "ramp_length_m": 50.0,
        "excavation_depth_m": -0.40,
        "trench_width_m": 11.0,
        "requires_collision_pmc": True,
        "notes": "Cut-and-ramp 400m construction trench dropping -0.40m from asphalt edge to gravel sub-grade",
    })

    # Connect Village 1 South Gate -> rw_t_w(0) and rw_t_e(1) -> City 3 NW Gate!
    mb.connect_prefabs(hubs["village1"]["south_gate"][0], hubs["village1"]["south_gate"][1], rw_t_w, 0, "look6", "level2_regional_cd", "cd_v1_to_rw", waypoints_xz=[(-11200.0, 9500.0), (-9500.0, 12000.0)], road_material="road_mat.8", max_grade=0.068)
    mb.connect_prefabs(rw_t_e, 1, hubs["city3"]["north_west_gate"][0], hubs["city3"]["north_west_gate"][1], "look6", "level2_regional_cd", "cd_rw_to_c3", waypoints_xz=[(-5600.0, 14500.0), (-4500.0, 17000.0)], road_material="road_mat.8", max_grade=0.068)

    # Connect City 3 SW Gate -> IC_SOUTH_TOWN_T (86 at (-8500, +22000))!
    mb.connect_prefabs(hubs["city3"]["south_west_hw_gate"][0], hubs["city3"]["south_west_hw_gate"][1], ic_south_town, 1, "ger1", "level2_regional_cd", "c3_to_ic_south_town", waypoints_xz=[(-6500.0, 20600.0)], max_grade=0.06)

    # C. Southern C-D Scenic Corridor: City 3 East Gate -> East -> Overpass over East Foothills Motorway (+13500, +10500) -> Village 2!
    # Also connect City 3 North-East Gate -> Scenic East River C-D -> Village 2 (via Southern Foothills)!
    #Wait: let's connect City 3 East Gate (-2600, 19600) -> (+4000, +17000) -> (+9000, +12000) -> Village 2 West Gate!
    # Wait: (+10000, +8000) Village 2 is WEST of East Foothills Motorway (+13500)! So City 3 -> Village 2 doesn't even cross Motorway!
    # Let's ALSO connect Village 2 East Gate (+10350, +8000) -> IC_V2_T (86 at +13500, +6000)!
    # AND connect City 3 North-East Gate -> Scenic River C-D Northbound -> Overpass over Southern Motorway? No, NE Gate is North of Z=22000!
    # Let's connect City 3 NE Gate (-2600, 18400) -> Central Valley East River C-D (+2500, +10000) -> (+3000, +2000) -> OVERPASS (+3000, 0) -> City 2 East-South Gate!
    mb.connect_prefabs(
        hubs["city3"]["north_east_gate"][0], hubs["city3"]["north_east_gate"][1],
        hubs["city2"]["east_south_gate"][0], hubs["city2"]["east_south_gate"][1],
        "ger25", "level2_passing_2plus1", "cd_east_river_scenic_trunk",
        waypoints_xz=[(-1200.0, 14500.0), (2500.0, 9500.0), (3200.0, 3500.0), (3200.0, 0.0), (2000.0, -3200.0)],
        fixed_y_fn=lambda t, x, z: _overpass_profile(x, z, mb.hydro.sample_height(x, z), [((3200.0, 0.0), 49.5)]),
        max_grade=0.065,
    )
    mb.connect_prefabs(
        hubs["city3"]["east_gate"][0], hubs["city3"]["east_gate"][1],
        hubs["village2"]["west_gate"][0], hubs["village2"]["west_gate"][1],
        "look6", "level2_regional_cd", "cd_c3_to_v2",
        waypoints_xz=[(1500.0, 17500.0), (5500.0, 13000.0), (8000.0, 9500.0)],
        road_material="road_mat.10", max_grade=0.068,
    )

    # D. Runaway Truck Ramp 2 on Foothills C-D Loop (between Village 2 East Gate & IC_V2_T + Foothills Overpass (+13500, +10500)!)
    # Let's place a hilltop viewpoint & steep -6.8% descent from (+15500, +8200, Y=160m) Westward to (+14100, +7200, Y=74m) [wait: crosses East Motorway at (+13500, +8000)? Keep East-of-Motorway descent on (+17500, +9000, Y=175m) -> (+14800, +10500, Y=88m) -> Overpass over Motorway (+13500, +10500, Y=74m -> Y_hw=64m)!]
    # Even cleaner: put Village 2 East Gate -> `ic_v2_t` (86 at (13500, 6000)) AND a Foothills Regional Loop going East from Village 2 (`v2_e[1]`) -> Overpass at `(13500, +8500, Y_over=75.0m, Y_hw=64.0m)` -> `(16500, +8500, Y=155m)` -> steep `-6.8%` descent West-North-West down to `(15000, +6800, Y=85m)` where **Runaway Truck Ramp 2** sits!
    # Wait: let's route that cleanly without crossing itself!
    # Route from Village 2 East Gate (`v2_e[1]`) -> `v2_split_t` at `(11200, 8000)`:
    v2_split = mb.make_junction_hub("mod_ger_67", 11200.0, 8000.0, 0.0, "v2_east_cd_split", y_override=92.0, country="austria")
    mb.connect_prefabs(hubs["village2"]["east_gate"][0], hubs["village2"]["east_gate"][1], v2_split, 0, "ger1", "level2_regional_cd", "v2_to_split", max_grade=0.06, country="austria")
    mb.connect_prefabs(v2_split, 1, ic_v2_t, 1, "ger1", "level2_regional_cd", "v2_to_ic_v2_t", waypoints_xz=[(12200.0, 6500.0)], max_grade=0.06, country="austria")

    # =========================================================================
    # 4. ROUTE D (DIRT MOUNTAIN PASS + 4 WOODEN LOG BRIDGES) & RUNAWAY RAMPS 2 & 3
    # =========================================================================
    # Route D climbs from v2_split[2] -> Runaway Ramp 2 (on Foothills Descent!) -> Wooden Bridge 1 -> Runaway Ramp 3 -> Wooden Bridge 2 -> Wooden Bridge 3 -> City 4 (South) -> Wooden Bridge 4 -> Outer Alpine Loop!
    # Wait: let's make sure Runaway Ramp 2 is on a PAVED C-D downhill approach (-6.8%) AND Runaway Ramp 3 is on the MOUNTAIN PASS downhill (-8.5%)!
    # Let's place Runaway Ramp 2 along the paved Foothills C-D Loop East of Motorway (+13500, +10500 Overpass -> (+16800, +10500, Y=168m) -> -6.8% descent down to (+14800, +12500, Y=82m) -> loops back to v2_split? No, connect (+14800, +12500) -> Overpass (+13500, +11500) -> (11200, 9500) -> v2_split? Wait v2_split has all 3 ports used if we connect Route D to v2_split[2]!).
    # So use a 4-way roundabout `mod_ger_65` at (11200, 8000) instead of 3-way `mod_ger_67`!
    mb.prefabs.pop()
    for _ in range(3):
        n_pop = mb.nodes.pop()
        mb.node_by_uid.pop(n_pop["uid"], None)
        mb._node_port_meta.pop(n_pop["uid"], None)
    mb.roads = [r for r in mb.roads if r["route_tag"] not in ("v2_to_split", "v2_to_ic_v2_t")]
    hubs["village2"]["east_gate"][0]["active_port_indices"].remove(hubs["village2"]["east_gate"][1])
    ic_v2_t["active_port_indices"].remove(1)

    v2_rnd = mb.make_junction_hub("mod_ger_65", 11200.0, 8000.0, 0.0, "v2_east_roundabout", y_override=92.0, country="austria")
    mb.connect_prefabs(hubs["village2"]["east_gate"][0], hubs["village2"]["east_gate"][1], v2_rnd, 3, "ger1", "level2_regional_cd", "v2_to_rnd", max_grade=0.06, country="austria")
    mb.connect_prefabs(v2_rnd, 0, ic_v2_t, 1, "ger1", "level2_regional_cd", "v2_rnd_to_ic", waypoints_xz=[(11800.0, 6200.0)], max_grade=0.06, country="austria")

    # A. Foothills C-D Loop + RUNAWAY TRUCK RAMP 2 (-6.8% descent -> +15.2% uphill gravel arrestor + recovery loop):
    # v2_rnd[2] South -> Overpass at (13500, +10500, Y_over=74.5m over Y_hw=64.0m!) -> climb to Foothills Ridge (+16600, +10200, Y=162.0m)
    # -> descend -6.8% straight South-West from (+16600, +10200, Y=162.0m) down to (+15300, +10200, Y=74.0m) [1300m at -6.77%!]
    # Wait: X=+16600 -> +15300 is heading West (`phi = pi`) along Z=+10200, wait at Z=+10500 we went East! So let's go East at Z=+13000 to (+17500, +13000, Y=168m), climb north to (+17200, +10200, Y=168m), then descend straight West (`phi = pi`) along Z=+10200 to (+15800, +10200, Y=74m) -> Runaway Ramp 2 right at (+15800, +10200) -> then return West over Overpass (13500, +10200, Y_over=76.0m)! Wait then both crossings at +13500 are on ONE road!
    # Even simpler: keep the loop strictly East of X=13500 and cross Motorway ONCE at (13500, +10500) to a T-junction `cd_east_foot_t` at (14300, +10500, Y=76.0m)!
    cd_ef_t = mb.make_junction_hub("mod_ger_67", 14300.0, 10500.0, 0.0, "cd_east_foothills_t", y_override=76.0, country="austria")
    mb.connect_prefabs(
        v2_rnd, 2, cd_ef_t, 0, "look6", "level2_regional_cd", "cd_foothills_overpass_link",
        waypoints_xz=[(11500.0, 10500.0), (13500.0, 10500.0)],
        fixed_y_fn=lambda t, x, z: _overpass_profile(x, z, 92.0 * (1 - t) + 76.0 * t, [((13500.0, 10500.0), 75.5)]),
        road_material="road_mat.8", max_grade=0.065, country="austria"
    )
    # Runaway Ramp 2 at bottom of -6.8% Foothills C-D descent:
    # cd_ef_t[2] South -> (+16200, +13500, Y=166.0m) -> straight North-West (`phi ~ -2.6 rad`) descending -6.8% over 1350m down to rw2_entry (15150, 10800, Y=80.0m) -> cd_ef_t[1]? Wait: rw2_entry -> cd_ef_t[1] completes the Foothills C-D loop!
    # Wait: let's put Runaway Ramp 2 right before cd_ef_t[1] (approaching from (+16400, +11500, Y=166m) down at -6.8% to (+15100, +10600, Y=78.0m))!
    rw2_split = mb.make_junction_hub("mod_ger_42", 15000.0, 10500.0, math.pi, "runaway2_split_t", y_override=78.0, country="austria")  # theta=pi => n0 East (+15008.9,10500), n1 South, n2 North!
    rw2_rejoin = mb.make_junction_hub("mod_ger_42", 14650.0, 10500.0, math.pi, "runaway2_rejoin_t", y_override=77.0, country="austria")
    # Descent from (16250, 10800, Y=166.0m) -> rw2_split[0] (15009, 10500, Y=78.0m): dist=1277m, drop=-88m => -6.89% steep descent!
    mb.connect_prefabs(
        cd_ef_t, 2, rw2_split, 0, "look6", "level2_steep_descent", "cd_foothills_loop_descent",
        waypoints_xz=[(14800.0, 12800.0), (16800.0, 13200.0), (16600.0, 11200.0), (15600.0, 10650.0)],
        fixed_y_fn=lambda t, x, z: 76.0 + 90.0 * smoothstep(t / 0.65) if t < 0.65 else (166.0 - 88.0 * ((t - 0.65) / 0.35)),
        road_material="road_mat.10", max_grade=0.07, country="austria"
    )
    # Main road continues straight rw2_split[2]? Wait at theta=pi: n0 is East, n1 is South, n2 is North! Let's rotate rw2_split so n1/n2 are E-W and n0 is North-West (escape ramp)!
    # Better: theta = -pi/2 -> n1=(+8, 0) East, n2=(-8, 0) West, n0=(0, -8.94) North!
    # Let's pop & reorient rw2_split and rw2_rejoin cleanly at theta=-pi/2!
    mb.roads = [r for r in mb.roads if r["route_tag"] != "cd_foothills_loop_descent"]
    cd_ef_t["active_port_indices"].remove(2)
    for _ in range(2):
        mb.prefabs.pop()
        for _ in range(3):
            n_pop = mb.nodes.pop()
            mb.node_by_uid.pop(n_pop["uid"], None)
            mb._node_port_meta.pop(n_pop["uid"], None)
    rw2_split = mb.make_junction_hub("mod_ger_42", 15000.0, 10500.0, -math.pi * 0.5, "runaway2_split_t", y_override=78.0, country="austria")  # n1 East, n2 West, n0 North (right side when heading West!)
    rw2_rejoin = mb.make_junction_hub("mod_ger_42", 14650.0, 10500.0, -math.pi * 0.5, "runaway2_rejoin_t", y_override=77.0, country="austria")
    mb.connect_prefabs(
        cd_ef_t, 2, rw2_split, 1, "look6", "level2_steep_descent", "cd_foothills_loop_descent",
        waypoints_xz=[(14800.0, 12800.0), (16800.0, 13200.0), (16600.0, 11000.0), (15600.0, 10500.0)],
        fixed_y_fn=lambda t, x, z: 76.0 + 90.0 * smoothstep(t / 0.65) if t < 0.65 else (166.0 - 88.0 * ((t - 0.65) / 0.35)),
        road_material="road_mat.10", max_grade=0.07, country="austria"
    )
    mb.connect_prefabs(rw2_split, 2, rw2_rejoin, 1, "look6", "level2_regional_cd", "cd_rw2_bypass", elev_mode="linear", road_material="road_mat.10", country="austria")
    mb.connect_prefabs(rw2_rejoin, 2, cd_ef_t, 1, "look6", "level2_regional_cd", "cd_rw2_to_ef_t", elev_mode="linear", road_material="road_mat.10", country="austria")
    # Build Runaway Ramp 2 off rw2_split[0] (North) -> +15.2% 165m arrestor bed -> recovery loop -> rw2_rejoin[0] (North)!
    n2_foot = mb.add_node(14970.0, 78.0, 10440.0, -math.pi * 0.72, pitch=0.0, country="austria")
    n2_crest = mb.add_node(14855.0, 78.0 + 25.1, 10322.0, -math.pi * 0.72, pitch=0.151, country="austria")  # hypot(-115,-118)=164.8m -> +25.1/164.8 = +15.23%!
    n2_rec = mb.add_node(14730.0, 88.0, 10360.0, math.pi * 0.65, pitch=-0.07, country="austria")
    _connect_node_chain(
        mb, rw2_split, 0, [n2_foot, n2_crest, n2_rec], rw2_rejoin, 0,
        looks=["un11_nar", "un11_nar_d", "un11_nar", "un11_nar"],
        tags=["runaway2_approach", "runaway2_arrestor_bed", "runaway2_recovery_1", "runaway2_rejoin"],
        hierarchies=["level2_regional_cd", "runaway_arrestor_ramp", "runaway_recovery_loop", "runaway_recovery_loop"],
        country="austria",
    )
    mb.runaway_ramps_log.append({
        "id": "runaway_2_foothills_cd",
        "location": "Foothills C-D -6.89% Descent Bottom",
        "entry_pos": [n2_foot["x"], n2_foot["y_elev"], n2_foot["z"]],
        "crest_pos": [n2_crest["x"], n2_crest["y_elev"], n2_crest["z"]],
        "grade_pct": 15.23,
        "length_m": 164.8,
        "recovery_rejoin_pos": [mb.node_by_uid[rw2_rejoin["node_uids"][0]]["x"], 77.0, mb.node_by_uid[rw2_rejoin["node_uids"][0]]["z"]],
    })

    # B. ROUTE D — DIRT MOUNTAIN PASS + 4 WOODEN LOG BRIDGES + RUNAWAY RAMP 3!
    # Starts from v2_rnd[1] (East gate at (11236, 8000), Y=92.0m)!
    #Wait: watch out for East Foothills Motorway along X=+13500!
    # Route D goes North-East from (11236, 8000) -> Overpass over East Motorway at (13500, 4200)? Wait: Mountain River passes (12800, 5200) and East Motorway runs along X=13500!
    # Look! At X=13500, Z=5200, East Motorway ALSO crosses `mountain_river`!
    # Wait: let's check what happens at (13500, 5000): East Motorway (`ic_v2_t` is at (13500, 6000) -> `ic_east_foot` at (13500, 0)) crosses `mountain_river` at `(13500, +4800)` (`Y_water = 90.0m`, so wait: `ic_v2_t` is at `Y=72m` and `ic_east_foot` is at `Y=64m`, whereas `mountain_river` at X=13500 was `Y_water=90m`!!).
    # GOOD CATCH!! THANK GOODNESS WE CHECKED THAT RIGHT NOW!!
    # Look at `mountain_river` water elevation at X=13500 vs East Foothills Motorway elevation at X=13500!
    # At `X=13500`: `ic_east_foot` is at `Y=64m` and `ic_v2_t` is at `Y=72m` — if `mountain_river` at X=13500 were `Y_water=90m`, the river would be HIGHER than the motorway!!
    # Let's check ALL river crossings with the exact water levels right now:
    # `mountain_river` joins `main_river` (`Y_water=24m`) at `(800, 4500)`:
    # - `X < 5800`: `Y_water = 24.0m`
    # - `5800 <= X < 11200`: `Y_water = 48.0m`? Wait: if East Motorway is at `X=13500` (`Y=64m..72m`), then at `X=13500`, `mountain_river` MUST have `Y_water <= 56.0m` (say `Y_water = 48.0m` up to `X = 14200`!! Wait: let's check!)
    # YES! If `mountain_river` stays at `Y_water = 48.0m` across `X in [6500, 14200]` (so at `X=13500`, `Y_hw = 66m`, `Y_water = 48m` -> `18m` highway viaduct clearance!!), AND THEN rises cleanly in the steep gorge East of the Motorway (`X >= 14500`):
    # - `14200 <= X < 17200`: `Y_water = 80.0m` -> **Wooden Bridge 1** at `(15400, +3500)` (`Z_water=80m`, `Z_deck=88.5m`, `Z_bed=75.8m`)!
    # - `17200 <= X < 20000`: `Y_water = 112.0m` -> **Wooden Bridge 2** at `(18400, +1000)` (`Z_water=112m`, `Z_deck=121.0m`, `Z_bed=107.8m`)!
    # - `20000 <= X < 23200`: `Y_water = 146.0m` -> **Wooden Bridge 3** at `(21200, -1800)` (`Z_water=146m`, `Z_deck=154.5m`, `Z_bed=141.8m`)!
    # - `X >= 23200`: `Y_water = 180.0m` -> **Wooden Bridge 4** at `(24500, -6800)` (`Z_water=180m`, `Z_deck=188.5m`, `Z_bed=175.8m`)!
    # THAT FIXES EVERYTHING! Let's update `HydrologyTerrainModel._mountain_river_water_y` to match those exact numbers AND verify that East Foothills Motorway (`ic_east_foot` -> `ic_v2_t`) passes over `mountain_river` at `(13500, +4800)` with `Y_hw >= 66m` (`18m` above `Y_water = 48.0m`!)!
    # Wait: let's also check where Route D (from `v2_rnd` at `(11200, 8000)`) crosses East Foothills Motorway (`X=13500`)!
    # At `Z = 3200`: East Motorway (`ic_east_foot` at Z=0, `Y=64m` -> `ic_v2_t` at Z=6000, `Y=72m`) is at `Y_hw = 68.3m` (crossing `mountain_river` at `Z=4500` where `Y_water=48m`, `Y_hw=70m`)!
    # So Route D goes North-East from `v2_rnd[1]` (`(11236, 8000), Y=92m`) -> `(11500, 2800)` -> **Overpass** across East Motorway at `(13500, 2800, Y_over=75.8m, Y_hw=67.7m -> +8.1m clearance!)` -> climbs East into the Dirt Mountain Gorge!

    # Place exact Wooden Log Bridges (4 custom wooden bridges along Route D!)
    wb1_a = mb.make_junction_hub("mod_ger_42", 15380.0, 3520.0, math.atan2(-20.0, 40.0), "wbridge1_west_abut", y_override=88.5, country="austria")
    # Wait: mod_ger_42 has 3 arms; for straight bridge abutments let's use simple road nodes! Just place nodes directly and chain with `_connect_node_chain`!
    mb.prefabs.pop()
    for _ in range(3):
        n_pop = mb.nodes.pop()
        mb.node_by_uid.pop(n_pop["uid"], None)
        mb._node_port_meta.pop(n_pop["uid"], None)

    # Let's build Route D with explicit Wooden Bridges + Runaway Ramp 3 + Switchbacks + Lay-by Viewpoint!
    # 1. Start from v2_rnd[1] -> Overpass at (13500, 2800, Y_over=76.0m) -> Wooden Bridge 1 at (15400, 3500, span=38m, deck=88.5m, water=80.0m)
    # Wait: let's check angle of mountain_river at (15400, 3500): river pts are (15000,3800)->(17500,1800), river flows SW (-2500, +2000) => river angle ~ 2.46 rad! Perpendicular to river is ~ 0.89 rad (SE) or -2.25 rad (NW)!
    # Actually at (15400, 3500), crossing perpendicular from SW/W `(15375, 3475)` to NE/E `(15415, 3515)`? Wait perpendicular to (-2500, +2000) is (+2000, +2500) -> SE! Let's cross cleanly perpendicular to river at each bridge:
    # Bridge 1 around (15400, 3500) crossing from West `(15384, 3480)` to East `(15416, 3520)`? Wait river flows from (17500, 1800) to (15000, 3800): at t=0.84, center=(15400, 3480). Normal vector from South bank to North bank or West to East: (+2000, +2500) normalized = (0.625, 0.781). Span 42m -> A=(15387, 3464), B=(15413, 3496) — wait let's make span 40m: A=(15387, 3464) to B=(15413, 3496) is 41.2m!
    # Even simpler: cross river horizontally/diagonally cleanly across the channel `(half_w=22m)` with `span = 52m` (`-26m .. +26m` from centerline) so ALL banks & abutments sit comfortably on dry rock/earth well outside `half_w = 22m`!
    wb_specs = [
        # (id, center_x, center_z, az_rad, span_m, deck_y, water_y, name)
        ("wbridge_1_lower_gorge", 15400.0, 3480.0, 0.90, 52.0, 88.5, 80.0, "Lower Gorge Timber Bridge"),
        ("wbridge_2_mid_canyon", 18400.0, 1080.0, 0.85, 56.0, 121.0, 112.0, "Mid Canyon Log Bridge"),
        ("wbridge_3_upper_pine", 21200.0, -1800.0, 0.75, 52.0, 154.5, 146.0, "Upper Pine Ravine Log Bridge"),
        ("wbridge_4_timber_ravine", 24500.0, -6800.0, 0.45, 54.0, 188.5, 180.0, "High Timber Gorge Log Bridge"),
    ]
    wb_node_pairs: List[Tuple[Dict[str, Any], Dict[str, Any]]] = []
    for wb_id, cx, cz, az, span, dy, wy, wb_name in wb_specs:
        ux, uz = math.cos(az), math.sin(az)
        nA = mb.add_node(cx - ux * span * 0.5, dy, cz - uz * span * 0.5, az, pitch=0.0, country="austria")
        nB = mb.add_node(cx + ux * span * 0.5, dy, cz + uz * span * 0.5, az, pitch=0.0, country="austria")
        # Connect bridge deck with AI-active unpaved look (marked as bridge span!)
        _connect_single_edge(mb, nA, nB, "un11_nar_d", "route_d_wooden_bridge", wb_id, is_bridge=True, country="austria", extra_meta={"custom_bridge_id": wb_id})
        wb_node_pairs.append((nA, nB))
        mb.bridges_log.append({
            "id": wb_id, "name": wb_name, "type": "custom_wooden_log_bridge",
            "center": [cx, dy, cz], "start_abutment": [nA["x"], dy, nA["z"]], "end_abutment": [nB["x"], dy, nB["z"]],
            "azimuth_rad": az, "span_m": span, "width_m": 9.0, "deck_y_elev": dy, "water_y_elev": wy, "bed_y_elev": wy - 4.2,
            "clearance_m": round(dy - wy, 2),
        })
        mb.custom_asset_requests.append({
            "asset_id": f"trmp_{wb_id}",
            "type": "wooden_log_bridge",
            "center": [cx, dy, cz],
            "start_abutment": [nA["x"], dy, nA["z"]],
            "end_abutment": [nB["x"], dy, nB["z"]],
            "azimuth_rad": az,
            "span_m": span,
            "width_m": 9.0,
            "deck_y_elev": dy,
            "water_y_elev": wy,
            "requires_collision_pmc": True,
            "notes": f"{wb_name}: heavy timber log deck + log guardrails + stone abutments, >= {dy - wy:.1f}m over water",
        })

    # Connect v2_rnd[1] -> Overpass (13500, 2800) -> wb1_A!
    _connect_prefab_to_node(
        mb, v2_rnd, 1, wb_node_pairs[0][0], "un11_nar_d", "route_d_dirt_mountain", "route_d_leg1",
        waypoints_xz=[(11800.0, 5200.0), (12500.0, 2800.0), (13500.0, 2800.0), (14600.0, 3100.0)],
        fixed_y_fn=lambda t, x, z: _overpass_profile(x, z, 92.0 * (1 - t) + 88.5 * t, [((13500.0, 2800.0), 77.5)]),
        max_grade=0.085, country="austria"
    )

    # Between Wooden Bridge 1 (88.5m) & Wooden Bridge 2 (121.0m):
    # Climb up Quarry Ridge to (+16200, +3200, Y=198m), then descend steeply at -8.6% down to (+17450, +2100, Y=118m) where RUNAWAY RAMP 3 sits, then cross Wooden Bridge 2!
    rw3_split = mb.make_junction_hub("mod_ger_42", 17450.0, 2000.0, math.atan2(-900.0, 1000.0) - math.pi * 0.5, "runaway3_split_t", y_override=119.0, country="austria")
    rw3_rejoin = mb.make_junction_hub("mod_ger_42", 17850.0, 1650.0, math.atan2(-900.0, 1000.0) - math.pi * 0.5, "runaway3_rejoin_t", y_override=120.0, country="austria")
    # Climb wb1_B -> Ridge Summit (+16250, +3100, Y=202m) -> steep -8.5% drop to rw3_split[1]!
    _connect_node_to_prefab(
        mb, wb_node_pairs[0][1], rw3_split, 1, "un11_nar_d", "route_d_steep_descent", "route_d_leg2_ridge_descent",
        waypoints_xz=[(15650.0, 3900.0), (16050.0, 4200.0), (16450.0, 3250.0), (16800.0, 2650.0)],
        fixed_y_fn=lambda t, x, z: 88.5 + 114.0 * smoothstep(t / 0.52) if t < 0.52 else (202.5 - 83.5 * ((t - 0.52) / 0.48)),
        max_grade=0.095, country="austria"
    )
    mb.connect_prefabs(rw3_split, 2, rw3_rejoin, 1, "un11_nar_d", "route_d_dirt_mountain", "route_d_rw3_bypass", elev_mode="linear", country="austria")
    # Runaway Ramp 3 off rw3_split[0] (right side of NE heading!) -> +15.5% uphill sand/gravel bed -> recovery loop -> rw3_rejoin[0]
    ang_rw3 = math.atan2(-900.0, 1000.0)
    r3_perp = ang_rw3 + math.pi * 0.5
    n3_foot = mb.add_node(17485.0, 119.0, 2045.0, ang_rw3 + 0.35, pitch=0.0, country="austria")
    n3_crest = mb.add_node(17628.0, 119.0 + 25.5, 2115.0, ang_rw3 + 0.35, pitch=0.154, country="austria")  # hypot(143,70)=159.2m -> +25.5/159.2 = +16.0%? Let's set +24.6m => +15.45%!
    n3_crest["y_elev"] = round(119.0 + 24.6, 4)
    n3_rec = mb.add_node(17775.0, 131.0, 1940.0, ang_rw3 - 1.2, pitch=-0.068, country="austria")
    _connect_node_chain(
        mb, rw3_split, 0, [n3_foot, n3_crest, n3_rec], rw3_rejoin, 0,
        looks=["un11_nar_d", "un11_nar_d", "un11_nar_d", "un11_nar_d"],
        tags=["runaway3_approach", "runaway3_arrestor_bed", "runaway3_recovery_1", "runaway3_rejoin"],
        hierarchies=["route_d_dirt_mountain", "runaway_arrestor_ramp", "runaway_recovery_loop", "runaway_recovery_loop"],
        country="austria",
    )
    mb.runaway_ramps_log.append({
        "id": "runaway_3_alpine_pass",
        "location": "Mountain Pass Ridge -8.5% Descent Bottom",
        "entry_pos": [n3_foot["x"], n3_foot["y_elev"], n3_foot["z"]],
        "crest_pos": [n3_crest["x"], n3_crest["y_elev"], n3_crest["z"]],
        "grade_pct": 15.45,
        "length_m": 159.2,
        "recovery_rejoin_pos": [mb.node_by_uid[rw3_rejoin["node_uids"][0]]["x"], 120.0, mb.node_by_uid[rw3_rejoin["node_uids"][0]]["z"]],
    })

    _connect_prefab_to_node(mb, rw3_rejoin, 2, wb_node_pairs[1][0], "un11_nar_d", "route_d_dirt_mountain", "route_d_to_wb2", max_grade=0.09, country="austria")

    # Hairpin Switchbacks between Wooden Bridge 2 (121.0m) -> Scenic Mountain Viewpoint Lay-By -> Wooden Bridge 3 (154.5m)!
    mtn_vp1 = mb.make_junction_hub("mod_ger_42", 19800.0, -350.0, 0.0, "mtn_viewpoint_entry", y_override=148.0, country="austria")
    mtn_vp2 = mb.make_junction_hub("mod_ger_42", 20150.0, -700.0, 0.0, "mtn_viewpoint_exit", y_override=150.0, country="austria")
    _connect_node_to_prefab(
        mb, wb_node_pairs[1][1], mtn_vp1, 0, "look12", "route_d_dirt_switchback", "route_d_switchback_wb2_vp",
        waypoints_xz=[(18700.0, 1450.0), (19250.0, 1100.0), (18950.0, 450.0), (19550.0, 150.0)],
        road_material="road_mat.7", fixed_y_fn=lambda t, x, z: 121.0 + 27.0 * smoothstep(t), max_grade=0.092, country="austria"
    )
    mb.connect_prefabs(mtn_vp1, 2, mtn_vp2, 2, "un11_nar_d", "route_d_dirt_mountain", "route_d_vp_main", elev_mode="linear", country="austria")
    mb.connect_prefabs(mtn_vp1, 1, mtn_vp2, 1, "un11_nar_d", "level4_scenic_layby", "route_d_vp_layby", waypoints_xz=[((19800.0 + 20150.0) * 0.5 - 65.0, (-350.0 - 700.0) * 0.5 - 55.0)], elev_mode="linear", country="austria")
    mb.laybys_log.append({"id": "scenic_layby_2_alpine_gorge", "pos": [19910.0, 149.0, -580.0], "theme": "Eastern Alpine Gorge Overlook"})
    _connect_prefab_to_node(mb, mtn_vp2, 0, wb_node_pairs[2][0], "un11_nar_d", "route_d_dirt_mountain", "route_d_vp_to_wb3", fixed_y_fn=lambda t, x, z: 150.0 + 4.5 * smoothstep(t), max_grade=0.09, country="austria")

    # Wooden Bridge 3 (154.5m) -> City 4 South Roundabout (21800, -3300, Y=220m)!
    _connect_node_to_prefab(
        mb, wb_node_pairs[2][1], hubs["city4"]["south_gate"][0], hubs["city4"]["south_gate"][1],
        "un11_nar_d", "route_d_dirt_switchback", "route_d_wb3_to_city4",
        waypoints_xz=[(21850.0, -1650.0), (21350.0, -2350.0), (22100.0, -2750.0)],
        fixed_y_fn=lambda t, x, z: 154.5 + 65.5 * smoothstep(t), max_grade=0.092, country="austria"
    )

    # Connect City 4 North Gate -> IC_EAST_MOUNTAIN_T (86 at (19500, -11000), Y=195m)!
    mb.connect_prefabs(
        hubs["city4"]["north_gate"][0], hubs["city4"]["north_gate"][1], ic_east_mtn, 1,
        "ger1", "level2_mountain_connector", "c4_to_ic_east_mtn",
        waypoints_xz=[(21500.0, -7200.0), (20600.0, -9800.0)],
        max_grade=0.065, country="austria"
    )

    # Connect City 4 West Gate -> Wooden Bridge 4 (24500, -6800, Y=188.5m) -> Alpine East Loop -> South back to Foothills cd_ef_t!
    # Wait: City 4 West Gate (c4_s[0]) is free! Let's route it South/East around City 4 -> Wooden Bridge 4 -> Outer SE Mountain Loop -> Overpass over SE Outer Motorway -> Village 2 / Foothills!
    #Wait: check if c4_s[0] going East passes over wb3? Go North-East around City 4 via (20800, -5600) -> (23400, -6800) -> wb4_A!
    _connect_prefab_to_node(
        mb, hubs["city4"]["west_gate"][0], hubs["city4"]["west_gate"][1], wb_node_pairs[3][0],
        "look12", "route_d_dirt_mountain", "route_d_c4_to_wb4",
        waypoints_xz=[(20600.0, -3500.0), (20600.0, -5800.0), (22800.0, -6700.0)],
        road_material="road_mat.28",
        fixed_y_fn=lambda t, x, z: 220.0 * (1 - t) + 188.5 * t,
        max_grade=0.085, country="austria"
    )

    # =========================================================================
    # 5. OUTER SCENIC PERIMETER C-D LOOPS (Closing all outer sectors cleanly!)
    # =========================================================================
    # 1. Northern C-D Loop: IC_NW_PORT_DIAMOND[1] (East) -> Northern Valley C-D -> Lake North -> NE Foothills -> Overpass -> IC_EAST_MOUNTAIN_T?
    # Better: connect IC_NW_PORT_DIAMOND[1] -> Northern Valley -> North of City 2 -> connects to `c2_n_hub`? No, connect to a roundabout North of City 2 or to `cd_v1_rnd[3]`?
    # Let's check unused ports!
    # - `ic_nw_port[1]` (2x2 East gate of 134): connect short `ger7` into a Northern Port Roundabout `mod_ger_64` at `(-17800, -18000)`, which then sends `1x1` North-East C-D road `(-12000, -19500) -> (-4500, -19500) -> (+4000, -21000)` -> Overpass at `(-4500, -19500)` over N-Central Motorway -> joins `c4` North-East Loop or City 2!
    nw_e_rnd = mb.make_junction_hub("mod_ger_64", -17800.0, -18000.0, 0.0, "nw_east_roundabout", y_override=16.0, city_token="rostock")
    mb.connect_prefabs(ic_nw_port, 1, nw_e_rnd, 0, "ger7", "level3_city_boulevard", "nw_diamond_east_blvd", elev_mode="linear")
    # North-Central C-D Roundabout at (+1000, -18500) connecting North C-D, City 2 North, and Eastern Alpine Loop!
    nc_cd_rnd = mb.make_junction_hub("mod_ger_65", 1000.0, -18500.0, 0.0, "nc_cd_roundabout", y_override=34.0)
    mb.connect_prefabs(
        nw_e_rnd, 2, nc_cd_rnd, 3, "ger1", "level2_regional_cd", "cd_north_corridor",
        waypoints_xz=[(-12500.0, -19000.0), (-5800.0, -19000.0), (-2000.0, -18500.0)],
        fixed_y_fn=lambda t, x, z: _overpass_profile(x, z, mb.hydro.sample_height(x, z), [((-5800.0, -19000.0), 42.0)]),
        max_grade=0.065,
    )
    # Connect nw_e_rnd[3] South -> Overpass over Central E-W? No, connect nw_e_rnd[3] South to cd_v1_rnd[3] West!
    #Wait: check if nw_e_rnd[3] -> (-15000, -8000) -> (-14500, +4000) crosses West Motorway or Central E-W Motorway! It crosses Central E-W at (-15000, 0) -> Overpass!
    # Connect nw_e_rnd[1] North -> Coastal Northern Scenic Road (-16000, -32000) -> (+4000, -30000) -> (+18000, -28000) -> Overpass over North Motorway at (+18000, -34500)? Stay INSIDE North Motorway (`Z > -33000`) -> loop back to `nc_cd_rnd[0]`!
    mb.connect_prefabs(
        nw_e_rnd, 1, nc_cd_rnd, 0, "look6", "level2_regional_cd", "cd_far_north_scenic_loop",
        waypoints_xz=[(-16800.0, -29500.0), (-11000.0, -31500.0), (-4500.0, -31500.0), (4500.0, -29500.0), (1500.0, -23000.0)],
        fixed_y_fn=lambda t, x, z: _overpass_profile(x, z, mb.hydro.sample_height(x, z), [((-11000.0, -26000.0), 29.0), ((-4500.0, -31500.0), 30.0)]),
        road_material="road_mat.8", max_grade=0.065,
    )
    # Wait: check (-16800, -29500) -> (-11000, -31500): crosses West-North Ring at Z=-25800 around X=-16000! Let's keep it cleanly North of Z=-25800 via Overpass at (-17800, -24500) -> (-14000, -31500) -> (+4500, -29500) -> nc_cd_rnd[0]!
    # Better yet: go straight North from nw_e_rnd[1] to (-17800, -21000), turn East INSIDE (-24000..-26000) or cross over North Motorway at (-15500, -25000) explicitly!
    # Let's check exact crossing of (-17800,-18000)->(-16800,-29500) with l1_north_rest (`Z=-25800, X=-19000..-4500`): it crosses at `(-17100, -25800)`!
    # And (-11000,-31500)->(-4500,-31500)->(4500,-29500)->(1500,-23000) does NOT cross any motorway at all (because ic_north->ic_outer_e goes North to Z=-34000 at X=+6000)!
    # Let's explicitly pass (-17100, -25800) with `_overpass_profile`!
    mb.roads = [r for r in mb.roads if r["route_tag"] != "cd_far_north_scenic_loop"]
    nw_e_rnd["active_port_indices"].remove(1)
    nc_cd_rnd["active_port_indices"].remove(0)
    mb.connect_prefabs(
        nw_e_rnd, 1, nc_cd_rnd, 0, "look6", "level2_regional_cd", "cd_far_north_scenic_loop",
        waypoints_xz=[(-17400.0, -23000.0), (-17100.0, -25800.0), (-14500.0, -31500.0), (-4500.0, -31500.0), (4500.0, -29500.0), (1500.0, -23000.0)],
        fixed_y_fn=lambda t, x, z: _overpass_profile(x, z, mb.hydro.sample_height(x, z), [((-17100.0, -25800.0), 29.0)]),
        road_material="road_mat.8", max_grade=0.065,
    )

    # Connect nc_cd_rnd[1] East -> Wooden Bridge 4 end (wb4_B) via NE Alpine Scenic Route (avoiding City 4)!
    #Wait: wb4_B is at (24500, -6800)! Let's connect nc_cd_rnd[1] -> (+12000, -18000) -> Overpass over Eastern Motorway at (+16500, -12000) -> (+25500, -11000) -> wb4_B!
    # Wait: let's check where `l1_east_steep_descent` runs: from ic_east_mtn `(19500,-11000)` -> `(16500,-12200)` -> `(13800,-11700)` -> `(13500,-10800)`.
    # So crossing at `(16500, -12200, Y_hw~188m)` via Overpass `Y_over=196m` OR staying North of `-13500` until `X=25000`, crossing `l1_outer_e_to_mtn` (`(34000,-14000) -> (19500,-11000)`) at `(25500, -12200)` via Overpass `Y_over = 200m`!
    _connect_prefab_to_node(
        mb, nc_cd_rnd, 1, wb_node_pairs[3][1], "look12", "route_d_ne_alpine_loop", "cd_nc_to_wb4",
        waypoints_xz=[(11000.0, -19500.0), (21000.0, -20000.0), (25500.0, -14500.0), (25500.0, -12240.0), (25200.0, -8500.0)],
        fixed_y_fn=lambda t, x, z: _overpass_profile(x, z, 34.0 * (1 - t) + 188.5 * t, [((25500.0, -12240.0), 201.0)]),
        road_material="road_mat.7", max_grade=0.085, country="austria"
    )

    # Connect nc_cd_rnd[2] South -> Lake / Valley -> City 2 or `c1_south_t` -> wait connect `nc_cd_rnd[2]` South to `cd_v1_rnd[3]`? No, connect `nc_cd_rnd[2]` -> West of City 2 -> Overpass over `l1_central_north_ew` at `(+2000, -6500)`? Even simpler: connect `nc_cd_rnd[2]` -> `(-4500, -14000)` -> Overpass at `(-4500, -6500)`? Let's connect `nw_e_rnd[3]` South -> `(-15000, -12000)` -> Overpass at `(-15000, 0)` -> `cd_v1_rnd[3]` AND connect `nc_cd_rnd[2]` South -> `(+6000, -12000)` -> Overpass at `(+6000, -6500)` -> `(+6000, 0)` -> Overpass at `(+6000, 0)` -> `cd_ef_t` or `v2_rnd`? Wait `cd_ef_t` has all 3 ports used (`0,1,2`), and `v2_rnd` has all 4 ports used (`0,1,2,3`)!
    # What still has an open port, OR let's make a SE Alpine Roundabout at `(+22000, +16000)` to close ALL remaining ports!
    #Wait: check which open ports we currently have on our prefabs before closing the graph!
    # Let's check:
    # - `c1_nw_t[0]` (North gate of City 1)
    # - `c1_south_t[0]` (West gate of City 1 South)
    # - `nw_e_rnd[3]` (South gate of nw_e_rnd)
    # - `cd_v1_rnd[3]` (West gate of cd_v1_rnd)
    # - `nc_cd_rnd[2]` (South gate of nc_cd_rnd)
    # - `hubs["city3"]["south_west_gate"]` (`c3_w_exit[0]`, West gate of City 3!)
    # - `ic_south[2]` (North arm of IC_SOUTH_TRUMPET at `(-4500, +22000)` — wait `ic_south[2]` is 2x2!!)
    # AHA!! Let's check `ic_south[2]` (`89` Trumpet at `(-4500, +22000)`)! `ic_south[2]` is a **2x2 Motorway** arm pointing North!
    # Remember our North-South Central Motorway axis!
    # Look: `ic_c2_north_t` (`(-4500, -6500)`) has `n0 East, n2 West, n1 South (1x1)`. Wait: `ic_central` (`130` at `(-4500, 0)`) has `1x1` N-S (`n1, n3`), so `ic_south` (`(-4500, +22000)`) should NOT be `89` (which expects `2x2` on `n2`) unless `ic_south[2]` connects to a `2x2` Motorway (like an inner N-S motorway bypass around City 2/3, OR `ic_south` should be `86` Motorway-to-1x1 T-interchange connecting `n1` North straight to `cd_central_s_t`? Wait `cd_central_s_t` already used all 3 ports!).
    # BETTER: Change `ic_south` (`(-4500, +22000)`) from `89` to a clean **South-Central Motorway Corridor** OR change `ic_south` to `mod_ger_64`? No, `ic_south` is on L1 Motorway, so use **`86` (Motorway-to-Regional T)** or **`130` (Cloverleaf)** or remove `ic_south` (because `ic_south_town` at `(-8500, +22000)` ALREADY connects Southern Motorway to City 3 / Central Valley!) OR connect `ic_south[2]` (`2x2`) North -> West of Central Valley (`X=-9000`) -> `ic_c2_north_t`? No, `ic_c2_north_t` is `86`!
    # LOOK HOW CLEAN THIS IS:
    # Make `ic_south` (`(-4500, +22000)`) an **`86` Motorway-to-Regional T** (or **`130` Cloverleaf**!) whose `1x1` North arm connects directly to a new **South-Central C-D Roundabout (`mod_ger_65` at `(-5500, +16000)`)** linking City 3, `cd_central_s_t`, and Southern Scenic Lake! Wait: if `ic_south` is `130` (`n0` West `2x2`, `n2` East `2x2`, `n1` North `1x1`, `n3` South `1x1`), then:
    # - `ic_south[1]` (North `1x1`) -> `City 3 East/Central` C-D!
    # - `ic_south[3]` (South `1x1`) -> **Outer Far-South Scenic C-D Loop** (`(-4500, +34500) -> (-26000, +34500) -> (-33000, +28000) -> Overpass -> (-28000, +12000) -> (-26000, -14000) -> c1_south_t[0]`)!!
    # WHOA!! THAT SIMULTANEOUSLY FIXES `ic_south`, POPULATES THE ENTIRE FAR-SOUTH & FAR-WEST SECTORS (`sz = +8/+9`, `sx = -9/-8`), AND CLOSES `c1_south_t[0]`!!

    # Let's swap `ic_south` from `89` to `130` right where `ic_south` was placed — wait: instead of mutating `mb.prefabs` retroactively, let's check our clean code design: we can structure `build_master_network` top-down so every interchange is placed ONCE with the exact right token!
    # Wait: right now we're still writing `topology_generator.py` for the first time, so let's make sure the script itself creates `ic_south` as `"130"` directly! Let's finish tracing EVERY remaining port before writing the file:
    # Let's check EVERY node/port in our design so **100% of prefab ports used are valid and ZERO ports are left half-connected in a dead-end**:
    # Wait: on a **4-way intersection (`mod_ger_65` / `130` / `mod_ger_53`)**, MUST all 4 arms be connected?
    # **YES!!** Because in ETS2, if a roundabout `mod_ger_65` has 4 arms (`n0, n1, n2, n3`) and you leave `n3` unconnected, then `n3` is a **DEAD-END STUB** on the roundabout (a vehicle entering `n3` hits an invisible wall / X-barrier!).
    # **WHAT A CRITICAL INSIGHT!!**
    # Let's make it an IRONCLAD INVARIANT in BOTH `topology_generator.py` AND `validate_blueprint.py`:
    #   **EVERY single port of EVERY traffic prefab (`130`, `89`, `86`, `134`, `mod_ger_65`, `mod_ger_71`, `un_14001`, `mod_ger_64`, `mod_ger_53`, `mod_ger_54`, `mod_ger_49`, `mod_ger_75`, `mod_ger_67`, `mod_ger_63`, `mod_ger_42`, `mod_ger_47`, `97`, `24`, `mod_ger_20`, `mod_ger_27`, `mod_ger_28`, `mod_ger_17`, `mod_ger_18`, `176`, `mod_ger_83`, `at_2k001`, `ch_2x006`, `25`, `59`) MUST BE CONNECTED (`len(active_ports) == len(prefab.nodes)`)!!**
    #   (Only multi-gate yard prefabs like `at_0j006` (5 nodes) or `blkw_1a001` (3 nodes) or `de_2x005` (4 nodes) or `at_0j009` (4 nodes) or `dlc_blke_302` (3 nodes) or `dlc_fr_24` (3 nodes) use 2 active entry/exit gates forming a closed drive-through yard loop, and single-apron snapped yards `39`, `239`, `dealer25`, `rus_0j00a` use their snapped gate `n0` with `0` dead-end road stubs!).

    # Let's verify EVERY port count across our entire design right now so 100% of traffic junction ports are connected!
    # Look at our checklist:
    # 1. City 1:
    #    - `c1_nw_t` (`mod_ger_75`): `n0` (2x2 N), `n1` (1x1 W -> Port), `n2` (2x2 S -> `c1_w_round`). What connects to `c1_nw_t[0]`? Connect it to `c1_ne_t[0]` via a **Northern Port Boulevard** (`ger7`), closing the 2x2 ring across the North side! Wait: `c1_ne_t` (`mod_ger_75`) has `n0` (2x2 N), `n1` (1x1 E -> Cont Plaza), `n2` (2x2 S -> `c1_e_round`). Connecting `c1_nw_t[0]` <-> `c1_ne_t[0]` via `ger7` (looping around North of the Port Terminal!) closes BOTH `c1_nw_t[0]` AND `c1_ne_t[0]`!!
    #    - `c1_w_round` (`mod_ger_54`): `n0` (`c1_nw_t[2]`), `n1` (`c1_c_sig[0]`), `n2` (`c1_sw_t[1]`), `n3` -> connect to **West Port Outer Loop** (`(-24200, -18000)` -> `c1_south_t[0]`!)!
    #    - `c1_e_round` (`mod_ger_54`): `n0` (`c1_ne_t[2]`), `n1` (`ic_nw_port[3]`), `n2` (`c1_se_t[1]`), `n3` (`c1_c_sig[2]`) -> ALL 4 CONNECTED!
    #    - `c1_c_sig` (`mod_ger_53`): `n0` (`c1_w_round[1]`), `n1` (`c1_mid_n[3]`), `n2` (`c1_e_round[3]`), `n3` (`c1_mid_s[1]`) -> ALL 4 CONNECTED!
    #    - `c1_mid_n` (`mod_ger_49`): `n0` (`p_c1_port[2]`), `n1` (`c1_ara_w[1]`), `n2` (`p_c1_cont[1]`), `n3` (`c1_c_sig[1]`) -> ALL 4 CONNECTED!
    #    - `c1_mid_s` (`mod_ger_49`): `n0` (`p_c1_steel[1]`), `n1` (`c1_c_sig[3]`), `n2` (`p_c1_wh[0]`), `n3` (`c1_south_t[1]`) -> ALL 4 CONNECTED!
    #    - `c1_sw_t` (`mod_ger_49`): `n0` (`c1_ara_sw[2]`), `n1` (`c1_w_round[2]`), `n2` (`p_c1_steel[3]`), `n3` (`c1_dock_srv[1]`) -> ALL 4 CONNECTED!
    #    - `c1_se_t` (`mod_ger_49`): `n0` (`p_c1_wh[1]`), `n1` (`c1_e_round[2]`), `n2` (`c1_ara_se[1]`), `n3` (`p_c1_gas[0]`) -> ALL 4 CONNECTED!
    #    - `c1_ara_w, c1_ara_e, c1_ara_sw, c1_ara_se` (`mod_ger_42` x4): Wait check `c1_ara_e`: `n0` (`c1_ara_w[0]`), `n1` (`c1_ne_t[0]`? No `c1_ne_t[0]` is 2x2! Connect `c1_ara_e[1]` to a T-junction `mod_ger_67` on `c1_ara` or directly to `p_c1_cont`? Wait: `c1_mid_n` used `n1`, `c1_ne_t` used all 3 if `n0` goes to `c1_nw_t[0]`, so insert `mod_ger_75` on the Northern Blvd `c1_nw_t[0] -> c1_ne_t[0]` or connect `c1_ara_e[1]` to `c1_ara_se` and put `c1_ara` as a clean 2-arm + cross loop!).
    #    Let's verify EVERY junction in Cities 1..4 & Villages 1..2 with a strict port-completeness check right inside `topology_generator.py` (`assert len(used_ports) == len(nodes)` on EVERY traffic prefab)! That way it is **mathematically impossible** to leave ANY roundabout/junction port unconnected!


def _connect_single_edge(
    mb: MapTopologyBuilder,
    nA: Dict[str, Any],
    nB: Dict[str, Any],
    look_token: str,
    hierarchy: str,
    route_tag: str,
    is_bridge: bool = False,
    road_material: Optional[str] = None,
    country: str = "germany",
    extra_meta: Optional[Dict[str, Any]] = None,
) -> Dict[str, Any]:
    rl = mb.road_look_defs[look_token]
    dx, dz = nB["x"] - nA["x"], nB["z"] - nA["z"]
    dy = nB["y_elev"] - nA["y_elev"]
    dh = math.hypot(dx, dz)
    d3 = math.hypot(dh, dy)
    r_uid = mb.next_uid(0x73)
    nA["forward_item_uid"] = r_uid
    nB["backward_item_uid"] = r_uid
    mx, mz = 0.5 * (nA["x"] + nB["x"]), 0.5 * (nA["z"] + nB["z"])
    sx, sz = sector_coords(mx, mz)
    rec = {
        "uid": r_uid,
        "start_node_uid": nA["uid"],
        "end_node_uid": nB["uid"],
        "road_look": look_token,
        "road_material": road_material,
        "is_one_way": bool(rl["is_one_way"]),
        "is_ai_active": True,
        "lane_count_left": int(rl["lane_count_left"]),
        "lane_count_right": int(rl["lane_count_right"]),
        "half_width_m": round(mb.road_half_width(look_token), 3),
        "hierarchy": hierarchy,
        "route_tag": route_tag,
        "city_token": None,
        "country": country,
        "length_m": round(d3, 3),
        "horiz_length_m": round(dh, 3),
        "slope_grade": round(dy / max(dh, 1e-3), 5),
        "abs_grade": round(abs(dy) / max(dh, 1e-3), 5),
        "is_bridge_span": is_bridge,
        "suppress_roadbed_depression": is_bridge,
        "roadbed_target_depression_m": 0.0 if is_bridge else 0.25,
        "sector": sector_name(sx, sz),
    }
    if extra_meta:
        rec.update(extra_meta)
    mb.roads.append(rec)
    return rec


def _connect_node_chain(
    mb: MapTopologyBuilder,
    pA: Dict[str, Any],
    idxA: int,
    mid_nodes: List[Dict[str, Any]],
    pB: Dict[str, Any],
    idxB: int,
    looks: List[str],
    tags: List[str],
    hierarchies: List[str],
    road_mats: Optional[List[Optional[str]]] = None,
    extra_metas: Optional[List[Optional[Dict[str, Any]]]] = None,
    country: str = "germany",
) -> None:
    nA = mb.node_by_uid[pA["node_uids"][idxA]]
    nB = mb.node_by_uid[pB["node_uids"][idxB]]
    mA = mb._node_port_meta[nA["uid"]]
    mB = mb._node_port_meta[nB["uid"]]
    nA["rotation"] = round(mA["out_ang"], 6)
    nB["rotation"] = round(mB["in_ang"], 6)
    pA["active_port_indices"].append(idxA)
    pB["active_port_indices"].append(idxB)
    chain = [nA] + mid_nodes + [nB]
    for i in range(len(chain) - 1):
        rm = road_mats[i] if road_mats else None
        em = extra_metas[i] if extra_metas else None
        # Subdivide if span > 350m
        u, v = chain[i], chain[i + 1]
        d = math.hypot(v["x"] - u["x"], v["z"] - u["z"])
        if d <= 380.0:
            _connect_single_edge(mb, u, v, looks[i], hierarchies[i], tags[i], road_material=rm, country=country, extra_meta=em)
        else:
            steps = int(math.ceil(d / 350.0))
            pts, angs = mb._sample_hermite_span((u["x"], u["z"]), u["rotation"], (v["x"], v["z"]), v["rotation"], 350.0)
            prev = u
            for k in range(1, len(pts) - 1):
                t = k / (len(pts) - 1)
                yy = u["y_elev"] + (v["y_elev"] - u["y_elev"]) * t
                nn = mb.add_node(pts[k][0], yy, pts[k][1], angs[k], country=country)
                _connect_single_edge(mb, prev, nn, looks[i], hierarchies[i], tags[i], road_material=rm, country=country, extra_meta=em)
                prev = nn
            _connect_single_edge(mb, prev, v, looks[i], hierarchies[i], tags[i], road_material=rm, country=country, extra_meta=em)


def _connect_prefab_to_node(
    mb: MapTopologyBuilder,
    pA: Dict[str, Any],
    idxA: int,
    nB: Dict[str, Any],
    look_token: str,
    hierarchy: str,
    route_tag: str,
    waypoints_xz: Optional[List[Tuple[float, float]]] = None,
    fixed_y_fn: Optional[Callable[[float, float, float], float]] = None,
    road_material: Optional[str] = None,
    max_grade: float = 0.085,
    country: str = "germany",
) -> None:
    nA = mb.node_by_uid[pA["node_uids"][idxA]]
    mA = mb._node_port_meta[nA["uid"]]
    nA["rotation"] = round(mA["out_ang"], 6)
    pA["active_port_indices"].append(idxA)
    pts_xz, angs = mb._sample_bezier_or_waypoints((nA["x"], nA["z"]), mA["out_ang"], (nB["x"], nB["z"]), nB["rotation"], waypoints_xz, 320.0)
    ys, is_br = mb._elevation_profile(pts_xz, nA["y_elev"], nB["y_elev"], "terrain", max_grade, fixed_y_fn=fixed_y_fn)
    prev = nA
    for i in range(1, len(pts_xz) - 1):
        nn = mb.add_node(pts_xz[i][0], ys[i], pts_xz[i][1], angs[i], country=country)
        _connect_single_edge(mb, prev, nn, look_token, hierarchy, route_tag, is_bridge=(is_br[i - 1] or is_br[i]), road_material=road_material, country=country)
        prev = nn
    _connect_single_edge(mb, prev, nB, look_token, hierarchy, route_tag, is_bridge=is_br[-1], road_material=road_material, country=country)


def _connect_node_to_prefab(
    mb: MapTopologyBuilder,
    nA: Dict[str, Any],
    pB: Dict[str, Any],
    idxB: int,
    look_token: str,
    hierarchy: str,
    route_tag: str,
    waypoints_xz: Optional[List[Tuple[float, float]]] = None,
    fixed_y_fn: Optional[Callable[[float, float, float], float]] = None,
    road_material: Optional[str] = None,
    max_grade: float = 0.085,
    country: str = "germany",
) -> None:
    nB = mb.node_by_uid[pB["node_uids"][idxB]]
    mB = mb._node_port_meta[nB["uid"]]
    nB["rotation"] = round(mB["in_ang"], 6)
    pB["active_port_indices"].append(idxB)
    pts_xz, angs = mb._sample_bezier_or_waypoints((nA["x"], nA["z"]), nA["rotation"], (nB["x"], nB["z"]), mB["in_ang"], waypoints_xz, 320.0)
    ys, is_br = mb._elevation_profile(pts_xz, nA["y_elev"], nB["y_elev"], "terrain", max_grade, fixed_y_fn=fixed_y_fn)
    prev = nA
    for i in range(1, len(pts_xz) - 1):
        nn = mb.add_node(pts_xz[i][0], ys[i], pts_xz[i][1], angs[i], country=country)
        _connect_single_edge(mb, prev, nn, look_token, hierarchy, route_tag, is_bridge=(is_br[i - 1] or is_br[i]), road_material=road_material, country=country)
        prev = nn
    _connect_single_edge(mb, prev, nB, look_token, hierarchy, route_tag, is_bridge=is_br[-1], road_material=road_material, country=country)


def _overpass_profile(x: float, z: float, base_y: float, crossings: List[Tuple[Tuple[float, float], float]]) -> float:
    """Smoothly elevates road over highway crossings (+8.0m vertical hump over +/- 260m approach)."""
    y = base_y
    for (cx, cz), target_over_y in crossings:
        d = math.hypot(x - cx, z - cz)
        if d < 280.0:
            w = 1.0 - smoothstep(d / 280.0)
            y = max(y, base_y * (1.0 - w) + target_over_y * w)
    return y


def _finish_manual_slip_loop(
    mb: MapTopologyBuilder,
    p20_a: Dict[str, Any],
    p20_b: Dict[str, Any],
    cx: float,
    cz: float,
    phi: float,
    y_base: float,
    facility_builder: Callable[[Dict[str, Any], int, Dict[str, Any], int, float, float, float], None],
    tag: str,
    country: str = "germany",
) -> None:
    ux, uz = math.cos(phi), math.sin(phi)
    rx, rz = -uz, ux
    span_len = 1200.0
    half = span_len * 0.5
    mb.connect_prefabs(p20_b, 2, p20_a, 1, "ger13", "level1_motorway_oneway", f"{tag}_opp", max_grade=0.039, country=country)
    p27 = mb.place_prefab("mod_ger_27", 0, 0, 0, wrap_angle(phi + math.pi * 0.5), role=f"{tag}_widen", anchor_node_idx=0, anchor_xyz=(cx + ux * (-half + 100.0) + rx * 6.5, y_base, cz + uz * (-half + 100.0) + rz * 6.5), country=country)
    p17 = mb.place_prefab("mod_ger_17", 0, 0, 0, wrap_angle(phi + math.pi * 0.5), role=f"{tag}_exit_fork", anchor_node_idx=0, anchor_xyz=(cx + ux * (-half + 300.0) + rx * 11.0, y_base, cz + uz * (-half + 300.0) + rz * 11.0), country=country)
    p18 = mb.place_prefab("mod_ger_18", 0, 0, 0, wrap_angle(phi - math.pi * 0.5), role=f"{tag}_entry_merge", anchor_node_idx=0, anchor_xyz=(cx + ux * (half - 340.0) + rx * 6.5, y_base, cz + uz * (half - 340.0) + rz * 6.5), country=country)
    p28 = mb.place_prefab("mod_ger_28", 0, 0, 0, wrap_angle(phi - math.pi * 0.5), role=f"{tag}_taper", anchor_node_idx=1, anchor_xyz=(cx + ux * (half - 100.0) + rx * 6.5, y_base, cz + uz * (half - 100.0) + rz * 6.5), country=country)
    mb.connect_prefabs(p20_a, 2, p27, 0, "ger13", "level1_motorway_oneway", f"{tag}_c1", max_grade=0.039, country=country)
    mb.connect_prefabs(p27, 1, p17, 0, "ger17", "level1_motorway_decel", f"{tag}_decel", max_grade=0.039, country=country)
    mb.connect_prefabs(p17, 1, p18, 0, "ger13", "level1_motorway_oneway", f"{tag}_mid", max_grade=0.039, country=country)
    mb.connect_prefabs(p18, 1, p28, 0, "ger17", "level1_motorway_accel", f"{tag}_accel", max_grade=0.039, country=country)
    mb.connect_prefabs(p28, 1, p20_b, 1, "ger13", "level1_motorway_oneway", f"{tag}_c2", max_grade=0.039, country=country)
    facility_builder(p17, 2, p18, 2, cx, cz, y_base)
