"""Headless Blender 5.3 builder and compiler for TruckRoadMP Stage 1A custom ETS 2 assets.

Run via:
    blender.exe --background --python d:\\TruckRoadMP\\map_compiler\\build_custom_assets.py
"""

from __future__ import annotations

import json
import math
import random
import sys
from pathlib import Path
from typing import Dict, List, Optional, Sequence, Tuple

import bmesh
import bpy

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

import scs_custom_codec as codec
import custom_assets_materials as matlib
import bmesh_scs_helpers as bh


OUT_ROOT = SCRIPT_DIR / "custom_assets"
MODEL_OUT_DIR = OUT_ROOT / "model" / "truckroad_custom"
PREVIEW_DIR = OUT_ROOT / "previews"


class MultiMatBuilder:
    """Collects separate BMesh geometry buckets per custom material key."""

    def __init__(self, preview_mats: Dict[str, bpy.types.Material]):
        self.preview_mats = preview_mats
        self.visual: Dict[str, bmesh.types.BMesh] = {}
        self.collision: Dict[str, bmesh.types.BMesh] = {}

    def vis(self, mat_key: str) -> bmesh.types.BMesh:
        bm = self.visual.get(mat_key)
        if bm is None:
            bm = bmesh.new()
            self.visual[mat_key] = bm
        return bm

    def coll(self, mat_key: str) -> bmesh.types.BMesh:
        bm = self.collision.get(mat_key)
        if bm is None:
            bm = bmesh.new()
            self.collision[mat_key] = bm
        return bm

    def realize_in_blender(self, slug: str) -> Dict[str, int]:
        """Attach all visual meshes into active Blender scene for Eevee preview rendering."""
        counts: Dict[str, int] = {}
        for mat_key, bm in self.visual.items():
            if len(bm.faces) == 0:
                continue
            counts[mat_key] = len(bm.faces)
            bh.attach_bmesh_to_scene(f"{slug}_{mat_key}", bm, self.preview_mats[mat_key])
        return counts

    def compile_and_save(
        self,
        slug: str,
        pmc_substances: Sequence[str],
        pmc_shapes: Sequence[codec.PmcShape],
        pmc_meshes: Optional[Sequence[codec.PmcMesh]] = None,
        ao_fn=None,
    ) -> dict:
        mat_keys: List[str] = [k for k, bm in self.visual.items() if len(bm.faces) > 0]
        coll_keys: List[str] = [k for k, bm in self.collision.items() if len(bm.faces) > 0]
        all_keys = mat_keys + coll_keys
        mat_idx_map = {k: i for i, k in enumerate(all_keys)}
        mat_paths = [matlib.CUSTOM_MATERIALS[k].pmd_path for k in all_keys]

        vis_pieces: List[codec.PmgPiece] = []
        for k in mat_keys:
            spec = matlib.CUSTOM_MATERIALS[k]
            vis_pieces.extend(
                bh.bmesh_to_pmg_pieces(
                    self.visual[k],
                    mat_idx=mat_idx_map[k],
                    use_tangents=spec.uses_tangents,
                    is_collision=False,
                    ao_fn=ao_fn,
                )
            )

        coll_pieces: List[codec.PmgPiece] = []
        for k in coll_keys:
            coll_pieces.extend(
                bh.bmesh_to_pmg_pieces(
                    self.collision[k],
                    mat_idx=mat_idx_map[k],
                    use_tangents=False,
                    is_collision=True,
                )
            )

        parts: List[codec.CompiledPartSpec] = [codec.CompiledPartSpec("defaultpart", vis_pieces)]
        if coll_pieces:
            parts.append(codec.CompiledPartSpec("coll", coll_pieces))

        pmd_bytes, pmg_bytes, pmc_bytes = codec.compile_ets2_model(
            part_specs=parts,
            materials_by_look=[mat_paths],
            pmc_substances=pmc_substances,
            pmc_shapes_by_variant=[list(pmc_shapes)],
            pmc_meshes=pmc_meshes,
        )

        MODEL_OUT_DIR.mkdir(parents=True, exist_ok=True)
        pmd_path = MODEL_OUT_DIR / f"{slug}.pmd"
        pmg_path = MODEL_OUT_DIR / f"{slug}.pmg"
        pmc_path = MODEL_OUT_DIR / f"{slug}.pmc"
        pmd_path.write_bytes(pmd_bytes)
        pmg_path.write_bytes(pmg_bytes)
        if pmc_bytes is not None:
            pmc_path.write_bytes(pmc_bytes)

        vis_verts = sum(len(p.positions) for p in vis_pieces)
        vis_tris = sum(len(p.indices) // 3 for p in vis_pieces)
        coll_verts = sum(len(p.positions) for p in coll_pieces)
        coll_tris = sum(len(p.indices) // 3 for p in coll_pieces)

        pmg_parsed = codec.parse_pmg(pmg_bytes)
        return {
            "slug": slug,
            "pmd_path": str(pmd_path),
            "pmg_path": str(pmg_path),
            "pmc_path": str(pmc_path) if pmc_bytes else None,
            "pmd_bytes": len(pmd_bytes),
            "pmg_bytes": len(pmg_bytes),
            "pmc_bytes": len(pmc_bytes) if pmc_bytes else 0,
            "materials": mat_paths,
            "vis_pieces": len(vis_pieces),
            "vis_verts": vis_verts,
            "vis_tris": vis_tris,
            "coll_pieces": len(coll_pieces),
            "coll_verts": coll_verts,
            "coll_tris": coll_tris,
            "pmc_shapes": len(pmc_shapes),
            "pmc_meshes": len(pmc_meshes) if pmc_meshes else 0,
            "ets2_bb_min": [round(v, 3) for v in pmg_parsed.bb_min],
            "ets2_bb_max": [round(v, 3) for v in pmg_parsed.bb_max],
        }

    def free_all(self) -> None:
        for bm in list(self.visual.values()) + list(self.collision.values()):
            bm.free()


def _ets_quat_rot_x(angle_rad: float) -> Tuple[float, float, float, float]:
    """Quaternion (w, x, y, z) for pure X-axis pitch in ETS2."""
    h = angle_rad * 0.5
    return (math.cos(h), math.sin(h), 0.0, 0.0)


def _add_coll_box(
    bm: bmesh.types.BMesh,
    center_bl: Sequence[float],
    size_xyz: Sequence[float],
    rot_euler: Sequence[float] = (0.0, 0.0, 0.0),
) -> None:
    """Add a clean triangulated collision box directly in Blender space."""
    from mathutils import Euler, Matrix, Vector

    ret = bmesh.ops.create_cube(bm, size=1.0)
    verts = ret["verts"]
    sx, sy, sz = size_xyz
    for v in verts:
        v.co.x *= sx
        v.co.y *= sy
        v.co.z *= sz
    xf = Matrix.Translation(Vector(center_bl)) @ Euler(rot_euler, "XYZ").to_matrix().to_4x4()
    bmesh.ops.transform(bm, matrix=xf, verts=verts)
    faces = list({f for v in verts for f in v.link_faces})
    for f in faces:
        f.smooth = False
    bmesh.ops.recalc_face_normals(bm, faces=faces)


def _add_deck_planks(
    b: MultiMatBuilder,
    y_start: float,
    y_end: float,
    plank_width_x: float,
    plank_len_y: float,
    gap_y: float,
    top_z: float,
    thickness: float,
    seed: int,
    ao_scale: float = 1.0,
) -> None:
    rng = random.Random(seed)
    pitch = plank_len_y + gap_y
    n_planks = max(2, int(round((y_end - y_start) / pitch)))
    actual_pitch = (y_end - y_start) / n_planks
    actual_len = actual_pitch - gap_y
    for i in range(n_planks):
        cy = y_start + (i + 0.5) * actual_pitch
        dz = rng.uniform(-0.004, 0.003)
        rx = rng.uniform(-0.003, 0.003)
        ry = rng.uniform(-0.002, 0.002)
        rz = rng.uniform(-0.003, 0.003)
        w_var = plank_width_x + rng.uniform(-0.04, 0.04)
        tone = rng.uniform(0.84, 1.04) * ao_scale
        p_faces = bh.add_beveled_timber(
            b.vis("wood_planks"),
            center=(rng.uniform(-0.025, 0.025), cy, top_z - thickness * 0.5 + dz),
            size_xyz=(w_var, actual_len, thickness),
            bevel_w=0.016,
            segs=2,
            rot_euler=(rx, ry, rz),
            uv_scale=0.32,
            grain_axis="x",
            tint=(tone, tone * rng.uniform(0.95, 1.0), tone * rng.uniform(0.90, 0.98)),
            noise_amp=0.004,
            seed=seed + i * 7,
        )
        # Muddy tire-rut grime along wheel paths (|X| ~= 1.65m) & moss weathering at plank ends
        col_layer = b.vis("wood_planks").loops.layers.color.get("Col")
        if col_layer is not None:
            for f in p_faces:
                for loop in f.loops:
                    co = loop.vert.co
                    rut = math.exp(-((abs(co.x) - 1.65) / 0.62) ** 2)
                    edge_moss = max(0.0, (abs(co.x) - (plank_width_x * 0.42)) / 0.5)
                    wear = 1.0 - 0.28 * rut - 0.14 * min(1.0, edge_moss)
                    c4 = loop[col_layer]
                    loop[col_layer] = (
                        c4[0] * wear,
                        c4[1] * (wear * (1.03 if edge_moss > 0.1 else 0.97)),
                        c4[2] * (wear * 0.92),
                        1.0,
                    )


def _bridge_ao(p_ets: Tuple[float, float, float]) -> float:
    """Vertex AO for bridge structures: sunlit deck=1.00, underdeck/waterline piers darken naturally."""
    _, y_ets, _ = p_ets
    if y_ets >= -0.05:
        return 1.00
    if y_ets >= -2.0:
        return 0.80
    return max(0.68, 0.80 + (y_ets + 2.0) * 0.012)


# ===========================================================================
# 1. WOOD LOG BRIDGE 36m (model.tr_bridge_01)
# ===========================================================================

def build_wood_log_bridge_36m(preview_mats: Dict[str, bpy.types.Material]) -> Tuple[dict, list]:
    b = MultiMatBuilder(preview_mats)
    L = 36.0
    half_L = L * 0.5
    clear_half_w = 4.50

    # A. Stepped stone masonry abutments at both ends (down to -11.0m)
    for sign_y, sd in ((-1.0, 100), (1.0, 200)):
        bh.add_stone_abutment(
            b.vis("stone_masonry"),
            center_x=0.0,
            y_front=sign_y * 16.0,
            y_back=sign_y * 18.05,
            z_top=-0.42,
            z_bottom=-11.0,
            width_front=10.0,
            width_back=11.4,
            wing_flare=1.2,
            seed=sd,
        )
        # Timber sill bed log atop abutment
        bh.add_organic_log(
            b.vis("wood_peeled"),
            (-5.0, sign_y * 16.95, -0.58),
            (5.0, sign_y * 16.95, -0.58),
            radius=0.22,
            segs_u=14,
            segs_v=10,
            wobble=0.012,
            seed=sd + 11,
        )
        # Organic river boulder riprap clusters stabilizing flared wingwalls & abutment toe (staying |Y|<=18.2m)
        for sx in (-1.0, 1.0):
            bh.add_riprap_cluster(
                b.vis("rock_riprap"),
                center=(sx * 5.2, sign_y * 16.2, -5.8),
                spread_xyz=(2.4, 2.2, 4.2),
                count=12,
                min_r=0.36,
                max_r=0.82,
                z_floor=-11.0,
                seed=sd + (50 if sx < 0 else 80),
            )
            bh.add_riprap_cluster(
                b.vis("rock_riprap"),
                center=(sx * 3.8, sign_y * 15.2, -9.8),
                spread_xyz=(3.2, 1.4, 1.6),
                count=8,
                min_r=0.38,
                max_r=0.88,
                z_floor=-11.0,
                seed=sd + (110 if sx < 0 else 140),
            )

    # B. Three deep multi-log pier bents (-8.5, 0.0, +8.5m) down to Z=-11.0m
    for bi, by in enumerate((-8.5, 0.0, 8.5)):
        bh.add_riprap_cluster(
            b.vis("rock_riprap"),
            center=(0.0, by, -10.4),
            spread_xyz=(8.8, 1.8, 0.9),
            count=12,
            min_r=0.32,
            max_r=0.72,
            z_floor=-11.0,
            seed=380 + bi * 17,
        )
        # Heavy transverse cap timber
        bh.add_organic_log(
            b.vis("wood_peeled"),
            (-5.05, by, -0.92),
            (5.05, by, -0.92),
            radius=0.26,
            segs_u=14,
            segs_v=12,
            wobble=0.012,
            seed=300 + bi * 20,
            tint=(0.88, 0.85, 0.82),
        )
        pile_xs = (-4.05, -1.55, 1.55, 4.05)
        for pi, px in enumerate(pile_xs):
            batter = px * 1.12
            # Upper dry bark pile (-0.92 -> -4.2) & lower wet creosote pile (-4.0 -> -11.0)
            bh.add_organic_log(
                b.vis("wood_logs"),
                (px, by, -0.92),
                (px + (batter - px) * 0.35, by, -4.3),
                radius=0.25,
                segs_u=14,
                segs_v=8,
                wobble=0.018,
                seed=400 + bi * 30 + pi,
            )
            bh.add_organic_log(
                b.vis("wood_dark"),
                (px + (batter - px) * 0.30, by, -4.0),
                (batter, by, -11.0),
                radius=0.26,
                segs_u=14,
                segs_v=10,
                wobble=0.018,
                seed=450 + bi * 30 + pi,
                tint=(0.75, 0.72, 0.70),
            )
            bh.add_iron_collar_and_bolts(
                b.vis("metal_iron"), (px, by, -0.92), (batter, by, -11.0), 0.035, 0.25, width=0.11, bolts=4
            )
            bh.add_iron_collar_and_bolts(
                b.vis("metal_iron"), (px, by, -0.92), (batter, by, -11.0), 0.32, 0.26, width=0.18, bolts=6
            )

        # Horizontal sway walers & diagonal X-braces across the pier bent
        for wz in (-3.6, -7.2):
            bh.add_beveled_timber(
                b.vis("wood_dark"),
                (0.0, by + 0.26, wz),
                (9.3, 0.14, 0.24),
                bevel_w=0.015,
                segs=1,
                uv_scale=0.35,
                tint=(0.82, 0.80, 0.78),
                seed=500 + bi,
            )
            bh.add_beveled_timber(
                b.vis("wood_dark"),
                (0.0, by - 0.26, wz),
                (9.3, 0.14, 0.24),
                bevel_w=0.015,
                segs=1,
                uv_scale=0.35,
                tint=(0.82, 0.80, 0.78),
                seed=510 + bi,
            )
        for sx in (-2.8, 0.0, 2.8):
            bh.add_organic_log(
                b.vis("wood_peeled"),
                (sx - 1.25, by + 0.22, -1.1),
                (sx + 1.25, by + 0.22, -3.5),
                radius=0.11,
                segs_u=10,
                segs_v=6,
                wobble=0.008,
                seed=520 + bi,
            )
            bh.add_organic_log(
                b.vis("wood_peeled"),
                (sx + 1.25, by - 0.22, -1.1),
                (sx - 1.25, by - 0.22, -3.5),
                radius=0.11,
                segs_u=10,
                segs_v=6,
                wobble=0.008,
                seed=530 + bi,
            )
        # Longitudinal knee braces from pier bent out to longitudinal stringers
        for kx in (-3.8, -1.9, 0.0, 1.9, 3.8):
            for dir_y in (-1.0, 1.0):
                bh.add_organic_log(
                    b.vis("wood_peeled"),
                    (kx, by, -3.1),
                    (kx, by + dir_y * 2.35, -0.68),
                    radius=0.13,
                    segs_u=10,
                    segs_v=6,
                    wobble=0.008,
                    seed=560 + bi * 10,
                )

    # C. 5 heavy longitudinal log stringers spanning abutment-to-abutment
    for si, sx in enumerate((-3.8, -1.9, 0.0, 1.9, 3.8)):
        bh.add_organic_log(
            b.vis("wood_peeled"),
            (sx, -17.3, -0.44),
            (sx, 17.3, -0.44),
            radius=0.28,
            segs_u=16,
            segs_v=18,
            wobble=0.014,
            taper=0.02,
            seed=600 + si,
            uv_scale=(0.45, 0.25),
            tint=(0.88, 0.85, 0.82),
        )
        for ty in (-12.5, -4.2, 4.2, 12.5):
            bh.add_iron_collar_and_bolts(
                b.vis("metal_iron"), (sx, -17.3, -0.44), (sx, 17.3, -0.44), (ty + 17.3) / 34.6, 0.28, width=0.09, bolts=4
            )

    # D. 64 individually beveled rustic deck planks (top surface Z=0.0m, 9.4m total plank span)
    _add_deck_planks(b, -17.92, 17.92, plank_width_x=9.56, plank_len_y=0.515, gap_y=0.045, top_z=0.00, thickness=0.15, seed=700)

    # E. Raised wheel-guide curb timbers with drainage scupper riser blocks + bolt straps
    for side_s in (-1.0, 1.0):
        cx = side_s * (clear_half_w + 0.14)  # +-4.64m, inner clear face at +-4.50m
        bh.add_beveled_timber(
            b.vis("wood_peeled"),
            (cx, 0.0, 0.16),
            (0.28, 35.8, 0.16),
            bevel_w=0.024,
            segs=2,
            grain_axis="y",
            uv_scale=0.30,
            tint=(0.94, 0.90, 0.85),
            seed=800 + int(side_s),
        )
        for ri, ry in enumerate([-16.2 + i * 2.7 for i in range(13)]):
            bh.add_beveled_timber(
                b.vis("wood_dark"),
                (cx, ry, 0.04),
                (0.26, 0.45, 0.08),
                bevel_w=0.012,
                segs=1,
                uv_scale=0.40,
                seed=820 + ri,
            )
            bh.add_gusset_plate(
                b.vis("metal_iron"),
                (cx, ry, 0.245),
                (0.20, 0.14, 0.022),
                bolt_grid=(2, 2),
                bolt_axis="z",
            )

        # F. Chamfered guardrail posts + outward knee stays + twin bark-log rails
        post_x = side_s * 5.02
        for pi, py in enumerate([-16.8 + i * 2.8 for i in range(13)]):
            bh.add_beveled_timber(
                b.vis("wood_peeled"),
                (post_x, py, 0.36),
                (0.20, 0.20, 1.62),
                bevel_w=0.022,
                segs=1,
                grain_axis="z",
                uv_scale=0.35,
                seed=860 + pi,
            )
            # Outward strut brace down to stringer cap
            bh.add_beveled_timber(
                b.vis("wood_dark"),
                (post_x - side_s * 0.24, py, -0.26),
                (0.12, 0.12, 0.72),
                bevel_w=0.012,
                segs=1,
                rot_euler=(0.0, side_s * 0.62, 0.0),
                grain_axis="z",
                seed=880 + pi,
            )
            bh.add_gusset_plate(
                b.vis("metal_iron"),
                (post_x - side_s * 0.11, py, 0.06),
                (0.03, 0.22, 0.26),
                bolt_grid=(2, 2),
                bolt_axis="x",
            )

        for rail_z, r_rad, sd_r in ((0.54, 0.105, 900), (0.98, 0.115, 920)):
            rail_x = side_s * 5.06
            # Split into 3 scarf-jointed realistic bark logs per side
            for seg_i, (ya, yb) in enumerate(((-17.95, -5.8), (-6.1, 6.1), (5.8, 17.95))):
                bh.add_organic_log(
                    b.vis("wood_logs"),
                    (rail_x, ya, rail_z),
                    (rail_x, yb, rail_z),
                    radius=r_rad,
                    segs_u=12,
                    segs_v=10,
                    wobble=0.010,
                    seed=sd_r + seg_i + (0 if side_s < 0 else 50),
                )
            bh.add_iron_collar_and_bolts(b.vis("metal_iron"), (rail_x, -17.95, rail_z), (rail_x, 17.95, rail_z), 0.33, r_rad, width=0.14, bolts=4)
            bh.add_iron_collar_and_bolts(b.vis("metal_iron"), (rail_x, -17.95, rail_z), (rail_x, 17.95, rail_z), 0.67, r_rad, width=0.14, bolts=4)

    # G. Drivable .pmg collision mesh (exact Y_ets=0.0 deck + beveled wheel curbs)
    bh.add_terrain_grid_mesh(
        b.coll("coll_wood"),
        xs=[-4.52 + i * (9.04 / 10.0) for i in range(11)],
        ys=[-18.0 + j * (36.0 / 36.0) for j in range(37)],
        height_fn=lambda x, y: 0.0,
        smooth=False,
    )
    for side_s in (-1.0, 1.0):
        _add_coll_box(b.coll("coll_wood"), (side_s * 4.86, 0.0, 0.56), (0.68, 36.0, 1.24))

    # H. PMC v6 physics (substances: 0=wood, 1=concrete)
    pmc_shapes = [
        codec.PmcShape(1, 0, 0.0, "deck", (0.0, -0.18, 0.0), box_size=(9.04, 0.36, 36.0)),
        codec.PmcShape(1, 0, 0.0, "rail_l", (-4.88, 0.58, 0.0), box_size=(0.68, 1.24, 36.0)),
        codec.PmcShape(1, 0, 0.0, "rail_r", (4.88, 0.58, 0.0), box_size=(0.68, 1.24, 36.0)),
        codec.PmcShape(1, 0, 0.0, "pier_n", (0.0, -6.0, -8.5), box_size=(9.4, 10.0, 0.85)),
        codec.PmcShape(1, 0, 0.0, "pier_c", (0.0, -6.0, 0.0), box_size=(9.4, 10.0, 0.85)),
        codec.PmcShape(1, 0, 0.0, "pier_s", (0.0, -6.0, 8.5), box_size=(9.4, 10.0, 0.85)),
        codec.PmcShape(1, 1, 0.0, "abut_n", (0.0, -5.7, -17.05), box_size=(10.2, 10.6, 2.05)),
        codec.PmcShape(1, 1, 0.0, "abut_s", (0.0, -5.7, 17.05), box_size=(10.2, 10.6, 2.05)),
    ]

    b.realize_in_blender("wood_log_bridge_36m")
    info = b.compile_and_save(
        "wood_log_bridge_36m",
        pmc_substances=["wood", "concrete"],
        pmc_shapes=pmc_shapes,
        ao_fn=_bridge_ao,
    )
    b.free_all()
    cam_views = [
        ("hero", (-21.0, -25.0, 9.5), (0.0, 0.0, -1.2)),
        ("detail", (3.2, -16.5, 2.3), (0.0, 4.0, 0.4)),
    ]
    return info, cam_views


# ===========================================================================
# 2. WOOD TRUSS BRIDGE 44m (model.tr_bridge_02)
# ===========================================================================

def build_wood_truss_bridge_44m(preview_mats: Dict[str, bpy.types.Material]) -> Tuple[dict, list]:
    b = MultiMatBuilder(preview_mats)
    L = 44.0

    # A. Battered stone masonry wing-wall abutments at Y = +-19.3..-22.0m down to Z = -12.0m + boulder riprap
    for sign_y, sd in ((-1.0, 1100), (1.0, 1200)):
        bh.add_stone_abutment(
            b.vis("stone_masonry"),
            center_x=0.0,
            y_front=sign_y * 19.3,
            y_back=sign_y * 22.0,
            z_top=-0.46,
            z_bottom=-12.0,
            width_front=10.8,
            width_back=12.4,
            wing_flare=1.5,
            seed=sd,
        )
        for sx in (-1.0, 1.0):
            bh.add_riprap_cluster(
                b.vis("rock_riprap"),
                center=(sx * 5.8, sign_y * 19.8, -6.2),
                spread_xyz=(2.6, 2.4, 4.6),
                count=12,
                min_r=0.38,
                max_r=0.88,
                z_floor=-11.8,
                seed=sd + (45 if sx < 0 else 90),
            )

    # B. Deck substructure: floor beams every 4.0m + 5 longitudinal stringers + 78 deck planks
    truss_ys = [-20.0 + i * 4.0 for i in range(11)]  # -20,-16,-12,-8,-4,0,4,8,12,16,20
    for yi, fy in enumerate(truss_ys):
        bh.add_beveled_timber(
            b.vis("wood_peeled"),
            (0.0, fy, -0.52),
            (10.5, 0.34, 0.42),
            bevel_w=0.02,
            segs=1,
            grain_axis="x",
            uv_scale=0.30,
            tint=(0.86, 0.84, 0.80),
            seed=1300 + yi,
        )
    for si, sx in enumerate((-3.8, -1.9, 0.0, 1.9, 3.8)):
        bh.add_beveled_timber(
            b.vis("wood_dark"),
            (sx, 0.0, -0.22),
            (0.28, 41.2, 0.24),
            bevel_w=0.018,
            segs=1,
            grain_axis="y",
            uv_scale=0.30,
            seed=1340 + si,
        )
    _add_deck_planks(b, -21.92, 21.92, plank_width_x=9.50, plank_len_y=0.515, gap_y=0.045, top_z=0.00, thickness=0.14, seed=1400)

    # C. Arched Howe Timber Truss Superstructure (X = +-4.98m => clear inner width = 9.48m > 9.0m!)
    def arch_top_z(y_val: float) -> float:
        # Portal ends Y=+-20 -> 0.1m; Y=+-16 -> 5.05m; arch crown at Y=0 -> 6.55m!
        ay = abs(y_val)
        if ay >= 19.5:
            return 0.05
        u = ay / 16.0
        return 6.55 - 1.50 * (u ** 1.7)

    truss_x = 4.98
    for side_s in (-1.0, 1.0):
        tx = side_s * truss_x
        # Raised beveled timber wheel-guide curb at +-4.56m
        bh.add_beveled_timber(
            b.vis("wood_peeled"),
            (side_s * 4.56, 0.0, 0.14),
            (0.24, 43.8, 0.22),
            bevel_w=0.02,
            segs=2,
            grain_axis="y",
            uv_scale=0.32,
            seed=1480 + int(side_s),
        )
        # Double bottom chord heavy peeled timbers
        bh.add_beveled_timber(
            b.vis("wood_peeled"),
            (tx, 0.0, -0.14),
            (0.42, 41.2, 0.36),
            bevel_w=0.025,
            segs=2,
            grain_axis="y",
            uv_scale=0.28,
            seed=1500 + int(side_s),
        )
        # Safety guardrail bar at z=+1.05m inside truss
        bh.add_beveled_timber(
            b.vis("wood_peeled"),
            (tx - side_s * 0.26, 0.0, 1.05),
            (0.14, 40.0, 0.18),
            bevel_w=0.015,
            segs=1,
            grain_axis="y",
            uv_scale=0.35,
            seed=1510 + int(side_s),
        )

        # Panel arch ribs, vertical posts/steel tension rods, diagonal Howe struts, & iron gussets
        for i in range(len(truss_ys) - 1):
            y0, y1 = truss_ys[i], truss_ys[i + 1]
            z0 = arch_top_z(y0)
            z1 = arch_top_z(y1)
            # Top arch chord log between (y0, z0) and (y1, z1)
            bh.add_organic_log(
                b.vis("wood_logs"),
                (tx, y0, z0),
                (tx, y1, z1),
                radius=0.23,
                segs_u=14,
                segs_v=8,
                wobble=0.008,
                seed=1550 + i + (0 if side_s < 0 else 40),
            )
            bh.add_iron_collar_and_bolts(b.vis("metal_iron"), (tx, y0, z0), (tx, y1, z1), 0.12, 0.23, width=0.10, bolts=4)
            bh.add_iron_collar_and_bolts(b.vis("metal_iron"), (tx, y0, z0), (tx, y1, z1), 0.88, 0.23, width=0.10, bolts=4)

            # Diagonal Howe compression strut tilting toward center
            if i == 0 or i == len(truss_ys) - 2:
                # End portal diagonal brace already formed by inclined end post; add inner counter brace
                pass
            else:
                if (y0 + y1) * 0.5 < 0.0:
                    p_bot, p_top = (tx, y0, 0.0), (tx, y1, z1)
                else:
                    p_bot, p_top = (tx, y1, 0.0), (tx, y0, z0)
                bh.add_organic_log(
                    b.vis("wood_peeled"),
                    p_bot,
                    p_top,
                    radius=0.145,
                    segs_u=12,
                    segs_v=8,
                    wobble=0.007,
                    seed=1620 + i,
                )

        # Vertical truss members (paired steel tension tie-rods + timber posts) & gusset plates
        for ni, ny in enumerate(truss_ys[1:-1], start=1):
            nz = arch_top_z(ny)
            # Outer heavy timber compression column
            bh.add_beveled_timber(
                b.vis("wood_peeled"),
                (tx + side_s * 0.08, ny, nz * 0.5),
                (0.24, 0.24, nz),
                bevel_w=0.02,
                segs=1,
                grain_axis="z",
                uv_scale=0.30,
                seed=1700 + ni,
            )
            # Paired forged iron vertical tie-rods
            for dy_rod in (-0.12, 0.12):
                bh.add_organic_log(
                    b.vis("metal_iron"),
                    (tx - side_s * 0.12, ny + dy_rod, -0.50),
                    (tx - side_s * 0.12, ny + dy_rod, nz + 0.15),
                    radius=0.036,
                    segs_u=8,
                    segs_v=4,
                    wobble=0.0,
                    taper=0.0,
                    bevel_end=0.01,
                    seed=1750 + ni,
                )
            # Lower & upper bolted gusset plates at panel nodes
            bh.add_gusset_plate(
                b.vis("metal_iron"),
                (tx, ny, -0.10),
                (0.46, 0.62, 0.50),
                bolt_grid=(3, 2),
                bolt_axis="x",
            )
            bh.add_gusset_plate(
                b.vis("metal_iron"),
                (tx, ny, nz),
                (0.48, 0.62, 0.44),
                bolt_grid=(3, 2),
                bolt_axis="x",
            )

    # D. Overhead portal cross-beams, knee-braces & roof wind-bracing (headroom >= 5.0m clear!)
    inner_ys = truss_ys[1:-1]  # -16 .. +16
    for pi, py in enumerate(inner_ys):
        tz = arch_top_z(py)
        bh.add_beveled_timber(
            b.vis("wood_peeled"),
            (0.0, py, tz - 0.10),
            (10.2, 0.28, 0.34),
            bevel_w=0.02,
            segs=1,
            grain_axis="x",
            uv_scale=0.30,
            seed=1800 + pi,
        )
        # Corner portal knee-braces staying high above 4.8m inside X = +-4.5m!
        for sx in (-1.0, 1.0):
            bh.add_organic_log(
                b.vis("wood_peeled"),
                (sx * 4.88, py, tz - 1.05),
                (sx * 3.70, py, tz - 0.12),
                radius=0.105,
                segs_u=10,
                segs_v=5,
                wobble=0.004,
                seed=1850 + pi,
            )
    # Upper longitudinal wind-bracing X diagonals
    for i in range(len(inner_ys) - 1):
        ya, yb = inner_ys[i], inner_ys[i + 1]
        za, zb = arch_top_z(ya) - 0.08, arch_top_z(yb) - 0.08
        bh.add_organic_log(b.vis("wood_dark"), (-4.75, ya, za), (4.75, yb, zb), radius=0.09, segs_u=8, segs_v=6, wobble=0.005, seed=1900 + i)
        bh.add_organic_log(b.vis("wood_dark"), (4.75, ya, za), (-4.75, yb, zb), radius=0.09, segs_u=8, segs_v=6, wobble=0.005, seed=1920 + i)

    # E. Drivable .pmg collision + PMC v6
    bh.add_terrain_grid_mesh(
        b.coll("coll_wood"),
        xs=[-4.50 + i * (9.00 / 10.0) for i in range(11)],
        ys=[-22.0 + j * (44.0 / 44.0) for j in range(45)],
        height_fn=lambda x, y: 0.0,
        smooth=False,
    )
    for sx in (-1.0, 1.0):
        _add_coll_box(b.coll("coll_wood"), (sx * 4.92, 0.0, 3.2), (0.76, 44.0, 6.6))

    pmc_shapes = [
        codec.PmcShape(1, 0, 0.0, "deck", (0.0, -0.20, 0.0), box_size=(9.00, 0.40, 44.0)),
        codec.PmcShape(1, 0, 0.0, "truss_l", (-4.94, 3.25, 0.0), box_size=(0.74, 6.70, 44.0)),
        codec.PmcShape(1, 0, 0.0, "truss_r", (4.94, 3.25, 0.0), box_size=(0.74, 6.70, 44.0)),
        codec.PmcShape(1, 0, 0.0, "portal_top", (0.0, 5.85, 0.0), box_size=(9.20, 0.65, 32.6)),
        codec.PmcShape(1, 1, 0.0, "abut_n", (0.0, -6.2, -20.65), box_size=(11.2, 11.6, 2.75)),
        codec.PmcShape(1, 1, 0.0, "abut_s", (0.0, -6.2, 20.65), box_size=(11.2, 11.6, 2.75)),
    ]

    b.realize_in_blender("wood_truss_bridge_44m")
    info = b.compile_and_save(
        "wood_truss_bridge_44m",
        pmc_substances=["wood", "concrete"],
        pmc_shapes=pmc_shapes,
        ao_fn=_bridge_ao,
    )
    b.free_all()
    cam_views = [
        ("hero", (-25.0, -30.0, 11.5), (0.0, 0.0, 1.2)),
        ("portal", (2.8, -26.0, 3.0), (0.0, 6.0, 2.2)),
    ]
    return info, cam_views


# ===========================================================================
# 3. WOOD GORGE BRIDGE 30m (model.tr_bridge_03)
# ===========================================================================

def build_wood_gorge_bridge_30m(preview_mats: Dict[str, bpy.types.Material]) -> Tuple[dict, list]:
    b = MultiMatBuilder(preview_mats)
    clear_half_w = 4.30

    def _add_log_crib_pier(cx: float, cy: float, w_top_x: float, w_top_y: float, z_top: float, z_bot: float, sd: int):
        h = z_top - z_bot
        n_layers = max(6, int(round(h / 0.44)))
        dz = h / n_layers
        for li in range(n_layers):
            t = li / max(1, n_layers - 1)
            zz = z_bot + (li + 0.5) * dz
            batter = 1.0 + (1.0 - t) * 0.24
            mat_k = "wood_dark" if zz < -4.2 else "wood_logs"
            lx = w_top_x * batter
            ly = w_top_y * batter
            r_log = 0.225
            if li % 2 == 0:
                for sy in (-ly * 0.5, 0.0, ly * 0.5):
                    bh.add_organic_log(b.vis(mat_k), (cx - lx * 0.55, cy + sy, zz), (cx + lx * 0.55, cy + sy, zz), r_log, segs_u=12, segs_v=8, wobble=0.015, seed=sd + li * 11)
            else:
                for sx in (-lx * 0.48, -lx * 0.16, lx * 0.16, lx * 0.48):
                    bh.add_organic_log(b.vis(mat_k), (cx + sx, cy - ly * 0.58, zz), (cx + sx, cy + ly * 0.58, zz), r_log, segs_u=12, segs_v=6, wobble=0.014, seed=sd + li * 13)
        # Iron corner tie-straps pinning upper crib layers
        for sx in (-w_top_x * 0.48, w_top_x * 0.48):
            for sy in (-w_top_y * 0.48, w_top_y * 0.48):
                bh.add_gusset_plate(
                    b.vis("metal_iron"),
                    (cx + sx, cy + sy, z_top - 0.9),
                    (0.14, 0.14, 1.5),
                    bolt_grid=(2, 4),
                    bolt_axis="y",
                )

    # A. Two tall gorge timber cribbing piers (down to -12.0m) + rock-crib end sills (-5.5m)
    _add_log_crib_pier(0.0, -7.8, 9.0, 2.2, -0.82, -12.0, sd=2100)
    _add_log_crib_pier(0.0, 7.8, 9.0, 2.2, -0.82, -12.0, sd=2200)
    _add_log_crib_pier(0.0, -14.2, 9.2, 1.6, -0.78, -5.5, sd=2300)
    _add_log_crib_pier(0.0, 14.2, 9.2, 1.6, -0.78, -5.5, sd=2400)
    # Authentic rock-ballast boulder riprap packed inside gorge crib pier interiors & bank toes
    for cy_c, z_hi, z_lo, n_b, sd_b in (
        (-7.8, -3.2, -11.5, 16, 2410),
        (7.8, -3.2, -11.5, 16, 2430),
        (-13.8, -1.8, -5.4, 12, 2450),
        (13.8, -1.8, -5.4, 12, 2470),
    ):
        bh.add_riprap_cluster(
            b.vis("rock_riprap"),
            center=(0.0, cy_c, (z_hi + z_lo) * 0.5),
            spread_xyz=(7.6, 1.3, max(1.2, (z_hi - z_lo) * 0.75)),
            count=n_b,
            min_r=0.35,
            max_r=0.78,
            z_floor=z_lo,
            seed=sd_b,
        )

    # B. Heavy crib-cap beams + 6 round peeled stringers spanning 30m
    for cy in (-14.2, -7.8, 7.8, 14.2):
        bh.add_organic_log(b.vis("wood_peeled"), (-4.85, cy, -0.66), (4.85, cy, -0.66), 0.25, segs_u=14, segs_v=10, wobble=0.01, seed=2500 + int(cy))
    for si, sx in enumerate((-3.85, -2.35, -0.80, 0.80, 2.35, 3.85)):
        bh.add_organic_log(b.vis("wood_peeled"), (sx, -14.8, -0.34), (sx, 14.8, -0.34), 0.23, segs_u=14, segs_v=16, wobble=0.012, seed=2550 + si)

    # C. Heavy cross-tie deck timbers (top at -0.04m) + longitudinal dual wheel-track planks (top flush at Z=0.00m!)
    _add_deck_planks(b, -14.95, 14.95, plank_width_x=9.15, plank_len_y=0.58, gap_y=0.05, top_z=-0.04, thickness=0.14, seed=2600, ao_scale=0.92)

    rng = random.Random(2650)
    # 5 longitudinal runner planks per wheel lane (Z top flush at 0.00m, thickness 0.055m -> seated into cross-ties!)
    for lane_center in (-2.25, 2.25):
        for ri in range(5):
            rx = lane_center + (ri - 2) * 0.44
            for seg_y0, seg_y1 in ((-14.95, -5.05), (-4.98, 4.98), (5.05, 14.95)):
                bh.add_beveled_timber(
                    b.vis("wood_peeled"),
                    (rx, (seg_y0 + seg_y1) * 0.5, -0.025 + rng.uniform(-0.002, 0.002)),
                    (0.39, seg_y1 - seg_y0 - 0.02, 0.055),
                    bevel_w=0.012,
                    segs=1,
                    grain_axis="y",
                    uv_scale=0.35,
                    tint=(rng.uniform(0.92, 1.04), rng.uniform(0.88, 1.00), rng.uniform(0.82, 0.94)),
                    seed=2700 + ri * 17,
                )

    # D. Heavy log wheel-curbs & rugged logging handrail
    for side_s in (-1.0, 1.0):
        bh.add_organic_log(b.vis("wood_logs"), (side_s * 4.44, -14.9, 0.14), (side_s * 4.44, 14.9, 0.14), 0.18, segs_u=12, segs_v=16, wobble=0.014, seed=2800 + int(side_s))
        post_x = side_s * 4.74
        for pi, py in enumerate([-14.0 + i * 2.8 for i in range(11)]):
            bh.add_beveled_timber(b.vis("wood_dark"), (post_x, py, 0.30), (0.20, 0.20, 1.48), bevel_w=0.02, segs=1, grain_axis="z", seed=2820 + pi)
            bh.add_gusset_plate(b.vis("metal_iron"), (post_x - side_s * 0.10, py, -0.02), (0.03, 0.20, 0.24), bolt_grid=(2, 2), bolt_axis="x")
        bh.add_organic_log(b.vis("wood_peeled"), (post_x, -14.9, 0.88), (post_x, 14.9, 0.88), 0.115, segs_u=12, segs_v=14, wobble=0.012, seed=2860 + int(side_s))
        bh.add_organic_log(b.vis("wood_peeled"), (post_x, -14.9, 0.46), (post_x, 14.9, 0.46), 0.095, segs_u=10, segs_v=14, wobble=0.010, seed=2880 + int(side_s))

    # E. Collision
    bh.add_terrain_grid_mesh(
        b.coll("coll_wood"),
        xs=[-4.30 + i * (8.60 / 10.0) for i in range(11)],
        ys=[-15.0 + j * (30.0 / 30.0) for j in range(31)],
        height_fn=lambda x, y: 0.0,
        smooth=False,
    )
    for sx in (-1.0, 1.0):
        _add_coll_box(b.coll("coll_wood"), (sx * 4.62, 0.0, 0.50), (0.62, 30.0, 1.10))

    pmc_shapes = [
        codec.PmcShape(1, 0, 0.0, "deck", (0.0, -0.18, 0.0), box_size=(8.60, 0.36, 30.0)),
        codec.PmcShape(1, 0, 0.0, "rail_l", (-4.62, 0.52, 0.0), box_size=(0.62, 1.12, 30.0)),
        codec.PmcShape(1, 0, 0.0, "rail_r", (4.62, 0.52, 0.0), box_size=(0.62, 1.12, 30.0)),
        codec.PmcShape(1, 0, 0.0, "crib_n", (0.0, -6.4, -7.8), box_size=(10.4, 11.2, 2.5)),
        codec.PmcShape(1, 0, 0.0, "crib_s", (0.0, -6.4, 7.8), box_size=(10.4, 11.2, 2.5)),
        codec.PmcShape(1, 0, 0.0, "seat_n", (0.0, -3.1, -14.2), box_size=(9.8, 4.7, 1.8)),
        codec.PmcShape(1, 0, 0.0, "seat_s", (0.0, -3.1, 14.2), box_size=(9.8, 4.7, 1.8)),
    ]

    b.realize_in_blender("wood_gorge_bridge_30m")
    info = b.compile_and_save(
        "wood_gorge_bridge_30m",
        pmc_substances=["wood"],
        pmc_shapes=pmc_shapes,
        ao_fn=_bridge_ao,
    )
    b.free_all()
    cam_views = [
        ("hero", (-19.5, -22.5, 8.0), (0.0, 0.0, -1.5)),
        ("crib", (11.5, -15.0, -2.5), (0.0, -6.5, -3.2)),
    ]
    return info, cam_views


# ===========================================================================
# 4. EXCAVATED ROADWORKS TRENCH 40m (model.tr_trench_40)
# ===========================================================================

def build_excavated_trench_segment(preview_mats: Dict[str, bpy.types.Material]) -> Tuple[dict, list]:
    b = MultiMatBuilder(preview_mats)

    # A. Sunken excavated aggregate & dirt floor (9.0m clear drive trough at Z = -0.40m, buried -1.4m skirt)
    def trench_floor_z(x: float, y: float) -> float:
        rut = -0.022 * (math.exp(-((x + 1.65) / 0.58) ** 2) + math.exp(-((x - 1.65) / 0.58) ** 2))
        micro = bh.value_noise_3d(x * 1.1, y * 0.45, 1.0, seed=3100) * 0.018
        return -0.40 + rut + micro

    bh.add_terrain_grid_mesh(
        b.vis("dirt_excavated"),
        xs=[-4.62 + i * (9.24 / 20.0) for i in range(21)],
        ys=[-20.0 + j * (40.0 / 48.0) for j in range(49)],
        height_fn=trench_floor_z,
        uv_scale=0.22,
        smooth=True,
        skirt_z=-1.40,
        tint_fn=lambda x, y, z: (0.64, 0.60, 0.55) if (abs(abs(x) - 1.65) < 0.68) else (0.90, 0.87, 0.82),
    )

    # Heavy contractor ribbed rusted-steel culvert utility grates & staggered steel road-plates along wheel tracks
    for plate_y in (-12.0, 0.0, 12.0):
        bh.add_ribbed_steel_plate(
            b.vis("metal_iron"),
            center=(0.0, plate_y, -0.398),
            size_xyz=(8.5, 2.3, 0.048),
            n_ribs=12,
            rib_axis="y",
            tint=(0.82, 0.78, 0.75),
            seed=3150 + int(plate_y),
        )
    for pi, wheel_y in enumerate((-16.2, -6.0, 6.0, 16.2)):
        for sx in (-1.65, 1.65):
            bh.add_ribbed_steel_plate(
                b.vis("metal_iron"),
                center=(sx, wheel_y, -0.402),
                size_xyz=(1.42, 3.35, 0.044),
                rot_euler=(0.0, 0.0, 0.012 if (pi % 2 == 0) else -0.010),
                n_ribs=8,
                rib_axis="x",
                tint=(0.86, 0.82, 0.78),
                seed=3170 + pi,
            )

    # B. Deep -1.4m buried timber shoring walls, rusty H-beam soldier piles, utility pipes & terrain-melting spoil berms
    for side_s in (-1.0, 1.0):
        # Timber shoring lagging planks extending down to buried -1.40m (so ground seam is sealed)
        for bay_i in range(10):
            cy = -18.0 + bay_i * 4.0
            for pl_i, (pz, ph) in enumerate(((-0.92, 0.96), (-0.34, 0.16), (-0.17, 0.16), (-0.01, 0.14))):
                bh.add_beveled_timber(
                    b.vis("wood_dark"),
                    (side_s * 4.62, cy, pz),
                    (0.11, 3.84, ph),
                    bevel_w=0.012,
                    segs=1,
                    grain_axis="y",
                    uv_scale=0.35,
                    tint=(0.74 if pz < -0.5 else (0.86 - pl_i * 0.03), 0.80, 0.76),
                    seed=3200 + bay_i * 10 + pl_i,
                )
        # Rusty steel H-beam soldier piles every 4.0m (down to -1.40m) + horizontal steel waler beam
        bh.add_beveled_timber(
            b.vis("metal_iron"),
            (side_s * 4.53, 0.0, -0.22),
            (0.08, 39.8, 0.13),
            bevel_w=0.008,
            segs=1,
            grain_axis="y",
            tint=(0.78, 0.74, 0.70),
            seed=3245,
        )
        for pi in range(11):
            py = -20.0 + pi * 4.0
            px = side_s * 4.58
            bh.add_beveled_timber(b.vis("metal_iron"), (px, py, -0.62), (0.18, 0.04, 1.56), bevel_w=0.006, segs=1, seed=3250 + pi)
            bh.add_beveled_timber(b.vis("metal_iron"), (px - side_s * 0.08, py, -0.62), (0.035, 0.18, 1.56), bevel_w=0.005, segs=1, seed=3260 + pi)
            bh.add_beveled_timber(b.vis("metal_iron"), (px + side_s * 0.08, py, -0.62), (0.035, 0.18, 1.56), bevel_w=0.005, segs=1, seed=3270 + pi)
        # Exposed rusted utility conduit pipes tucked along left trench wall
        if side_s < 0:
            for p_z, p_r, p_sd in ((-0.31, 0.07, 3280), (-0.11, 0.055, 3290)):
                bh.add_organic_log(
                    b.vis("metal_iron"),
                    (-4.42, -19.8, p_z),
                    (-4.42, 19.8, p_z),
                    radius=p_r,
                    segs_u=10,
                    segs_v=14,
                    wobble=0.002,
                    taper=0.0,
                    bevel_end=0.015,
                    tint=(0.76, 0.72, 0.68),
                    seed=p_sd,
                )

        # Jagged fractured cut-asphalt breakup shoulder (|X| = 4.62..5.50m at Z = 0.00m, skirt -1.4m)
        xs_asp = [side_s * (4.62 + t * 0.88) for t in (0.0, 0.18, 0.45, 1.0)]
        if side_s < 0:
            xs_asp = list(reversed(xs_asp))
        bh.add_terrain_grid_mesh(
            b.vis("asphalt_cut"),
            xs=xs_asp,
            ys=[-20.0 + j * (40.0 / 64.0) for j in range(65)],
            height_fn=lambda x, y: (
                -0.055 + bh.value_noise_3d(x * 3.8, y * 1.6, 2.0, seed=3300) * 0.038
                if abs(x) < 4.78
                else bh.value_noise_3d(x * 1.9, y * 0.9, 2.0, seed=3310) * 0.014
            ),
            uv_scale=0.30,
            smooth=False,
            skirt_z=-1.40,
        )

        # Organic terrain-melting excavated spoil berm ridge (|X| = 5.42..8.35m, outer skirt sinks down to -0.78m!)
        xs_berm = [side_s * (5.42 + i * (2.93 / 10.0)) for i in range(11)]
        if side_s < 0:
            xs_berm = list(reversed(xs_berm))

        def berm_z(x: float, y: float) -> float:
            u = max(0.0, min(1.0, (abs(x) - 5.42) / 2.93))
            if u < 0.55:
                arch = math.sin(math.pi * (u / 0.55)) ** 0.85
                crest = 0.64 + 0.24 * math.sin(y * 0.35 + 0.5) + bh.value_noise_3d(x * 1.2, y * 0.42, 0.0, seed=3400) * 0.22
                return -0.02 + arch * max(0.22, crest)
            # Outer slope smoothly descends below ETS2 terrain height (-0.78m) so it blends cleanly
            t_out = (u - 0.55) / 0.45
            return -0.02 - 0.76 * (t_out ** 1.35) + bh.value_noise_3d(x * 1.2, y * 0.45, 3.0, seed=3410) * 0.08

        bh.add_terrain_grid_mesh(
            b.vis("dirt_excavated"),
            xs=xs_berm,
            ys=[-20.0 + j * (40.0 / 54.0) for j in range(55)],
            height_fn=berm_z,
            uv_scale=0.22,
            smooth=True,
            skirt_z=-1.40,
            tint_fn=lambda x, y, z: (0.76, 0.72, 0.66) if z < -0.10 else (0.94, 0.90, 0.84),
        )
        # Scattered excavated rock boulders resting in spoil piles (staying inside |Y| <= 18.6m)
        for bi in range(6):
            by_r = -17.5 + bi * 7.0 + (1.2 if side_s > 0 else 0.0)
            bx_r = side_s * (6.15 + 0.35 * math.sin(bi * 2.1))
            bh.add_riprap_cluster(
                b.vis("rock_riprap"),
                center=(bx_r, by_r, 0.12),
                spread_xyz=(1.1, 1.4, 0.35),
                count=4,
                min_r=0.24,
                max_r=0.52,
                z_floor=-0.05,
                seed=3450 + bi * 19 + (0 if side_s < 0 else 100),
            )

    # C. Drivable .pmg collision + PMC
    bh.add_terrain_grid_mesh(
        b.coll("coll_road_dirt"),
        xs=[-4.52 + i * (9.04 / 10.0) for i in range(11)],
        ys=[-20.0 + j * (40.0 / 24.0) for j in range(25)],
        height_fn=lambda x, y: -0.40,
        smooth=False,
    )
    for sx in (-1.0, 1.0):
        _add_coll_box(b.coll("coll_road_dirt"), (sx * 5.85, 0.0, 0.15), (2.50, 40.0, 1.30))

    pmc_shapes = [
        codec.PmcShape(1, 0, 0.0, "trench_bed", (0.0, -0.58, 0.0), box_size=(9.04, 0.36, 40.0)),
        codec.PmcShape(1, 1, 0.0, "shoring_l", (-5.05, 0.0, 0.0), box_size=(0.95, 0.90, 40.0)),
        codec.PmcShape(1, 1, 0.0, "shoring_r", (5.05, 0.0, 0.0), box_size=(0.95, 0.90, 40.0)),
        codec.PmcShape(1, 2, 0.0, "berm_l", (-6.35, 0.30, 0.0), box_size=(1.75, 1.00, 40.0)),
        codec.PmcShape(1, 2, 0.0, "berm_r", (6.35, 0.30, 0.0), box_size=(1.75, 1.00, 40.0)),
    ]

    b.realize_in_blender("excavated_trench_segment")
    info = b.compile_and_save(
        "excavated_trench_segment",
        pmc_substances=["road_dirt", "concrete", "dirt"],
        pmc_shapes=pmc_shapes,
        ao_fn=lambda p: 0.78 if p[1] < -0.2 else 1.0,
    )
    b.free_all()
    cam_views = [
        ("hero", (-16.5, -24.0, 6.2), (0.0, 0.0, -0.2)),
        ("curb", (2.8, -14.0, 1.4), (5.0, 2.0, -0.1)),
    ]
    return info, cam_views


# ===========================================================================
# 5. EXCAVATED RAMP 25m (model.tr_ramp_25m)
# ===========================================================================

def build_excavated_ramp_25m(preview_mats: Dict[str, bpy.types.Material]) -> Tuple[dict, list]:
    b = MultiMatBuilder(preview_mats)
    # Blender Y_bl = +12.5 (ETS2 Z = -12.5, approach end) is z = 0.00m
    # Blender Y_bl = -12.5 (ETS2 Z = +12.5, trench end) is z = -0.40m (-1.6% smooth grade!)
    slope_ang = math.atan2(0.40, 25.0)

    def ramp_z(y_bl: float) -> float:
        t = max(0.0, min(1.0, (12.5 - y_bl) / 25.0))
        return -0.40 * t

    # A. Compacted dark aggregate/soil sub-base ramp bed (9.0m wide, -1.2m buried perimeter skirt)
    bh.add_terrain_grid_mesh(
        b.vis("dirt_excavated"),
        xs=[-4.58 + i * (9.16 / 18.0) for i in range(19)],
        ys=[-12.5 + j * (25.0 / 50.0) for j in range(51)],
        height_fn=lambda x, y: (
            ramp_z(y)
            - 0.018 * (math.exp(-((x + 1.65) / 0.58) ** 2) + math.exp(-((x - 1.65) / 0.58) ** 2))
            + bh.value_noise_3d(x * 1.1, y * 0.5, 3.0, seed=4100) * 0.012
        ),
        uv_scale=0.24,
        smooth=True,
        skirt_z=-1.20,
        tint_fn=lambda x, y, z: (0.64, 0.60, 0.55) if abs(abs(x) - 1.65) < 0.68 else (0.90, 0.87, 0.82),
    )

    # Heavy weathered ribbed rusted-steel crossing apron plates & dual-lane contractor steel wheelway plates!
    bh.add_ribbed_steel_plate(
        b.vis("metal_iron"),
        center=(0.0, 11.72, ramp_z(11.72) - 0.005),
        size_xyz=(8.7, 1.45, 0.048),
        rot_euler=(slope_ang, 0.0, 0.0),
        n_ribs=10,
        rib_axis="y",
        tint=(0.82, 0.78, 0.74),
        seed=4120,
    )
    bh.add_ribbed_steel_plate(
        b.vis("metal_iron"),
        center=(0.0, -11.72, ramp_z(-11.72) - 0.005),
        size_xyz=(8.7, 1.45, 0.048),
        rot_euler=(slope_ang, 0.0, 0.0),
        n_ribs=10,
        rib_axis="y",
        tint=(0.82, 0.78, 0.74),
        seed=4130,
    )
    for pi, py_plate in enumerate((6.2, 0.0, -6.2)):
        for sx in (-1.65, 1.65):
            bh.add_ribbed_steel_plate(
                b.vis("metal_iron"),
                center=(sx, py_plate, ramp_z(py_plate) - 0.004),
                size_xyz=(1.46, 4.35, 0.044),
                rot_euler=(slope_ang, 0.0, 0.008 if (pi % 2 == 0) else -0.008),
                n_ribs=8,
                rib_axis="x",
                tint=(0.86, 0.82, 0.78),
                seed=4150 + pi,
            )

    # B. Deep -1.2m buried timber/steel H-pile shoring walls, jagged cut-asphalt & terrain-melting spoil berms
    for side_s in (-1.0, 1.0):
        for bi in range(6):
            ya = -12.5 + bi * (25.0 / 6.0)
            yb = ya + (25.0 / 6.0)
            ym = (ya + yb) * 0.5
            # Extend timber shoring buried down to -1.20m while top tapers along cut face
            z_top_cut = 0.02
            z_bot_buried = -1.20
            bh.add_beveled_timber(
                b.vis("wood_dark"),
                (side_s * 4.58, ym, (z_top_cut + z_bot_buried) * 0.5),
                (0.11, (yb - ya) - 0.12, z_top_cut - z_bot_buried),
                bevel_w=0.012,
                segs=1,
                grain_axis="y",
                tint=(0.82, 0.78, 0.74),
                seed=4200 + bi,
            )
            bh.add_beveled_timber(
                b.vis("metal_iron"),
                (side_s * 4.56, ya + 0.12, -0.56),
                (0.17, 0.16, 1.28),
                bevel_w=0.008,
                segs=1,
                tint=(0.78, 0.74, 0.70),
                seed=4240 + bi,
            )

        # Level jagged cut-asphalt edge apron (stays at Z = 0.00m with -1.2m buried skirt)
        xs_asp = [side_s * (4.60 + t * 0.90) for t in (0.0, 0.25, 0.6, 1.0)]
        if side_s < 0:
            xs_asp = list(reversed(xs_asp))
        bh.add_terrain_grid_mesh(
            b.vis("asphalt_cut"),
            xs=xs_asp,
            ys=[-12.5 + j * (25.0 / 44.0) for j in range(45)],
            height_fn=lambda x, y: bh.value_noise_3d(x * 3.4, y * 1.5, 1.0, seed=4300) * (0.030 if abs(x) < 4.74 else 0.012),
            uv_scale=0.30,
            smooth=False,
            skirt_z=-1.20,
        )

        # Irregular terrain-melting excavated spoil berm (tapers down to -0.75m along outer edge |X|=8.0m)
        xs_berm = [side_s * (5.42 + i * (2.60 / 10.0)) for i in range(11)]
        if side_s < 0:
            xs_berm = list(reversed(xs_berm))

        def ramp_berm_z(x: float, y: float) -> float:
            u = max(0.0, min(1.0, (abs(x) - 5.42) / 2.60))
            t = max(0.0, min(1.0, (12.5 - y) / 25.0))
            if u < 0.55:
                arch = math.sin(math.pi * (u / 0.55)) ** 0.85
                h = 0.16 + 0.58 * t + bh.value_noise_3d(x * 1.4, y * 0.5, 2.0, seed=4350) * 0.14
                return -0.02 + arch * max(0.10, h)
            t_out = (u - 0.55) / 0.45
            return -0.02 - 0.72 * (t_out ** 1.35) + bh.value_noise_3d(x * 1.2, y * 0.5, 5.0, seed=4360) * 0.06

        bh.add_terrain_grid_mesh(
            b.vis("dirt_excavated"),
            xs=xs_berm,
            ys=[-12.5 + j * (25.0 / 34.0) for j in range(35)],
            height_fn=ramp_berm_z,
            uv_scale=0.22,
            smooth=True,
            skirt_z=-1.20,
            tint_fn=lambda x, y, z: (0.76, 0.72, 0.66) if z < -0.10 else (0.94, 0.90, 0.84),
        )
        for bi in range(4):
            by_r = -9.5 + bi * 6.2
            bh.add_riprap_cluster(
                b.vis("rock_riprap"),
                center=(side_s * 6.10, by_r, 0.08),
                spread_xyz=(1.0, 1.3, 0.30),
                count=3,
                min_r=0.22,
                max_r=0.46,
                z_floor=-0.05,
                seed=4420 + bi * 13 + (0 if side_s < 0 else 60),
            )

    # C. Smooth ultra-fine .pmg drive ramp collision (exact -0.40m / 25m slope)
    bh.add_terrain_grid_mesh(
        b.coll("coll_road_dirt"),
        xs=[-4.55 + i * (9.10 / 10.0) for i in range(11)],
        ys=[-12.5 + j * (25.0 / 48.0) for j in range(49)],
        height_fn=lambda x, y: ramp_z(y),
        smooth=True,
    )
    for sx in (-1.0, 1.0):
        _add_coll_box(b.coll("coll_road_dirt"), (sx * 5.75, 0.0, 0.15), (2.30, 25.0, 1.25))

    # D. PMC v6: Exact pitched box along the 1.6% slope + closed convex wedge hull (mesh_idx=0)
    slope_ang = math.atan2(0.40, 25.0)  # 0.015999 rad; top slopes down from Z_ets=-12.5 (Y=0) to Z_ets=+12.5 (Y=-0.40)
    slab_len = math.hypot(25.0, 0.40)
    # In ETS2: positive Z goes from approach (-12.5) toward trench (+12.5), Y decreases from 0 to -0.40 -> +pitch around X!
    pmc_quat_ramp = _ets_quat_rot_x(slope_ang)
    # Build closed convex slab wedge in ETS2 coords for rt=8 mesh backup
    wedge_verts = [
        (-4.55, 0.0, -12.5),
        (4.55, 0.0, -12.5),
        (4.55, -0.40, 12.5),
        (-4.55, -0.40, 12.5),
        (-4.55, -0.45, -12.5),
        (4.55, -0.45, -12.5),
        (4.55, -0.80, 12.5),
        (-4.55, -0.80, 12.5),
    ]
    wedge_tris = [
        0, 1, 2, 0, 2, 3,  # top
        4, 6, 5, 4, 7, 6,  # bottom
        0, 3, 7, 0, 7, 4,  # left
        1, 5, 6, 1, 6, 2,  # right
        0, 4, 5, 0, 5, 1,  # front
        3, 2, 6, 3, 6, 7,  # back
    ]
    pmc_meshes = [codec.PmcMesh(wedge_verts, wedge_tris)]
    pmc_shapes = [
        # Tilted box center Y_ets = -0.20 - 0.18*cos(ang)
        codec.PmcShape(1, 0, 0.0, "ramp_box", (0.0, -0.20 - 0.18 * math.cos(slope_ang), 0.0), quat=pmc_quat_ramp, box_size=(9.10, 0.36, slab_len)),
        codec.PmcShape(8, 0, 0.0, "ramp_hull", (0.0, 0.0, 0.0), mesh_idx=0),
        codec.PmcShape(1, 1, 0.0, "edge_l", (-5.05, 0.0, 0.0), box_size=(0.95, 0.85, 25.0)),
        codec.PmcShape(1, 1, 0.0, "edge_r", (5.05, 0.0, 0.0), box_size=(0.95, 0.85, 25.0)),
    ]

    b.realize_in_blender("excavated_ramp_25m")
    info = b.compile_and_save(
        "excavated_ramp_25m",
        pmc_substances=["road_dirt", "concrete"],
        pmc_shapes=pmc_shapes,
        pmc_meshes=pmc_meshes,
        ao_fn=lambda p: 0.86 if p[1] < -0.15 else 1.0,
    )
    b.free_all()
    cam_views = [
        ("hero", (-14.5, 19.0, 5.2), (0.0, -2.0, -0.2)),
        ("side", (-16.0, 0.0, 2.2), (0.0, 0.0, -0.2)),
    ]
    return info, cam_views


# ===========================================================================
# 6. RUNAWAY GRAVEL ARRESTOR BED 60m (model.tr_arrest_60)
# ===========================================================================

def build_runaway_arrestor_bed(preview_mats: Dict[str, bpy.types.Material]) -> Tuple[dict, list]:
    b = MultiMatBuilder(preview_mats)
    # 60m long: Blender Y = +30 (ETS2 Z = -30, entry open) -> Y = -30 (ETS2 Z = +30, terminal tire wall + berm)

    # A. Weathered entry asphalt apron (Y = +26.8 .. +30.0m, Z=0.0m -> -0.04m, buried skirt -0.8m)
    bh.add_terrain_grid_mesh(
        b.vis("asphalt_cut"),
        xs=[-4.50 + i * (9.00 / 12.0) for i in range(13)],
        ys=[26.8 + j * (3.2 / 8.0) for j in range(9)],
        height_fn=lambda x, y: -0.03 * max(0.0, min(1.0, (28.6 - y) / 1.8)) + bh.value_noise_3d(x * 2.5, y * 2.5, 0.0, seed=5050) * 0.008,
        uv_scale=0.28,
        smooth=True,
        skirt_z=-0.80,
    )

    # B. Organic sunken coarse mounded pea-gravel trough (Y = -27.6 .. +27.2m, |X| <= 4.50m)
    def arrestor_gravel_z(x: float, y: float) -> float:
        fade_in = max(0.0, min(1.0, (27.2 - y) / 2.2))
        edge_dish = 0.09 * ((abs(x) / 4.45) ** 2.2)
        mounds = 0.14 * (0.5 + 0.5 * math.sin(y * (2.0 * math.pi / 2.2)))
        ruts = -0.11 * (math.exp(-((x + 1.55) / 0.56) ** 2) + math.exp(-((x - 1.55) / 0.56) ** 2))
        noise = bh.value_noise_3d(x * 1.6, y * 1.2, 0.5, seed=5100) * 0.048
        return fade_in * (-0.08 + edge_dish + mounds + ruts + noise)

    bh.add_terrain_grid_mesh(
        b.vis("gravel_arrestor"),
        xs=[-4.50 + i * (9.00 / 24.0) for i in range(25)],
        ys=[-27.6 + j * (54.8 / 116.0) for j in range(117)],
        height_fn=arrestor_gravel_z,
        uv_scale=0.26,
        smooth=True,
        skirt_z=-0.80,
        tint_fn=lambda x, y, z: (0.64, 0.60, 0.54) if (abs(abs(x) - 1.55) < 0.65 or z < -0.07) else (0.95, 0.91, 0.84),
    )

    # C. Organic terrain-melting earth/gravel shoulders (-0.8m outer skirts) + spaced weathered Jersey curbs + slender delineators
    for side_s in (-1.0, 1.0):
        xs_sh = [side_s * (4.42 + i * (3.38 / 10.0)) for i in range(11)]
        if side_s < 0:
            xs_sh = list(reversed(xs_sh))

        def shoulder_z(x: float, y: float) -> float:
            u = max(0.0, min(1.0, (abs(x) - 4.42) / 3.38))
            if u < 0.42:
                arch = math.sin(math.pi * (u / 0.42)) ** 0.8
                return -0.02 + arch * (0.34 + bh.value_noise_3d(x * 1.1, y * 0.45, 2.0, seed=5180) * 0.09)
            t_out = (u - 0.42) / 0.58
            return -0.02 - 0.78 * (t_out ** 1.25) + bh.value_noise_3d(x * 0.9, y * 0.4, 4.0, seed=5190) * 0.06

        bh.add_terrain_grid_mesh(
            b.vis("dirt_excavated"),
            xs=xs_sh,
            ys=[-29.8 + j * (59.6 / 68.0) for j in range(69)],
            height_fn=shoulder_z,
            uv_scale=0.22,
            smooth=True,
            skirt_z=-0.85,
            tint_fn=lambda x, y, z: (0.72, 0.68, 0.62) if z < -0.15 else (0.90, 0.87, 0.81),
        )

        # Spaced weathered F-shape sloped Jersey concrete blocks (NO 60m candy-cane stripes!)
        cx = side_s * 4.72
        rng_j = random.Random(5200 + (0 if side_s < 0 else 99))
        for ci in range(15):
            cy = -25.2 + ci * 3.65
            bh.add_jersey_barrier_segment(
                b.vis("concrete_curb"),
                center=(cx + rng_j.uniform(-0.02, 0.02), cy, -0.02 + rng_j.uniform(-0.01, 0.01)),
                length_y=3.20,
                rot_euler=(0.0, 0.0, rng_j.uniform(-0.014, 0.014)),
                bot_w=0.54,
                top_w=0.18,
                height=0.50,
                tint=(rng_j.uniform(0.82, 0.92), rng_j.uniform(0.81, 0.90), rng_j.uniform(0.78, 0.86)),
                seed=5250 + ci,
            )
        # Slender roadside rusty-steel delineator posts every 9.0m with tiny reflector tabs ONLY
        for pi in range(7):
            py = -25.5 + pi * 8.5
            bh.add_beveled_timber(
                b.vis("metal_iron"),
                (side_s * 5.20, py, 0.56),
                (0.065, 0.075, 0.96),
                bevel_w=0.008,
                segs=1,
                tint=(0.82, 0.78, 0.74),
                seed=5300 + pi,
            )
            bh.add_beveled_timber(
                b.vis("chevron_stripe"),
                (side_s * 5.20, py, 0.95),
                (0.072, 0.082, 0.14),
                bevel_w=0.006,
                segs=1,
                seed=5330 + pi,
            )

    # D. Far-end impact tire-wall crash cushions WITH inner steel rims & chain bindings + timber-cribbed berm (-28..-30m)
    rng = random.Random(5400)
    for row_i, ry in enumerate((-26.45, -27.42)):
        for col_i in range(9):
            rx = -3.80 + col_i * 0.95 + (0.18 if row_i == 1 else 0.0)
            if abs(rx) > 4.05:
                continue
            for tier_i, rz in enumerate((0.46, 1.38)):
                bh.add_wheel_with_rim(
                    b.vis("tire_rubber"),
                    b.vis("metal_iron"),
                    center=(rx + rng.uniform(-0.03, 0.03), ry + rng.uniform(-0.04, 0.04), rz),
                    outer_r=0.49,
                    tube_r=0.16,
                    rot_euler=(math.radians(90.0 + rng.uniform(-4, 4)), rng.uniform(-0.08, 0.08), rng.uniform(-0.12, 0.12)),
                    segs_major=22,
                    segs_minor=12,
                )
    # Rusted sagging iron chain bindings & heavy timber backwall
    for strap_z in (0.52, 1.38):
        bh.add_chain_cable(b.vis("metal_iron"), (-4.40, -25.92, strap_z), (0.0, -25.92, strap_z), sag=0.14, n_links=14, radius=0.024, seed=5480)
        bh.add_chain_cable(b.vis("metal_iron"), (0.0, -25.92, strap_z), (4.40, -25.92, strap_z), sag=0.14, n_links=14, radius=0.024, seed=5490)
    for tz in (0.35, 0.85, 1.35, 1.85):
        bh.add_organic_log(b.vis("wood_peeled"), (-4.75, -28.05, tz), (4.75, -28.05, tz), 0.22, segs_u=12, segs_v=10, wobble=0.012, seed=5500 + int(tz * 10))
    for tx in (-4.2, -2.1, 0.0, 2.1, 4.2):
        bh.add_beveled_timber(b.vis("wood_dark"), (tx, -27.85, 0.95), (0.24, 0.24, 2.35), bevel_w=0.02, segs=1, grain_axis="z", seed=5550)

    # Organic terrain-melting earth/sand containment berm at Y = -28.0 .. -30.0m (rising to +2.15m, melting to -0.80m on flanks)
    bh.add_terrain_grid_mesh(
        b.vis("dirt_excavated"),
        xs=[-7.60 + i * (15.20 / 20.0) for i in range(21)],
        ys=[-30.0 + j * (2.10 / 8.0) for j in range(9)],
        height_fn=lambda x, y: (
            max(
                -0.78,
                (
                    2.15 * (math.sin(math.pi * max(0.0, min(1.0, (y + 30.0) / 2.10))) ** 0.55)
                    * max(0.0, 1.0 - max(0.0, (abs(x) - 4.0) / 3.6) ** 1.4)
                    - 0.78 * (max(0.0, (abs(x) - 4.4) / 3.2) ** 1.35)
                    + bh.value_noise_3d(x * 1.1, y * 1.1, 0.0, seed=5600) * 0.14
                ),
            )
        ),
        uv_scale=0.22,
        smooth=True,
        skirt_z=-0.90,
        tint_fn=lambda x, y, z: (0.72, 0.68, 0.62) if z < -0.10 else (0.94, 0.90, 0.84),
    )
    bh.add_riprap_cluster(
        b.vis("rock_riprap"),
        center=(-5.4, -28.6, 0.15),
        spread_xyz=(1.4, 1.0, 0.45),
        count=5,
        min_r=0.26,
        max_r=0.55,
        z_floor=-0.10,
        seed=5650,
    )
    bh.add_riprap_cluster(
        b.vis("rock_riprap"),
        center=(5.4, -28.6, 0.15),
        spread_xyz=(1.4, 1.0, 0.45),
        count=5,
        min_r=0.26,
        max_r=0.55,
        z_floor=-0.10,
        seed=5670,
    )

    # E. Drivable .pmg collision (gently undulating arrestor gravel bed + concrete curbs + end bumper)
    def coll_gravel_z(x: float, y: float) -> float:
        if y >= 27.0:
            return -0.04 * max(0.0, min(1.0, (28.5 - y) / 1.5))
        return -0.05 + 0.035 * math.sin(y * (2.0 * math.pi / 2.2))

    bh.add_terrain_grid_mesh(
        b.coll("coll_gravel"),
        xs=[-4.25 + i * (8.50 / 8.0) for i in range(9)],
        ys=[-26.2 + j * (56.2 / 70.0) for j in range(71)],
        height_fn=coll_gravel_z,
        smooth=True,
    )
    for sx in (-1.0, 1.0):
        _add_coll_box(b.coll("coll_concrete"), (sx * 4.62, 0.0, 0.30), (0.60, 60.0, 0.68))
    _add_coll_box(b.coll("coll_concrete"), (0.0, -27.2, 0.95), (9.0, 1.85, 2.0))

    pmc_shapes = [
        codec.PmcShape(1, 0, 0.0, "gravel_bed", (0.0, -0.22, -1.0), box_size=(8.50, 0.34, 58.0)),
        codec.PmcShape(1, 1, 0.0, "curb_l", (-4.60, 0.30, 0.0), box_size=(0.60, 0.68, 60.0)),
        codec.PmcShape(1, 1, 0.0, "curb_r", (4.60, 0.30, 0.0), box_size=(0.60, 0.68, 60.0)),
        codec.PmcShape(1, 2, 0.0, "tire_wall", (0.0, 0.92, 26.95), box_size=(8.50, 1.90, 1.85)),
        codec.PmcShape(1, 3, 0.0, "earth_berm", (0.0, 1.05, 28.95), box_size=(9.90, 2.25, 2.10)),
    ]

    b.realize_in_blender("runaway_arrestor_bed")
    info = b.compile_and_save(
        "runaway_arrestor_bed",
        pmc_substances=["gravel", "concrete", "rubber", "dirt"],
        pmc_shapes=pmc_shapes,
        ao_fn=lambda p: 0.90 if p[1] < -0.05 else 1.0,
    )
    b.free_all()
    cam_views = [
        ("hero", (-17.0, 32.0, 8.2), (0.0, -4.0, 0.2)),
        ("tirewall", (-8.5, -16.5, 3.2), (0.0, -27.2, 0.8)),
    ]
    return info, cam_views


# ===========================================================================
# Main Batch Build & Render
# ===========================================================================

def main() -> None:
    matlib.write_all_materials(OUT_ROOT)
    sii_path = matlib.write_model_sii(OUT_ROOT)
    PREVIEW_DIR.mkdir(parents=True, exist_ok=True)

    builders = [
        build_wood_log_bridge_36m,
        build_wood_truss_bridge_44m,
        build_wood_gorge_bridge_30m,
        build_excavated_trench_segment,
        build_excavated_ramp_25m,
        build_runaway_arrestor_bed,
    ]

    manifest = {
        "sii_path": str(sii_path),
        "materials_count": len(matlib.CUSTOM_MATERIALS),
        "assets": [],
        "previews": [],
    }

    pmd_to_unit = {pmd_desc: unit_name for unit_name, pmd_desc in matlib.CUSTOM_MODEL_DEFS}
    for builder_fn in builders:
        preview_mats = bh.reset_blender_scene()
        info, cam_views = builder_fn(preview_mats)
        info["unit"] = pmd_to_unit[f"/model/truckroad_custom/{info['slug']}.pmd"]
        rendered = bh.render_asset_previews(PREVIEW_DIR, info["slug"], cam_views)
        info["previews"] = [str(p) for p in rendered]
        manifest["assets"].append(info)
        manifest["previews"].extend(info["previews"])
        print(
            f"[BUILT] {info['slug']}: vis_verts={info['vis_verts']} vis_tris={info['vis_tris']} "
            f"coll_tris={info['coll_tris']} pmc_shapes={info['pmc_shapes']} "
            f"bounds={info['ets2_bb_min']}..{info['ets2_bb_max']}"
        )

    manifest_path = OUT_ROOT / "build_manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    print(f"[DONE] Saved manifest to {manifest_path}")


if __name__ == "__main__":
    main()
