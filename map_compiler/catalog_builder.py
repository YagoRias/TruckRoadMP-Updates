#!/usr/bin/env python3
"""
TruckRoadMP Official SCS Asset & Zero-DLC Catalog Builder.

Cross-verifies ETS 2 read-only JSON exports (ETS2MAP 1.59.1.3) directly against
installed local base-game HashFS v2 archives (def.scs, base.scs, base_share.scs,
base_map.scs, base_vehicle.scs) with ZERO DLC archives mounted.

Outputs:
  - d:\\TruckRoadMP\\map_compiler\\data\\scs_verified_catalog.json
"""

from __future__ import annotations

import json
import os
import re
import struct
import sys
import time
from collections import Counter, defaultdict
from pathlib import Path, PurePosixPath
from typing import Any, Dict, List, Optional, Set, Tuple

sys.path.insert(0, str(Path(__file__).resolve().parent))
from hashfs_v2 import HashFSv2Archive  # noqa: E402

ETS2_DIR = Path(r"D:\Steam\steamapps\common\Euro Truck Simulator 2")
ETS2MAP_DIR = Path(r"C:\Users\demir\Desktop\lazım olursa\ETS2MAP\ETS2MAP")
OUT_JSON = Path(r"d:\TruckRoadMP\map_compiler\data\scs_verified_catalog.json")

BASE_ARCHIVES = ("def.scs", "base.scs", "base_share.scs", "base_map.scs", "base_vehicle.scs")

# Allowed def/world/*.sii suffix whitelist (strictly base game & base-map reskins;
# explicitly excludes *.dlc_*.sii, *.mod_greece.sii, *.mod_iceland.sii, *.iceland.sii,
# *.mod_polar_circle.sii, *.mod_balkan_w.sii, *.forest_harvesting.sii, *.base_vehicle.sii,
# *.mod_academy.sii, *.mod_scania_demo_center.sii, *.mod_volvo_center.sii, *.mod_feldbinder.sii, etc.)
ALLOWED_SII_SUFFIXES = {
    ".sii",
    ".base_share.sii",
    ".core_scs.sii",
    ".stable.sii",
    ".sports.sii",
    ".walls.sii",
    ".farmprops.sii",
    ".custom.sii",
    ".template.sii",
    ".template.mod_universal_roads.sii",
    ".mod_universal_roads.sii",
    ".mod_germany4_reskin.sii",
    ".mod_germany5_reskin.sii",
    ".mod_switzerland_reskin.sii",
    ".mod_benelux_reskin.sii",
}

SPAWN_TYPE_NAMES = {
    1: "company_unload_or_dock",
    2: "company_trailer_spawn",
    3: "gas_pump",
    4: "service_repair",
    5: "truck_stop_generic",
    6: "weigh_station",
    7: "truck_dealer",
    8: "hotel_rest",
    9: "company_parking_or_cargo",
    10: "rest_parking",
    11: "buy_marker_generic",
    12: "camera_or_viewpoint",
    13: "company_entrance_trigger",
    14: "garage_buy_point",
    15: "garage_truck_spawn",
    16: "recruitment_agency",
    17: "ferry_port",
    18: "bus_station",
    19: "company_load_easy",
    20: "company_load_hard",
    21: "company_special",
    22: "custom_trigger",
    23: "checkpoint",
    24: "garage_or_dealer_exit_spawn",
    25: "company_unload_special",
}


class BaseArchiveVerifier:
    """Mounts only base-game .scs archives and verifies transitive asset chains."""

    def __init__(self, ets2_dir: Path) -> None:
        self.archives: Dict[str, HashFSv2Archive] = {}
        for name in BASE_ARCHIVES:
            p = ets2_dir / name
            if not p.exists():
                raise FileNotFoundError(f"Required base archive not found: {p}")
            self.archives[name] = HashFSv2Archive(str(p))

        self._exists_cache: Dict[str, Optional[str]] = {}
        self._mat_cache: Dict[str, Tuple[bool, str, List[str]]] = {}
        self._pmd_cache: Dict[str, Tuple[bool, str, Optional[str], List[str]]] = {}
        self._pmg_bbox_cache: Dict[str, Optional[Dict[str, List[float]]]] = {}

    def close(self) -> None:
        for arc in self.archives.values():
            arc.close()

    @staticmethod
    def norm(path: str) -> str:
        return path.strip().lstrip("/").replace("\\", "/")

    def find_archive(self, path: str) -> Optional[str]:
        p = self.norm(path)
        if not p:
            return None
        cached = self._exists_cache.get(p)
        if p in self._exists_cache:
            return cached
        for name in BASE_ARCHIVES:
            if self.archives[name].has_path(p):
                self._exists_cache[p] = name
                return name
        self._exists_cache[p] = None
        return None

    def read_bytes(self, path: str) -> Tuple[Optional[str], Optional[bytes]]:
        p = self.norm(path)
        arc_name = self.find_archive(p)
        if not arc_name:
            return None, None
        return arc_name, self.archives[arc_name].read_file(p)

    def read_text(self, path: str) -> Tuple[Optional[str], Optional[str]]:
        arc_name, raw = self.read_bytes(path)
        if raw is None:
            return None, None
        return arc_name, raw.decode("utf-8", errors="replace")

    def list_dir(self, archive: str, path: str) -> List[str]:
        return self.archives[archive].list_dir(path)

    def verify_pmd_chain(self, pmd_path: str) -> Tuple[bool, str, Optional[str], List[str]]:
        """Verify .pmd -> .pmg + all embedded .mat -> all referenced .tobj exist in base archives."""
        p = self.norm(pmd_path)
        if p in self._pmd_cache:
            return self._pmd_cache[p]

        arc_name, pmd_bytes = self.read_bytes(p)
        if pmd_bytes is None:
            res = (False, f"missing_pmd:{p}", None, [])
            self._pmd_cache[p] = res
            return res

        pmg_path = p.rsplit(".", 1)[0] + ".pmg"
        pmg_arc = self.find_archive(pmg_path)
        if not pmg_arc:
            res = (False, f"missing_pmg:{pmg_path}", arc_name, [])
            self._pmd_cache[p] = res
            return res

        used_archives = {arc_name, pmg_arc}
        mats = sorted(set(m.decode("ascii", errors="ignore") for m in re.findall(rb"/[A-Za-z0-9_./-]+\.mat", pmd_bytes)))
        for mat in mats:
            if mat not in self._mat_cache:
                m_norm = self.norm(mat)
                m_dir = PurePosixPath(m_norm).parent
                m_arc, m_txt = self.read_text(m_norm)
                if m_txt is None:
                    self._mat_cache[mat] = (False, f"missing_mat:{mat}", [])
                else:
                    tobjs = re.findall(r'"([^"]+\.tobj)"', m_txt)
                    t_arcs = []
                    missing_t = None
                    for t in tobjs:
                        t_resolved = t if t.startswith("/") else str(m_dir / t)
                        ta = self.find_archive(t_resolved)
                        if not ta and not t.startswith("/"):
                            ta = self.find_archive(t)
                        if not ta:
                            missing_t = t_resolved
                            break
                        t_arcs.append(ta)
                    if missing_t:
                        self._mat_cache[mat] = (False, f"missing_tobj:{missing_t}", [m_arc])
                    else:
                        self._mat_cache[mat] = (True, "ok", sorted(set([m_arc] + t_arcs)))
            ok, msg, m_arcs = self._mat_cache[mat]
            if not ok:
                res = (False, msg, arc_name, sorted(used_archives))
                self._pmd_cache[p] = res
                return res
            used_archives.update(m_arcs)

        res = (True, "ok", arc_name, sorted(used_archives))
        self._pmd_cache[p] = res
        return res

    def get_pmg_bbox(self, pmd_or_pmg_path: str) -> Optional[Dict[str, List[float]]]:
        """Extract PMG v0x15 bounding box (min/max XYZ at float offsets [12:18])."""
        p = self.norm(pmd_or_pmg_path)
        if p.endswith(".pmd"):
            p = p[:-4] + ".pmg"
        if p in self._pmg_bbox_cache:
            return self._pmg_bbox_cache[p]
        _, raw = self.read_bytes(p)
        if not raw or len(raw) < 72:
            self._pmg_bbox_cache[p] = None
            return None
        ver = raw[0]
        if ver in (0x14, 0x15):
            # PMG v0x14/0x15 header stores bounding center/radius then bb_min (xyz) & bb_max (xyz) at byte offset 48..72
            vals = struct.unpack_from("<6f", raw, 48)
            if all(-10000.0 < v < 10000.0 for v in vals) and vals[3] >= vals[0] - 1e-4:
                res = {
                    "min": [round(vals[0], 4), round(vals[1], 4), round(vals[2], 4)],
                    "max": [round(vals[3], 4), round(vals[4], 4), round(vals[5], 4)],
                }
                self._pmg_bbox_cache[p] = res
                return res
        self._pmg_bbox_cache[p] = None
        return None


