"""Self-contained Stage 1A SCS Binary Model Codec (.pmd v4, .pmg v0x15, .pmc v6, .mat) for TruckRoadMP.

Provides:
1. Lossless byte-for-byte parse/serialize round-trip on ETS 2 base `.pmd`, `.pmg`, and `.pmc` assets.
2. Mesh & collision compilation from Blender BMesh triangles with Lengyel tangent basis generation,
   `2.0x` vertex color packing, `eut2.none.rfx` PMG collision surfaces, and `.pmc` v6 Bullet hulls.
"""

from __future__ import annotations

import math
import re
import struct
from dataclasses import dataclass, field
from typing import Dict, List, Optional, Sequence, Tuple

ALPHA_BASE38 = "\x000123456789abcdefghijklmnopqrstuvwxyz_"

PMG_MAGIC_V15 = b"\x15gmP"

# Verified from base.scs:/material/material.db
MATERIAL_DB_IDS: Dict[str, int] = {
    "static": 0,
    "road": 1,
    "dirt": 3,
    "grass": 5,
    "road_dirt": 6,
    "metal": 9,
    "rubber": 10,
    "rumble_stripe": 11,
    "plastic": 12,
    "wood": 14,
    "road_smooth": 16,
    "road_coarse": 17,
    "gravel": 18,
    "concrete": 19,
}


def encode_token(name: str) -> int:
    """Encode an up-to-12-char lowercase identifier using SCS base-38 token packing."""
    if not name:
        return 0
    if len(name) > 12:
        raise ValueError(f"SCS token too long (>12 chars): {name!r}")
    val = 0
    mult = 1
    for ch in name.lower():
        idx = ALPHA_BASE38.find(ch)
        if idx <= 0:
            raise ValueError(f"Invalid SCS token character {ch!r} in {name!r}")
        val += idx * mult
        mult *= 38
    return val


def decode_token(tok: int) -> str:
    """Decode an SCS base-38 uint64 token back into a string."""
    if tok == 0:
        return ""
    chars: List[str] = []
    v = int(tok)
    while v > 0:
        rem = v % 38
        v //= 38
        chars.append(ALPHA_BASE38[rem] if rem < len(ALPHA_BASE38) else "?")
    return "".join(chars)


def blender_to_ets2_pos(v: Sequence[float]) -> Tuple[float, float, float]:
    """Convert Blender (X right, Y forward, Z up) to ETS 2 (X right, Y up, Z backward)."""
    return (float(v[0]), float(v[2]), -float(v[1]))


def blender_to_ets2_dir(v: Sequence[float]) -> Tuple[float, float, float]:
    """Convert a Blender unit direction/normal vector to ETS 2 local coordinates."""
    x, y, z = float(v[0]), float(v[2]), -float(v[1])
    ln = math.sqrt(x * x + y * y + z * z)
    if ln < 1e-12:
        return (0.0, 1.0, 0.0)
    return (x / ln, y / ln, z / ln)


# ---------------------------------------------------------------------------
# .mat Helpers
# ---------------------------------------------------------------------------

def format_mat_shadowonly() -> str:
    return 'effect : "eut2.shadowonly.rfx" {\n\tshadowmap_bias : 0.000000\n}\n'


def format_mat_collision(substance: str = "road") -> str:
    return f'effect : "eut2.none.rfx" {{\n\tsubstance : "{substance}"\n}}\n'


def format_mat_dif_spec(
    base_tobj: str,
    nmap_tobj: Optional[str] = None,
    diffuse: Tuple[float, float, float] = (1.0, 1.0, 1.0),
    specular: Tuple[float, float, float] = (0.12, 0.12, 0.12),
    shininess: float = 16.0,
    substance: Optional[str] = None,
) -> str:
    eff = "eut2.dif.spec.tsnmapuv.rfx" if nmap_tobj else "eut2.dif.spec.rfx"
    lines = [
        f'effect : "{eff}" {{',
        "\tadditional_ambient : 0.000000",
        f"\tdiffuse : {{ {diffuse[0]:.6f} , {diffuse[1]:.6f} , {diffuse[2]:.6f} }}",
        "\treflection : 0.000000",
        f"\tshininess : {shininess:.6f}",
        f"\tspecular : {{ {specular[0]:.6f} , {specular[1]:.6f} , {specular[2]:.6f} }}",
    ]
    if substance:
        lines.append(f'\tsubstance : "{substance}"')
    lines.extend([
        '\ttexture : "texture_base" {',
        f'\t\tsource : "{base_tobj}"',
        "\t\tsampler : default",
        "\t}",
    ])
    if nmap_tobj:
        lines.extend([
            '\ttexture : "texture_nmap" {',
            f'\t\tsource : "{nmap_tobj}"',
            "\t\tsampler : default",
            "\t}",
        ])
    lines.append("}")
    return "\n".join(lines) + "\n"


