#!/usr/bin/env python3
"""
TruckRoadMP Base-Game Terrain, Edge, Vegetation, Overlay & Traffic Rules Catalog Builder.

Extracts and transitively verifies core `def.scs` (`def/world/*.sii` & `.sui`) terrain/edge
definitions directly against ONLY the 5 local base-game HashFS v2 archives
(`def.scs`, `base.scs`, `base_share.scs`, `base_map.scs`, `base_vehicle.scs`),
with ZERO DLC archives mounted.

Outputs:
  - d:\\TruckRoadMP\\map_compiler\\data\\terrain_and_edge_catalog.json
"""

from __future__ import annotations

import json
import re
import sys
import time
from collections import Counter, defaultdict
from pathlib import Path, PurePosixPath
from typing import Any, Dict, List, Optional, Set, Tuple

sys.path.insert(0, str(Path(__file__).resolve().parent))
from catalog_builder import (  # noqa: E402
    BASE_ARCHIVES,
    BaseArchiveVerifier,
    ETS2_DIR,
    parse_bool,
    parse_float,
    parse_list,
    parse_sii_units,
    parse_str,
)

OUT_JSON = Path(r"d:\TruckRoadMP\map_compiler\data\terrain_and_edge_catalog.json")

ALPHA_BASE38 = "\x000123456789abcdefghijklmnopqrstuvwxyz_"
A2I = {c: i for i, c in enumerate(ALPHA_BASE38)}


def encode_scs_token(s: str) -> Optional[int]:
    if not s or len(s) > 12:
        return None
    val = 0
    mul = 1
    for ch in s:
        idx = A2I.get(ch)
        if idx is None:
            return None
        val += idx * mul
        mul *= 38
    return val


def has_dlc_tag(token: str, path: Optional[str] = None, name: Optional[str] = None) -> bool:
    s = f"{token} {path or ''} {name or ''}".lower()
    return bool(re.search(r"(^|[_\-/\.])dlc[_\-]", s)) or bool(
        re.search(r"(?:^|_)(ibe|balt|blke|blkw|greece|no|swe|dk|fr|it|rus)(?:_|$)", token.lower())
    )


def parse_vec_ints(body: str, key: str) -> Optional[List[int]]:
    m = re.search(rf"^\s*{re.escape(key)}\s*:\s*\(([^)]+)\)", body, re.M)
    if not m:
        return None
    return [int(float(x.strip())) for x in m.group(1).split(",")]


def parse_float_list(body: str, key: str) -> List[float]:
    return [float(m.group(1)) for m in re.finditer(rf"^\s*{re.escape(key)}\[\]\s*:\s*([-+]?\d+(?:\.\d+)?)", body, re.M)]


def parse_tuple_int_list(body: str, key: str) -> List[List[int]]:
    out = []
    for m in re.finditer(rf"^\s*{re.escape(key)}\[\]\s*:\s*\(([^)]+)\)", body, re.M):
        out.append([int(float(x.strip())) for x in m.group(1).split(",")])
    return out


def parse_mat_properties(ver: BaseArchiveVerifier, mat_path: str) -> Tuple[bool, str, Dict[str, Any]]:
    norm_p = ver.norm(mat_path)
    arc, txt = ver.read_text(norm_p)
    if txt is None:
        return False, f"missing_mat:{norm_p}", {}

    m_dir = PurePosixPath(norm_p).parent
    tobjs = re.findall(r'"([^"]+\.tobj)"', txt)
    resolved_tobjs: List[str] = []
    arcs: Set[str] = {arc} if arc else set()
    for t in tobjs:
        rp = t if t.startswith("/") else str(m_dir / t)
        ta = ver.find_archive(rp)
        if not ta and not t.startswith("/"):
            ta = ver.find_archive(t)
            if ta:
                rp = t
        if not ta:
            return False, f"missing_tobj:{rp}", {}
        arcs.add(ta)
        resolved_tobjs.append("/" + ver.norm(rp))

    m_eff = re.search(r'(?:effect|material)\s*:\s*"([^"]+)"', txt)
    m_sub = re.search(r'^\s*substance\s*:\s*"([^"]+)"', txt, re.M)

    def parse_vec(key: str) -> Optional[List[float]]:
        mm = re.search(rf"^\s*{re.escape(key)}\s*:\s*\{{([^}}]+)\}}", txt, re.M)
        if not mm:
            return None
        return [float(x.strip()) for x in mm.group(1).split(",")]

    def parse_scalar(key: str) -> Optional[float]:
        mm = re.search(rf"^\s*{re.escape(key)}\s*:\s*([-+]?\d+(?:\.\d+)?)", txt, re.M)
        return float(mm.group(1)) if mm else None

    props: Dict[str, Any] = {
        "mat_archive": arc,
        "archives_used": sorted(arcs),
        "effect": m_eff.group(1) if m_eff else None,
        "substance": m_sub.group(1) if m_sub else None,
        "tobjs": resolved_tobjs,
        "diffuse": parse_vec("diffuse"),
        "specular": parse_vec("specular"),
        "shininess": parse_scalar("shininess"),
        "far_color": parse_vec("far_color"),
        "texgen_0_gen": parse_vec("texgen_0_gen"),
        "heightmap_height_range": parse_vec("heightmap_height_range"),
        "heightmap_feather_size": parse_scalar("heightmap_feather_size"),
        "lod_switch_distance": parse_scalar("lod_switch_distance"),
    }
    return True, "ok", props