def is_allowed_sii(prefix: str, filename: str) -> bool:
    p = prefix.rstrip(".")
    if not filename.startswith(p + ".") or not filename.endswith(".sii"):
        return False
    suffix = filename[len(p) :]
    return suffix in ALLOWED_SII_SUFFIXES


def parse_sii_units(text: str, unit_class: str) -> List[Tuple[str, str, str]]:
    """
    Parse `unit_class : full_unit_name { ... }` blocks (non-nested braces inside SiiNunit).
    Returns list of (token, full_unit_name, body).
    """
    pattern = re.compile(rf"^\s*{re.escape(unit_class)}\s*:\s*([^\s{{]+)\s*\{{([^}}]*)\}}", re.M | re.S)
    results = []
    for m in pattern.finditer(text):
        full_name = m.group(1)
        token = full_name.split(".", 1)[1] if "." in full_name else full_name
        results.append((token, full_name, m.group(2)))
    return results


def parse_float(body: str, key: str) -> Optional[float]:
    m = re.search(rf"^\s*{re.escape(key)}\s*:\s*([-+]?\d+(?:\.\d+)?)", body, re.M)
    return float(m.group(1)) if m else None


def parse_str(body: str, key: str) -> Optional[str]:
    m = re.search(rf'^\s*{re.escape(key)}\s*:\s*"([^"]*)"', body, re.M)
    return m.group(1) if m else None


def parse_bool(body: str, key: str) -> bool:
    m = re.search(rf"^\s*{re.escape(key)}\s*:\s*(true|false)", body, re.M | re.I)
    return bool(m and m.group(1).lower() == "true")


def parse_list(body: str, key: str) -> List[str]:
    return [m.group(1).strip().strip('"') for m in re.finditer(rf"^\s*{re.escape(key)}\[\]\s*:\s*([^\n#]+)", body, re.M)]


def parse_tuple_list(body: str, key: str) -> List[List[float]]:
    out = []
    for m in re.finditer(rf"^\s*{re.escape(key)}\[\]\s*:\s*\(([^)]+)\)", body, re.M):
        parts = [float(x.strip()) for x in m.group(1).split(",")]
        out.append(parts)
    return out


def is_uk_prefab(token: str, path: str) -> bool:
    s = (token + " " + path).lower()
    return bool(re.search(r"([_\-/]uk(?:$|[_\-./]))|(\d+uk$)", s))


def is_ai_vehicle_lane(lane: str) -> bool:
    if lane.startswith("traffic_lane.no_vehicles"):
        return False
    if lane.startswith("traffic_lane.rail."):
        return False
    return True


def classify_road_look(
    token: str,
    name: str,
    lanes_left: List[str],
    lanes_right: List[str],
    road_offset: Optional[float],
    ets2map_offset: Optional[float],
    is_invisible: bool,
) -> str:
    all_lanes = lanes_left + lanes_right
    ai_lanes = [l for l in all_lanes if is_ai_vehicle_lane(l)]
    if not ai_lanes:
        return "non_ai_or_rail"
    if is_invisible or any("slow_road" in l for l in ai_lanes):
        return "invisible_ai_bypass"

    ai_l = [l for l in lanes_left if is_ai_vehicle_lane(l)]
    ai_r = [l for l in lanes_right if is_ai_vehicle_lane(l)]
    n_l, n_r = len(ai_l), len(ai_r)
    s = (token + " " + name).lower()

    has_motorway = any("motorway" in l for l in ai_lanes)
    has_dust = any(".dust" in l for l in ai_lanes)

    # Dirt / ground mountain roads with AI active lanes
    if has_dust or "dirt" in s or "ground road" in s:
        return "level4_unpaved_dirt_ai_active"

    # One-way motorway / slip roads / exit ramps
    if (n_l == 0 or n_r == 0) and (has_motorway or "exit" in s or "hw" in s or "gas" in s):
        if has_motorway or "hw" in s or "exit" in s:
            return "level1_motorway_oneway_or_ramp"
        return "level4_narrow_urban_1lane"

    if n_l == 0 or n_r == 0:
        if max(n_l, n_r) >= 2:
            return "level3_city_boulevard_2x2_plus"
        return "level4_narrow_urban_1lane"

    # Divided motorway >= 2x2
    eff_off = road_offset if road_offset is not None else (ets2map_offset or 0.0)
    if has_motorway and n_l >= 2 and n_r >= 2 and eff_off > 0:
        return "level1_motorway_divided"

    # Asymmetric passing (1+2 / 2+1)
    if n_l != n_r:
        return "level2_asymmetric_passing"

    # City boulevards >= 2x2
    if n_l >= 2 and n_r >= 2:
        return "level3_city_boulevard_2x2_plus"

    # Narrow 1x1
    if any("narrow" in l for l in ai_lanes) or "narrow" in s:
        return "level4_narrow_urban_1lane"

    # 1x1 motorway/1m offset regional or standard 1x1 asphalt
    return "level2_regional_1x1_asphalt"


