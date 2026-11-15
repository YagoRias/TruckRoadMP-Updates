"""Shared BMesh procedural sculpting, UV unwrapping, Eevee preview shaders, and PMG piece extraction."""

from __future__ import annotations

import math
import random
from pathlib import Path
from typing import Callable, Dict, List, Optional, Sequence, Tuple

import bmesh
import bpy
from mathutils import Euler, Matrix, Vector

import scs_custom_codec as codec


# ---------------------------------------------------------------------------
# Deterministic organic noise helpers (zero external deps inside Blender Python)
# ---------------------------------------------------------------------------

def _hash3(ix: int, iy: int, iz: int, seed: int = 0) -> float:
    n = (ix * 374761393 + iy * 668265263 + iz * 2147483647 + seed * 1274126177) & 0xFFFFFFFF
    n = ((n ^ (n >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((n ^ (n >> 16)) & 0xFFFF) / 65535.0


def value_noise_3d(x: float, y: float, z: float, seed: int = 0) -> float:
    """Smooth trilinear value noise in [-1.0, +1.0]."""
    ix, iy, iz = math.floor(x), math.floor(y), math.floor(z)
    fx, fy, fz = x - ix, y - iy, z - iz
    ux = fx * fx * (3.0 - 2.0 * fx)
    uy = fy * fy * (3.0 - 2.0 * fy)
    uz = fz * fz * (3.0 - 2.0 * fz)

    c000 = _hash3(ix, iy, iz, seed)
    c100 = _hash3(ix + 1, iy, iz, seed)
    c010 = _hash3(ix, iy + 1, iz, seed)
    c110 = _hash3(ix + 1, iy + 1, iz, seed)
    c001 = _hash3(ix, iy, iz + 1, seed)
    c101 = _hash3(ix + 1, iy, iz + 1, seed)
    c011 = _hash3(ix, iy + 1, iz + 1, seed)
    c111 = _hash3(ix + 1, iy + 1, iz + 1, seed)

    x00 = c000 + (c100 - c000) * ux
    x10 = c010 + (c110 - c010) * ux
    x01 = c001 + (c101 - c001) * ux
    x11 = c011 + (c111 - c011) * ux
    xy0 = x00 + (x10 - x00) * uy
    xy1 = x01 + (x11 - x01) * uy
    val = xy0 + (xy1 - xy0) * uz
    return val * 2.0 - 1.0


def _orthonormal_frame(axis: Vector) -> Tuple[Vector, Vector, Vector]:
    w = axis.normalized()
    ref = Vector((0.0, 0.0, 1.0)) if abs(w.z) < 0.92 else Vector((1.0, 0.0, 0.0))
    u = w.cross(ref).normalized()
    v = w.cross(u).normalized()
    return u, v, w


def ensure_uv_and_col_layers(bm: bmesh.types.BMesh):
    uv_layer = bm.loops.layers.uv.get("UVMap") or bm.loops.layers.uv.new("UVMap")
    col_layer = bm.loops.layers.color.get("Col") or bm.loops.layers.color.new("Col")
    return uv_layer, col_layer


def set_face_tint(faces: Sequence[bmesh.types.BMFace], col_layer, rgb: Tuple[float, float, float]) -> None:
    r, g, b = rgb
    for f in faces:
        for loop in f.loops:
            loop[col_layer] = (r, g, b, 1.0)


def apply_box_uvs(
    faces: Sequence[bmesh.types.BMFace],
    uv_layer,
    axis_u: Vector,
    axis_v: Vector,
    axis_w: Vector,
    scale_u: float = 0.35,
    scale_v: float = 0.35,
    offset: Tuple[float, float] = (0.0, 0.0),
) -> None:
    """Assign clean box-projected UVs aligned to local axes (e.g., plank length along axis_u)."""
    ox, oy = offset
    for f in faces:
        n = f.normal
        du, dv, dw = abs(n.dot(axis_u)), abs(n.dot(axis_v)), abs(n.dot(axis_w))
        for loop in f.loops:
            co = loop.vert.co
            pu = co.dot(axis_u)
            pv = co.dot(axis_v)
            pw = co.dot(axis_w)
            if dw >= du and dw >= dv:
                u, v = pu * scale_u, pv * scale_v
            elif dv >= du:
                u, v = pu * scale_u, pw * scale_v
            else:
                # End-grain cap: keep perpendicular grain scale
                u, v = pv * scale_u, pw * scale_v
            loop[uv_layer].uv = (u + ox, v + oy)


# ---------------------------------------------------------------------------
# Procedural BMesh Architecture & Sculpting Primitives
# ---------------------------------------------------------------------------

def add_organic_log(
    bm: bmesh.types.BMesh,
    p0: Sequence[float],
    p1: Sequence[float],
    radius: float,
    segs_u: int = 14,
    segs_v: int = 10,
    wobble: float = 0.018,
    taper: float = 0.05,
    seed: int = 0,
    uv_scale: Tuple[float, float] = (0.45, 0.35),
    tint: Tuple[float, float, float] = (1.0, 1.0, 1.0),
    bevel_end: float = 0.035,
) -> List[bmesh.types.BMFace]:
    """Build a subdivided, gently crooked & bark-undulated cylinder log with chamfered ends."""
    uv_layer, col_layer = ensure_uv_and_col_layers(bm)
    a = Vector(p0)
    b = Vector(p1)
    vec = b - a
    length = vec.length
    if length < 1e-4:
        return []
    u_ax, v_ax, w_ax = _orthonormal_frame(vec)
    rng = random.Random(seed)
    bow_u = rng.uniform(-wobble * 1.4, wobble * 1.4)
    bow_v = rng.uniform(-wobble * 1.4, wobble * 1.4)
    u_off = rng.uniform(0.0, 10.0)
    v_off = rng.uniform(0.0, 10.0)

    # Longitudinal station fractions & radius multipliers (including slight end bevel chamfer)
    end_frac = min(0.06, bevel_end / length)
    t_vals = [0.0, end_frac]
    for i in range(1, segs_v):
        t = end_frac + (1.0 - 2.0 * end_frac) * (i / segs_v)
        t_vals.append(t)
    t_vals.extend([1.0 - end_frac, 1.0])

    rings: List[List[bmesh.types.BMVert]] = []
    ring_ts: List[float] = []
    circ = 2.0 * math.pi * radius
    for idx_r, t in enumerate(t_vals):
        chamfer = 0.80 if (idx_r == 0 or idx_r == len(t_vals) - 1) else 1.0
        base_r = radius * (1.0 + taper * (0.5 - t)) * chamfer
        arch = math.sin(math.pi * t)
        center = a.lerp(b, t) + u_ax * (bow_u * arch) + v_ax * (bow_v * arch)
        ring: List[bmesh.types.BMVert] = []
        for j in range(segs_u):
            ang = 2.0 * math.pi * (j / segs_u)
            ca, sa = math.cos(ang), math.sin(ang)
            n_rad = value_noise_3d(ca * 2.2 + seed * 0.13, sa * 2.2, t * 4.5, seed=seed) * wobble
            # Subtle longitudinal bark fissures on rough bark logs
            bark = (math.sin(ang * 7.0 + t * 5.0 + seed * 0.7) * 0.0045) if wobble >= 0.011 else 0.0
            r_loc = max(0.01, base_r + (n_rad + bark) * chamfer)
            pt = center + (u_ax * ca + v_ax * sa) * r_loc
            ring.append(bm.verts.new(pt))
        rings.append(ring)
        ring_ts.append(t)

    created_faces: List[bmesh.types.BMFace] = []
    # Side quads
    for ri in range(len(rings) - 1):
        r0 = rings[ri]
        r1 = rings[ri + 1]
        v0_uv = ring_ts[ri] * length * uv_scale[1] + v_off
        v1_uv = ring_ts[ri + 1] * length * uv_scale[1] + v_off
        is_chamfer = (ri == 0 or ri == len(rings) - 2)
        for j in range(segs_u):
            jn = (j + 1) % segs_u
            f = bm.faces.new((r0[j], r0[jn], r1[jn], r1[j]))
            f.smooth = not is_chamfer
            u0_uv = (j / segs_u) * circ * uv_scale[0] + u_off
            u1_uv = ((j + 1) / segs_u) * circ * uv_scale[0] + u_off
            uvs_q = [(u0_uv, v0_uv), (u1_uv, v0_uv), (u1_uv, v1_uv), (u0_uv, v1_uv)]
            for loop, uv_val in zip(f.loops, uvs_q):
                loop[uv_layer].uv = uv_val
                loop[col_layer] = (*tint, 1.0)
            created_faces.append(f)

    # End caps with center vertex for clean fan & UV
    for end_idx, (ring_verts, flip) in enumerate(((rings[0], True), (rings[-1], False))):
        c_pos = sum((v.co for v in ring_verts), Vector((0.0, 0.0, 0.0))) / len(ring_verts)
        c_vert = bm.verts.new(c_pos)
        for j in range(segs_u):
            jn = (j + 1) % segs_u
            verts_tri = (c_vert, ring_verts[jn], ring_verts[j]) if flip else (c_vert, ring_verts[j], ring_verts[jn])
            f = bm.faces.new(verts_tri)
            f.smooth = False
            for loop in f.loops:
                rel = loop.vert.co - c_pos
                loop[uv_layer].uv = (0.5 + rel.dot(u_ax) * 0.9, 0.5 + rel.dot(v_ax) * 0.9)
                loop[col_layer] = (tint[0] * 0.88, tint[1] * 0.88, tint[2] * 0.88, 1.0)
            created_faces.append(f)

    bmesh.ops.recalc_face_normals(bm, faces=created_faces)
    return created_faces


def add_beveled_timber(
    bm: bmesh.types.BMesh,
    center: Sequence[float],
    size_xyz: Sequence[float],
    bevel_w: float = 0.018,
    segs: int = 2,
    rot_euler: Sequence[float] = (0.0, 0.0, 0.0),
    uv_scale: float = 0.35,
    grain_axis: str = "x",
    tint: Tuple[float, float, float] = (1.0, 1.0, 1.0),
    noise_amp: float = 0.004,
    seed: int = 0,
) -> List[bmesh.types.BMFace]:
    """Create a chamfered/beveled timber plank or beam with grain-aligned UVs & organic wear."""
    uv_layer, col_layer = ensure_uv_and_col_layers(bm)
    sx, sy, sz = size_xyz
    rot_m = Euler(rot_euler, "XYZ").to_matrix().to_4x4()
    trans_m = Matrix.Translation(Vector(center))
    xform = trans_m @ rot_m

    prev_faces = set(bm.faces)
    ret = bmesh.ops.create_cube(bm, size=1.0)
    verts: List[bmesh.types.BMVert] = ret["verts"]
    for v in verts:
        v.co.x *= sx
        v.co.y *= sy
        v.co.z *= sz
    edges = list({e for v in verts for e in v.link_edges})
    bmesh.ops.bevel(
        bm,
        geom=edges,
        offset=min(bevel_w, sx * 0.25, sy * 0.25, sz * 0.25),
        segments=segs,
        profile=0.5,
        affect="EDGES",
    )
    all_faces = [f for f in bm.faces if f not in prev_faces]
    all_verts = list({v for f in all_faces for v in f.verts})

    if noise_amp > 0.0:
        for v in all_verts:
            d = value_noise_3d(v.co.x * 3.1, v.co.y * 2.1, v.co.z * 3.1, seed=seed) * noise_amp
            v.co += Vector((d * 0.6, d * 0.3, d))

    # Transform to world BEFORE UV or compute UVs in local plank frame!
    # Computing UVs in local plank frame ensures tilted beams get exact grain-along-length UVs!
    if grain_axis == "y":
        ax_u, ax_v, ax_w = Vector((0, 1, 0)), Vector((1, 0, 0)), Vector((0, 0, 1))
    elif grain_axis == "z":
        ax_u, ax_v, ax_w = Vector((0, 0, 1)), Vector((1, 0, 0)), Vector((0, 1, 0))
    else:
        ax_u, ax_v, ax_w = Vector((1, 0, 0)), Vector((0, 1, 0)), Vector((0, 0, 1))

    rng = random.Random(seed)
    uv_off = (rng.uniform(0.0, 4.0), rng.uniform(0.0, 4.0))
    bmesh.ops.recalc_face_normals(bm, faces=all_faces)
    apply_box_uvs(all_faces, uv_layer, ax_u, ax_v, ax_w, scale_u=uv_scale, scale_v=uv_scale, offset=uv_off)
    for f in all_faces:
        f.smooth = False
        for loop in f.loops:
            loop[col_layer] = (*tint, 1.0)

    bmesh.ops.transform(bm, matrix=xform, verts=all_verts)
    bmesh.ops.recalc_face_normals(bm, faces=all_faces)
    return all_faces


def _waterline_Stone_tint(z: float, z_bottom: float, z_top: float, base_tone: float) -> Tuple[float, float, float]:
    """Blend mossy damp riverbed grime (0x3a3e34-like) up to dry weathered masonry stone."""
    wet_z = min(z_top - 0.8, max(z_bottom + 1.5, -3.4))
    t = max(0.0, min(1.0, (z - wet_z) / max(0.5, z_top - wet_z)))
    moss = (0.54 * base_tone, 0.58 * base_tone, 0.47 * base_tone)
    dry = (0.95 * base_tone, 0.92 * base_tone, 0.87 * base_tone)
    return (
        moss[0] + (dry[0] - moss[0]) * t,
        moss[1] + (dry[1] - moss[1]) * t,
        moss[2] + (dry[2] - moss[2]) * t,
    )


def add_stone_abutment(
    bm: bmesh.types.BMesh,
    center_x: float,
    y_front: float,
    y_back: float,
    z_top: float,
    z_bottom: float,
    width_front: float,
    width_back: float,
    wing_flare: float = 1.4,
    seed: int = 10,
) -> List[bmesh.types.BMFace]:
    """Build a smooth battered trapezoidal masonry headwall with flared 30-deg sloping wingwalls & coping."""
    uv_layer, col_layer = ensure_uv_and_col_layers(bm)
    all_faces: List[bmesh.types.BMFace] = []
    y_dir = 1.0 if y_back >= y_front else -1.0
    depth = abs(y_back - y_front)
    z_head_top = z_top - 0.12

    # 1. Continuous battered trapezoidal headwall grid (front battered face + top seat + sides + back)
    nx = 12
    nz = 10
    z_vals = [z_bottom + (z_head_top - z_bottom) * (iz / nz) for iz in range(nz + 1)]
    front_grid: List[List[bmesh.types.BMVert]] = []
    back_grid: List[List[bmesh.types.BMVert]] = []

    for iz, zv in enumerate(z_vals):
        tz = (zv - z_bottom) / max(0.1, z_head_top - z_bottom)  # 0 at bottom, 1 at top
        # Smooth trapezoidal batter: wider toward base & sloped forward toward channel
        hw = (width_front * 0.5) + (1.0 - tz) * (max(0.45, (width_back - width_front) * 0.5 + wing_flare * 0.45))
        batter_y = (1.0 - tz) * 0.72
        row_f: List[bmesh.types.BMVert] = []
        row_b: List[bmesh.types.BMVert] = []
        for ix in range(nx + 1):
            fx = -1.0 + 2.0 * (ix / nx)
            xv = center_x + fx * hw
            n_front = value_noise_3d(xv * 0.75, zv * 0.85, 1.0, seed=seed) * 0.032
            n_side = value_noise_3d(xv * 0.65, zv * 0.75, 4.0, seed=seed + 7) * 0.025
            yf = y_front - y_dir * (batter_y + n_front)
            yb = y_back + y_dir * 0.15
            row_f.append(bm.verts.new((xv + fx * n_side, yf, zv)))
            row_b.append(bm.verts.new((xv + fx * 0.08, yb, zv)))
        front_grid.append(row_f)
        back_grid.append(row_b)

    def _emit_quad(v0, v1, v2, v3, smooth_f: bool = False):
        f = bm.faces.new((v0, v1, v2, v3))
        f.smooth = smooth_f
        for loop in f.loops:
            co = loop.vert.co
            n = f.normal
            if abs(n.x) >= abs(n.y) and abs(n.x) >= abs(n.z):
                loop[uv_layer].uv = (co.y * 0.28, co.z * 0.28)
            elif abs(n.z) >= abs(n.y):
                loop[uv_layer].uv = (co.x * 0.28, co.y * 0.28)
            else:
                loop[uv_layer].uv = (co.x * 0.28, co.z * 0.28)
            tone = 0.96 + 0.06 * value_noise_3d(co.x * 0.5, co.y * 0.5, co.z * 0.5, seed=seed + 19)
            rgb = _waterline_Stone_tint(co.z, z_bottom, z_top, tone)
            loop[col_layer] = (*rgb, 1.0)
        all_faces.append(f)

    # Front & Back faces
    for iz in range(nz):
        for ix in range(nx):
            if y_dir > 0:
                _emit_quad(front_grid[iz][ix], front_grid[iz][ix + 1], front_grid[iz + 1][ix + 1], front_grid[iz + 1][ix], True)
                _emit_quad(back_grid[iz][ix + 1], back_grid[iz][ix], back_grid[iz + 1][ix], back_grid[iz + 1][ix + 1], False)
            else:
                _emit_quad(front_grid[iz][ix + 1], front_grid[iz][ix], front_grid[iz + 1][ix], front_grid[iz + 1][ix + 1], True)
                _emit_quad(back_grid[iz][ix], back_grid[iz][ix + 1], back_grid[iz + 1][ix + 1], back_grid[iz + 1][ix], False)
    # Left & Right sloped sides + Top seat + Bottom
    for iz in range(nz):
        if y_dir > 0:
            _emit_quad(back_grid[iz][0], front_grid[iz][0], front_grid[iz + 1][0], back_grid[iz + 1][0], True)
            _emit_quad(front_grid[iz][nx], back_grid[iz][nx], back_grid[iz + 1][nx], front_grid[iz + 1][nx], True)
        else:
            _emit_quad(front_grid[iz][0], back_grid[iz][0], back_grid[iz + 1][0], front_grid[iz + 1][0], True)
            _emit_quad(back_grid[iz][nx], front_grid[iz][nx], front_grid[iz + 1][nx], back_grid[iz + 1][nx], True)
    for ix in range(nx):
        if y_dir > 0:
            _emit_quad(front_grid[nz][ix], front_grid[nz][ix + 1], back_grid[nz][ix + 1], back_grid[nz][ix], False)
        else:
            _emit_quad(back_grid[nz][ix], back_grid[nz][ix + 1], front_grid[nz][ix + 1], front_grid[nz][ix], False)

    # 2. Dressed beveled stone coping cap slab along abutment seat top
    cap_y = y_front + y_dir * (depth * 0.48)
    cap_faces = add_beveled_timber(
        bm,
        center=(center_x, cap_y, z_head_top + 0.08),
        size_xyz=(width_front + 0.48, depth + 0.32, 0.18),
        bevel_w=0.045,
        segs=2,
        uv_scale=0.28,
        tint=(0.90, 0.87, 0.82),
        noise_amp=0.008,
        seed=seed + 999,
    )
    all_faces.extend(cap_faces)

    # 3. Flared ~30-degree angled sloping wingwalls integrated into headwall flanks
    wing_len = max(1.6, depth * 0.92)
    flare_ang = math.radians(28.0)
    for side_s in (-1.0, 1.0):
        # Wing runs from front corner diagonally outward & backward (staying inside y_back + 0.25m!)
        sx0 = center_x + side_s * (width_front * 0.5 - 0.15)
        sy0 = y_front + y_dir * 0.12
        dx_step = side_s * math.sin(flare_ang) * wing_len
        dy_step = y_dir * math.cos(flare_ang) * wing_len * 0.88
        n_w = 5
        n_wz = 7
        w_thick = 0.62
        in_grid: List[List[bmesh.types.BMVert]] = []
        out_grid: List[List[bmesh.types.BMVert]] = []
        # Tangent & outward normal in XY
        w_dir = Vector((dx_step, dy_step, 0.0)).normalized()
        w_norm = Vector((-w_dir.y * side_s * y_dir, w_dir.x * side_s * y_dir, 0.0)).normalized()
        if w_norm.x * side_s < 0:
            w_norm = -w_norm
        for iz in range(n_wz + 1):
            tz = iz / n_wz
            row_in: List[bmesh.types.BMVert] = []
            row_out: List[bmesh.types.BMVert] = []
            for iw in range(n_w + 1):
                tw = iw / n_w
                # Sloping wingwall crest drops from z_top down by 1.85m along its flared length
                top_local = z_top - tw * 1.85
                zv = z_bottom + (top_local - z_bottom) * tz
                batter_out = (1.0 - tz) * 0.42
                base_pt = Vector((sx0 + dx_step * tw, sy0 + dy_step * tw, zv))
                rel_n = value_noise_3d(base_pt.x * 0.8, base_pt.y * 0.8, zv * 0.8, seed=seed + 55) * 0.025
                p_in = base_pt - w_norm * (w_thick * 0.45)
                p_out = base_pt + w_norm * (w_thick * 0.55 + batter_out + rel_n)
                row_in.append(bm.verts.new(p_in))
                row_out.append(bm.verts.new(p_out))
            in_grid.append(row_in)
            out_grid.append(row_out)

        for iz in range(n_wz):
            for iw in range(n_w):
                _emit_quad(out_grid[iz][iw], out_grid[iz][iw + 1], out_grid[iz + 1][iw + 1], out_grid[iz + 1][iw], True)
                _emit_quad(in_grid[iz][iw + 1], in_grid[iz][iw], in_grid[iz + 1][iw], in_grid[iz + 1][iw + 1], False)
        for iw in range(n_w):
            _emit_quad(in_grid[n_wz][iw], in_grid[n_wz][iw + 1], out_grid[n_wz][iw + 1], out_grid[n_wz][iw], False)
        for iz in range(n_wz):
            _emit_quad(in_grid[iz][n_w], out_grid[iz][n_w], out_grid[iz + 1][n_w], in_grid[iz + 1][n_w], False)

    bmesh.ops.recalc_face_normals(bm, faces=all_faces)
    return all_faces


def add_iron_collar_and_bolts(
    bm: bmesh.types.BMesh,
    p0: Sequence[float],
    p1: Sequence[float],
    t_pos: float,
    log_r: float,
    width: float = 0.10,
    thickness: float = 0.022,
    bolts: int = 4,
    seed: int = 0,
) -> List[bmesh.types.BMFace]:
    """Create a forged steel strap collar around a log with protruding hexagonal bolt heads."""
    uv_layer, col_layer = ensure_uv_and_col_layers(bm)
    a, b = Vector(p0), Vector(p1)
    axis = (b - a)
    center = a.lerp(b, t_pos)
    u_ax, v_ax, w_ax = _orthonormal_frame(axis)
    faces: List[bmesh.types.BMFace] = []
    segs = 14
    r_in = log_r - 0.002
    r_out = log_r + thickness
    half_w = width * 0.5

    ring_in0: List[bmesh.types.BMVert] = []
    ring_in1: List[bmesh.types.BMVert] = []
    ring_out0: List[bmesh.types.BMVert] = []
    ring_out1: List[bmesh.types.BMVert] = []
    for j in range(segs):
        ang = 2.0 * math.pi * (j / segs)
        radial = u_ax * math.cos(ang) + v_ax * math.sin(ang)
        ring_in0.append(bm.verts.new(center - w_ax * half_w + radial * r_in))
        ring_in1.append(bm.verts.new(center + w_ax * half_w + radial * r_in))
        ring_out0.append(bm.verts.new(center - w_ax * half_w + radial * r_out))
        ring_out1.append(bm.verts.new(center + w_ax * half_w + radial * r_out))

    for j in range(segs):
        jn = (j + 1) % segs
        for quad, sm in (
            ((ring_out0[j], ring_out0[jn], ring_out1[jn], ring_out1[j]), True),
            ((ring_out0[jn], ring_out0[j], ring_in0[j], ring_in0[jn]), False),
            ((ring_out1[j], ring_out1[jn], ring_in1[jn], ring_in1[j]), False),
        ):
            f = bm.faces.new(quad)
            f.smooth = sm
            for li, loop in enumerate(f.loops):
                loop[uv_layer].uv = ((j + (li % 2)) * 0.15, (li // 2) * 0.15)
                loop[col_layer] = (0.85, 0.85, 0.85, 1.0)
            faces.append(f)

    # Hex bolt heads seated on outer band
    rot_m = Matrix((u_ax, v_ax, w_ax)).transposed().to_4x4()
    for bi in range(bolts):
        ang = 2.0 * math.pi * (bi / bolts) + 0.35
        radial = u_ax * math.cos(ang) + v_ax * math.sin(ang)
        b_center = center + radial * (r_out + 0.016)
        # Align bolt axis along radial
        b_u, b_v, b_w = _orthonormal_frame(radial)
        b_mat = Matrix.Translation(b_center) @ Matrix((b_u, b_v, b_w)).transposed().to_4x4()
        res = bmesh.ops.create_cone(
            bm,
            cap_ends=True,
            cap_tris=False,
            segments=6,
            radius1=0.026,
            radius2=0.024,
            depth=0.036,
            matrix=b_mat,
        )
        b_verts = res["verts"]
        b_faces = list({f for v in b_verts for f in v.link_faces})
        for f in b_faces:
            f.smooth = False
            for loop in f.loops:
                loop[uv_layer].uv = (0.25 + loop.vert.co.x * 0.5, 0.25 + loop.vert.co.y * 0.5)
                loop[col_layer] = (0.75, 0.75, 0.78, 1.0)
        faces.extend(b_faces)

    bmesh.ops.recalc_face_normals(bm, faces=faces)
    return faces


def add_gusset_plate(
    bm: bmesh.types.BMesh,
    center: Sequence[float],
    size_xyz: Sequence[float],
    rot_euler: Sequence[float] = (0.0, 0.0, 0.0),
    bolt_grid: Tuple[int, int] = (2, 2),
    bolt_axis: str = "x",
) -> List[bmesh.types.BMFace]:
    """Create a beveled structural steel gusset plate with raised hex bolt heads."""
    uv_layer, col_layer = ensure_uv_and_col_layers(bm)
    faces = add_beveled_timber(
        bm,
        center=center,
        size_xyz=size_xyz,
        bevel_w=0.008,
        segs=1,
        rot_euler=rot_euler,
        uv_scale=0.6,
        tint=(0.82, 0.82, 0.84),
        noise_amp=0.0,
    )
    rot_m = Euler(rot_euler, "XYZ").to_matrix()
    c_vec = Vector(center)
    sx, sy, sz = size_xyz
    nx, ny = bolt_grid
    for ix in range(nx):
        for iy in range(ny):
            fx = -0.30 + 0.60 * (ix / max(1, nx - 1)) if nx > 1 else 0.0
            fy = -0.30 + 0.60 * (iy / max(1, ny - 1)) if ny > 1 else 0.0
            if bolt_axis == "x":
                local_offsets = [Vector((sx * 0.5 + 0.016, fy * sy, fx * sz)), Vector((-sx * 0.5 - 0.016, fy * sy, fx * sz))]
                local_dir = Vector((1.0, 0.0, 0.0))
            elif bolt_axis == "y":
                local_offsets = [Vector((fx * sx, sy * 0.5 + 0.016, fy * sz)), Vector((fx * sx, -sy * 0.5 - 0.016, fy * sz))]
                local_dir = Vector((0.0, 1.0, 0.0))
            else:
                local_offsets = [Vector((fx * sx, fy * sy, sz * 0.5 + 0.016))]
                local_dir = Vector((0.0, 0.0, 1.0))
            w_dir = (rot_m @ local_dir).normalized()
            bu, bv, bw = _orthonormal_frame(w_dir)
            for off in local_offsets:
                pos = c_vec + (rot_m @ off)
                mat = Matrix.Translation(pos) @ Matrix((bu, bv, bw)).transposed().to_4x4()
                res = bmesh.ops.create_cone(
                    bm, cap_ends=True, cap_tris=False, segments=6, radius1=0.028, radius2=0.025, depth=0.032, matrix=mat
                )
                bf = list({f for v in res["verts"] for f in v.link_faces})
                for f in bf:
                    f.smooth = False
                    for loop in f.loops:
                        loop[uv_layer].uv = (0.3, 0.3)
                        loop[col_layer] = (0.72, 0.72, 0.75, 1.0)
                faces.extend(bf)
    return faces


def add_sculpted_tire(
    bm: bmesh.types.BMesh,
    center: Sequence[float],
    outer_r: float = 0.52,
    tube_r: float = 0.165,
    rot_euler: Sequence[float] = (0.0, 0.0, 0.0),
    segs_major: int = 22,
    segs_minor: int = 12,
    tint: Tuple[float, float, float] = (0.88, 0.88, 0.90),
) -> List[bmesh.types.BMFace]:
    """Build a realistic treaded truck tire crash-cushion torus."""
    uv_layer, col_layer = ensure_uv_and_col_layers(bm)
    major_r = outer_r - tube_r
    rot_m = Euler(rot_euler, "XYZ").to_matrix()
    c_vec = Vector(center)
    verts_grid: List[List[bmesh.types.BMVert]] = []
    for i in range(segs_major):
        theta = 2.0 * math.pi * (i / segs_major)
        ct, st = math.cos(theta), math.sin(theta)
        ring: List[bmesh.types.BMVert] = []
        for j in range(segs_minor):
            phi = 2.0 * math.pi * (j / segs_minor)
            cp, sp = math.cos(phi), math.sin(phi)
            # Subtle tread lug bump on outer shoulder (cp > 0.35)
            lug = 0.012 * max(0.0, cp - 0.35) * math.cos(theta * 18.0)
            rr = major_r + (tube_r + lug) * cp
            local = Vector((rr * ct, rr * st, (tube_r * 1.12) * sp))
            ring.append(bm.verts.new(c_vec + rot_m @ local))
        verts_grid.append(ring)

    faces: List[bmesh.types.BMFace] = []
    for i in range(segs_major):
        inext = (i + 1) % segs_major
        r0 = verts_grid[i]
        r1 = verts_grid[inext]
        for j in range(segs_minor):
            jnext = (j + 1) % segs_minor
            f = bm.faces.new((r0[j], r1[j], r1[jnext], r0[jnext]))
            f.smooth = True
            u0, u1 = (i / segs_major) * 3.0, ((i + 1) / segs_major) * 3.0
            v0, v1 = (j / segs_minor) * 1.5, ((j + 1) / segs_minor) * 1.5
            for loop, uv in zip(f.loops, ((u0, v0), (u1, v0), (u1, v1), (u0, v1))):
                loop[uv_layer].uv = uv
                loop[col_layer] = (*tint, 1.0)
            faces.append(f)

    bmesh.ops.recalc_face_normals(bm, faces=faces)
    return faces


def add_sculpted_boulder(
    bm: bmesh.types.BMesh,
    center: Sequence[float],
    radii_xyz: Sequence[float] = (0.65, 0.55, 0.44),
    rot_euler: Sequence[float] = (0.0, 0.0, 0.0),
    tint: Tuple[float, float, float] = (0.90, 0.88, 0.84),
    seed: int = 0,
) -> List[bmesh.types.BMFace]:
    """Build a sculpted craggy river/quarry boulder with triplanar UVs & moss base tint."""
    uv_layer, col_layer = ensure_uv_and_col_layers(bm)
    prev_faces = set(bm.faces)
    res = bmesh.ops.create_icosphere(bm, subdivisions=2, radius=1.0)
    verts: List[bmesh.types.BMVert] = res["verts"]
    rx, ry, rz = radii_xyz
    rot_m = Euler(rot_euler, "XYZ").to_matrix().to_4x4()
    trans_m = Matrix.Translation(Vector(center))
    xform = trans_m @ rot_m

    for v in verts:
        p = v.co
        n1 = value_noise_3d(p.x * 1.9 + 3.1, p.y * 1.9, p.z * 1.9, seed=seed)
        n2 = abs(value_noise_3d(p.x * 3.8, p.y * 3.8 + 1.7, p.z * 3.8, seed=seed + 13))
        disp = 1.0 + n1 * 0.24 - n2 * 0.22
        v.co.x *= rx * disp
        v.co.y *= ry * disp
        # Slightly flatten underside so boulder beds solidly
        flat_z = v.co.z if v.co.z > -0.45 else -0.45 + (v.co.z + 0.45) * 0.40
        v.co.z = flat_z * rz * disp

    faces = [f for f in bm.faces if f not in prev_faces]
    bmesh.ops.transform(bm, matrix=xform, verts=verts)
    bmesh.ops.recalc_face_normals(bm, faces=faces)

    cz = center[2]
    for f in faces:
        f.smooth = True
        n = f.normal
        for loop in f.loops:
            co = loop.vert.co
            if abs(n.x) >= abs(n.y) and abs(n.x) >= abs(n.z):
                loop[uv_layer].uv = (co.y * 0.38, co.z * 0.38)
            elif abs(n.z) >= abs(n.y):
                loop[uv_layer].uv = (co.x * 0.38, co.y * 0.38)
            else:
                loop[uv_layer].uv = (co.x * 0.38, co.z * 0.38)
            moss_f = 0.68 if (co.z < cz - rz * 0.15 or co.z < -3.0) else 1.0
            loop[col_layer] = (tint[0] * moss_f, tint[1] * (moss_f * 1.04 if moss_f < 1.0 else 1.0), tint[2] * (moss_f * 0.90 if moss_f < 1.0 else 1.0), 1.0)
    return faces


def add_riprap_cluster(
    bm: bmesh.types.BMesh,
    center: Sequence[float],
    spread_xyz: Sequence[float] = (2.4, 1.2, 0.7),
    count: int = 12,
    min_r: float = 0.32,
    max_r: float = 0.72,
    z_floor: Optional[float] = None,
    seed: int = 0,
) -> List[bmesh.types.BMFace]:
    """Scatter organic clustered riprap boulders around abutment wing toes or cribs."""
    rng = random.Random(seed)
    all_faces: List[bmesh.types.BMFace] = []
    cx, cy, cz = center
    sx, sy, sz = spread_xyz
    for i in range(count):
        bx = cx + rng.uniform(-0.5, 0.5) * sx
        by = cy + rng.uniform(-0.5, 0.5) * sy
        bz = cz + rng.uniform(-0.4, 0.4) * sz
        if z_floor is not None:
            bz = max(z_floor, bz)
        r0 = rng.uniform(min_r, max_r)
        radii = (r0 * rng.uniform(0.85, 1.35), r0 * rng.uniform(0.80, 1.25), r0 * rng.uniform(0.62, 0.92))
        rot = (rng.uniform(-0.4, 0.4), rng.uniform(-0.4, 0.4), rng.uniform(0.0, math.tau))
        tone = rng.uniform(0.76, 0.98)
        all_faces.extend(
            add_sculpted_boulder(
                bm,
                center=(bx, by, bz),
                radii_xyz=radii,
                rot_euler=rot,
                tint=(tone, tone * 0.98, tone * 0.93),
                seed=seed + i * 29,
            )
        )
    return all_faces


def add_ribbed_steel_plate(
    bm: bmesh.types.BMesh,
    center: Sequence[float],
    size_xyz: Sequence[float],
    rot_euler: Sequence[float] = (0.0, 0.0, 0.0),
    n_ribs: int = 6,
    rib_axis: str = "x",
    tint: Tuple[float, float, float] = (0.84, 0.80, 0.76),
    seed: int = 0,
) -> List[bmesh.types.BMFace]:
    """Build a heavy weathered contractor ribbed steel road-crossing plate with anchor bolts."""
    uv_layer, col_layer = ensure_uv_and_col_layers(bm)
    faces = add_beveled_timber(
        bm,
        center=center,
        size_xyz=size_xyz,
        bevel_w=min(0.020, size_xyz[2] * 0.35),
        segs=2,
        rot_euler=rot_euler,
        uv_scale=0.45,
        tint=tint,
        noise_amp=0.002,
        seed=seed,
    )
    sx, sy, sz = size_xyz
    rot_m = Euler(rot_euler, "XYZ").to_matrix()
    c_vec = Vector(center)
    # Top raised anti-slip steel traction ribs
    for ri in range(n_ribs):
        frac = -0.40 + 0.80 * (ri / max(1, n_ribs - 1)) if n_ribs > 1 else 0.0
        if rib_axis == "x":
            local_pos = Vector((0.0, frac * sy, sz * 0.5 + 0.005))
            r_size = (sx * 0.92, 0.042, 0.014)
        else:
            local_pos = Vector((frac * sx, 0.0, sz * 0.5 + 0.005))
            r_size = (0.042, sy * 0.92, 0.014)
        faces.extend(
            add_beveled_timber(
                bm,
                center=tuple(c_vec + rot_m @ local_pos),
                size_xyz=r_size,
                bevel_w=0.005,
                segs=1,
                rot_euler=rot_euler,
                uv_scale=0.6,
                tint=(tint[0] * 0.90, tint[1] * 0.90, tint[2] * 0.90),
                noise_amp=0.0,
                seed=seed + 100 + ri,
            )
        )
    # Recessed anchor bolt clusters near plate corners
    w_dir = (rot_m @ Vector((0.0, 0.0, 1.0))).normalized()
    bu, bv, bw = _orthonormal_frame(w_dir)
    for bx_f in (-0.42, 0.42):
        for by_f in (-0.38, 0.38):
            pos = c_vec + rot_m @ Vector((bx_f * sx, by_f * sy, sz * 0.5 + 0.012))
            mat = Matrix.Translation(pos) @ Matrix((bu, bv, bw)).transposed().to_4x4()
            res = bmesh.ops.create_cone(
                bm, cap_ends=True, cap_tris=False, segments=6, radius1=0.026, radius2=0.022, depth=0.024, matrix=mat
            )
            bf = list({f for v in res["verts"] for f in v.link_faces})
            for f in bf:
                f.smooth = False
                for loop in f.loops:
                    loop[uv_layer].uv = (0.25, 0.25)
                    loop[col_layer] = (0.62, 0.58, 0.55, 1.0)
            faces.extend(bf)
    return faces


def add_jersey_barrier_segment(
    bm: bmesh.types.BMesh,
    center: Sequence[float],
    length_y: float = 2.92,
    rot_euler: Sequence[float] = (0.0, 0.0, 0.0),
    bot_w: float = 0.54,
    top_w: float = 0.18,
    height: float = 0.52,
    uv_scale: float = 0.32,
    tint: Tuple[float, float, float] = (0.88, 0.87, 0.84),
    seed: int = 0,
) -> List[bmesh.types.BMFace]:
    """Build a realistic sloped F-shape precast concrete roadside barrier segment (NOT a rectangle)."""
    uv_layer, col_layer = ensure_uv_and_col_layers(bm)
    rot_m = Euler(rot_euler, "XYZ").to_matrix().to_4x4()
    xform = Matrix.Translation(Vector(center)) @ rot_m
    half_y = length_y * 0.5
    chamfer_y = min(0.05, length_y * 0.04)

    # Sloped Jersey profile in XZ (local Z=0 is barrier foot base)
    prof_xz = [
        (-bot_w * 0.50, 0.0),
        (bot_w * 0.50, 0.0),
        (bot_w * 0.46, 0.09),
        (top_w * 0.72, 0.22),
        (top_w * 0.50, height),
        (-top_w * 0.50, height),
        (-top_w * 0.72, 0.22),
        (-bot_w * 0.46, 0.09),
    ]
    y_stations = [
        (-half_y, 0.94),
        (-half_y + chamfer_y, 1.0),
        (0.0, 1.0),
        (half_y - chamfer_y, 1.0),
        (half_y, 0.94),
    ]
    rings: List[List[bmesh.types.BMVert]] = []
    for yv, sc in y_stations:
        ring: List[bmesh.types.BMVert] = []
        for xv, zv in prof_xz:
            n = value_noise_3d(xv * 2.0, yv * 0.8, zv * 2.0, seed=seed) * 0.006
            pt = xform @ Vector((xv * sc + n, yv, max(0.0, (zv if zv > 0 else 0.0) * (1.0 if zv == 0 else sc) + n * 0.5)))
            ring.append(bm.verts.new(pt))
        rings.append(ring)

    faces: List[bmesh.types.BMFace] = []
    n_p = len(prof_xz)
    for si in range(len(rings) - 1):
        r0, r1 = rings[si], rings[si + 1]
        for pi in range(n_p):
            pn = (pi + 1) % n_p
            f = bm.faces.new((r0[pi], r0[pn], r1[pn], r1[pi]))
            f.smooth = False
            for loop in f.loops:
                co = loop.vert.co
                loop[uv_layer].uv = (co.y * uv_scale, (co.z + co.x) * uv_scale)
                # Ground-splash darkening along bottom apron
                h_rel = max(0.0, min(1.0, (co.z - (center[2] - 0.02)) / max(0.1, height)))
                grime = 0.72 + 0.28 * h_rel
                loop[col_layer] = (tint[0] * grime, tint[1] * grime, tint[2] * (grime * 0.96), 1.0)
            faces.append(f)
    # End caps
    for cap_ring, flip in ((rings[0], True), (rings[-1], False)):
        verts = list(reversed(cap_ring)) if flip else cap_ring
        f = bm.faces.new(verts)
        f.smooth = False
        for loop in f.loops:
            co = loop.vert.co
            loop[uv_layer].uv = (co.x * uv_scale, co.z * uv_scale)
            loop[col_layer] = (tint[0] * 0.84, tint[1] * 0.84, tint[2] * 0.82, 1.0)
        faces.append(f)

    bmesh.ops.recalc_face_normals(bm, faces=faces)
    return faces


def add_wheel_with_rim(
    bm_rubber: bmesh.types.BMesh,
    bm_metal: bmesh.types.BMesh,
    center: Sequence[float],
    outer_r: float = 0.49,
    tube_r: float = 0.16,
    rot_euler: Sequence[float] = (0.0, 0.0, 0.0),
    segs_major: int = 22,
    segs_minor: int = 12,
) -> None:
    """Build a realistic salvaged heavy-truck tire WITH recessed steel rim dish, hub cap & lug nuts."""
    add_sculpted_tire(
        bm_rubber,
        center=center,
        outer_r=outer_r,
        tube_r=tube_r,
        rot_euler=rot_euler,
        segs_major=segs_major,
        segs_minor=segs_minor,
        tint=(0.82, 0.82, 0.84),
    )
    uv_m, col_m = ensure_uv_and_col_layers(bm_metal)
    rot_m = Euler(rot_euler, "XYZ").to_matrix()
    c_vec = Vector(center)
    rim_r = max(0.14, outer_r - tube_r * 1.92)
    rim_mat = Matrix.Translation(c_vec) @ rot_m.to_4x4()
    # Main steel rim drum
    res_drum = bmesh.ops.create_cone(
        bm_metal, cap_ends=True, cap_tris=False, segments=14, radius1=rim_r, radius2=rim_r, depth=tube_r * 1.15, matrix=rim_mat
    )
    # Recessed center axle hub
    res_hub = bmesh.ops.create_cone(
        bm_metal, cap_ends=True, cap_tris=False, segments=10, radius1=rim_r * 0.42, radius2=rim_r * 0.36, depth=tube_r * 1.48, matrix=rim_mat
    )
    all_verts = list(res_drum["verts"]) + list(res_hub["verts"])
    # 6 lug studs on exposed front wheel face (local +Z and -Z)
    ax_z = (rot_m @ Vector((0.0, 0.0, 1.0))).normalized()
    bu, bv, bw = _orthonormal_frame(ax_z)
    lug_rot = Matrix((bu, bv, bw)).transposed().to_4x4()
    for li in range(6):
        ang = 2.0 * math.pi * (li / 6.0)
        lug_local = Vector((math.cos(ang) * rim_r * 0.65, math.sin(ang) * rim_r * 0.65, tube_r * 0.62))
        for sign_z in (-1.0, 1.0):
            lp = c_vec + rot_m @ Vector((lug_local.x, lug_local.y, sign_z * lug_local.z))
            l_mat = Matrix.Translation(lp) @ lug_rot
            rl = bmesh.ops.create_cone(bm_metal, cap_ends=True, cap_tris=False, segments=6, radius1=0.018, radius2=0.016, depth=0.032, matrix=l_mat)
            all_verts.extend(rl["verts"])

    m_faces = list({f for v in all_verts for f in v.link_faces})
    for f in m_faces:
        f.smooth = False
        for loop in f.loops:
            co = loop.vert.co
            loop[uv_m].uv = (co.x * 0.6, co.z * 0.6)
            loop[col_m] = (0.76, 0.72, 0.68, 1.0)


def add_chain_cable(
    bm: bmesh.types.BMesh,
    p0: Sequence[float],
    p1: Sequence[float],
    sag: float = 0.12,
    n_links: int = 12,
    radius: float = 0.022,
    seed: int = 0,
) -> List[bmesh.types.BMFace]:
    """Create a realistic sagging heavy-iron chain cable with alternating link shackles."""
    a, b = Vector(p0), Vector(p1)
    all_faces: List[bmesh.types.BMFace] = []
    pts: List[Vector] = []
    for i in range(n_links + 1):
        t = i / n_links
        pt = a.lerp(b, t)
        pt.z -= sag * math.sin(math.pi * t)
        pts.append(pt)
    for i in range(n_links):
        r_link = radius * (1.30 if (i % 2 == 0) else 0.90)
        all_faces.extend(
            add_organic_log(
                bm,
                tuple(pts[i]),
                tuple(pts[i + 1]),
                radius=r_link,
                segs_u=6,
                segs_v=2,
                wobble=0.002,
                taper=0.0,
                bevel_end=0.008,
                tint=(0.74, 0.68, 0.64),
                seed=seed + i,
            )
        )
    return all_faces


def add_terrain_grid_mesh(
    bm: bmesh.types.BMesh,
    xs: Sequence[float],
    ys: Sequence[float],
    height_fn: Callable[[float, float], float],
    uv_scale: float = 0.22,
    smooth: bool = True,
    skirt_z: Optional[float] = None,
    tint_fn: Optional[Callable[[float, float, float], Tuple[float, float, float]]] = None,
) -> List[bmesh.types.BMFace]:
    """Build a subdivided displaced terrain/gravel/berm surface with optional boundary skirt."""
    uv_layer, col_layer = ensure_uv_and_col_layers(bm)
    nx, ny = len(xs), len(ys)
    grid: List[List[bmesh.types.BMVert]] = []
    for y in ys:
        row: List[bmesh.types.BMVert] = []
        for x in xs:
            z = height_fn(x, y)
            row.append(bm.verts.new((x, y, z)))
        grid.append(row)

    faces: List[bmesh.types.BMFace] = []
    for iy in range(ny - 1):
        for ix in range(nx - 1):
            v00 = grid[iy][ix]
            v10 = grid[iy][ix + 1]
            v11 = grid[iy + 1][ix + 1]
            v01 = grid[iy + 1][ix]
            f = bm.faces.new((v00, v10, v11, v01))
            f.smooth = smooth
            for loop in f.loops:
                co = loop.vert.co
                loop[uv_layer].uv = (co.x * uv_scale, co.y * uv_scale)
                rgb = tint_fn(co.x, co.y, co.z) if tint_fn else (1.0, 1.0, 1.0)
                loop[col_layer] = (*rgb, 1.0)
            faces.append(f)

    if skirt_z is not None:
        # Build vertical boundary skirts along all 4 perimeter edges so mesh is closed/solid
        perimeter: List[Tuple[bmesh.types.BMVert, bmesh.types.BMVert]] = []
        for ix in range(nx - 1):
            perimeter.append((grid[0][ix + 1], grid[0][ix]))
            perimeter.append((grid[ny - 1][ix], grid[ny - 1][ix + 1]))
        for iy in range(ny - 1):
            perimeter.append((grid[iy][0], grid[iy + 1][0]))
            perimeter.append((grid[iy + 1][nx - 1], grid[iy][nx - 1]))
        for va, vb in perimeter:
            va_b = bm.verts.new((va.co.x, va.co.y, min(skirt_z, va.co.z - 0.05)))
            vb_b = bm.verts.new((vb.co.x, vb.co.y, min(skirt_z, vb.co.z - 0.05)))
            f = bm.faces.new((va, vb, vb_b, va_b))
            f.smooth = False
            for loop in f.loops:
                co = loop.vert.co
                loop[uv_layer].uv = ((co.x + co.y) * uv_scale, co.z * uv_scale)
                loop[col_layer] = (0.78, 0.78, 0.78, 1.0)
            faces.append(f)

    bmesh.ops.recalc_face_normals(bm, faces=faces)
    return faces


# ---------------------------------------------------------------------------
# PMG Vertex Extraction (Blender -> ETS2) with AO & Chunking
# ---------------------------------------------------------------------------

def _compute_split_normals(bm: bmesh.types.BMesh) -> Dict[int, Vector]:
    """Compute per-loop smooth/sharp normals in Blender space before triangulation."""
    bm.normal_update()
    loop_normals: Dict[int, Vector] = {}
    for f in bm.faces:
        fn = f.normal.copy()
        for loop in f.loops:
            if not f.smooth:
                loop_normals[loop.index] = fn
                continue
            acc = Vector((0.0, 0.0, 0.0))
            for lf in loop.vert.link_faces:
                if lf.smooth and lf.normal.dot(fn) > 0.35:
                    acc += lf.normal * lf.calc_area()
            if acc.length_squared < 1e-12:
                loop_normals[loop.index] = fn
            else:
                loop_normals[loop.index] = acc.normalized()
    return loop_normals


def bmesh_to_pmg_pieces(
    bm: bmesh.types.BMesh,
    mat_idx: int,
    use_tangents: bool = True,
    is_collision: bool = False,
    ao_fn: Optional[Callable[[Tuple[float, float, float]], float]] = None,
    max_verts_per_piece: int = 45000,
) -> List[codec.PmgPiece]:
    """Convert a BMesh into chunked ETS2 PmgPieces (Blender->ETS2 coords, uint16 safe)."""
    if len(bm.faces) == 0:
        return []

    work = bm.copy()
    uv_layer = work.loops.layers.uv.get("UVMap") or work.loops.layers.uv.new("UVMap")
    col_layer = work.loops.layers.color.get("Col")

    # Assign loop indices before triangulate so split normals track nicely
    work.verts.ensure_lookup_table()
    work.faces.ensure_lookup_table()
    loop_idx = 0
    for f in work.faces:
        for l in f.loops:
            l.index = loop_idx
            loop_idx += 1
    orig_normals = _compute_split_normals(work)

    # Save per-loop normal into a custom float layer so triangulate preserves exact split normals
    n_x = work.loops.layers.float.new("_nx")
    n_y = work.loops.layers.float.new("_ny")
    n_z = work.loops.layers.float.new("_nz")
    for f in work.faces:
        for l in f.loops:
            nv = orig_normals[l.index]
            l[n_x], l[n_y], l[n_z] = nv.x, nv.y, nv.z

    bmesh.ops.triangulate(work, faces=work.faces, quad_method="BEAUTY", ngon_method="BEAUTY")
    work.verts.ensure_lookup_table()
    work.faces.ensure_lookup_table()

    pieces: List[codec.PmgPiece] = []
    positions: List[Tuple[float, float, float]] = []
    normals: List[Tuple[float, float, float]] = []
    uvs: List[Tuple[float, float]] = []
    colors: List[Tuple[int, int, int, int]] = []
    indices: List[int] = []
    vert_cache: Dict[tuple, int] = {}

    def flush_piece():
        nonlocal positions, normals, uvs, colors, indices, vert_cache
        if not indices:
            return
        pieces.append(
            codec.PmgPiece.from_mesh(
                mat_idx=mat_idx,
                positions=positions,
                normals=normals,
                indices=indices,
                uvs=None if is_collision else uvs,
                colors=colors,
                use_tangents=(use_tangents and not is_collision),
                is_collision=is_collision,
            )
        )
        positions, normals, uvs, colors, indices = [], [], [], [], []
        vert_cache = {}

    for f in work.faces:
        if len(f.loops) != 3:
            continue
        if len(positions) + 3 > max_verts_per_piece:
            flush_piece()
        tri_indices: List[int] = []
        for l in f.loops:
            co_bl = l.vert.co
            p_ets = codec.blender_to_ets2_pos((co_bl.x, co_bl.y, co_bl.z))
            n_ets = codec.blender_to_ets2_dir((l[n_x], l[n_y], l[n_z]))
            if is_collision:
                uv_val = (0.0, 0.0)
                col_val = (0, 0, 0, 255)
            else:
                uv_raw = l[uv_layer].uv
                # Flip V for DDS/TOBJ top-left origin vs Blender bottom-left V
                uv_val = (float(uv_raw.x), 1.0 - float(uv_raw.y))
                ao = ao_fn(p_ets) if ao_fn else 1.0
                if col_layer is not None:
                    c4 = l[col_layer]
                    # ETS2 uses 2x color multiplier -> 128 = 1.0x neutral
                    cr = max(32, min(160, int(round(c4[0] * ao * 128.0))))
                    cg = max(32, min(160, int(round(c4[1] * ao * 128.0))))
                    cb = max(32, min(160, int(round(c4[2] * ao * 128.0))))
                else:
                    v8 = max(32, min(160, int(round(ao * 128.0))))
                    cr = cg = cb = v8
                col_val = (cr, cg, cb, 255)

            key = (
                l.vert.index,
                round(n_ets[0], 3),
                round(n_ets[1], 3),
                round(n_ets[2], 3),
                round(uv_val[0], 4),
                round(uv_val[1], 4),
                col_val,
            )
            idx = vert_cache.get(key)
            if idx is None:
                idx = len(positions)
                vert_cache[key] = idx
                positions.append(p_ets)
                normals.append(n_ets)
                uvs.append(uv_val)
                colors.append(col_val)
            tri_indices.append(idx)
        indices.extend(tri_indices)

    flush_piece()
    work.free()
    return pieces


# ---------------------------------------------------------------------------
# Blender Eevee Preview Materials & Multi-Angle Rendering
# ---------------------------------------------------------------------------

def _make_blender_preview_material(name: str, mode: str) -> bpy.types.Material:
    """Create rich multi-scale procedural Blender 5.3 PBR material reflecting authentic ETS2 base textures."""
    mat = bpy.data.materials.new(name=f"prev_{name}")
    mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()

    out = nt.nodes.new("ShaderNodeOutputMaterial")
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])

    tex_coord = nt.nodes.new("ShaderNodeTexCoord")
    attr_col = nt.nodes.new("ShaderNodeAttribute")
    attr_col.attribute_name = "Col"

    mix_col = nt.nodes.new("ShaderNodeMix")
    mix_col.data_type = "RGBA"
    mix_col.blend_type = "MULTIPLY"
    mix_col.inputs["Factor"].default_value = 0.92
    in_a = next(s for s in mix_col.inputs if s.name == "A" and s.type == "RGBA")
    in_b = next(s for s in mix_col.inputs if s.name == "B" and s.type == "RGBA")
    out_rgba = next(s for s in mix_col.outputs if s.name == "Result" and s.type == "RGBA")

    bump = nt.nodes.new("ShaderNodeBump")
    bump.inputs["Distance"].default_value = 0.035
    nt.links.new(bump.outputs["Normal"], bsdf.inputs["Normal"])

    def set_rough_spec(rough: float, metal: float = 0.0, spec: float = 0.25, bump_str: float = 0.35, bump_dist: float = 0.035):
        bsdf.inputs["Roughness"].default_value = rough
        bsdf.inputs["Metallic"].default_value = metal
        bsdf.inputs["Specular IOR Level"].default_value = spec
        bump.inputs["Strength"].default_value = bump_str
        bump.inputs["Distance"].default_value = bump_dist

    if mode in ("wood_planks", "wood_logs", "wood_peeled", "wood_dark"):
        mapping = nt.nodes.new("ShaderNodeMapping")
        # Stretch procedural noise strongly along wood grain (U axis)
        mapping.inputs["Scale"].default_value = (1.0, 9.5, 1.0) if mode != "wood_logs" else (7.5, 1.2, 1.0)
        nt.links.new(tex_coord.outputs["UV"], mapping.inputs["Vector"])

        noise_grain = nt.nodes.new("ShaderNodeTexNoise")
        noise_grain.inputs["Scale"].default_value = 8.0 if mode != "wood_logs" else 5.5
        noise_grain.inputs["Detail"].default_value = 12.0
        noise_grain.inputs["Roughness"].default_value = 0.72
        noise_grain.inputs["Distortion"].default_value = 0.85 if mode != "wood_logs" else 1.4
        nt.links.new(mapping.outputs["Vector"], noise_grain.inputs["Vector"])

        wave = nt.nodes.new("ShaderNodeTexWave")
        wave.wave_type = "BANDS"
        wave.bands_direction = "Y" if mode != "wood_logs" else "X"
        wave.inputs["Scale"].default_value = 7.0 if mode == "wood_planks" else 4.5
        wave.inputs["Distortion"].default_value = 4.5 if mode != "wood_logs" else 8.5
        wave.inputs["Detail"].default_value = 8.0
        nt.links.new(mapping.outputs["Vector"], wave.inputs["Vector"])

        mix_f = nt.nodes.new("ShaderNodeMix")
        mix_f.data_type = "FLOAT"
        mix_f.inputs["Factor"].default_value = 0.52
        nt.links.new(wave.outputs["Fac"], next(s for s in mix_f.inputs if s.name == "A" and s.type == "VALUE"))
        nt.links.new(noise_grain.outputs["Fac"], next(s for s in mix_f.inputs if s.name == "B" and s.type == "VALUE"))
        res_f = next(s for s in mix_f.outputs if s.name == "Result" and s.type == "VALUE")

        ramp = nt.nodes.new("ShaderNodeValToRGB")
        palettes = {
            "wood_planks": ((0.13, 0.085, 0.05, 1.0), (0.31, 0.21, 0.125, 1.0)),
            "wood_logs": ((0.09, 0.06, 0.04, 1.0), (0.24, 0.16, 0.10, 1.0)),
            "wood_peeled": ((0.18, 0.12, 0.065, 1.0), (0.38, 0.27, 0.15, 1.0)),
            "wood_dark": ((0.055, 0.04, 0.03, 1.0), (0.14, 0.10, 0.07, 1.0)),
        }
        c0, c1 = palettes[mode]
        ramp.color_ramp.elements[0].position = 0.28
        ramp.color_ramp.elements[0].color = c0
        ramp.color_ramp.elements[1].position = 0.72
        ramp.color_ramp.elements[1].color = c1
        nt.links.new(res_f, ramp.inputs["Fac"])
        nt.links.new(ramp.outputs["Color"], in_a)
        nt.links.new(attr_col.outputs["Color"], in_b)
        nt.links.new(out_rgba, bsdf.inputs["Base Color"])
        nt.links.new(res_f, bump.inputs["Height"])
        set_rough_spec(
            0.88 if mode != "wood_logs" else 0.95,
            0.0,
            0.18,
            0.48 if mode != "wood_logs" else 0.70,
            0.03 if mode != "wood_logs" else 0.05,
        )

    elif mode in ("stone_masonry", "rock_riprap"):
        vor = nt.nodes.new("ShaderNodeTexVoronoi")
        vor.feature = "DISTANCE_TO_EDGE" if mode == "stone_masonry" else "F1"
        vor.inputs["Scale"].default_value = 3.6 if mode == "stone_masonry" else 2.8
        nt.links.new(tex_coord.outputs["Object"], vor.inputs["Vector"])

        noise = nt.nodes.new("ShaderNodeTexNoise")
        noise.inputs["Scale"].default_value = 12.0 if mode == "stone_masonry" else 8.5
        noise.inputs["Detail"].default_value = 12.0
        noise.inputs["Roughness"].default_value = 0.78
        nt.links.new(tex_coord.outputs["Object"], noise.inputs["Vector"])

        mix_f = nt.nodes.new("ShaderNodeMix")
        mix_f.data_type = "FLOAT"
        mix_f.inputs["Factor"].default_value = 0.55
        nt.links.new(vor.outputs["Distance"], next(s for s in mix_f.inputs if s.name == "A" and s.type == "VALUE"))
        nt.links.new(noise.outputs["Fac"], next(s for s in mix_f.inputs if s.name == "B" and s.type == "VALUE"))
        res_f = next(s for s in mix_f.outputs if s.name == "Result" and s.type == "VALUE")

        ramp = nt.nodes.new("ShaderNodeValToRGB")
        ramp.color_ramp.elements[0].position = 0.25
        ramp.color_ramp.elements[0].color = (0.11, 0.105, 0.095, 1.0) if mode == "stone_masonry" else (0.09, 0.088, 0.082, 1.0)
        ramp.color_ramp.elements[1].position = 0.72
        ramp.color_ramp.elements[1].color = (0.31, 0.29, 0.25, 1.0) if mode == "stone_masonry" else (0.28, 0.26, 0.23, 1.0)
        nt.links.new(res_f, ramp.inputs["Fac"])
        nt.links.new(ramp.outputs["Color"], in_a)
        nt.links.new(attr_col.outputs["Color"], in_b)
        nt.links.new(out_rgba, bsdf.inputs["Base Color"])
        nt.links.new(res_f, bump.inputs["Height"])
        set_rough_spec(0.90, 0.0, 0.20, 0.65, 0.045)

    elif mode == "metal_iron":
        noise = nt.nodes.new("ShaderNodeTexNoise")
        noise.inputs["Scale"].default_value = 9.5
        noise.inputs["Detail"].default_value = 10.0
        noise.inputs["Roughness"].default_value = 0.75
        nt.links.new(tex_coord.outputs["Object"], noise.inputs["Vector"])
        ramp = nt.nodes.new("ShaderNodeValToRGB")
        ramp.color_ramp.elements[0].position = 0.34
        ramp.color_ramp.elements[0].color = (0.17, 0.068, 0.032, 1.0)  # deep oxidized iron rust
        ramp.color_ramp.elements[1].position = 0.68
        ramp.color_ramp.elements[1].color = (0.085, 0.082, 0.080, 1.0)  # dark mill-scale steel
        nt.links.new(noise.outputs["Fac"], ramp.inputs["Fac"])
        nt.links.new(ramp.outputs["Color"], in_a)
        nt.links.new(attr_col.outputs["Color"], in_b)
        nt.links.new(out_rgba, bsdf.inputs["Base Color"])
        nt.links.new(noise.outputs["Fac"], bump.inputs["Height"])
        set_rough_spec(0.68, 0.55, 0.40, 0.45, 0.025)

    elif mode in ("dirt_excavated", "gravel_arrestor"):
        vor = nt.nodes.new("ShaderNodeTexVoronoi")
        vor.feature = "F1"
        vor.inputs["Scale"].default_value = 28.0 if mode == "gravel_arrestor" else 16.0
        nt.links.new(tex_coord.outputs["Object"], vor.inputs["Vector"])

        noise = nt.nodes.new("ShaderNodeTexNoise")
        noise.inputs["Scale"].default_value = 7.5 if mode == "dirt_excavated" else 12.0
        noise.inputs["Detail"].default_value = 12.0
        noise.inputs["Roughness"].default_value = 0.85
        nt.links.new(tex_coord.outputs["Object"], noise.inputs["Vector"])

        mix_f = nt.nodes.new("ShaderNodeMix")
        mix_f.data_type = "FLOAT"
        mix_f.inputs["Factor"].default_value = 0.50
        nt.links.new(vor.outputs["Distance"], next(s for s in mix_f.inputs if s.name == "A" and s.type == "VALUE"))
        nt.links.new(noise.outputs["Fac"], next(s for s in mix_f.inputs if s.name == "B" and s.type == "VALUE"))
        res_f = next(s for s in mix_f.outputs if s.name == "Result" and s.type == "VALUE")

        ramp = nt.nodes.new("ShaderNodeValToRGB")
        ramp.color_ramp.elements[0].position = 0.30
        ramp.color_ramp.elements[1].position = 0.72
        if mode == "dirt_excavated":
            ramp.color_ramp.elements[0].color = (0.095, 0.068, 0.042, 1.0)
            ramp.color_ramp.elements[1].color = (0.26, 0.19, 0.115, 1.0)
        else:
            ramp.color_ramp.elements[0].color = (0.14, 0.125, 0.10, 1.0)
            ramp.color_ramp.elements[1].color = (0.36, 0.32, 0.27, 1.0)
        nt.links.new(res_f, ramp.inputs["Fac"])
        nt.links.new(ramp.outputs["Color"], in_a)
        nt.links.new(attr_col.outputs["Color"], in_b)
        nt.links.new(out_rgba, bsdf.inputs["Base Color"])
        nt.links.new(res_f, bump.inputs["Height"])
        set_rough_spec(0.94, 0.0, 0.15, 0.72, 0.045)

    elif mode in ("asphalt_cut", "concrete_curb"):
        vor = nt.nodes.new("ShaderNodeTexVoronoi")
        vor.inputs["Scale"].default_value = 42.0 if mode == "asphalt_cut" else 18.0
        nt.links.new(tex_coord.outputs["Object"], vor.inputs["Vector"])

        noise = nt.nodes.new("ShaderNodeTexNoise")
        noise.inputs["Scale"].default_value = 14.0 if mode == "asphalt_cut" else 7.0
        noise.inputs["Detail"].default_value = 12.0
        noise.inputs["Roughness"].default_value = 0.80
        nt.links.new(tex_coord.outputs["Object"], noise.inputs["Vector"])

        mix_f = nt.nodes.new("ShaderNodeMix")
        mix_f.data_type = "FLOAT"
        mix_f.inputs["Factor"].default_value = 0.45
        nt.links.new(vor.outputs["Distance"], next(s for s in mix_f.inputs if s.name == "A" and s.type == "VALUE"))
        nt.links.new(noise.outputs["Fac"], next(s for s in mix_f.inputs if s.name == "B" and s.type == "VALUE"))
        res_f = next(s for s in mix_f.outputs if s.name == "Result" and s.type == "VALUE")

        ramp = nt.nodes.new("ShaderNodeValToRGB")
        ramp.color_ramp.elements[0].position = 0.30
        ramp.color_ramp.elements[1].position = 0.72
        if mode == "asphalt_cut":
            ramp.color_ramp.elements[0].color = (0.032, 0.032, 0.036, 1.0)
            ramp.color_ramp.elements[1].color = (0.11, 0.11, 0.118, 1.0)
        else:
            ramp.color_ramp.elements[0].color = (0.18, 0.175, 0.165, 1.0)
            ramp.color_ramp.elements[1].color = (0.37, 0.355, 0.33, 1.0)
        nt.links.new(res_f, ramp.inputs["Fac"])
        nt.links.new(ramp.outputs["Color"], in_a)
        nt.links.new(attr_col.outputs["Color"], in_b)
        nt.links.new(out_rgba, bsdf.inputs["Base Color"])
        nt.links.new(res_f, bump.inputs["Height"])
        set_rough_spec(0.86 if mode == "asphalt_cut" else 0.82, 0.0, 0.20, 0.42, 0.03)

    elif mode == "chevron_stripe":
        wave = nt.nodes.new("ShaderNodeTexWave")
        wave.wave_type = "BANDS"
        wave.bands_direction = "DIAGONAL"
        wave.wave_profile = "SAW"
        wave.inputs["Scale"].default_value = 2.0
        wave.inputs["Distortion"].default_value = 0.0
        nt.links.new(tex_coord.outputs["UV"], wave.inputs["Vector"])
        ramp = nt.nodes.new("ShaderNodeValToRGB")
        ramp.color_ramp.interpolation = "CONSTANT"
        ramp.color_ramp.elements[0].color = (0.58, 0.05, 0.04, 1.0)
        e1 = ramp.color_ramp.elements[1]
        e1.position = 0.50
        e1.color = (0.76, 0.74, 0.70, 1.0)
        nt.links.new(wave.outputs["Fac"], ramp.inputs["Fac"])
        nt.links.new(ramp.outputs["Color"], in_a)
        nt.links.new(attr_col.outputs["Color"], in_b)
        nt.links.new(out_rgba, bsdf.inputs["Base Color"])
        set_rough_spec(0.55, 0.0, 0.30, 0.05, 0.01)

    elif mode == "tire_rubber":
        noise = nt.nodes.new("ShaderNodeTexNoise")
        noise.inputs["Scale"].default_value = 18.0
        noise.inputs["Detail"].default_value = 10.0
        nt.links.new(tex_coord.outputs["UV"], noise.inputs["Vector"])
        ramp = nt.nodes.new("ShaderNodeValToRGB")
        ramp.color_ramp.elements[0].color = (0.024, 0.024, 0.027, 1.0)
        ramp.color_ramp.elements[1].color = (0.075, 0.075, 0.080, 1.0)
        nt.links.new(noise.outputs["Fac"], ramp.inputs["Fac"])
        nt.links.new(ramp.outputs["Color"], in_a)
        nt.links.new(attr_col.outputs["Color"], in_b)
        nt.links.new(out_rgba, bsdf.inputs["Base Color"])
        nt.links.new(noise.outputs["Fac"], bump.inputs["Height"])
        set_rough_spec(0.86, 0.0, 0.16, 0.42, 0.025)

    return mat


def _build_preview_material_map() -> Dict[str, bpy.types.Material]:
    keys = (
        "wood_planks",
        "wood_logs",
        "wood_peeled",
        "wood_dark",
        "stone_masonry",
        "rock_riprap",
        "metal_iron",
        "asphalt_cut",
        "dirt_excavated",
        "gravel_arrestor",
        "concrete_curb",
        "chevron_stripe",
        "tire_rubber",
    )
    return {k: _make_blender_preview_material(k, k) for k in keys}


def reset_blender_scene() -> Dict[str, bpy.types.Material]:
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.render.engine = "BLENDER_EEVEE"
    scene.render.resolution_x = 1280
    scene.render.resolution_y = 800
    scene.render.resolution_percentage = 100
    scene.render.image_settings.file_format = "PNG"

    # European overcast diffused sky world
    world = bpy.data.worlds.new("TruckRoadSky")
    scene.world = world
    world.use_nodes = True
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs["Color"].default_value = (0.48, 0.55, 0.64, 1.0)
        bg.inputs["Strength"].default_value = 0.55

    # Low oblique afternoon sun to catch bevels, gravel mounds & wood relief + cool sky bounce
    sun_data = bpy.data.lights.new("SunKey", type="SUN")
    sun_data.energy = 2.45
    sun_data.angle = math.radians(3.5)
    sun_data.color = (1.0, 0.94, 0.85)
    sun_obj = bpy.data.objects.new("SunKey", sun_data)
    sun_obj.rotation_euler = Euler((math.radians(56), math.radians(-22), math.radians(42)), "XYZ")
    scene.collection.objects.link(sun_obj)

    fill_data = bpy.data.lights.new("SunFill", type="SUN")
    fill_data.energy = 0.62
    fill_data.angle = math.radians(8.0)
    fill_data.color = (0.72, 0.82, 0.96)
    fill_obj = bpy.data.objects.new("SunFill", fill_data)
    fill_obj.rotation_euler = Euler((math.radians(58), math.radians(24), math.radians(-140)), "XYZ")
    scene.collection.objects.link(fill_obj)

    return _build_preview_material_map()


def attach_bmesh_to_scene(name: str, bm: bmesh.types.BMesh, mat: bpy.types.Material) -> bpy.types.Object:
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    mesh.materials.append(mat)
    # Apply smooth flags cleanly; Blender 5 keeps loop smooth from bmesh
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    return obj


def render_asset_previews(
    preview_dir: Path,
    slug: str,
    cam_views: Sequence[Tuple[str, Tuple[float, float, float], Tuple[float, float, float]]],
) -> List[Path]:
    """Render multiple camera angles for an asset currently loaded in Blender scene."""
    preview_dir.mkdir(parents=True, exist_ok=True)
    scene = bpy.context.scene
    cam_data = bpy.data.cameras.new("PreviewCam")
    cam_data.lens = 35.0
    cam_data.clip_end = 500.0
    cam_obj = bpy.data.objects.new("PreviewCam", cam_data)
    scene.collection.objects.link(cam_obj)
    scene.camera = cam_obj

    rendered: List[Path] = []
    for suffix, cam_pos, target_pos in cam_views:
        cam_obj.location = Vector(cam_pos)
        direction = Vector(target_pos) - cam_obj.location
        cam_obj.rotation_euler = direction.to_track_quat("-Z", "Y").to_euler()
        out_png = preview_dir / f"{slug}_{suffix}.png"
        scene.render.filepath = str(out_png)
        bpy.ops.render.render(write_still=True)
        rendered.append(out_png)
    return rendered