def parse_mat_info(text: str) -> Tuple[Optional[str], List[str]]:
    m_eff = re.search(r'(?:effect|material)\s*:\s*"([^"]+)"', text)
    eff = m_eff.group(1) if m_eff else None
    tobjs = re.findall(r'source\s*:\s*"([^"]+)"', text)
    return eff, tobjs


# ---------------------------------------------------------------------------
# .pmd (Prism Model Descriptor v4)
# ---------------------------------------------------------------------------

@dataclass
class PmdAttribLink:
    from_attrib: int
    to_attrib: int


@dataclass
class PmdAttribDef:
    name_token: int
    type_id: int
    offset: int


@dataclass
class PmdFile:
    version: int
    mat_count: int
    piece_count: int
    looks: List[int]
    variants: List[int]
    parts: List[PmdAttribLink]
    attribs: List[PmdAttribDef]
    attrib_val_size: int
    attrib_values_raw: bytes
    materials: List[List[str]]


def parse_pmd(data: bytes) -> PmdFile:
    (
        ver,
        mat_c,
        look_c,
        piece_c,
        var_c,
        part_c,
        attr_c,
        attr_val_sz,
        _mat_blk_sz,
        o_look,
        o_var,
        o_part,
        o_attr_val,
        o_attr,
        o_mat_off,
        _o_mat_str,
    ) = struct.unpack_from("<16I", data, 0)
    if ver != 4:
        raise ValueError(f"Unsupported PMD version {ver} (expected 4)")

    looks = list(struct.unpack_from(f"<{look_c}Q", data, o_look)) if look_c else []
    variants = list(struct.unpack_from(f"<{var_c}Q", data, o_var)) if var_c else []
    parts = [PmdAttribLink(*struct.unpack_from("<II", data, o_part + i * 8)) for i in range(part_c)]
    attribs = [PmdAttribDef(*struct.unpack_from("<QII", data, o_attr + i * 16)) for i in range(attr_c)]
    attrib_values_raw = data[o_attr_val:o_mat_off]

    flat_offs = struct.unpack_from(f"<{look_c * mat_c}I", data, o_mat_off) if look_c * mat_c else ()
    materials: List[List[str]] = []
    idx = 0
    for _ in range(look_c):
        row: List[str] = []
        for _ in range(mat_c):
            off = flat_offs[idx]
            idx += 1
            end = data.index(0, off)
            row.append(data[off:end].decode("utf-8"))
        materials.append(row)

    return PmdFile(
        version=ver,
        mat_count=mat_c,
        piece_count=piece_c,
        looks=looks,
        variants=variants,
        parts=parts,
        attribs=attribs,
        attrib_val_size=attr_val_sz,
        attrib_values_raw=attrib_values_raw,
        materials=materials,
    )


def serialize_pmd(pmd: PmdFile) -> bytes:
    look_c = len(pmd.looks)
    var_c = len(pmd.variants)
    part_c = len(pmd.parts)
    attr_c = len(pmd.attribs)

    o_look = 0x40
    o_var = o_look + look_c * 8
    o_part = o_var + var_c * 8
    o_attr = o_part + part_c * 8
    o_attr_val = o_attr + attr_c * 16
    o_mat_off = o_attr_val + len(pmd.attrib_values_raw)
    o_mat_str = o_mat_off + look_c * pmd.mat_count * 4

    mat_pool = bytearray()
    mat_str_offsets: Dict[str, int] = {}
    flat_offsets: List[int] = []
    for row in pmd.materials:
        for mpath in row:
            off = mat_str_offsets.get(mpath)
            if off is None:
                off = o_mat_str + len(mat_pool)
                mat_str_offsets[mpath] = off
                mat_pool.extend(mpath.encode("utf-8"))
                mat_pool.append(0)
            flat_offsets.append(off)

    out = bytearray(
        struct.pack(
            "<16I",
            pmd.version,
            pmd.mat_count,
            look_c,
            pmd.piece_count,
            var_c,
            part_c,
            attr_c,
            pmd.attrib_val_size,
            len(mat_pool),
            o_look,
            o_var,
            o_part,
            o_attr_val,
            o_attr,
            o_mat_off,
            o_mat_str,
        )
    )
    if look_c:
        out.extend(struct.pack(f"<{look_c}Q", *pmd.looks))
    if var_c:
        out.extend(struct.pack(f"<{var_c}Q", *pmd.variants))
    for p in pmd.parts:
        out.extend(struct.pack("<II", p.from_attrib, p.to_attrib))
    for a in pmd.attribs:
        out.extend(struct.pack("<QII", a.name_token, a.type_id, a.offset))
    out.extend(pmd.attrib_values_raw)
    if flat_offsets:
        out.extend(struct.pack(f"<{len(flat_offsets)}I", *flat_offsets))
    out.extend(mat_pool)
    return bytes(out)