def classify_prefab(p: Dict[str, Any]) -> List[str]:
    path = p["path"].lower()
    sp_types = {s["type"] for s in p.get("spawnPoints", [])}
    sem_profiles = {s.get("profile", "").lower() for s in p.get("semaphores", [])}
    node_count = len(p.get("nodes", []))
    cats: List[str] = []

    if "/gas" in path or "gasstation" in path or "gas_station" in path or "gas_big" in path or "gas_corner" in path or 3 in sp_types:
        gas_pump_count = sum(1 for s in p.get("spawnPoints", []) if s["type"] == 3)
        if "big" in path or "plaza" in path or "motorway" in path or gas_pump_count >= 4:
            cats.append("gas_station_large_plaza")
        elif ("small" in path or "1_2" in path or gas_pump_count == 1) and "fork" not in path:
            cats.append("gas_station_small")
        elif "fork" not in path:
            cats.append("gas_station_medium")

    if "/service" in path or 4 in sp_types:
        cats.append("repair_service")
    if "/garage" in path or 14 in sp_types or 15 in sp_types:
        cats.append("garage")
    if "/truck_dealer" in path or "/dealer" in path or 7 in sp_types:
        cats.append("truck_dealer")
    if "weight_station" in path or "weigh_station" in path or "weigh" in path or 6 in sp_types:
        cats.append("weigh_station")
    if "tollgate" in path or "border" in path:
        cats.append("tollgate_border")
    if 10 in sp_types or "/parking" in path or "/rest" in path:
        cats.append("rest_parking_area")
    if 18 in sp_types or "/bus_station" in path:
        cats.append("bus_station")

    if "roundabout" in path or "/round_" in path or "_round" in path:
        cats.append("roundabout")
    if "/bridge/" in path or "/ecoduct/" in path or "bridge_" in path or "_bridge" in path or "/tunnel" in path:
        cats.append("bridge_tunnel_ecoduct")
    if "/roadwork/" in path or "/construction/" in path or "/construction_dock/" in path:
        if not ({1, 2, 9, 13, 19, 20, 25} & sp_types):
            cats.append("roadwork_construction")

    # Depots
    is_depot = ("/depot/" in path or "/ika/" in path or "/supermarket/" in path or "/warehouse" in path
                or "/logistic" in path or "/quarry" in path or "/deposit" in path or "/sawmill" in path
                or "/wood_logging" in path or "/car_factory" in path or "/oil_storage" in path
                or "/rafinery" in path or "/furniture_factory" in path or "/concrete_factory" in path
                or "/food_processing" in path or "/railway_terminal" in path or "/container_plaza" in path
                or "/building_mat_store" in path or "/tires_factory" in path or "/motorbikes_factory" in path
                or ({1, 2, 13, 19, 20, 25} & sp_types and 7 not in sp_types))
    if is_depot:
        if any(w in path for w in ["port", "container", "marina", "shipyard", "ferry"]):
            cats.append("company_depot_port_container")
        elif any(w in path for w in ["logistic", "warehouse", "custom", "load_unload", "railway_terminal", "airport_cargo", "expo"]):
            cats.append("company_depot_customs_logistics_warehouse")
        elif any(w in path for w in ["sawmill", "wood", "timber", "logging"]):
            cats.append("company_depot_sawmill_timber_logging")
        elif any(w in path for w in ["quarry", "deposit", "mine", "cement", "concrete"]):
            cats.append("company_depot_quarry_mine")
        elif any(w in path for w in ["factory", "plant", "steel", "construction", "scrapyard", "car_", "wind_", "heavy_machinery"]):
            cats.append("company_depot_factory_industrial")
        else:
            cats.append("company_depot_farm_food_chemical_other")

    # Road junctions & highway forks/interchanges (exclude depots/gas/service)
    if "/fork" in path and ("hw" in path or "highway" in path or "split" in path or "merge" in path or "exit" in path):
        cats.append("highway_fork_split_merge")
    if ("/cross/hw" in path or "/fork/hw2-2_x_hw2-2_full" in path or "hw2-2" in path or "hw3-2" in path) and node_count >= 3:
        cats.append("highway_interchange_3_4_way")

    if ("/cross" in path or "/fork" in path or "round" in path) and not any(
        k in c for c in cats for k in ("depot", "gas", "tollgate", "weigh")
    ):
        has_traffic_light = any(
            prof and "gas" not in prof and "rail" not in prof and "barrier" not in prof
            for prof in sem_profiles
        )
        if "roundabout" not in cats and ("cross" in path or "fork" in path):
            if has_traffic_light and node_count >= 3:
                cats.append("signalized_intersection_3_4_way")
            elif not has_traffic_light and "highway_fork_split_merge" not in cats and "highway_interchange_3_4_way" not in cats and node_count >= 3:
                cats.append("unsignalized_t_y_cross_junction")

    if not cats:
        cats.append("other_misc")
    return cats


def classify_prop_or_model(token: str, path: str, name: str, cat: str, unit_kind: str) -> List[str]:
    s = f"{token} {path} {name} {cat}".lower()
    tags: List[str] = []
    if any(w in s for w in ["bridge", "viaduct", "ecoduct", "overpass", "footbridge"]):
        tags.append("bridges_and_viaducts")
    if "speed_bump" in s or "speedbump" in s or "speed bump" in s or "parking_bumper" in s:
        tags.append("speed_bumps")
    if any(w in s for w in ["roadwork", "road_work", "excavator", "cone", "pylon", "roadblock", "work_"]):
        tags.append("roadworks_cones_barriers_excavators_flashers")
    if unit_kind == "railing" or any(w in s for w in ["barrier", "jersey", "railing", "crash_barrier", "guardrail", "bollard"]):
        tags.append("guardrails_and_barriers")
    if any(w in s for w in ["crane", "container"]):
        tags.append("port_cranes_and_containers")
    if any(w in s for w in ["/rock", "boulder", "cliff", "quarry", "hillside_rock", "stone_"]):
        tags.append("rocks_boulders_cliffs_quarry")
    if any(w in s for w in ["/lamp", "streetlight", "street_light", "fill_light"]):
        tags.append("street_lamps_and_lights")
    if "tunnel" in s or "portal" in s:
        tags.append("tunnels_and_portals")
    if any(w in s for w in ["/building", "warehouse", "factory", "apartment", "house", "office", "hall"]):
        tags.append("urban_and_industrial_buildings")
    if not tags:
        tags.append("other_prop")
    return tags


