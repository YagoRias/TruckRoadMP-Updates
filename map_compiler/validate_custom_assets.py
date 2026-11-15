"""Automated validation gate for TruckRoadMP Stage 1A custom SCS `.pmd`/`.pmg`/`.pmc`/`.mat`/`.sii` assets.

Verifies:
1. Lossless byte-for-byte round-trip of `scs_model_codec` on real ETS 2 base models.
2. Clean parse & round-trip of all generated custom `.pmd` (v4), `.pmg` (v0x15), `.pmc` (v6).
3. Valid vertex/normal/tangent/UV/index buffers, `uint16` bounds, finite AABBs, and drivable collision integrity.
4. `def/world/model.truckroad_custom.sii` unit completeness and 100% base-archive `.tobj` resolution
   across ONLY the 5 base archives (`def.scs`, `base.scs`, `base_share.scs`, `base_map.scs`, `base_vehicle.scs`).
"""

from __future__ import annotations

import json
import math
import re
import sys
from pathlib import Path
from typing import Dict, List, Set

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from hashfs_v2 import HashFSv2Archive
import scs_custom_codec as codec

ETS2_DIR = Path(r"D:\Steam\steamapps\common\Euro Truck Simulator 2")
BASE_ARCHIVES = ("def.scs", "base.scs", "base_share.scs", "base_map.scs", "base_vehicle.scs")
ASSET_ROOT = SCRIPT_DIR / "custom_assets"

BASE_ROUNDTRIP_MODELS = [
    "model/speed_bumps",
    "model/bridge/2_railway_bridge_metal",
    "model2/bridge/ibe_rail_arch_bridge",
    "prefab2/bridge/drawbridge_zijkanaalbrug_02_lux",
    "model2/props/container/single/container_stand_01_at",
    "asset/props/construction/close/construction_light_portable_01_de",
    "model/scania_competition/red_level_6_barrier",
    "model/pillar/slim_cylinder",
    "model/lamp/lamp_bus_station_02",
    "model/activation/border",
    "prefab2/faroe_bridge_sc",
]


def _parse_model_sii(sii_path: Path) -> Dict[str, str]:
    txt = sii_path.read_text(encoding="utf-8")
    units: Dict[str, str] = {}
    pat = re.compile(
        r'model_def\s*:\s*(\S+)\s*\{[^}]*?model_desc\s*:\s*"([^"]+)"[^}]*?\}',
        re.DOTALL,
    )
    for m in pat.finditer(txt):
        units[m.group(1)] = m.group(2)
    return units


def _assert_finite_vec(v, label: str) -> None:
    if not all(math.isfinite(x) for x in v):
        raise AssertionError(f"Non-finite value in {label}: {v}")