# ---------------------------------------------------------------------------
# .pmg (Prism Model Geometry v0x15)
# ---------------------------------------------------------------------------

def _compute_bbox_stats(positions: Sequence[Tuple[float, float, float]]) -> Tuple[Tuple[float, float, float], float, Tuple[float, float, float], Tuple[float, float, float]]:
    if not positions:
        z = (0.0, 0.0, 0.0)
        return z, 0.0, z, z
    xs = [p[0] for p in positions]
    ys = [p[1] for p in positions]
    zs = [p[2] for p in positions]
    bmin = (min(xs), min(ys), min(zs))
    bmax = (max(xs), max(ys), max(zs))
    center = ((bmin[0] + bmax[0]) * 0.5, (bmin[1] + bmax[1]) * 0.5, (bmin[2] + bmax[2]) * 0.5)
    rad = max(
        math.sqrt((p[0] - center[0]) ** 2 + (p[1] - center[1]) ** 2 + (p[2] - center[2]) ** 2)
        for p in positions
    )
    return center, rad, bmin, bmax


def _pack_bbox(center: Tuple[float, float, float], rad: float, bmin: Tuple[float, float, float], bmax: Tuple[float, float, float]) -> bytes:
    return struct.pack("<3ff3f3f", center[0], center[1], center[2], rad, bmin[0], bmin[1], bmin[2], bmax[0], bmax[1], bmax[2])


def _compute_lengyel_tangents(
    positions: Sequence[Tuple[float, float, float]],
    normals: Sequence[Tuple[float, float, float]],
    uvs: Sequence[Tuple[float, float]],
    indices: Sequence[int],
) -> List[Tuple[float, float, float, float]]:
    n_verts = len(positions)
    tan1 = [[0.0, 0.0, 0.0] for _ in range(n_verts)]
    tan2 = [[0.0, 0.0, 0.0] for _ in range(n_verts)]

    for t in range(0, len(indices), 3):
        i0, i1, i2 = indices[t], indices[t + 1], indices[t + 2]
        x0, y0, z0 = positions[i0]
        x1, y1, z1 = positions[i1]
        x2, y2, z2 = positions[i2]
        u0, v0 = uvs[i0]
        u1, v1 = uvs[i1]
        u2, v2 = uvs[i2]

        dx1, dy1, dz1 = x1 - x0, y1 - y0, z1 - z0
        dx2, dy2, dz2 = x2 - x0, y2 - y0, z2 - z0
        du1, dv1 = u1 - u0, v1 - v0
        du2, dv2 = u2 - u0, v2 - v0
        det = du1 * dv2 - du2 * dv1
        if abs(det) < 1e-12:
            continue
        r = 1.0 / det
        sx, sy, sz = (dv2 * dx1 - dv1 * dx2) * r, (dv2 * dy1 - dv1 * dy2) * r, (dv2 * dz1 - dv1 * dz2) * r
        tx, ty, tz = (du1 * dx2 - du2 * dx1) * r, (du1 * dy2 - du2 * dy1) * r, (du1 * dz2 - du2 * dz1) * r
        for vi in (i0, i1, i2):
            tan1[vi][0] += sx
            tan1[vi][1] += sy
            tan1[vi][2] += sz
            tan2[vi][0] += tx
            tan2[vi][1] += ty
            tan2[vi][2] += tz

    out: List[Tuple[float, float, float, float]] = []
    for i in range(n_verts):
        nx, ny, nz = normals[i]
        tx, ty, tz = tan1[i]
        dot_nt = nx * tx + ny * ty + nz * tz
        ox, oy, oz = tx - nx * dot_nt, ty - ny * dot_nt, tz - nz * dot_nt
        ol = math.sqrt(ox * ox + oy * oy + oz * oz)
        if ol < 1e-8:
            # Stable fallback orthogonal to normal
            ax, ay, az = (1.0, 0.0, 0.0) if abs(nx) < 0.9 else (0.0, 1.0, 0.0)
            cx = ny * az - nz * ay
            cy = nz * ax - nx * az
            cz = nx * ay - ny * ax
            cl = math.sqrt(cx * cx + cy * cy + cz * cz) or 1.0
            out.append((cx / cl, cy / cl, cz / cl, 1.0))
        else:
            tx_n, ty_n, tz_n = ox / ol, oy / ol, oz / ol
            # Cross(n, t) dot tan2 gives handedness sign
            bx = ny * tz_n - nz * ty_n
            by = nz * tx_n - nx * tz_n
            bz = nx * ty_n - ny * tx_n
            w = -1.0 if (bx * tan2[i][0] + by * tan2[i][1] + bz * tan2[i][2]) < 0.0 else 1.0
            out.append((tx_n, ty_n, tz_n, w))
    return out