def classify_sign(token: str, path: str, name: str, cat: str) -> List[str]:
    s = f"{token} {path} {name} {cat}".lower()
    tags: List[str] = []
    if "speedlimit" in s or "speed_limit" in s or "speed_bump" in s and "sign" in s:
        if "speed_bump" not in s:
            tags.append("speed_limits")
    if any(w in s for w in ["steep", "ascend", "descend", "slope", "hill_road", "incline", "downhill", "uphill"]):
        tags.append("steep_slope_and_hill")
    if any(w in s for w in ["emergency_stop", "runaway", "escape", "arrest"]):
        tags.append("runaway_emergency_and_escape")
    if any(w in s for w in ["chevron", "sharp_turn", "curve", "turn_left", "turn_right", "hairpin", "dangerous_turn"]):
        tags.append("chevrons_and_curves")
    if any(w in s for w in ["roadwork", "road_work", "cone", "barrel", "road_block"]):
        tags.append("roadworks_and_cones")
    if any(w in s for w in ["gantry", "portal"]):
        tags.append("highway_gantries_and_portals")
    if "citylimit" in s or "city_limit" in s or "city_enter" in s or "city_exit" in s:
        tags.append("city_limits")
    if "/lamp" in s or "lamp" in s:
        tags.append("street_lamps")
    if any(w in s for w in ["navigation", "direction", "exit_", "autostrada", "autobahn", "motorway"]):
        tags.append("directional_and_navigation")
    if any(w in s for w in ["give_way", "stop", "priority", "yield", "narrow", "bump", "slippery", "falling_rocks", "warning", "crossroad", "barrier", "no_overtaking", "no_entry", "weight", "height"]):
        tags.append("warning_and_priority")
    if not tags:
        tags.append("other_sign")
    return tags


def classify_company_industry(name: str, token: str, prefab_paths: List[str]) -> str:
    s = (name + " " + token + " " + " ".join(prefab_paths)).lower()
    if any(w in s for w in ["port", "cont_port", "marina", "shipyard", "euroflow", "polaris", "dfh", "container"]):
        return "port_and_maritime"
    if any(w in s for w in ["quarry", "steinbr", "cement", "concrete", "stronghold", "deposit"]):
        return "quarry_mining_concrete"
    if any(w in s for w in ["tree_et", "sawmill", "wood", "timber", "logging"]):
        return "forestry_sawmill_timber"
    if any(w in s for w in ["logistic", "lkwlog", "posped", "tradeaux", "transinet", "stokes", "rt_log", "warehouse", "lisette", "cargotras", "han_expo", "airport_cargo", "fle", "aci"]):
        return "logistics_customs_warehouse"
    if any(w in s for w in ["euroacres", "farm", "food", "suikersmij", "granoro", "charmey", "shuttle", "tesore"]):
        return "agriculture_and_food"
    if any(w in s for w in ["sellplan", "kaarfor", "ika", "supermarket", "domdepo", "cesare", "bhv"]):
        return "retail_and_supermarket"
    if any(w in s for w in ["oil", "chem", "cnp", "wgcc", "nbfc", "rafinery"]):
        return "oil_and_chemicals"
    if any(w in s for w in ["dlr", "truck_dealer"]):
        return "truck_dealer"
    if any(w in s for w in ["sanbuild", "batisse", "construction"]):
        return "construction"
    return "manufacturing_and_industrial"