def classify_terrain_material(token: str, name: str, path: str, substance: Optional[str], effect: Optional[str]) -> str:
    s = f"{name} {path}".lower()
    eff = (effect or "").lower()
    sub = (substance or "").lower()

    if "water" in eff or token.startswith(("wtr_", "water")):
        return "riverbed_water_bed"
    if any(w in s for w in ["riverbed", "river_bed", "river bank", "riverbank", "water ", "creek", "pond", "wetland"]):
        return "riverbed_water_bed"
    if any(w in s for w in ["asphalt", "cobble", "pavement", "paving", "concrete", "brick", "tile", "sidewalk", "tarmac", "macadam", "street", "stone_road", "blocks_"]):
        return "pavement_cobble"
    if any(w in s for w in ["pine", "needle", "forest", "leaf", "leaves", "moss", "fern", "bark", "twig", "spruce", "birch"]):
        return "forest_pine_needle"
    if any(w in s for w in ["rock", "cliff", "mountain", "granite", "slate", "limestone", "basalt", "crag", "boulder", "stonewall", "scree", "shale", "bedrock", "quarry", "slope_stone"]):
        return "rock_cliff_mountain"
    if any(w in s for w in ["sand", "gravel", "pebble", "stones", "ballast", "shingle", "beach", "dune"]) or sub == "gravel":
        return "sand_gravel_runaway_bed"
    if any(w in s for w in ["dirt", "mud", "soil", "earth", "clay", "peat", "plough", "plow", "field", "track", "excav", "rubbish", "roadwork", "farm", "furrow", "loam", "mulch", "straw", "hay", "hillside"]):
        return "dirt_mud_roadworks"
    if any(w in s for w in ["grass", "meadow", "lawn", "turf", "pasture", "clover", "weeds", "heath", "steppe", "greenery", "succulent"]) or sub == "grass":
        return "grass_meadow"
    if sub in ("road", "concrete", "road_coarse"):
        return "pavement_cobble"
    if sub in ("dirt", "road_dirt"):
        return "dirt_mud_roadworks"
    return "other_terrain"


def classify_terrain_profile(name: str, heights: List[float]) -> str:
    nm = name.lower()
    if not heights:
        return "other"
    h_min = min(heights)
    h_max = max(heights)
    h_fin = heights[-1]
    if "embank" in nm or "scarp" in nm:
        return "embankment_or_scarp"
    if "ditch" in nm or "drain" in nm or "creek" in nm or "trench" in nm or (h_min < -1.0 and h_fin > h_min + 2.0):
        return "cutting_ditch_trench"
    if h_min == 0.0 and h_max == 0.0:
        return "flat_plain"
    if "plain" in nm and abs(h_min) <= 1.0 and abs(h_max) <= 1.0:
        return "flat_or_curb_plain"
    if h_fin <= -1.0 and h_max <= 0.5:
        return "downhill_drop_slope"
    if h_fin >= 1.0 and h_min >= -1.0:
        return "uphill_hill_or_mountain"
    return "compound_slope"