@dataclass
class PmgPart:
    name_token: int
    piece_count: int
    first_piece_idx: int
    locator_count: int = 0
    first_locator_idx: int = 0

    @property
    def name(self) -> str:
        return decode_token(self.name_token)


@dataclass
class PmgLocator:
    name_token: int
    pos_raw: bytes
    scale_raw: bytes
    rot_raw: bytes
    hookup_name: Optional[str] = None


@dataclass
class PmgPiece:
    edges: int
    verts: int
    uv_mask: int
    uv_count: int
    material_index: int
    bbox_raw: bytes
    vertex_stride: int
    rel_pos: int
    rel_nrm: int
    rel_uv: int
    rel_col: int
    rel_col2: int
    rel_tan: int
    rel_bone_idx: int
    rel_bone_weight: int
    vertex_data: bytes
    indices: Tuple[int, ...]

    @property
    def positions(self) -> List[Tuple[float, float, float]]:
        if self.rel_pos < 0:
            return []
        return [
            struct.unpack_from("<3f", self.vertex_data, i * self.vertex_stride + self.rel_pos)
            for i in range(self.verts)
        ]

    @property
    def normals(self) -> List[Tuple[float, float, float]]:
        if self.rel_nrm < 0:
            return []
        return [
            struct.unpack_from("<3f", self.vertex_data, i * self.vertex_stride + self.rel_nrm)
            for i in range(self.verts)
        ]

    @property
    def tangents(self) -> Optional[List[Tuple[float, float, float, float]]]:
        if self.rel_tan < 0:
            return None
        return [
            struct.unpack_from("<4f", self.vertex_data, i * self.vertex_stride + self.rel_tan)
            for i in range(self.verts)
        ]

    @classmethod
    def from_mesh(
        cls,
        mat_idx: int,
        positions: Sequence[Tuple[float, float, float]],
        normals: Sequence[Tuple[float, float, float]],
        indices: Sequence[int],
        uvs: Optional[Sequence[Tuple[float, float]]] = None,
        colors: Optional[Sequence[Tuple[int, int, int, int]]] = None,
        use_tangents: bool = False,
        is_collision: bool = False,
    ) -> PmgPiece:
        n_verts = len(positions)
        if n_verts == 0 or n_verts > 65535:
            raise ValueError(f"Piece vertex count out of uint16 range: {n_verts}")
        if colors is None:
            default_c = (0, 0, 0, 255) if is_collision else (128, 128, 128, 255)
            colors = [default_c] * n_verts

        center, rad, bmin, bmax = _compute_bbox_stats(positions)
        bbox_raw = _pack_bbox(center, rad, bmin, bmax)
        vbuf = bytearray()

        if is_collision or uvs is None:
            stride = 28
            uv_mask = 0xFFFFFFFF
            uv_count = 0
            rel_pos, rel_nrm, rel_col, rel_uv, rel_tan = 0, 12, 24, -1, -1
            for i in range(n_verts):
                px, py, pz = positions[i]
                nx, ny, nz = normals[i]
                r, g, b, a = colors[i]
                vbuf.extend(struct.pack("<6f4B", px, py, pz, nx, ny, nz, r, g, b, a))
        elif use_tangents:
            tans = _compute_lengyel_tangents(positions, normals, uvs, indices)
            stride = 52
            uv_mask = 0xFFFFFFF0
            uv_count = 1
            rel_pos, rel_nrm, rel_tan, rel_col, rel_uv = 0, 12, 24, 40, 44
            for i in range(n_verts):
                px, py, pz = positions[i]
                nx, ny, nz = normals[i]
                tx, ty, tz, tw = tans[i]
                r, g, b, a = colors[i]
                u, v = uvs[i]
                vbuf.extend(struct.pack("<10f4B2f", px, py, pz, nx, ny, nz, tx, ty, tz, tw, r, g, b, a, u, v))
        else:
            stride = 36
            uv_mask = 0xFFFFFFF0
            uv_count = 1
            rel_pos, rel_nrm, rel_col, rel_uv, rel_tan = 0, 12, 24, 28, -1
            for i in range(n_verts):
                px, py, pz = positions[i]
                nx, ny, nz = normals[i]
                r, g, b, a = colors[i]
                u, v = uvs[i]
                vbuf.extend(struct.pack("<6f4B2f", px, py, pz, nx, ny, nz, r, g, b, a, u, v))

        return cls(
            edges=len(indices),
            verts=n_verts,
            uv_mask=uv_mask,
            uv_count=uv_count,
            material_index=mat_idx,
            bbox_raw=bbox_raw,
            vertex_stride=stride,
            rel_pos=rel_pos,
            rel_nrm=rel_nrm,
            rel_uv=rel_uv,
            rel_col=rel_col,
            rel_col2=-1,
            rel_tan=rel_tan,
            rel_bone_idx=-1,
            rel_bone_weight=-1,
            vertex_data=bytes(vbuf),
            indices=tuple(int(i) for i in indices),
        )