def run_validation() -> dict:
    archives = {n: HashFSv2Archive(str(ETS2_DIR / n)) for n in BASE_ARCHIVES}
    valid_db_ids = set(codec.MATERIAL_DB_IDS.values())

    def read_base(path: str):
        for a in archives.values():
            if a.has_path(path):
                return a.read_file(path)
        return None

    def find_base_archive(tobj_path: str):
        rel = tobj_path.lstrip("/")
        for n, a in archives.items():
            if a.has_path(rel):
                return n
        return None

    try:
        # 1. Base round-trip check
        rt_checked = 0
        for m in BASE_ROUNDTRIP_MODELS:
            for ext, parser, ser in (
                (".pmd", codec.parse_pmd, codec.serialize_pmd),
                (".pmg", codec.parse_pmg, codec.serialize_pmg),
                (".pmc", codec.parse_pmc, codec.serialize_pmc),
            ):
                raw = read_base(m + ext)
                if raw is None:
                    continue
                rt_checked += 1
                out = ser(parser(raw))
                if out != raw:
                    raise AssertionError(f"Base round-trip mismatch for {m}{ext}")
        print(f"[PASS] Base binary round-trip: {rt_checked}/{rt_checked} exact matches.")

        # 2. Verify SII units + strict <=12-char Base-38 token encoding
        sii_path = ASSET_ROOT / "def" / "world" / "model.truckroad_custom.sii"
        if not sii_path.is_file():
            raise AssertionError(f"Missing SII file: {sii_path}")
        units = _parse_model_sii(sii_path)
        expected_units = {
            "model.tr_bridge_01",
            "model.tr_bridge_02",
            "model.tr_bridge_03",
            "model.tr_trench_40",
            "model.tr_ramp_25m",
            "model.tr_arrest_60",
        }
        if set(units.keys()) != expected_units:
            raise AssertionError(f"Unit mismatch: got {set(units.keys())}, expected {expected_units}")
        for unit_name in sorted(units.keys()):
            if "." not in unit_name:
                raise AssertionError(f"Invalid SII unit name without namespace dot: {unit_name}")
            prefix, suffix = unit_name.split(".", 1)
            if prefix != "model" or len(suffix) > 12:
                raise AssertionError(f"SII unit suffix exceeds 12-char Base-38 limit: {unit_name!r} (len={len(suffix)})")
            tok = codec.encode_token(suffix)
            if tok <= 0 or tok >= (1 << 64) or codec.decode_token(tok) != suffix:
                raise AssertionError(f"Base-38 encode/decode mismatch for {unit_name!r}: tok={tok}")
        print(f"[PASS] SII model_def units verified ({len(units)} units, all <=12-char Base-38 tokens).")

        # 3. Validate every .mat effect/substance against base automat + .tobj in base archives
        base_effects: Set[str] = set()
        for arch_name in ("base.scs", "base_share.scs"):
            a = archives[arch_name]
            for fp in a.list_all_files("automat"):
                if not fp.endswith(".mat"):
                    continue
                eff_b, _ = codec.parse_mat_info(a.read_file(fp).decode("utf-8", "replace"))
                if eff_b:
                    base_effects.add(eff_b)

        referenced_tobjs: Dict[str, str] = {}
        custom_mats = sorted((ASSET_ROOT / "material" / "truckroad_custom").glob("*.mat"))
        if not custom_mats:
            raise AssertionError("No custom .mat files found!")
        missing_tobjs: List[str] = []
        for mat_p in custom_mats:
            mat_txt = mat_p.read_text(encoding="utf-8")
            eff, tobjs = codec.parse_mat_info(mat_txt)
            if not eff or eff not in base_effects:
                raise AssertionError(f"Material effect {eff!r} not found in base automat/: {mat_p}")
            sub_m = re.search(r'substance\s*:\s*"([^"]+)"', mat_txt)
            if sub_m and sub_m.group(1) not in codec.MATERIAL_DB_IDS:
                raise AssertionError(f"Unknown substance {sub_m.group(1)!r} in {mat_p}")
            for t in tobjs:
                arch = find_base_archive(t)
                if arch is None:
                    missing_tobjs.append(f"{mat_p.name} -> {t}")
                else:
                    referenced_tobjs[t] = arch
        if missing_tobjs:
            raise AssertionError(f"Missing base .tobj references: {missing_tobjs}")
        print(
            f"[PASS] Verified {len(custom_mats)} .mat files (effects verified in base automat/); "
            f"{len(referenced_tobjs)} unique .tobj textures resolve 100% in base archives (ZERO missing)."
        )

        # 4. Validate every exported .pmd / .pmg / .pmc asset + geometric invariants
        report_assets = []
        for unit_name, pmd_rel in sorted(units.items()):
            stem = pmd_rel.lstrip("/")[:-4]  # without .pmd
            pmd_file = ASSET_ROOT / (stem + ".pmd")
            pmg_file = ASSET_ROOT / (stem + ".pmg")
            pmc_file = ASSET_ROOT / (stem + ".pmc")
            for req in (pmd_file, pmg_file, pmc_file):
                if not req.is_file():
                    raise AssertionError(f"Missing binary file for {unit_name}: {req}")

            pmd_raw = pmd_file.read_bytes()
            pmg_raw = pmg_file.read_bytes()
            pmc_raw = pmc_file.read_bytes()

            pmd = codec.parse_pmd(pmd_raw)
            pmg = codec.parse_pmg(pmg_raw)
            pmc = codec.parse_pmc(pmc_raw)

            # Custom round-trip check
            if codec.serialize_pmd(pmd) != pmd_raw:
                raise AssertionError(f"Custom PMD round-trip failed: {pmd_file}")
            if codec.serialize_pmg(pmg) != pmg_raw:
                raise AssertionError(f"Custom PMG round-trip failed: {pmg_file}")
            if codec.serialize_pmc(pmc) != pmc_raw:
                raise AssertionError(f"Custom PMC round-trip failed: {pmc_file}")

            if len(pmd.parts) != len(pmg.parts):
                raise AssertionError(f"Part count mismatch in {unit_name}: PMD={len(pmd.parts)} PMG={len(pmg.parts)}")
            if pmd.looks != pmc.looks or pmd.variants != pmc.variants:
                raise AssertionError(f"Look/variant mismatch between PMD & PMC in {unit_name}")

            # Verify PMD material links exist on disk & their .tobj exist in base archives
            for mat_row in pmd.materials:
                for mpath in mat_row:
                    mf = ASSET_ROOT / mpath.lstrip("/")
                    if not mf.is_file():
                        raise AssertionError(f"{unit_name} references missing material: {mpath}")
                    _, m_tobjs = codec.parse_mat_info(mf.read_text(encoding="utf-8"))
                    for t in m_tobjs:
                        if find_base_archive(t) is None:
                            raise AssertionError(f"{unit_name} mat {mpath} missing tobj {t}")

            # Verify PMG geometry integrity
            _assert_finite_vec(pmg.bb_min, f"{unit_name}.bb_min")
            _assert_finite_vec(pmg.bb_max, f"{unit_name}.bb_max")
            _assert_finite_vec(pmg.bb_center, f"{unit_name}.bb_center")
            part_names = [p.name for p in pmg.parts]
            if "defaultpart" not in part_names or "coll" not in part_names:
                raise AssertionError(f"{unit_name} missing required 'defaultpart' or 'coll' part: {part_names}")

            vis_verts = vis_tris = coll_verts = coll_tris = 0
            coll_ys: List[float] = []
            for part in pmg.parts:
                for p_idx in range(part.first_piece_idx, part.first_piece_idx + part.piece_count):
                    pc = pmg.pieces[p_idx]
                    n_v = len(pc.positions)
                    n_i = len(pc.indices)
                    if n_v == 0 or n_v > 65535 or n_i == 0 or n_i % 3 != 0:
                        raise AssertionError(f"Invalid piece geometry counts in {unit_name}: verts={n_v} idx={n_i}")
                    if max(pc.indices) >= n_v or min(pc.indices) < 0:
                        raise AssertionError(f"Out-of-range uint16 triangle index in {unit_name}")
                    if len(pc.normals) != n_v:
                        raise AssertionError(f"Normal count mismatch in {unit_name}")
                    for n in pc.normals:
                        nl = math.sqrt(n[0] ** 2 + n[1] ** 2 + n[2] ** 2)
                        if not (0.95 <= nl <= 1.05):
                            raise AssertionError(f"Non-unit normal {n} in {unit_name}")
                    if pc.tangents is not None:
                        for t in pc.tangents:
                            _assert_finite_vec(t, f"{unit_name}.tangent")
                            if abs(abs(t[3]) - 1.0) > 1e-4:
                                raise AssertionError(f"Invalid tangent handedness w={t[3]} in {unit_name}")
                    if part.name == "coll":
                        coll_verts += n_v
                        coll_tris += n_i // 3
                        # Track drive deck vertex Y_ets inside clear interior |X|<4.0
                        for pos in pc.positions:
                            if abs(pos[0]) <= 4.0:
                                coll_ys.append(pos[1])
                    else:
                        vis_verts += n_v
                        vis_tris += n_i // 3

            # Verify PMC collision validity
            for row in pmc.materials:
                for mid in row:
                    if mid not in valid_db_ids:
                        raise AssertionError(f"Invalid material.db substance id {mid} in {unit_name}.pmc")
            for msh in pmc.meshes:
                if not msh.verts or not msh.indices or len(msh.indices) % 3 != 0:
                    raise AssertionError(f"Invalid PMC mesh in {unit_name}")
                if max(msh.indices) >= len(msh.verts):
                    raise AssertionError(f"PMC mesh index overflow in {unit_name}")
            pmc_shape_cnt = sum(len(v) for v in pmc.variant_shapes)
            if pmc_shape_cnt == 0:
                raise AssertionError(f"Zero PMC collision shapes in {unit_name}")
            for sh_list in pmc.variant_shapes:
                for sh in sh_list:
                    _assert_finite_vec(sh.pos, f"{unit_name}.pmc.{sh.name}.pos")
                    if sh.rtype == 1 and sh.box_size:
                        if min(sh.box_size) <= 0.0:
                            raise AssertionError(f"Non-positive PMC box extent in {unit_name}.{sh.name}")
                    elif sh.rtype == 8:
                        if sh.mesh_idx is None or sh.mesh_idx >= len(pmc.meshes):
                            raise AssertionError(f"Invalid PMC mesh_idx in {unit_name}.{sh.name}")

            # Structural dimensional assertions
            dx = pmg.bb_max[0] - pmg.bb_min[0]
            dz = pmg.bb_max[2] - pmg.bb_min[2]
            c_ymin, c_ymax = min(coll_ys), max(coll_ys)
            if unit_name == "model.tr_bridge_01":
                assert 35.8 <= dz <= 37.5 and pmg.bb_min[1] <= -11.0, f"Bridge01 dims wrong: {pmg.bb_min}..{pmg.bb_max}"
                assert abs(c_ymin) < 0.01 and abs(c_ymax) < 0.01, f"Bridge01 coll deck Y={c_ymin}..{c_ymax}"
            elif unit_name == "model.tr_bridge_02":
                assert 43.8 <= dz <= 46.0 and pmg.bb_min[1] <= -12.0, f"Bridge02 dims wrong: {pmg.bb_min}..{pmg.bb_max}"
                assert abs(c_ymin) < 0.01 and abs(c_ymax) < 0.01
            elif unit_name == "model.tr_bridge_03":
                assert 29.8 <= dz <= 31.5 and pmg.bb_min[1] <= -12.0, f"Bridge03 dims wrong: {pmg.bb_min}..{pmg.bb_max}"
                assert abs(c_ymin) < 0.01 and abs(c_ymax) < 0.01
            elif unit_name == "model.tr_trench_40":
                assert 39.8 <= dz <= 41.0 and abs(c_ymin + 0.40) < 0.01 and abs(c_ymax + 0.40) < 0.01
            elif unit_name == "model.tr_ramp_25m":
                assert 24.8 <= dz <= 25.5 and abs(c_ymax) < 0.01 and abs(c_ymin + 0.40) < 0.01
            elif unit_name == "model.tr_arrest_60":
                assert 59.8 <= dz <= 60.5 and dx >= 9.5

            report_assets.append(
                {
                    "unit": unit_name,
                    "pmd": str(pmd_file),
                    "pmg": str(pmg_file),
                    "pmc": str(pmc_file),
                    "vis_verts": vis_verts,
                    "vis_tris": vis_tris,
                    "coll_verts": coll_verts,
                    "coll_tris": coll_tris,
                    "pmc_shapes": pmc_shape_cnt,
                    "pmc_meshes": len(pmc.meshes),
                    "bb_min": [round(x, 3) for x in pmg.bb_min],
                    "bb_max": [round(x, 3) for x in pmg.bb_max],
                    "drive_coll_y": [round(c_ymin, 3), round(c_ymax, 3)],
                }
            )
            print(
                f"[PASS] {unit_name}: vis=({vis_verts}v/{vis_tris}t) coll=({coll_verts}v/{coll_tris}t) "
                f"pmc_shapes={pmc_shape_cnt} drive_Y=[{c_ymin:.3f}, {c_ymax:.3f}] "
                f"bounds={pmg.bb_min[0]:.2f}..{pmg.bb_max[0]:.2f} x {pmg.bb_min[1]:.2f}..{pmg.bb_max[1]:.2f} x {pmg.bb_min[2]:.2f}..{pmg.bb_max[2]:.2f}"
            )

        out = {
            "base_roundtrip_passed": rt_checked,
            "sii_units": len(units),
            "mats_verified": len(custom_mats),
            "tobjs_verified_in_base": referenced_tobjs,
            "missing_tobjs": missing_tobjs,
            "assets": report_assets,
        }
        (ASSET_ROOT / "validation_report.json").write_text(json.dumps(out, indent=2), encoding="utf-8")
        print(f"\n[ALL VALIDATION CHECKS PASSED] Report saved to {ASSET_ROOT / 'validation_report.json'}")
        return out
    finally:
        for a in archives.values():
            a.close()


if __name__ == "__main__":
    run_validation()