def build_catalog() -> Dict[str, Any]:
    t0 = time.time()
    ver = BaseArchiveVerifier(ETS2_DIR)
    excluded: Dict[str, List[Dict[str, Any]]] = defaultdict(list)

    try:
        # 1. Terrain Materials
        tm_files = [
            "def/world/terrain_material.sii",
            "def/world/terrain_material.base_share.sii",
            "def/world/terrain_material.water.sii",
        ]
        terrain_materials: Dict[str, Any] = {}
        tmat_by_cat: Dict[str, List[str]] = defaultdict(list)
        tmat_by_cat_clean: Dict[str, List[str]] = defaultdict(list)
        for sp in tm_files:
            _, txt = ver.read_text(sp)
            if not txt:
                continue
            for tok, full_u, body in parse_sii_units(txt, "material_def"):
                mpath = parse_str(body, "path")
                name = parse_str(body, "name") or ""
                if not mpath:
                    excluded["terrain_materials"].append({"token": tok, "reason": "no_path"})
                    continue
                ok, msg, mprops = parse_mat_properties(ver, mpath)
                if not ok:
                    excluded["terrain_materials"].append({"token": tok, "path": mpath, "reason": msg})
                    continue
                cat = classify_terrain_material(tok, name, mpath, mprops["substance"], mprops["effect"])
                is_dnu = ("x dnu" in name.lower()) or ("donotuse" in mpath.lower())
                is_dlc_pref = has_dlc_tag(tok, mpath, name)
                terrain_materials[tok] = {
                    "token": tok,
                    "unit": full_u,
                    "token_u64": encode_scs_token(tok),
                    "name": name,
                    "category": cat,
                    "source_sii": sp,
                    "mat_path": mpath,
                    "editor_color": parse_vec_ints(body, "color"),
                    "do_not_use": is_dnu,
                    "has_dlc_prefix": is_dlc_pref,
                    **mprops,
                    "verified_base_chain": True,
                }
                tmat_by_cat[cat].append(tok)
                if not is_dlc_pref and not is_dnu:
                    tmat_by_cat_clean[cat].append(tok)

        # 2. Terrain Colors
        tc_files = [
            "def/world/terrain_color.sii",
            "def/world/terrain_color.base_share.sii",
            "def/world/terrain_color.water.sii",
        ]
        terrain_colors: Dict[str, Any] = {}
        ok_full_tmats = {v["unit"] for v in terrain_materials.values()}
        for sp in tc_files:
            _, txt = ver.read_text(sp)
            if not txt:
                continue
            for tok, full_u, body in parse_sii_units(txt, "terrain_color"):
                mat_single = re.search(r"^\s*material\s*:\s*([^\s#]+)", body, re.M)
                mats = parse_list(body, "materials")
                if mat_single:
                    mats = [mat_single.group(1)] + mats
                if not all(m in ok_full_tmats for m in mats):
                    excluded["terrain_colors"].append({"unit": full_u, "materials": mats, "reason": "unverified_material"})
                    continue
                names = parse_list(body, "names")
                colors = parse_tuple_int_list(body, "colors")
                terrain_colors[full_u] = {
                    "unit": full_u,
                    "source_sii": sp,
                    "materials": mats,
                    "palette": [
                        {"name": names[i] if i < len(names) else f"color_{i}", "rgb": colors[i]}
                        for i in range(len(colors))
                    ],
                }

        # 3. Terrain Profiles
        _, tp_txt = ver.read_text("def/world/terrain_profile.sii")
        terrain_profiles: Dict[str, Any] = {}
        tprof_by_cat: Dict[str, List[str]] = defaultdict(list)
        for tok, full_u, body in parse_sii_units(tp_txt or "", "terrain_profile"):
            name = parse_str(body, "name") or ""
            heights = parse_float_list(body, "height")
            steps = parse_float_list(body, "step")
            cat = classify_terrain_profile(name, heights)
            terrain_profiles[tok] = {
                "token": tok,
                "unit": full_u,
                "token_u64": encode_scs_token(tok),
                "name": name,
                "category": cat,
                "source_sii": "def/world/terrain_profile.sii",
                "point_count": len(heights),
                "total_width_m": round(sum(steps), 3),
                "min_height_m": min(heights) if heights else 0.0,
                "max_height_m": max(heights) if heights else 0.0,
                "final_height_m": heights[-1] if heights else 0.0,
                "heights": heights,
                "steps": steps,
            }
            tprof_by_cat[cat].append(tok)

        # 4. Terrain Edges
        _, te_txt = ver.read_text("def/world/terrain_edge.sii")
        terrain_edges: Dict[str, Any] = {}
        for tok, full_u, body in parse_sii_units(te_txt or "", "terrain_edge"):
            name = parse_str(body, "name") or ""
            model = parse_str(body, "model") or ""
            ok, msg, _, arcs = ver.verify_pmd_chain(model)
            if not ok:
                excluded["terrain_edges"].append({"token": tok, "model": model, "reason": msg})
                continue
            uv_m = re.search(r"^\s*uv_type\s*:\s*([^\s#]+)", body, re.M)
            terrain_edges[tok] = {
                "token": tok,
                "unit": full_u,
                "token_u64": encode_scs_token(tok),
                "name": name,
                "model": model,
                "uv_type": uv_m.group(1) if uv_m else None,
                "has_dlc_prefix": has_dlc_tag(tok, model, name),
                "pmg_bbox": ver.get_pmg_bbox(model),
                "archives_used": arcs,
                "verified_base_chain": True,
            }

        # 5. Road Edges
        re_files = ["def/world/road_edge.sii", "def/world/road_edge.mod_universal_roads.sii"]
        road_edges: Dict[str, Any] = {}
        for sp in re_files:
            _, txt = ver.read_text(sp)
            for tok, full_u, body in parse_sii_units(txt or "", "road_edge"):
                name = parse_str(body, "name") or ""
                model = parse_str(body, "model") or ""
                ok, msg, _, arcs = ver.verify_pmd_chain(model)
                if not ok:
                    excluded["road_edges"].append({"token": tok, "model": model, "reason": msg})
                    continue
                v5 = re.search(r"^\s*variant_5\s*:\s*([^\s#]+)", body, re.M)
                v15 = re.search(r"^\s*variant_15\s*:\s*([^\s#]+)", body, re.M)
                lk = re.search(r"^\s*look\s*:\s*([^\s#]+)", body, re.M)
                ul = re.search(r"^\s*use_road_look\s*:\s*([^\s#]+)", body, re.M)
                at = re.search(r"^\s*attach_to_override\s*:\s*([^\s#]+)", body, re.M)
                road_edges[tok] = {
                    "token": tok,
                    "unit": full_u,
                    "token_u64": encode_scs_token(tok),
                    "name": name,
                    "source_sii": sp,
                    "model": model,
                    "variant_5": v5.group(1) if v5 else None,
                    "variant_15": v15.group(1) if v15 else None,
                    "look": lk.group(1) if lk else None,
                    "width": parse_float(body, "width"),
                    "trans_type": parse_float(body, "trans_type"),
                    "shoulder_space": parse_float(body, "shoulder_space"),
                    "use_road_look": ul.group(1) if ul else None,
                    "attach_to_override": at.group(1) if at else None,
                    "has_dlc_prefix": has_dlc_tag(tok, model, name),
                    "pmg_bbox": ver.get_pmg_bbox(model),
                    "archives_used": arcs,
                    "verified_base_chain": True,
                }

        # 6. Road Sidewalks
        _, rsw_txt = ver.read_text("def/world/road_sidewalk.sii")
        road_sidewalks: Dict[str, Any] = {}
        for tok, full_u, body in parse_sii_units(rsw_txt or "", "material_def"):
            mpath = parse_str(body, "path") or ""
            ok, msg, mprops = parse_mat_properties(ver, mpath)
            if not ok:
                excluded["road_sidewalks"].append({"token": tok, "path": mpath, "reason": msg})
                continue
            road_sidewalks[tok] = {
                "token": tok,
                "unit": full_u,
                "token_u64": encode_scs_token(tok),
                "source_sii": "def/world/road_sidewalk.sii",
                "mat_path": mpath,
                **mprops,
                "verified_base_chain": True,
            }

        # 7. Detail Vegetation (global settings + defs)
        _, dv_glob_txt = ver.read_text("def/world/detail_vegetation.sii")
        dv_glob_units = parse_sii_units(dv_glob_txt or "", "detail_vegetation_data")
        dv_global: Dict[str, Any] = {}
        if dv_glob_units:
            _, full_u, body = dv_glob_units[0]
            dv_global = {
                "unit": full_u,
                "density": parse_float(body, "density"),
                "min_distance": parse_float(body, "min_distance"),
                "max_distance": parse_float(body, "max_distance"),
                "model_scale_tweak_coef": parse_float(body, "model_scale_tweak_coef"),
                "density_tweak_coef": parse_float(body, "density_tweak_coef"),
            }

        detail_veg_defs: Dict[str, Any] = {}
        for sp in ["def/world/detail_vegetation_def.sii", "def/world/detail_vegetation_def.base_share.sii"]:
            _, txt = ver.read_text(sp)
            for tok, full_u, body in parse_sii_units(txt or "", "detail_vegetation_def"):
                tex = parse_str(body, "texture")
                tex_arc = ver.find_archive(tex) if tex else None
                if not tex or not tex_arc:
                    excluded["detail_vegetation_defs"].append({"token": tok, "texture": tex, "reason": f"missing_tobj:{tex}"})
                    continue
                dmap = parse_str(body, "distribution_map_path")
                if dmap and not ver.find_archive(dmap):
                    excluded["detail_vegetation_defs"].append({"token": tok, "dmap": dmap, "reason": f"missing_dmap:{dmap}"})
                    continue
                raw_models = parse_list(body, "model")
                occ_strs = parse_list(body, "occurrence")
                models_out = []
                arcs: Set[str] = {tex_arc}
                bad_model = None
                for idx, entry in enumerate(raw_models):
                    parts = entry.split("|")
                    pmd = parts[0].strip()
                    ok, msg, _, m_arcs = ver.verify_pmd_chain(pmd)
                    if not ok:
                        bad_model = (pmd, msg)
                        break
                    arcs.update(m_arcs)
                    models_out.append({
                        "model": pmd,
                        "far_dist": parts[1] if len(parts) > 1 else None,
                        "kind": parts[2] if len(parts) > 2 else None,
                        "occurrence": int(float(occ_strs[idx])) if idx < len(occ_strs) else 1,
                    })
                if bad_model:
                    excluded["detail_vegetation_defs"].append({"token": tok, "bad_model": bad_model[0], "reason": bad_model[1]})
                    continue
                detail_veg_defs[tok] = {
                    "token": tok,
                    "unit": full_u,
                    "source_sii": sp,
                    "texture": tex,
                    "density": parse_float(body, "density"),
                    "distribution_map_path": dmap,
                    "distribution_tex_gen": parse_float(body, "distribution_tex_gen"),
                    "models": models_out,
                    "has_dlc_prefix": has_dlc_tag(tok, tex),
                    "archives_used": sorted(arcs),
                    "verified_base_chain": True,
                }

        # 8. Overlays
        _, ov_txt = ver.read_text("def/world/overlay.sii")
        city_names = parse_list(ov_txt or "", "city_names")
        road_names = parse_list(ov_txt or "", "road_names")

        # 9. Traffic Rules (excluding traffic_rules.mod_iceland.sii)
        traffic_rules: Dict[str, Any] = {}
        for sp in ["def/world/traffic_rules.sii", "def/world/traffic_rules_spawn.sui"]:
            _, txt = ver.read_text(sp)
            for tok, full_u, body in parse_sii_units(txt or "", "traffic_rule_data"):
                traffic_rules[tok] = {
                    "token": tok,
                    "unit": full_u,
                    "token_u64": encode_scs_token(tok),
                    "name": parse_str(body, "name"),
                    "rule": parse_str(body, "rule"),
                    "source_sii": sp,
                    "str_params": parse_list(body, "str_params"),
                    "num_params": parse_float_list(body, "num_params"),
                    "additional_rules": parse_list(body, "additional_rules"),
                    "editor_allow_signs": parse_bool(body, "editor_allow_signs"),
                    "editor_allow_traffic_areas": parse_bool(body, "editor_allow_traffic_areas"),
                }

        catalog = {
            "metadata": {
                "ets2_install_dir": str(ETS2_DIR),
                "archives_mounted": list(BASE_ARCHIVES),
                "dlc_archives_mounted": [],
                "excluded_non_base_sii": ["def/world/traffic_rules.mod_iceland.sii"],
                "build_timestamp_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
                "counts": {
                    "terrain_materials": len(terrain_materials),
                    "terrain_materials_clean_non_dlc_non_dnu": sum(len(v) for v in tmat_by_cat_clean.values()),
                    "terrain_materials_by_category": {k: len(v) for k, v in sorted(tmat_by_cat.items())},
                    "terrain_materials_clean_by_category": {k: len(v) for k, v in sorted(tmat_by_cat_clean.items())},
                    "terrain_colors": len(terrain_colors),
                    "terrain_profiles": len(terrain_profiles),
                    "terrain_profiles_by_category": {k: len(v) for k, v in sorted(tprof_by_cat.items())},
                    "terrain_edges": len(terrain_edges),
                    "road_edges": len(road_edges),
                    "road_sidewalks": len(road_sidewalks),
                    "detail_vegetation_defs": len(detail_veg_defs),
                    "overlay_city_names": len(city_names),
                    "overlay_road_names": len(road_names),
                    "traffic_rules": len(traffic_rules),
                    "excluded_failures": {k: len(v) for k, v in excluded.items()},
                },
            },
            "binary_encoding_reference": {
                "format_version": 907,
                "observed_from": "C:\\Users\\demir\\Documents\\Euro Truck Simulator 2\\mod\\user_map\\map\\europe\\*.base",
                "scs_base38_alphabet": "\\x00 + 0-9 + a-z + _ (base=38, max_len=12 chars -> uint64)",
                "rules": {
                    "terrain_material": "Stored in TerrainItem / road terrain strip materials[] as <u64 scs_token(suffix), u16 col_or_rot>. Numeric unit suffixes like terrain_mat.0 / terrain_mat.170 are encoded as Base-38 ASCII strings ('0'->1, '170'->enc_tok('170')), NOT raw integers.",
                    "terrain_profile": "Stored as u64 scs_token(suffix) in RoadItem (+0x4c right, +0x58 left) and TerrainItem (both sides), e.g. 'profile0', 'profile15', 'profile31', 'profile80'.",
                    "terrain_color": "Editor-only preset color palette keyed by material + RGB tuple; .base sector TerrainItem/road strips store final colors[] directly as packed u32 (0x00RRGGBB, e.g. 0xffffff, 0x979797, 0xd2d2d2).",
                    "road_edge": "Stored as u64 scs_token(suffix) in RoadItem (+0x2c edge_left, +0x34 edge_right), e.g. 'ger_sh_15', 'un_sh_15'.",
                    "road_material_and_sidewalk": "Legacy road_look.sii road_mat.<tok> stored in RoadItem +0x74 as u64 scs_token(suffix) (e.g. '0'->1, '10'->40, '18'->344, '19'->382). Sidewalk material_def units use '0'..'9' (max_len=1).",
                    "terrain_edge": "Unit suffix token (e.g. 'tre_01', 'un_tre_01', max_len=11) compatible with u64 Base-38 encoding.",
                    "detail_vegetation_def": "Runtime/editor assigns grass/stone meshes automatically by matching the terrain material texture .tobj path (no per-grassdef u64 token stored in .base).",
                    "overlay": "String tokens <=12 chars (e.g. 'e52', 'd_a1', 'quarry', 'toll_ico') used as Base-38 overlay identifiers.",
                    "traffic_rules": "Unit suffix tokens <=12 chars (e.g. 'major_road', 'give_way', 'stop', 'motorway') encoded via u64 Base-38.",
                },
            },
            "terrain_materials": {
                "items": terrain_materials,
                "by_category": dict(sorted(tmat_by_cat.items())),
                "clean_by_category": dict(sorted(tmat_by_cat_clean.items())),
            },
            "terrain_colors": terrain_colors,
            "terrain_profiles": {
                "items": terrain_profiles,
                "by_category": dict(sorted(tprof_by_cat.items())),
            },
            "terrain_edges": terrain_edges,
            "road_edges": road_edges,
            "road_sidewalks": road_sidewalks,
            "detail_vegetation": {
                "global_data": dv_global,
                "defs": detail_veg_defs,
            },
            "overlays": {
                "unit": ".overlay",
                "source_sii": "def/world/overlay.sii",
                "city_names": city_names,
                "road_names": road_names,
            },
            "traffic_rules": traffic_rules,
            "excluded_log": dict(excluded),
        }

        OUT_JSON.parent.mkdir(parents=True, exist_ok=True)
        OUT_JSON.write_text(json.dumps(catalog, indent=2), encoding="utf-8")
        print(f"Wrote {OUT_JSON} ({OUT_JSON.stat().st_size} bytes) in {time.time() - t0:.2f}s")
        print("Counts:", json.dumps(catalog["metadata"]["counts"], indent=2))
        return catalog
    finally:
        ver.close()


if __name__ == "__main__":
    build_catalog()