def main() -> None:
    t0 = time.time()
    print("Mounting base-game .scs archives (Zero-DLC)...")
    verifier = BaseArchiveVerifier(ETS2_DIR)

    try:
        def load_map_json(fname: str) -> Any:
            with open(ETS2MAP_DIR / fname, "r", encoding="utf-8") as f:
                return json.load(f)

        ets2map_version = (ETS2_DIR / "version.scs").name  # archive exists; version text read from ETS2MAP
        ver_txt = (ETS2MAP_DIR / "europe-version.txt").read_text(encoding="utf-8").strip()

        print("Loading ETS2MAP JSON datasets...")
        countries_raw = load_map_json("europe-countries.json")
        cities_raw = load_map_json("europe-cities.json")
        comp_defs_raw = load_map_json("europe-companyDefs.json")
        companies_raw = load_map_json("europe-companies.json")
        road_looks_raw = load_map_json("europe-roadLooks.json")
        roads_raw = load_map_json("europe-roads.json")
        prefab_descs_raw = load_map_json("europe-prefabDescriptions.json")
        prefabs_raw = load_map_json("europe-prefabs.json")
        model_descs_raw = load_map_json("europe-modelDescriptions.json")
        models_raw = load_map_json("europe-models.json")
        sign_descs_raw = load_map_json("europe-signDescriptions.json")
        signs_raw = load_map_json("europe-signs.json")

        world_files = sorted(verifier.list_dir("def.scs", "def/world"))

        # ------------------------------------------------------------------
        # 1. CITIES & COUNTRIES (dlcGuard == 0 + verified in def.scs)
        # ------------------------------------------------------------------
        print("Verifying cities & countries...")
        def_city_map: Dict[str, Dict[str, Any]] = {}
        for fn in sorted(verifier.list_dir("def.scs", "def/city")):
            if not fn.endswith(".sui"):
                continue
            _, txt = verifier.read_text(f"def/city/{fn}")
            if not txt:
                continue
            for tok, _, body in parse_sii_units(txt, "city_data"):
                def_city_map[tok] = {
                    "sui_file": f"def/city/{fn}",
                    "city_name": parse_str(body, "city_name"),
                    "country": re.search(r"^\s*country\s*:\s*(\S+)", body, re.M).group(1)
                    if re.search(r"^\s*country\s*:\s*(\S+)", body, re.M)
                    else None,
                    "population": parse_float(body, "population"),
                }

        cities_verified: List[Dict[str, Any]] = []
        base_city_tokens: Set[str] = set()
        base_country_tokens: Set[str] = set()
        for c in cities_raw:
            if c.get("dlcGuard", 0) != 0:
                continue
            tok = c["token"]
            if tok not in def_city_map:
                continue
            base_city_tokens.add(tok)
            base_country_tokens.add(c["countryToken"])
            entry = dict(c)
            entry["def_sui"] = def_city_map[tok]["sui_file"]
            entry["verified_in_def"] = True
            cities_verified.append(entry)

        def_country_files = {
            os.path.splitext(fn)[0]: f"def/country/{fn}"
            for fn in verifier.list_dir("def.scs", "def/country")
            if fn.endswith(".sui")
        }
        countries_verified: List[Dict[str, Any]] = []
        for co in countries_raw:
            tok = co["token"]
            if tok not in base_country_tokens:
                continue
            if tok not in def_country_files:
                continue
            entry = dict(co)
            entry["def_sui"] = def_country_files[tok]
            entry["verified_in_def"] = True
            countries_verified.append(entry)

        # ------------------------------------------------------------------
        # 2. TRAFFIC LANES & ROAD LOOKS
        # ------------------------------------------------------------------
        print("Parsing & verifying road_looks + road/terrain materials...")
        _, tl_txt = verifier.read_text("def/world/traffic_lane.sii")
        traffic_lanes: Dict[str, Dict[str, Any]] = {}
        if tl_txt:
            for tok, full_name, body in parse_sii_units(tl_txt, "traffic_lane_data"):
                sc_m = re.search(r"^\s*speed_class\s*:\s*(\S+)", body, re.M)
                rk_m = re.search(r"^\s*rank\s*:\s*(\d+)", body, re.M)
                rules = parse_list(body, "traffic_rules")
                traffic_lanes[full_name] = {
                    "speed_class": sc_m.group(1) if sc_m else None,
                    "rank": int(rk_m.group(1)) if rk_m else None,
                    "traffic_rules": rules,
                    "is_ai_active": is_ai_vehicle_lane(full_name),
                }

        rl_sii_parsed: Dict[str, Dict[str, Any]] = {}
        for fn in world_files:
            if not is_allowed_sii("road_look", fn):
                continue
            _, txt = verifier.read_text(f"def/world/{fn}")
            if not txt:
                continue
            for tok, _, body in parse_sii_units(txt, "road_look"):
                rl_sii_parsed[tok] = {
                    "source_sii": f"def/world/{fn}",
                    "sii_name": parse_str(body, "name"),
                    "road_size_left": parse_float(body, "road_size_left"),
                    "road_size_right": parse_float(body, "road_size_right"),
                    "road_offset": parse_float(body, "road_offset"),
                    "shoulder_size_left": parse_float(body, "shoulder_size_left"),
                    "shoulder_size_right": parse_float(body, "shoulder_size_right"),
                    "shoulder_space_left": parse_float(body, "shoulder_space_left"),
                    "shoulder_space_right": parse_float(body, "shoulder_space_right"),
                    "template_right": parse_str(body, "template_right"),
                    "template_left": parse_str(body, "template_left"),
                    "lanes_left": parse_list(body, "lanes_left"),
                    "lanes_right": parse_list(body, "lanes_right"),
                    "lane_offsets_left": parse_tuple_list(body, "lane_offsets_left"),
                    "lane_offsets_right": parse_tuple_list(body, "lane_offsets_right"),
                    "compatible_edges_left": parse_list(body, "compatible_edges_left"),
                    "compatible_edges_right": parse_list(body, "compatible_edges_right"),
                    "invisible": parse_bool(body, "invisible"),
                }

        rl_c0_counts = Counter(r["roadLookToken"] for r in roads_raw if r.get("dlcGuard", 0) == 0)
        rl_dlc_counts = Counter(r["roadLookToken"] for r in roads_raw if r.get("dlcGuard", 0) != 0)
        rl_map = {r["token"]: r for r in road_looks_raw}

        road_looks_items: Dict[str, Dict[str, Any]] = {}
        road_looks_by_cat: Dict[str, List[str]] = defaultdict(list)
        rl_verify_fails: List[Tuple[str, str]] = []

        for tok, c0_cnt in rl_c0_counts.most_common():
            if tok not in rl_sii_parsed or tok not in rl_map:
                rl_verify_fails.append((tok, "missing_from_sii_or_map"))
                continue
            sii = rl_sii_parsed[tok]
            em = rl_map[tok]

            # Verify template PMDs + PMGs + MATs + TOBJs exist in base archives
            t_bounds = {}
            chain_ok = True
            fail_reason = "ok"
            used_arcs: Set[str] = {"def.scs"}
            for side_key in ("template_right", "template_left"):
                tpath = sii[side_key]
                if tpath:
                    ok, msg, _, arcs_used = verifier.verify_pmd_chain(tpath)
                    if not ok:
                        chain_ok = False
                        fail_reason = msg
                        break
                    used_arcs.update(arcs_used)
                    t_bounds[side_key] = verifier.get_pmg_bbox(tpath)
            if not chain_ok:
                rl_verify_fails.append((tok, fail_reason))
                continue

            lanes_l = sii["lanes_left"] or em.get("lanesLeft", [])
            lanes_r = sii["lanes_right"] or em.get("lanesRight", [])
            ai_l = [l for l in lanes_l if is_ai_vehicle_lane(l)]
            ai_r = [l for l in lanes_r if is_ai_vehicle_lane(l)]

            # Record explicit road_size_left/right; derive template physical width from PMG bbox when template-based
            derived_w_r = None
            derived_w_l = None
            if sii["road_size_right"] is None and t_bounds.get("template_right"):
                bb = t_bounds["template_right"]
                derived_w_r = round(abs(bb["max"][0] - bb["min"][0]), 3)
            if sii["road_size_left"] is None:
                tb_l = t_bounds.get("template_left") or t_bounds.get("template_right")
                if tb_l:
                    derived_w_l = round(abs(tb_l["max"][0] - tb_l["min"][0]), 3)

            road_offset = sii["road_offset"] if sii["road_offset"] is not None else (
                float(em["offset"]) if em.get("offset") is not None else 0.0
            )
            cat = classify_road_look(
                tok,
                sii["sii_name"] or em.get("name", ""),
                lanes_l,
                lanes_r,
                sii["road_offset"],
                em.get("offset"),
                sii["invisible"],
            )

            item = {
                "token": tok,
                "name": sii["sii_name"] or em.get("name", ""),
                "category": cat,
                "source_sii": sii["source_sii"],
                "ets2map_c0_usage_count": c0_cnt,
                "ets2map_dlc_usage_count": rl_dlc_counts[tok],
                "road_size_left": sii["road_size_left"],
                "road_size_right": sii["road_size_right"],
                "template_width_left_m": derived_w_l,
                "template_width_right_m": derived_w_r,
                "road_offset": road_offset,
                "sii_road_offset_raw": sii["road_offset"],
                "ets2map_offset": em.get("offset"),
                "shoulder_size_left": sii["shoulder_size_left"],
                "shoulder_size_right": sii["shoulder_size_right"],
                "shoulder_space_left": sii["shoulder_space_left"],
                "shoulder_space_right": sii["shoulder_space_right"],
                "lanes_left": lanes_l,
                "lanes_right": lanes_r,
                "lane_count_left": len(lanes_l),
                "lane_count_right": len(lanes_r),
                "ai_active_lanes_left": len(ai_l),
                "ai_active_lanes_right": len(ai_r),
                "ai_active_lane_count": len(ai_l) + len(ai_r),
                "is_ai_active": (len(ai_l) + len(ai_r)) >= 1,
                "is_one_way": (len(lanes_l) == 0) != (len(lanes_r) == 0),
                "is_invisible": sii["invisible"],
                "template_right": sii["template_right"],
                "template_left": sii["template_left"],
                "template_pmg_bounds": t_bounds,
                "lane_offsets_left": sii["lane_offsets_left"],
                "lane_offsets_right": sii["lane_offsets_right"],
                "compatible_edges_left": sii["compatible_edges_left"],
                "compatible_edges_right": sii["compatible_edges_right"],
                "archives_used": sorted(used_arcs),
                "verified_base_chain": True,
            }
            road_looks_items[tok] = item
            road_looks_by_cat[cat].append(tok)

        # Parse road_material.sii (verifying each .mat + .tobj in base archives)
        road_materials: List[Dict[str, Any]] = []
        _, rm_txt = verifier.read_text("def/world/road_material.sii")
        if rm_txt:
            for tok, full_name, body in parse_sii_units(rm_txt, "road_material_def"):
                mpath = parse_str(body, "path")
                if not mpath:
                    continue
                marc, mtxt = verifier.read_text(mpath)
                if not marc or not mtxt:
                    continue
                m_dir = PurePosixPath(verifier.norm(mpath)).parent
                tobjs = re.findall(r'"([^"]+\.tobj)"', mtxt)
                resolved_tobjs = [t if t.startswith("/") else "/" + str(m_dir / t) for t in tobjs]
                if all(verifier.find_archive(t) for t in resolved_tobjs):
                    road_materials.append({
                        "unit": full_name,
                        "token": tok,
                        "path": mpath,
                        "kerb": parse_str(body, "kerb"),
                        "tobjs": resolved_tobjs,
                        "archive": marc,
                    })

        # ------------------------------------------------------------------
        # 3. PREFABS (dlcGuard == 0 placed + SII + PPD + PMD + PMG + MAT + TOBJ)
        # ------------------------------------------------------------------
        print("Verifying prefabs (nodes, spawnPoints, semaphores, triggerPoints, mapPoints, navCurves)...")
        pf_sii_parsed: Dict[str, Dict[str, str]] = {}
        for fn in world_files:
            if not is_allowed_sii("prefab.", fn):
                continue
            _, txt = verifier.read_text(f"def/world/{fn}")
            if not txt:
                continue
            for tok, _, body in parse_sii_units(txt, "prefab_model"):
                md = parse_str(body, "model_desc")
                pd = parse_str(body, "prefab_desc")
                if md and pd:
                    pf_sii_parsed[tok] = {
                        "source_sii": f"def/world/{fn}",
                        "model_desc": md,
                        "prefab_desc": pd,
                    }

        pf_c0_counts = Counter(p["token"] for p in prefabs_raw if p.get("dlcGuard", 0) == 0)
        pf_dlc_counts = Counter(p["token"] for p in prefabs_raw if p.get("dlcGuard", 0) != 0)
        pdesc_map = {p["token"]: p for p in prefab_descs_raw}

        prefabs_items: Dict[str, Dict[str, Any]] = {}
        prefabs_by_cat_cont: Dict[str, List[str]] = defaultdict(list)
        prefabs_by_cat_uk: Dict[str, List[str]] = defaultdict(list)
        pf_verify_fails: List[Tuple[str, str]] = []

        for tok, c0_cnt in pf_c0_counts.most_common():
            if tok not in pdesc_map:
                pf_verify_fails.append((tok, "missing_from_pdesc"))
                continue
            if tok not in pf_sii_parsed:
                pf_verify_fails.append((tok, "missing_from_allowed_sii"))
                continue
            sii = pf_sii_parsed[tok]
            ppd_arc = verifier.find_archive(sii["prefab_desc"])
            if not ppd_arc:
                pf_verify_fails.append((tok, f"missing_ppd:{sii['prefab_desc']}"))
                continue
            ok, msg, _, arcs_used = verifier.verify_pmd_chain(sii["model_desc"])
            if not ok:
                pf_verify_fails.append((tok, msg))
                continue

            pd = pdesc_map[tok]
            uk_flag = is_uk_prefab(tok, pd["path"])
            cats = classify_prefab(pd)
            sp_types = sorted({s["type"] for s in pd.get("spawnPoints", [])})
            sp_names = [SPAWN_TYPE_NAMES.get(t, f"type_{t}") for t in sp_types]
            bbox = verifier.get_pmg_bbox(sii["model_desc"])

            item = {
                "token": tok,
                "path": pd["path"],
                "source_sii": sii["source_sii"],
                "model_desc": sii["model_desc"],
                "prefab_desc": sii["prefab_desc"],
                "ets2map_c0_usage_count": c0_cnt,
                "ets2map_dlc_usage_count": pf_dlc_counts[tok],
                "is_uk": uk_flag,
                "has_dlc_prefix": tok.startswith("dlc_"),
                "categories": cats,
                "node_count": len(pd.get("nodes", [])),
                "spawn_point_types": sp_types,
                "spawn_point_type_names": sp_names,
                "semaphore_count": len(pd.get("semaphores", [])),
                "trigger_point_count": len(pd.get("triggerPoints", [])),
                "nav_curve_count": len(pd.get("navCurves", [])),
                "map_point_count": len(pd.get("mapPoints", [])),
                "pmg_bbox": bbox,
                "nodes": pd.get("nodes", []),
                "spawnPoints": pd.get("spawnPoints", []),
                "semaphores": pd.get("semaphores", []),
                "triggerPoints": pd.get("triggerPoints", []),
                "mapPoints": pd.get("mapPoints", []),
                "navCurves": pd.get("navCurves", []),
                "navNodes": pd.get("navNodes", []),
                "signs": pd.get("signs", []),
                "archives_used": sorted(set(arcs_used) | {ppd_arc, "def.scs"}),
                "verified_base_chain": True,
            }
            prefabs_items[tok] = item
            target_idx = prefabs_by_cat_uk if uk_flag else prefabs_by_cat_cont
            for cat in cats:
                target_idx[cat].append(tok)

        # ------------------------------------------------------------------
        # 4. COMPANIES (66 verified base placements)
        # ------------------------------------------------------------------
        print("Verifying base-game companies...")
        prefab_uid_to_inst = {p["uid"]: p for p in prefabs_raw}
        comp_def_map = {c["token"]: c for c in comp_defs_raw}
        def_comp_dirs = {d.strip("/") for d in verifier.list_dir("def.scs", "def/company") if d.startswith("/")}

        base_comp_counts: Counter = Counter()
        base_comp_prefabs: Dict[str, Set[str]] = defaultdict(set)
        base_comp_cities: Dict[str, Set[str]] = defaultdict(set)
        for c in companies_raw:
            if c.get("dlcGuard", 0) != 0:
                continue
            ctok = c.get("cityToken")
            if ctok not in base_city_tokens:
                continue
            pinst = prefab_uid_to_inst.get(c.get("prefabUid"))
            if not pinst or pinst.get("dlcGuard", 0) != 0 or pinst["token"] not in prefabs_items:
                continue
            tok = c["token"]
            if tok not in def_comp_dirs:
                continue
            base_comp_counts[tok] += 1
            base_comp_prefabs[tok].add(pinst["token"])
            base_comp_cities[tok].add(ctok)

        companies_verified: Dict[str, Dict[str, Any]] = {}
        companies_by_industry: Dict[str, List[str]] = defaultdict(list)
        for tok, cnt in base_comp_counts.most_common():
            cd = comp_def_map.get(tok, {})
            pref_toks = sorted(base_comp_prefabs[tok])
            pref_paths = [prefabs_items[pt]["path"] for pt in pref_toks]
            ind = classify_company_industry(cd.get("name", ""), tok, pref_paths)
            companies_verified[tok] = {
                "token": tok,
                "name": cd.get("name", tok),
                "industry_category": ind,
                "ets2map_c0_placement_count": cnt,
                "base_city_tokens": sorted(base_comp_cities[tok]),
                "base_prefab_tokens": pref_toks,
                "base_prefab_paths": pref_paths,
                "cargoInTokens": cd.get("cargoInTokens", []),
                "cargoOutTokens": cd.get("cargoOutTokens", []),
                "def_dir": f"def/company/{tok}/",
                "verified_base_only": True,
            }
            companies_by_industry[ind].append(tok)

        # ------------------------------------------------------------------
        # 5. MODELS, CURVE MODELS, RAILINGS, BUILDING MODELS & ETS2MAP BUILDINGS
        # ------------------------------------------------------------------
        print("Verifying models, curve_models, railings, building_models...")
        model_inst_counts = Counter(m["token"] for m in models_raw)
        mdesc_map = {m["token"]: m for m in model_descs_raw}

        # Track allowed def/world/*.sii definitions across model/building_model/curve_model/railing
        scenery_items: Dict[str, Dict[str, Any]] = {}
        scenery_by_cat: Dict[str, List[str]] = defaultdict(list)
        scenery_verify_fails: List[Tuple[str, str]] = []
        sii_specs = [
            ("model.", "model_def", "model"),
            ("curve_model.", "curve_model", "curve_model"),
            ("railing.", "railing_model", "railing"),
            ("building_model.", "building_model", "building_model"),
        ]
        # Exclude model_def entries that look like legacy DLC-specific tokens even inside model.sii ONLY?
        # No: we already verify full .pmd->.pmg->.mat->.tobj exists in base.scs+base_share+base_map+base_vehicle!
        # We ALSO record `has_dlc_prefix` so callers can filter `not has_dlc_prefix` if desired.
        for fn in world_files:
            matched_spec = None
            for pref, ucls, ukind in sii_specs:
                if is_allowed_sii(pref, fn):
                    matched_spec = (ucls, ukind)
                    break
            if not matched_spec:
                continue
            ucls, ukind = matched_spec
            _, txt = verifier.read_text(f"def/world/{fn}")
            if not txt:
                continue
            for tok, full_unit, body in parse_sii_units(txt, ucls):
                md = parse_str(body, "model_desc")
                if not md:
                    continue
                ok, msg, _, arcs_used = verifier.verify_pmd_chain(md)
                if not ok:
                    scenery_verify_fails.append((full_unit, msg))
                    continue
                name = parse_str(body, "name") or ""
                cat = parse_str(body, "category") or ""
                # Filter out units whose category itself explicitly says dlc_*
                if cat.lower().startswith("dlc_"):
                    continue
                tags = classify_prop_or_model(tok, md, name, cat, ukind)
                bbox = verifier.get_pmg_bbox(md)
                rec: Dict[str, Any] = {
                    "unit": full_unit,
                    "token": tok,
                    "kind": ukind,
                    "source_sii": f"def/world/{fn}",
                    "model_desc": md,
                    "name": name,
                    "sii_category": cat,
                    "categories": tags,
                    "has_dlc_prefix": tok.startswith("dlc_") or "_dlc_" in tok,
                    "pmg_bbox": bbox,
                    "archives_used": sorted(set(arcs_used) | {"def.scs"}),
                    "verified_base_chain": True,
                }
                if ukind == "building_model" and tok in mdesc_map:
                    rec["ets2map_building_info"] = mdesc_map[tok]
                    rec["ets2map_usage_count"] = model_inst_counts[tok]
                elif ukind == "model" and tok in mdesc_map:
                    rec["ets2map_model_info"] = mdesc_map[tok]
                    rec["ets2map_usage_count"] = model_inst_counts[tok]

                scenery_items[full_unit] = rec
                for t in tags:
                    scenery_by_cat[t].append(full_unit)

        # Cross-verify ETS2MAP modelDescriptions strictly against allowed base SII & base archives
        excluded_sii_model_paths: Set[str] = set()
        for fn in world_files:
            for pref, ucls in (("model.", "model_def"), ("building_model.", "building_model")):
                if fn.startswith(pref) and fn.endswith(".sii") and not is_allowed_sii(pref, fn):
                    _, txt = verifier.read_text(f"def/world/{fn}")
                    if txt:
                        for _, _, body in parse_sii_units(txt, ucls):
                            md = parse_str(body, "model_desc")
                            if md:
                                excluded_sii_model_paths.add(md.lstrip("/"))

        ets2map_buildings_verified: Dict[str, Dict[str, Any]] = {}
        allowed_model_paths = {v["model_desc"].lstrip("/"): v for v in scenery_items.values()}
        bld_fail_count = 0
        for tok, mdesc in mdesc_map.items():
            norm_p = mdesc["path"].lstrip("/")
            if norm_p in excluded_sii_model_paths and norm_p not in allowed_model_paths:
                bld_fail_count += 1
                continue
            if norm_p not in allowed_model_paths:
                bld_fail_count += 1
                continue
            ok, msg, _, arcs_used = verifier.verify_pmd_chain(norm_p)
            if not ok:
                bld_fail_count += 1
                continue
            ets2map_buildings_verified[tok] = {
                "token": tok,
                "path": mdesc["path"],
                "center": mdesc.get("center"),
                "start": mdesc.get("start"),
                "end": mdesc.get("end"),
                "height": mdesc.get("height"),
                "ets2map_usage_count": model_inst_counts[tok],
                "in_allowed_base_sii": True,
                "archives_used": sorted(arcs_used),
                "verified_base_chain": True,
            }

        # ------------------------------------------------------------------
        # 6. VEGETATION (trees, bushes, forests)
        # ------------------------------------------------------------------
        print("Verifying vegetation models & presets...")
        veg_models: Dict[str, Dict[str, Any]] = {}
        veg_model_fails = 0
        for fn in world_files:
            if not is_allowed_sii("vegetation_model", fn):
                continue
            _, txt = verifier.read_text(f"def/world/{fn}")
            if not txt:
                continue
            for tok, full_unit, body in parse_sii_units(txt, "vegetation_model"):
                sp = parse_str(body, "sprite_model")
                mp = parse_str(body, "med_poly_model")
                hp = parse_str(body, "hi_poly_model")
                paths = [x for x in (sp, mp, hp) if x]
                if not paths:
                    continue
                ok_all = True
                arcs_u: Set[str] = {"def.scs"}
                for vp in paths:
                    ok, _, _, ua = verifier.verify_pmd_chain(vp)
                    if not ok:
                        ok_all = False
                        break
                    arcs_u.update(ua)
                if not ok_all:
                    veg_model_fails += 1
                    continue
                veg_models[full_unit] = {
                    "unit": full_unit,
                    "token": tok,
                    "source_sii": f"def/world/{fn}",
                    "sprite_model": sp,
                    "med_poly_model": mp,
                    "hi_poly_model": hp,
                    "archives_used": sorted(arcs_u),
                    "verified_base_chain": True,
                }

        veg_presets: Dict[str, Dict[str, Any]] = {}
        for fn in world_files:
            if not is_allowed_sii("vegetation.", fn):
                continue
            _, txt = verifier.read_text(f"def/world/{fn}")
            if not txt:
                continue
            for tok, full_unit, body in parse_sii_units(txt, "vegetation_data"):
                models_ref = parse_list(body, "model")
                if not models_ref or not all(m in veg_models for m in models_ref):
                    continue
                veg_presets[full_unit] = {
                    "unit": full_unit,
                    "token": tok,
                    "name": parse_str(body, "name") or "",
                    "source_sii": f"def/world/{fn}",
                    "models": models_ref,
                    "verified_base_chain": True,
                }

        # ------------------------------------------------------------------
        # 7. SIGNS (ETS2MAP navigation signs + def.scs traffic/warning/roadworks/gantry/lamps)
        # ------------------------------------------------------------------
        print("Verifying traffic, warning, roadwork, gantry & navigation signs...")
        sign_inst_counts = Counter(s["token"] for s in signs_raw)
        sdesc_map = {s["token"]: s for s in sign_descs_raw}

        signs_items: Dict[str, Dict[str, Any]] = {}
        signs_by_cat: Dict[str, List[str]] = defaultdict(list)
        sign_verify_fails: List[Tuple[str, str]] = []

        for fn in world_files:
            if not is_allowed_sii("sign.", fn):
                continue
            _, txt = verifier.read_text(f"def/world/{fn}")
            if not txt:
                continue
            for tok, full_unit, body in parse_sii_units(txt, "sign_model"):
                md = parse_str(body, "model_desc")
                if not md:
                    continue
                cat = parse_str(body, "category") or ""
                if cat.lower().startswith("dlc_"):
                    continue
                ok, msg, _, arcs_used = verifier.verify_pmd_chain(md)
                if not ok:
                    sign_verify_fails.append((full_unit, msg))
                    continue
                sname = parse_str(body, "sign_name") or ""
                tags = classify_sign(tok, md, sname, cat)
                bbox = verifier.get_pmg_bbox(md)
                rec = {
                    "unit": full_unit,
                    "token": tok,
                    "source_sii": f"def/world/{fn}",
                    "model_desc": md,
                    "sign_name": sname,
                    "sii_category": cat,
                    "editable": parse_bool(body, "editable"),
                    "categories": tags,
                    "has_dlc_prefix": tok.startswith("dlc_") or "_dlc_" in tok,
                    "ets2map_usage_count": sign_inst_counts.get(tok, 0),
                    "pmg_bbox": bbox,
                    "archives_used": sorted(set(arcs_used) | {"def.scs"}),
                    "verified_base_chain": True,
                }
                signs_items[full_unit] = rec
                for t in tags:
                    signs_by_cat[t].append(full_unit)

        ets2map_signs_verified: Dict[str, Dict[str, Any]] = {}
        for tok, sd in sdesc_map.items():
            full_unit = f"sign.{tok}"
            if full_unit in signs_items:
                ets2map_signs_verified[tok] = {
                    **sd,
                    "ets2map_usage_count": sign_inst_counts.get(tok, 0),
                    "verified_base_chain": True,
                }

        # ------------------------------------------------------------------
        # 8. Assemble Final Catalog JSON
        # ------------------------------------------------------------------
        summary_counts = {
            "countries": len(countries_verified),
            "cities": len(cities_verified),
            "companies": len(companies_verified),
            "road_looks_total": len(road_looks_items),
            "road_looks_ai_active": sum(1 for v in road_looks_items.values() if v["is_ai_active"]),
            "road_looks_by_category": {k: len(v) for k, v in sorted(road_looks_by_cat.items())},
            "road_materials": len(road_materials),
            "prefabs_total": len(prefabs_items),
            "prefabs_continental": sum(1 for v in prefabs_items.values() if not v["is_uk"]),
            "prefabs_uk": sum(1 for v in prefabs_items.values() if v["is_uk"]),
            "prefabs_by_category_continental": {k: len(v) for k, v in sorted(prefabs_by_cat_cont.items())},
            "prefabs_by_category_uk": {k: len(v) for k, v in sorted(prefabs_by_cat_uk.items())},
            "scenery_and_models_total": len(scenery_items),
            "scenery_by_category": {k: len(v) for k, v in sorted(scenery_by_cat.items())},
            "ets2map_buildings_verified": len(ets2map_buildings_verified),
            "vegetation_models_verified": len(veg_models),
            "vegetation_presets_verified": len(veg_presets),
            "signs_def_total": len(signs_items),
            "signs_by_category": {k: len(v) for k, v in sorted(signs_by_cat.items())},
            "ets2map_navigation_signs_verified": len(ets2map_signs_verified),
            "excluded_verification_failures": {
                "road_looks": len(rl_verify_fails),
                "prefabs": len(pf_verify_fails),
                "scenery_and_models": len(scenery_verify_fails),
                "ets2map_buildings": bld_fail_count,
                "vegetation_models": veg_model_fails,
                "signs": len(sign_verify_fails),
            },
        }

        catalog = {
            "metadata": {
                "ets2map_version": ver_txt,
                "ets2_install_dir": str(ETS2_DIR),
                "archives_mounted": list(BASE_ARCHIVES),
                "dlc_archives_mounted": [],
                "zero_dlc_policy": (
                    "Strictly dlcGuard==0 for ETS2MAP placed roads, prefabs, cities, and companies; "
                    "DLC .sii files excluded; 100% of .ppd/.pmd/.pmg/.mat/.tobj dependencies verified "
                    "inside base archives (def.scs, base.scs, base_share.scs, base_map.scs, base_vehicle.scs)."
                ),
                "build_timestamp_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
                "counts": summary_counts,
            },
            "countries": countries_verified,
            "cities": cities_verified,
            "companies": {
                "items": companies_verified,
                "by_industry": dict(sorted(companies_by_industry.items())),
            },
            "traffic_lanes": traffic_lanes,
            "road_materials": road_materials,
            "road_looks": {
                "items": road_looks_items,
                "by_category": dict(sorted(road_looks_by_cat.items())),
            },
            "prefabs": {
                "items": prefabs_items,
                "by_category_continental": dict(sorted(prefabs_by_cat_cont.items())),
                "by_category_uk": dict(sorted(prefabs_by_cat_uk.items())),
            },
            "models": {
                "ets2map_buildings": ets2map_buildings_verified,
                "scenery_and_props": scenery_items,
                "by_category": dict(sorted(scenery_by_cat.items())),
            },
            "vegetation": {
                "presets": veg_presets,
                "models": veg_models,
            },
            "signs": {
                "def_signs": signs_items,
                "by_category": dict(sorted(signs_by_cat.items())),
                "ets2map_navigation_signs": ets2map_signs_verified,
            },
        }

        OUT_JSON.parent.mkdir(parents=True, exist_ok=True)
        print(f"Writing {OUT_JSON}...")
        with open(OUT_JSON, "w", encoding="utf-8") as f:
            json.dump(catalog, f, ensure_ascii=False, separators=(",", ":"))

        size_mb = OUT_JSON.stat().st_size / (1024 * 1024)
        elapsed = time.time() - t0
        print(f"Done in {elapsed:.2f}s! Output size: {size_mb:.2f} MB")
        print(json.dumps(summary_counts, indent=2))
    finally:
        verifier.close()


if __name__ == "__main__":
    main()