@dataclass
class PmgFile:
    magic: bytes
    weight_width: int
    skeleton_meta_raw: bytes
    bbox_raw: bytes
    bones: List[bytes]
    parts: List[PmgPart]
    locators: List[PmgLocator]
    pieces: List[PmgPiece]

    @property
    def bb_center(self) -> Tuple[float, float, float]:
        return struct.unpack_from("<3f", self.bbox_raw, 0)

    @property
    def bb_radius(self) -> float:
        return struct.unpack_from("<f", self.bbox_raw, 12)[0]

    @property
    def bb_min(self) -> Tuple[float, float, float]:
        return struct.unpack_from("<3f", self.bbox_raw, 16)

    @property
    def bb_max(self) -> Tuple[float, float, float]:
        return struct.unpack_from("<3f", self.bbox_raw, 28)


def parse_pmg(data: bytes) -> PmgFile:
    magic, piece_c, part_c, bone_c, weight_w, loc_c = struct.unpack_from("<4s5I", data, 0)
    if magic != PMG_MAGIC_V15:
        raise ValueError(f"Unsupported PMG magic {magic!r}")
    skel_meta = data[0x18:0x20]
    bbox_raw = data[0x20:0x48]
    o_bone, o_part, o_loc, o_piece, o_str, _str_sz, o_vtx, _vtx_sz, _o_idx, _idx_sz = struct.unpack_from("<10I", data, 0x48)

    bones = [data[o_bone + i * 200 : o_bone + (i + 1) * 200] for i in range(bone_c)]
    parts = [PmgPart(*struct.unpack_from("<Q4I", data, o_part + i * 24)) for i in range(part_c)]

    locators: List[PmgLocator] = []
    for i in range(loc_c):
        lo = o_loc + i * 44
        ntok = struct.unpack_from("<Q", data, lo)[0]
        pos_b = data[lo + 8 : lo + 20]
        sc_b = data[lo + 20 : lo + 24]
        rot_b = data[lo + 24 : lo + 40]
        soff = struct.unpack_from("<i", data, lo + 40)[0]
        hname: Optional[str] = None
        if soff >= 0:
            s_start = o_str + soff
            s_end = data.index(0, s_start)
            hname = data[s_start:s_end].decode("utf-8")
        locators.append(PmgLocator(ntok, pos_b, sc_b, rot_b, hname))

    raw_pieces = []
    for i in range(piece_c):
        po = o_piece + i * 100
        hdr5 = struct.unpack_from("<IiIIi", data, po)
        bbox40 = data[po + 20 : po + 60]
        offs10 = struct.unpack_from("<10i", data, po + 60)
        raw_pieces.append((*hdr5, bbox40, offs10))

    pieces: List[PmgPiece] = []
    v_cursor = o_vtx
    for edges, verts, umask, uvs, mat_i, pbbox, offs10 in raw_pieces:
        stride, a_pos, a_nrm, a_uv, a_col, a_col2, a_tan, a_bi, a_bw, a_ib = offs10
        v_base = a_pos if a_pos >= 0 else v_cursor
        v_data = data[v_base : v_base + verts * stride]
        v_cursor = v_base + verts * stride

        def to_rel(abs_o: int) -> int:
            return -1 if abs_o < 0 else abs_o - v_base

        indices = struct.unpack_from(f"<{edges}H", data, a_ib) if edges else ()
        pieces.append(
            PmgPiece(
                edges=edges,
                verts=verts,
                uv_mask=umask,
                uv_count=uvs,
                material_index=mat_i,
                bbox_raw=pbbox,
                vertex_stride=stride,
                rel_pos=to_rel(a_pos),
                rel_nrm=to_rel(a_nrm),
                rel_uv=to_rel(a_uv),
                rel_col=to_rel(a_col),
                rel_col2=to_rel(a_col2),
                rel_tan=to_rel(a_tan),
                rel_bone_idx=to_rel(a_bi),
                rel_bone_weight=to_rel(a_bw),
                vertex_data=v_data,
                indices=indices,
            )
        )

    return PmgFile(
        magic=magic,
        weight_width=weight_w,
        skeleton_meta_raw=skel_meta,
        bbox_raw=bbox_raw,
        bones=bones,
        parts=parts,
        locators=locators,
        pieces=pieces,
    )


def serialize_pmg(pmg: PmgFile) -> bytes:
    piece_c = len(pmg.pieces)
    part_c = len(pmg.parts)
    bone_c = len(pmg.bones)
    loc_c = len(pmg.locators)

    o_bone = 0x70
    o_part = o_bone + bone_c * 200
    o_loc = o_part + part_c * 24
    o_piece = o_loc + loc_c * 44
    o_str = o_piece + piece_c * 100

    str_pool = bytearray()
    str_offs: Dict[str, int] = {}
    loc_str_indices: List[int] = []
    for loc in pmg.locators:
        if loc.hookup_name is None:
            loc_str_indices.append(-1)
        else:
            off = str_offs.get(loc.hookup_name)
            if off is None:
                off = len(str_pool)
                str_offs[loc.hookup_name] = off
                str_pool.extend(loc.hookup_name.encode("utf-8"))
                str_pool.append(0)
            loc_str_indices.append(off)
    while len(str_pool) % 4 != 0:
        str_pool.append(0)
    str_sz = len(str_pool)

    o_vtx = o_str + str_sz
    vtx_blob = bytearray()
    piece_v_starts: List[int] = []
    for pc in pmg.pieces:
        piece_v_starts.append(o_vtx + len(vtx_blob))
        vtx_blob.extend(pc.vertex_data)
    vtx_sz = len(vtx_blob)

    o_idx = o_vtx + vtx_sz
    idx_blob = bytearray()
    piece_i_starts: List[int] = []
    for pc in pmg.pieces:
        while len(idx_blob) % 4 != 0:
            idx_blob.append(0)
        piece_i_starts.append(o_idx + len(idx_blob))
        idx_blob.extend(struct.pack(f"<{len(pc.indices)}H", *pc.indices))
    while len(idx_blob) % 4 != 0:
        idx_blob.append(0)
    idx_sz = len(idx_blob)

    out = bytearray(struct.pack("<4s5I", pmg.magic, piece_c, part_c, bone_c, pmg.weight_width, loc_c))
    out.extend(pmg.skeleton_meta_raw)
    out.extend(pmg.bbox_raw)
    out.extend(struct.pack("<10I", o_bone, o_part, o_loc, o_piece, o_str, str_sz, o_vtx, vtx_sz, o_idx, idx_sz))
    for b in pmg.bones:
        out.extend(b)
    for part in pmg.parts:
        out.extend(struct.pack("<Q4I", part.name_token, part.piece_count, part.first_piece_idx, part.locator_count, part.first_locator_idx))
    for loc, soff in zip(pmg.locators, loc_str_indices):
        out.extend(struct.pack("<Q", loc.name_token))
        out.extend(loc.pos_raw)
        out.extend(loc.scale_raw)
        out.extend(loc.rot_raw)
        out.extend(struct.pack("<i", soff))
    for pc, v_base, i_base in zip(pmg.pieces, piece_v_starts, piece_i_starts):
        def abs_off(rel: int) -> int:
            return -1 if rel < 0 else v_base + rel

        out.extend(struct.pack("<IiIIi", pc.edges, pc.verts, pc.uv_mask, pc.uv_count, pc.material_index))
        out.extend(pc.bbox_raw)
        out.extend(
            struct.pack(
                "<10i",
                pc.vertex_stride,
                abs_off(pc.rel_pos),
                abs_off(pc.rel_nrm),
                abs_off(pc.rel_uv),
                abs_off(pc.rel_col),
                abs_off(pc.rel_col2),
                abs_off(pc.rel_tan),
                abs_off(pc.rel_bone_idx),
                abs_off(pc.rel_bone_weight),
                i_base,
            )
        )
    out.extend(str_pool)
    out.extend(vtx_blob)
    out.extend(idx_blob)
    return bytes(out)


# ---------------------------------------------------------------------------
# .pmc (Prism Model Collision v6)
# ---------------------------------------------------------------------------

_PMC_EXTRA_SIZES = {1: 12, 3: 8, 7: 8, 8: 4}


@dataclass
class PmcMesh:
    verts: List[Tuple[float, float, float]]
    indices: List[int]


@dataclass
class PmcShape:
    rtype: int
    mat_idx: int
    mass: float
    name: str
    pos: Tuple[float, float, float]
    quat: Tuple[float, float, float, float] = (1.0, 0.0, 0.0, 0.0)
    box_size: Optional[Tuple[float, float, float]] = None
    radius: Optional[float] = None
    length: Optional[float] = None
    mesh_idx: Optional[int] = None

    def byte_size(self) -> int:
        return 52 + _PMC_EXTRA_SIZES[self.rtype]

    def serialize(self) -> bytes:
        bsz = self.byte_size()
        head = struct.pack(
            "<IiIfQ3f4f",
            self.rtype,
            bsz,
            self.mat_idx,
            self.mass,
            encode_token(self.name),
            self.pos[0],
            self.pos[1],
            self.pos[2],
            self.quat[0],
            self.quat[1],
            self.quat[2],
            self.quat[3],
        )
        if self.rtype == 1:
            ex = struct.pack("<3f", *(self.box_size or (1.0, 1.0, 1.0)))
        elif self.rtype in (3, 7):
            ex = struct.pack("<2f", float(self.radius or 0.5), float(self.length or 1.0))
        elif self.rtype == 8:
            ex = struct.pack("<I", int(self.mesh_idx or 0))
        else:
            raise ValueError(f"Unsupported PMC rtype {self.rtype}")
        return head + ex


@dataclass
class PmcFile:
    version: int
    looks: List[int]
    variants: List[int]
    mat_count: int
    materials: List[List[int]]
    meshes: List[PmcMesh]
    variant_shapes: List[List[PmcShape]]
    variant_is_null: List[bool] = field(default_factory=list)


def parse_pmc(data: bytes) -> PmcFile:
    ver, look_c, var_c, mat_c, mesh_c, o_look, o_var, o_mat, o_mesh, o_var_defs = struct.unpack_from("<10I", data, 0)
    if ver != 6:
        raise ValueError(f"Unsupported PMC version {ver} (expected 6)")

    looks = list(struct.unpack_from(f"<{look_c}Q", data, o_look)) if look_c else []
    variants = list(struct.unpack_from(f"<{var_c}Q", data, o_var)) if var_c else []
    flat_mats = list(struct.unpack_from(f"<{look_c * mat_c}I", data, o_mat)) if look_c * mat_c else []
    materials = [flat_mats[li * mat_c : (li + 1) * mat_c] for li in range(look_c)]

    meshes: List[PmcMesh] = []
    for i in range(mesh_c):
        idx_c, vtx_c, o_vtx, o_idx = struct.unpack_from("<4I", data, o_mesh + i * 16)
        verts = [struct.unpack_from("<3f", data, o_vtx + j * 12) for j in range(vtx_c)]
        idxs = list(struct.unpack_from(f"<{idx_c}H", data, o_idx)) if idx_c else []
        meshes.append(PmcMesh(verts, idxs))

    var_offs = struct.unpack_from(f"<{var_c}I", data, o_var_defs) if var_c else ()
    variant_shapes: List[List[PmcShape]] = []
    variant_is_null: List[bool] = []
    for p in var_offs:
        if p == 0xFFFFFFFF:
            variant_shapes.append([])
            variant_is_null.append(True)
            continue
        variant_is_null.append(False)
        shapes: List[PmcShape] = []
        while p < len(data):
            rtype, bsz = struct.unpack_from("<Ii", data, p)
            if rtype == 6:
                break
            mat_i, mass, ntok, px, py, pz, qw, qx, qy, qz = struct.unpack_from("<IfQ7f", data, p + 8)
            name = decode_token(ntok)
            extra_off = p + 52
            box_sz = rad_v = len_v = m_idx = None
            if rtype == 1:
                box_sz = struct.unpack_from("<3f", data, extra_off)
            elif rtype in (3, 7):
                rad_v, len_v = struct.unpack_from("<2f", data, extra_off)
            elif rtype == 8:
                m_idx = struct.unpack_from("<I", data, extra_off)[0]
            else:
                raise ValueError(f"Unsupported PMC rtype {rtype} at {p:#x}")
            shapes.append(
                PmcShape(
                    rtype=rtype,
                    mat_idx=mat_i,
                    mass=mass,
                    name=name,
                    pos=(px, py, pz),
                    quat=(qw, qx, qy, qz),
                    box_size=box_sz,
                    radius=rad_v,
                    length=len_v,
                    mesh_idx=m_idx,
                )
            )
            p += bsz
        variant_shapes.append(shapes)

    return PmcFile(
        version=ver,
        looks=looks,
        variants=variants,
        mat_count=mat_c,
        materials=materials,
        meshes=meshes,
        variant_shapes=variant_shapes,
        variant_is_null=variant_is_null,
    )


def serialize_pmc(pmc: PmcFile) -> bytes:
    look_c = len(pmc.looks)
    var_c = len(pmc.variants)
    mesh_c = len(pmc.meshes)

    o_look = 0x28
    o_var = o_look + look_c * 8
    o_mat = o_var + var_c * 8
    o_mesh = o_mat + look_c * pmc.mat_count * 4
    o_var_defs = o_mesh + mesh_c * 16

    base_data = o_var_defs + var_c * 4
    data_area = bytearray()
    mesh_hdrs: List[Tuple[int, int, int, int]] = []
    for msh in pmc.meshes:
        o_vtx = base_data + len(data_area)
        for v in msh.verts:
            data_area.extend(struct.pack("<3f", *v))
        o_idx = base_data + len(data_area)
        if msh.indices:
            data_area.extend(struct.pack(f"<{len(msh.indices)}H", *msh.indices))
        mesh_hdrs.append((len(msh.indices), len(msh.verts), o_vtx, o_idx))

    while (base_data + len(data_area)) % 4 != 0:
        data_area.append(0)

    var_offs: List[int] = []
    for vi, shapes in enumerate(pmc.variant_shapes):
        if vi < len(pmc.variant_is_null) and pmc.variant_is_null[vi]:
            var_offs.append(0xFFFFFFFF)
            continue
        var_offs.append(base_data + len(data_area))
        for sh in shapes:
            data_area.extend(sh.serialize())
        data_area.extend(struct.pack("<Ii", 6, -1))

    out = bytearray(
        struct.pack(
            "<10I",
            pmc.version,
            look_c,
            var_c,
            pmc.mat_count,
            mesh_c,
            o_look,
            o_var,
            o_mat,
            o_mesh,
            o_var_defs,
        )
    )
    if look_c:
        out.extend(struct.pack(f"<{look_c}Q", *pmc.looks))
    if var_c:
        out.extend(struct.pack(f"<{var_c}Q", *pmc.variants))
    flat_mats = [m for row in pmc.materials for m in row]
    if flat_mats:
        out.extend(struct.pack(f"<{len(flat_mats)}I", *flat_mats))
    for mh in mesh_hdrs:
        out.extend(struct.pack("<4I", *mh))
    if var_offs:
        out.extend(struct.pack(f"<{var_c}I", *var_offs))
    out.extend(data_area)
    return bytes(out)


# ---------------------------------------------------------------------------
# High-Level ETS 2 Model Compiler (Blender -> .pmd + .pmg + .pmc)
# ---------------------------------------------------------------------------

@dataclass
class CompiledPartSpec:
    name: str
    pieces: List[PmgPiece]


def compile_ets2_model(
    part_specs: Sequence[CompiledPartSpec],
    materials_by_look: Sequence[Sequence[str]],
    pmc_substances: Optional[Sequence[str]] = None,
    pmc_shapes_by_variant: Optional[Sequence[Sequence[PmcShape]]] = None,
    pmc_meshes: Optional[Sequence[PmcMesh]] = None,
) -> Tuple[bytes, bytes, Optional[bytes]]:
    look_tokens = [encode_token("default")]
    var_tokens = [encode_token("default")]
    n_parts = len(part_specs)
    mat_count = len(materials_by_look[0]) if materials_by_look else 0

    # Flatten pieces and build PMG parts
    all_pieces: List[PmgPiece] = []
    pmg_parts: List[PmgPart] = []
    all_positions: List[Tuple[float, float, float]] = []
    for pspec in part_specs:
        first_idx = len(all_pieces)
        for pc in pspec.pieces:
            all_pieces.append(pc)
            all_positions.extend(pc.positions)
        pmg_parts.append(PmgPart(encode_token(pspec.name), len(pspec.pieces), first_idx, 0, 0))

    center, rad, bmin, bmax = _compute_bbox_stats(all_positions)
    pmg = PmgFile(
        magic=PMG_MAGIC_V15,
        weight_width=0,
        skeleton_meta_raw=b"\x00" * 8,
        bbox_raw=_pack_bbox(center, rad, bmin, bmax),
        bones=[],
        parts=pmg_parts,
        locators=[],
        pieces=all_pieces,
    )

    vis_tok = encode_token("visible")
    pmd_parts = [PmdAttribLink(i, i + 1) for i in range(n_parts)]
    pmd_attribs = [PmdAttribDef(vis_tok, 0, i * 4) for i in range(n_parts)]
    attr_vals = struct.pack(f"<{n_parts}I", *([1] * n_parts)) if n_parts else b""
    pmd = PmdFile(
        version=4,
        mat_count=mat_count,
        piece_count=0,
        looks=look_tokens,
        variants=var_tokens,
        parts=pmd_parts,
        attribs=pmd_attribs,
        attrib_val_size=n_parts * 4,
        attrib_values_raw=attr_vals,
        materials=[list(row) for row in materials_by_look],
    )

    pmc_bytes: Optional[bytes] = None
    if pmc_substances is not None and pmc_shapes_by_variant is not None:
        mat_ids = [MATERIAL_DB_IDS[s] for s in pmc_substances]
        pmc = PmcFile(
            version=6,
            looks=look_tokens,
            variants=var_tokens,
            mat_count=len(mat_ids),
            materials=[mat_ids],
            meshes=list(pmc_meshes or []),
            variant_shapes=[list(s) for s in pmc_shapes_by_variant],
        )
        pmc_bytes = serialize_pmc(pmc)

    return serialize_pmd(pmd), serialize_pmg(pmg), pmc_bytes
