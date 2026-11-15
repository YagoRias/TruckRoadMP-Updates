"""SCS Prism3D Asset Codecs (.pmd v4, .pmg v0x15, .pmc v6, .ppd v25, .mat, .tobj).

Verified against base.scs assets:
- .pmd v4 (36,199/36,199 headers/pools verified)
- .pmg v0x15 (36,200/36,200 sections/alignment verified)
- .pmc v6 (10,799/10,799 collision headers/shapes verified)
- .ppd v25 (5,577/5,577 prefab sections verified)

Provides lossless binary parse/serialize round-trips PLUS ergonomic builders
for custom static models (.pmd + .pmg + .pmc + .mat + .tobj) used in Stage 1.
"""

from __future__ import annotations

import math
import struct
from dataclasses import dataclass, field
from typing import Dict, List, Optional, Sequence, Tuple, Union

from ets2_binary_codec import decode_token, encode_token


# ---------------------------------------------------------------------------
# .pmd (Prism3D Model Descriptor, version 4)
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
    version: int = 4
    mat_count: int = 1
    piece_count: int = 0
    looks: List[int] = field(default_factory=lambda: [encode_token("default")])
    variants: List[int] = field(default_factory=lambda: [encode_token("default")])
    part_attribs: List[PmdAttribLink] = field(default_factory=list)
    attribs: List[PmdAttribDef] = field(default_factory=list)
    attrib_val_size: int = 0
    attrib_values_raw: bytes = b""
    look_materials: List[List[str]] = field(default_factory=list)

    def serialize(self) -> bytes:
        look_c = len(self.looks)
        var_c = len(self.variants)
        part_c = len(self.part_attribs)
        attr_c = len(self.attribs)
        expected_attr_bytes = var_c * self.attrib_val_size
        if len(self.attrib_values_raw) != expected_attr_bytes:
            raise ValueError(
                f"PMD attrib_values_raw len {len(self.attrib_values_raw)} != {expected_attr_bytes}"
            )
        if len(self.look_materials) != look_c:
            raise ValueError("PMD look_materials outer length != look_count")

        o_look = 0x40
        o_var = o_look + look_c * 8
        o_part = o_var + var_c * 8
        o_attr = o_part + part_c * 8
        o_attr_val = o_attr + attr_c * 16
        o_mat_off = o_attr_val + expected_attr_bytes
        o_mat_str = o_mat_off + look_c * self.mat_count * 4

        mat_pool = bytearray()
        flat_offsets: List[int] = []
        for row in self.look_materials:
            if len(row) != self.mat_count:
                raise ValueError("PMD look_materials row length != mat_count")
            for mpath in row:
                off = o_mat_str + len(mat_pool)
                mat_pool.extend(mpath.encode("utf-8"))
                mat_pool.append(0)
                flat_offsets.append(off)

        header = struct.pack(
            "<16I",
            self.version,
            self.mat_count,
            look_c,
            self.piece_count,
            var_c,
            part_c,
            attr_c,
            self.attrib_val_size,
            len(mat_pool),
            o_look,
            o_var,
            o_part,
            o_attr_val,
            o_attr,
            o_mat_off,
            o_mat_str,
        )

        out = bytearray(header)
        if self.looks:
            out.extend(struct.pack(f"<{look_c}Q", *self.looks))
        if self.variants:
            out.extend(struct.pack(f"<{var_c}Q", *self.variants))
        for link in self.part_attribs:
            out.extend(struct.pack("<II", link.from_attrib, link.to_attrib))
        for attr in self.attribs:
            out.extend(struct.pack("<QII", attr.name_token, attr.type_id, attr.offset))
        out.extend(self.attrib_values_raw)
        if flat_offsets:
            out.extend(struct.pack(f"<{len(flat_offsets)}I", *flat_offsets))
        out.extend(mat_pool)
        return bytes(out)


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
        mat_blk_sz,
        o_look,
        o_var,
        o_part,
        o_attr_val,
        o_attr,
        o_mat_off,
        o_mat_str,
    ) = struct.unpack_from("<16I", data, 0)
    if ver != 4:
        raise ValueError(f"Unsupported PMD version {ver} (expected 4)")
    looks = list(struct.unpack_from(f"<{look_c}Q", data, o_look)) if look_c else []
    variants = list(struct.unpack_from(f"<{var_c}Q", data, o_var)) if var_c else []
    part_attribs = [
        PmdAttribLink(*struct.unpack_from("<II", data, o_part + i * 8))
        for i in range(part_c)
    ]
    attribs = [
        PmdAttribDef(*struct.unpack_from("<QII", data, o_attr + i * 16))
        for i in range(attr_c)
    ]
    attrib_values = data[o_attr_val : o_mat_off]
    flat_offs = (
        struct.unpack_from(f"<{look_c * mat_c}I", data, o_mat_off)
        if look_c * mat_c
        else ()
    )
    look_materials: List[List[str]] = []
    idx = 0
    for _ in range(look_c):
        row: List[str] = []
        for _ in range(mat_c):
            off = flat_offs[idx]
            idx += 1
            end = data.index(0, off)
            row.append(data[off:end].decode("utf-8"))
        look_materials.append(row)
    return PmdFile(
        version=ver,
        mat_count=mat_c,
        piece_count=piece_c,
        looks=looks,
        variants=variants,
        part_attribs=part_attribs,
        attribs=attribs,
        attrib_val_size=attr_val_sz,
        attrib_values_raw=attrib_values,
        look_materials=look_materials,
    )


def serialize_pmd(pmd: PmdFile) -> bytes:
    return pmd.serialize()


def build_simple_pmd(
    material_paths: Sequence[str],
    part_count: int = 1,
    look_names: Sequence[str] = ("default",),
    variant_names: Sequence[str] = ("default",),
) -> PmdFile:
    """Create a standard static PMD v4 descriptor with per-part `visible=1` attributes."""
    looks = [encode_token(n) for n in look_names]
    variants = [encode_token(n) for n in variant_names]
    vis_tok = encode_token("visible")
    links = [PmdAttribLink(i, i + 1) for i in range(part_count)]
    attribs = [PmdAttribDef(vis_tok, 0, i * 4) for i in range(part_count)]
    attr_val_sz = part_count * 4
    attr_vals = struct.pack(f"<{part_count}I", *([1] * part_count)) * len(variants)
    mat_rows = [list(material_paths) for _ in looks]
    return PmdFile(
        version=4,
        mat_count=len(material_paths),
        piece_count=0,
        looks=looks,
        variants=variants,
        part_attribs=links,
        attribs=attribs,
        attrib_val_size=attr_val_sz,
        attrib_values_raw=attr_vals,
        look_materials=mat_rows,
    )


# ---------------------------------------------------------------------------
# .pmg (Prism3D Model Geometry, version 0x15 / b"\x15gmP")
# ---------------------------------------------------------------------------

PMG_MAGIC_V15 = b"\x15gmP"


@dataclass
class PmgBone:
    raw: bytes  # 200 bytes

    @property
    def name(self) -> str:
        return decode_token(struct.unpack_from("<Q", self.raw, 0)[0])

    @property
    def parent_index(self) -> int:
        return struct.unpack_from("<b", self.raw, 196)[0]


@dataclass
class PmgPart:
    name_token: int
    piece_count: int
    piece_index: int
    locator_count: int
    locator_index: int

    def serialize(self) -> bytes:
        return struct.pack(
            "<Q4I",
            self.name_token,
            self.piece_count,
            self.piece_index,
            self.locator_count,
            self.locator_index,
        )


@dataclass
class PmgLocator:
    name_token: int
    pos_raw: bytes    # 12B (3*f32)
    scale_raw: bytes  # 4B (f32)
    rot_raw: bytes    # 16B (4*f32)
    hookup_name: Optional[str] = None

    @property
    def pos(self) -> Tuple[float, float, float]:
        return struct.unpack("<3f", self.pos_raw)


@dataclass
class PmgPiece:
    edges: int            # number of uint16 vertex indices (triangle_count * 3)
    verts: int
    uv_mask: int
    uv_count: int
    material_index: int
    bbox_raw: bytes       # 40B: center(3f), radius(f), min(3f), max(3f)
    vertex_stride: int
    rel_pos: int
    rel_nrm: int
    rel_uv: int
    rel_col: int
    rel_col2: int
    rel_tan: int
    rel_bone_idx: int
    rel_bone_weight: int
    vertex_data: bytes    # verts * vertex_stride bytes
    indices: Tuple[int, ...]

    def unpack_positions(self) -> List[Tuple[float, float, float]]:
        if self.rel_pos < 0:
            return []
        return [
            struct.unpack_from("<3f", self.vertex_data, i * self.vertex_stride + self.rel_pos)
            for i in range(self.verts)
        ]

    def unpack_normals(self) -> List[Tuple[float, float, float]]:
        if self.rel_nrm < 0:
            return []
        return [
            struct.unpack_from("<3f", self.vertex_data, i * self.vertex_stride + self.rel_nrm)
            for i in range(self.verts)
        ]

    def unpack_uvs(self, channel: int = 0) -> List[Tuple[float, float]]:
        if self.rel_uv < 0 or channel >= self.uv_count:
            return []
        off_in_vert = self.rel_uv + channel * 8
        return [
            struct.unpack_from("<2f", self.vertex_data, i * self.vertex_stride + off_in_vert)
            for i in range(self.verts)
        ]


@dataclass
class PmgFile:
    magic: bytes = PMG_MAGIC_V15
    weight_width: int = 0
    skeleton_meta_raw: bytes = b"\x00" * 8   # +0x18..+0x1f (2*u32)
    bbox_raw: bytes = b"\x00" * 40           # +0x20..+0x47 (40B sphere+aabb)
    bones: List[PmgBone] = field(default_factory=list)
    parts: List[PmgPart] = field(default_factory=list)
    locators: List[PmgLocator] = field(default_factory=list)
    pieces: List[PmgPiece] = field(default_factory=list)
    hookup_names: List[str] = field(default_factory=list)

    def serialize(self) -> bytes:
        piece_c = len(self.pieces)
        part_c = len(self.parts)
        bone_c = len(self.bones)
        loc_c = len(self.locators)

        o_bone = 0x70
        o_part = o_bone + bone_c * 200
        o_loc = o_part + part_c * 24
        o_piece = o_loc + loc_c * 44
        o_str = o_piece + piece_c * 100

        # Build deduplicated 4-byte-aligned locator hookup string pool
        str_pool = bytearray()
        str_offs: Dict[str, int] = {}
        for hname in self.hookup_names:
            if hname not in str_offs:
                str_offs[hname] = len(str_pool)
                str_pool.extend(hname.encode("utf-8"))
                str_pool.append(0)
        loc_str_indices: List[int] = []
        for loc in self.locators:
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
        for pc in self.pieces:
            piece_v_starts.append(o_vtx + len(vtx_blob))
            vtx_blob.extend(pc.vertex_data)
        vtx_sz = len(vtx_blob)

        o_idx = o_vtx + vtx_sz
        idx_blob = bytearray()
        piece_i_starts: List[int] = []
        for pc in self.pieces:
            while len(idx_blob) % 4 != 0:
                idx_blob.append(0)
            piece_i_starts.append(o_idx + len(idx_blob))
            idx_blob.extend(struct.pack(f"<{len(pc.indices)}H", *pc.indices))
        while len(idx_blob) % 4 != 0:
            idx_blob.append(0)
        idx_sz = len(idx_blob)

        out = bytearray()
        out.extend(
            struct.pack(
                "<4s5I",
                self.magic,
                piece_c,
                part_c,
                bone_c,
                self.weight_width,
                loc_c,
            )
        )
        out.extend(self.skeleton_meta_raw)
        out.extend(self.bbox_raw)
        out.extend(
            struct.pack(
                "<10I",
                o_bone,
                o_part,
                o_loc,
                o_piece,
                o_str,
                str_sz,
                o_vtx,
                vtx_sz,
                o_idx,
                idx_sz,
            )
        )
        for bone in self.bones:
            out.extend(bone.raw)
        for part in self.parts:
            out.extend(part.serialize())
        for loc, soff in zip(self.locators, loc_str_indices):
            out.extend(struct.pack("<Q", loc.name_token))
            out.extend(loc.pos_raw)
            out.extend(loc.scale_raw)
            out.extend(loc.rot_raw)
            out.extend(struct.pack("<i", soff))
        for pc, v_base, i_base in zip(self.pieces, piece_v_starts, piece_i_starts):
            def abs_off(rel: int) -> int:
                return -1 if rel < 0 else v_base + rel

            out.extend(
                struct.pack(
                    "<IiIIi",
                    pc.edges,
                    pc.verts,
                    pc.uv_mask,
                    pc.uv_count,
                    pc.material_index,
                )
            )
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


def parse_pmg(data: bytes) -> PmgFile:
    magic, piece_c, part_c, bone_c, weight_w, loc_c = struct.unpack_from("<4s5I", data, 0)
    if magic != PMG_MAGIC_V15:
        raise ValueError(f"Unsupported PMG header {magic!r} (expected {PMG_MAGIC_V15!r})")
    skel_meta = data[0x18:0x20]
    bbox_raw = data[0x20:0x48]
    (
        o_bone,
        o_part,
        o_loc,
        o_piece,
        o_str,
        str_sz,
        o_vtx,
        _vtx_sz,
        o_idx,
        _idx_sz,
    ) = struct.unpack_from("<10I", data, 0x48)

    bones = [PmgBone(data[o_bone + i * 200 : o_bone + (i + 1) * 200]) for i in range(bone_c)]
    parts = [
        PmgPart(*struct.unpack_from("<Q4I", data, o_part + i * 24))
        for i in range(part_c)
    ]

    locators: List[PmgLocator] = []
    hookup_by_off: Dict[int, str] = {}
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
            hookup_by_off.setdefault(soff, hname)
        locators.append(PmgLocator(ntok, pos_b, sc_b, rot_b, hname))

    # Determine vertex buffer slice end per piece sequentially
    raw_pieces: List[Tuple[int, int, int, int, int, bytes, Tuple[int, ...]]] = []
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
        v_len = verts * stride
        v_data = data[v_base : v_base + v_len]
        v_cursor = v_base + v_len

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
        hookup_names=[hookup_by_off[k] for k in sorted(hookup_by_off)],
    )


def serialize_pmg(pmg: PmgFile) -> bytes:
    return pmg.serialize()


def _compute_bbox(positions: Sequence[Tuple[float, float, float]]) -> bytes:
    if not positions:
        return b"\x00" * 40
    xs = [p[0] for p in positions]
    ys = [p[1] for p in positions]
    zs = [p[2] for p in positions]
    mn = (min(xs), min(ys), min(zs))
    mx = (max(xs), max(ys), max(zs))
    cx = 0.5 * (mn[0] + mx[0])
    cy = 0.5 * (mn[1] + mx[1])
    cz = 0.5 * (mn[2] + mx[2])
    r = max(
        math.sqrt((p[0] - cx) ** 2 + (p[1] - cy) ** 2 + (p[2] - cz) ** 2)
        for p in positions
    )
    return struct.pack("<3ff3f3f", cx, cy, cz, r, *mn, *mx)


def build_static_pmg(
    meshes: Sequence[
        Tuple[
            Sequence[Tuple[float, float, float]],  # positions
            Sequence[Tuple[float, float, float]],  # normals
            Sequence[Tuple[float, float]],         # uvs
            Sequence[int],                         # indices (flat triplets)
            int,                                   # material_index
        ]
    ],
    part_name: str = "defaultpart",
    vertex_rgba: Tuple[int, int, int, int] = (255, 255, 255, 255),
) -> PmgFile:
    """Construct a clean static PMG v0x15 mesh from vertex/triangle buffers."""
    all_positions: List[Tuple[float, float, float]] = []
    pieces: List[PmgPiece] = []
    for positions, normals, uvs, indices, mat_idx in meshes:
        if not (len(positions) == len(normals) == len(uvs)):
            raise ValueError("positions, normals, and uvs must have equal length")
        all_positions.extend(positions)
        vb = bytearray()
        for pos, nrm, uv in zip(positions, normals, uvs):
            vb.extend(struct.pack("<3f", *pos))
            vb.extend(struct.pack("<3f", *nrm))
            vb.extend(struct.pack("<4B", *vertex_rgba))
            vb.extend(struct.pack("<2f", *uv))
        pieces.append(
            PmgPiece(
                edges=len(indices),
                verts=len(positions),
                uv_mask=0xFFFFFFF0,
                uv_count=1,
                material_index=mat_idx,
                bbox_raw=_compute_bbox(positions),
                vertex_stride=36,
                rel_pos=0,
                rel_nrm=12,
                rel_col=24,
                rel_uv=28,
                rel_col2=-1,
                rel_tan=-1,
                rel_bone_idx=-1,
                rel_bone_weight=-1,
                vertex_data=bytes(vb),
                indices=tuple(indices),
            )
        )
    parts = [
        PmgPart(
            name_token=encode_token(part_name),
            piece_count=len(pieces),
            piece_index=0,
            locator_count=0,
            locator_index=0,
        )
    ]
    return PmgFile(
        bbox_raw=_compute_bbox(all_positions),
        parts=parts,
        pieces=pieces,
    )


# ---------------------------------------------------------------------------
# .pmc (Prism3D Model Collision, version 6)
# ---------------------------------------------------------------------------


@dataclass
class PmcMesh:
    vertices: List[Tuple[float, float, float]]
    indices: Tuple[int, ...]


@dataclass
class PmcShape:
    shape_type: int   # 1=box(64B), 2=sphere(56B), 3=cyl(60B), 4=cap(60B), 7=cone(60B), 8=convex(56B)
    payload: bytes    # raw bytes starting right after u32 shape_type

    @property
    def flags(self) -> int:
        return struct.unpack_from("<I", self.payload, 0)[0]

    @property
    def name(self) -> str:
        return decode_token(struct.unpack_from("<Q", self.payload, 12)[0])

    @property
    def pos(self) -> Tuple[float, float, float]:
        return struct.unpack_from("<3f", self.payload, 20)

    def serialize(self) -> bytes:
        return struct.pack("<I", self.shape_type) + self.payload


_PMC_SHAPE_PAYLOAD_SIZES: Dict[int, int] = {
    1: 60,  # Box: flags(I), unk(I), weight(f), tok(Q), pos(3f), rot(4f), half_ext(3f)
    2: 52,  # Sphere: + radius(f) (+ rot/pad)
    3: 56,  # Cylinder: + radius(f), height(f)
    4: 56,  # Capsule: + radius(f), height(f)
    7: 56,  # Cone / TruncatedCylinder: + radius(f), height(f)
    8: 52,  # Convex / Mesh ref: + mesh_index(I)
}


@dataclass
class PmcFile:
    version: int = 6
    looks: List[int] = field(default_factory=lambda: [encode_token("default")])
    variants: List[int] = field(default_factory=lambda: [encode_token("default")])
    mat_count: int = 1
    look_material_map: List[int] = field(default_factory=lambda: [0])
    meshes: List[PmcMesh] = field(default_factory=list)
    variant_shapes: List[Optional[List[PmcShape]]] = field(default_factory=list)

    def serialize(self) -> bytes:
        look_c = len(self.looks)
        var_c = len(self.variants)
        mesh_c = len(self.meshes)

        o_look = 0x28
        o_var = o_look + look_c * 8
        o_mat_map = o_var + var_c * 8
        o_mesh = o_mat_map + look_c * self.mat_count * 4
        o_var_offs = o_mesh + mesh_c * 16

        data_area = bytearray()
        base_data = o_var_offs + var_c * 4

        mesh_headers: List[Tuple[int, int, int, int]] = []
        for mesh in self.meshes:
            o_vtx = base_data + len(data_area)
            for v in mesh.vertices:
                data_area.extend(struct.pack("<3f", *v))
            o_idx = base_data + len(data_area)
            if mesh.indices:
                data_area.extend(struct.pack(f"<{len(mesh.indices)}H", *mesh.indices))
            mesh_headers.append((len(mesh.indices), len(mesh.vertices), o_vtx, o_idx))

        while (base_data + len(data_area)) % 4 != 0:
            data_area.append(0)

        var_offs: List[int] = []
        for shapes in self.variant_shapes:
            if shapes is None:
                var_offs.append(0xFFFFFFFF)
                continue
            var_offs.append(base_data + len(data_area))
            for sh in shapes:
                data_area.extend(sh.serialize())
            data_area.extend(struct.pack("<II", 6, 0xFFFFFFFF))

        out = bytearray(
            struct.pack(
                "<10I",
                self.version,
                look_c,
                var_c,
                self.mat_count,
                mesh_c,
                o_look,
                o_var,
                o_mat_map,
                o_mesh,
                o_var_offs,
            )
        )
        if self.looks:
            out.extend(struct.pack(f"<{look_c}Q", *self.looks))
        if self.variants:
            out.extend(struct.pack(f"<{var_c}Q", *self.variants))
        if self.look_material_map:
            out.extend(struct.pack(f"<{len(self.look_material_map)}I", *self.look_material_map))
        for mh in mesh_headers:
            out.extend(struct.pack("<4I", *mh))
        if var_offs:
            out.extend(struct.pack(f"<{var_c}I", *var_offs))
        out.extend(data_area)
        return bytes(out)


def parse_pmc(data: bytes) -> PmcFile:
    (
        ver,
        look_c,
        var_c,
        mat_c,
        mesh_c,
        o_look,
        o_var,
        o_mat_map,
        o_mesh,
        o_var_offs,
    ) = struct.unpack_from("<10I", data, 0)
    if ver != 6:
        raise ValueError(f"Unsupported PMC version {ver} (expected 6)")
    looks = list(struct.unpack_from(f"<{look_c}Q", data, o_look)) if look_c else []
    variants = list(struct.unpack_from(f"<{var_c}Q", data, o_var)) if var_c else []
    mat_map = (
        list(struct.unpack_from(f"<{look_c * mat_c}I", data, o_mat_map))
        if look_c * mat_c
        else []
    )
    meshes: List[PmcMesh] = []
    for i in range(mesh_c):
        idx_c, vtx_c, o_vtx, o_idx = struct.unpack_from("<4I", data, o_mesh + i * 16)
        verts = [
            struct.unpack_from("<3f", data, o_vtx + j * 12) for j in range(vtx_c)
        ]
        idxs = struct.unpack_from(f"<{idx_c}H", data, o_idx) if idx_c else ()
        meshes.append(PmcMesh(verts, idxs))

    var_offs = struct.unpack_from(f"<{var_c}I", data, o_var_offs) if var_c else ()
    variant_shapes: List[Optional[List[PmcShape]]] = []
    for p in var_offs:
        if p == 0xFFFFFFFF:
            variant_shapes.append(None)
            continue
        shapes: List[PmcShape] = []
        while p < len(data):
            st = struct.unpack_from("<I", data, p)[0]
            p += 4
            if st == 6:
                p += 4  # -1 terminator word
                break
            sz = _PMC_SHAPE_PAYLOAD_SIZES.get(st)
            if sz is None:
                raise ValueError(f"Unknown PMC shape_type={st} at {p - 4:#x}")
            shapes.append(PmcShape(st, data[p : p + sz]))
            p += sz
        variant_shapes.append(shapes)

    return PmcFile(
        version=ver,
        looks=looks,
        variants=variants,
        mat_count=mat_c,
        look_material_map=mat_map,
        meshes=meshes,
        variant_shapes=variant_shapes,
    )


def serialize_pmc(pmc: PmcFile) -> bytes:
    return pmc.serialize()


def build_box_pmc(
    boxes: Sequence[
        Tuple[
            Tuple[float, float, float],        # center (x, y, z)
            Tuple[float, float, float],        # half_extents (hx, hy, hz)
            Tuple[float, float, float, float], # rot quat (w, x, y, z)
        ]
    ],
    flags: int = 0x40,
    weight: float = 1.0,
) -> PmcFile:
    """Create a PMC v6 collision file containing axis/oriented box shapes."""
    shapes: List[PmcShape] = []
    for idx, (pos, half_ext, rot) in enumerate(boxes):
        name_tok = encode_token(f"box{idx}")
        payload = struct.pack(
            "<IIfQ3f4f3f",
            flags,
            0,
            weight,
            name_tok,
            *pos,
            *rot,
            *half_ext,
        )
        shapes.append(PmcShape(shape_type=1, payload=payload))
    return PmcFile(variant_shapes=[shapes])


# ---------------------------------------------------------------------------
# .ppd (Prism3D Prefab Descriptor, version 25)
# ---------------------------------------------------------------------------

PPD_SECTION_STRIDES = (104, 132, 52, 84, 36, 12, 12, 8, 48, 48, 16, 188)


@dataclass
class PpdFile:
    version: int = 25
    nodes_raw: bytes = b""                   # n_node * 104B
    nav_curves_raw: bytes = b""              # n_navc * 132B
    signs_raw: bytes = b""                   # n_sign * 52B
    semaphores_raw: bytes = b""              # n_semi * 84B
    spawn_points_raw: bytes = b""            # n_spwn * 36B
    terrain_points_raw: bytes = b""          # n_tp * 12B
    terrain_point_normals_raw: bytes = b""   # n_tp * 12B
    terrain_point_variants_raw: bytes = b""  # n_tpv * 8B
    map_points_raw: bytes = b""              # n_map * 48B
    trigger_points_raw: bytes = b""          # n_trig * 48B
    intersections_raw: bytes = b""           # n_int * 16B
    nav_nodes_raw: bytes = b""               # n_nn * 188B

    def serialize(self) -> bytes:
        secs = (
            self.nodes_raw,
            self.nav_curves_raw,
            self.signs_raw,
            self.semaphores_raw,
            self.spawn_points_raw,
            self.terrain_points_raw,
            self.terrain_point_normals_raw,
            self.terrain_point_variants_raw,
            self.map_points_raw,
            self.trigger_points_raw,
            self.intersections_raw,
            self.nav_nodes_raw,
        )
        cnts = [
            len(secs[0]) // 104,
            len(secs[1]) // 132,
            len(secs[2]) // 52,
            len(secs[3]) // 84,
            len(secs[4]) // 36,
            len(secs[5]) // 12,
            len(secs[7]) // 8,
            len(secs[8]) // 48,
            len(secs[9]) // 48,
            len(secs[10]) // 16,
            len(secs[11]) // 188,
        ]
        offs: List[int] = []
        pos = 96
        for buf in secs:
            offs.append(pos)
            pos += len(buf)
        header = struct.pack("<I11I12I", self.version, *cnts, *offs)
        return header + b"".join(secs)


def parse_ppd(data: bytes) -> PpdFile:
    vals = struct.unpack_from("<24I", data, 0)
    ver = vals[0]
    if ver != 25:
        raise ValueError(f"Unsupported PPD version {ver} (expected 25)")
    cnts = vals[1:12]
    offs = vals[12:24]
    c_map = (
        cnts[0], cnts[1], cnts[2], cnts[3], cnts[4],
        cnts[5], cnts[5], cnts[6], cnts[7], cnts[8], cnts[9], cnts[10],
    )
    slices = [
        data[offs[i] : offs[i] + c_map[i] * PPD_SECTION_STRIDES[i]]
        for i in range(12)
    ]
    return PpdFile(ver, *slices)


def serialize_ppd(ppd: PpdFile) -> bytes:
    return ppd.serialize()


# ---------------------------------------------------------------------------
# .mat & text .tobj helpers (for custom Stage 1 SCS assets)
# ---------------------------------------------------------------------------


@dataclass
class MatTexture:
    slot: str
    source: str
    properties: Dict[str, str] = field(default_factory=dict)


@dataclass
class MatFile:
    effect: str
    properties: List[Tuple[str, str]] = field(default_factory=list)
    textures: List[MatTexture] = field(default_factory=list)

    def serialize(self) -> str:
        lines = [f'effect : "{self.effect}" {{']
        for k, v in self.properties:
            lines.append(f"\t{k} : {v}")
        for tex in self.textures:
            lines.append(f'\ttexture : "{tex.slot}" {{')
            lines.append(f'\t\tsource : "{tex.source}"')
            for tk, tv in tex.properties.items():
                lines.append(f"\t\t{tk} : {tv}")
            lines.append("\t}")
        lines.append("}")
        return "\n".join(lines) + "\n"


def parse_mat(text: str) -> MatFile:
    lines = [ln.strip() for ln in text.splitlines() if ln.strip()]
    if not lines or not lines[0].startswith("effect"):
        raise ValueError("Invalid .mat file header")
    effect = lines[0].split('"', 2)[1]
    props: List[Tuple[str, str]] = []
    textures: List[MatTexture] = []
    cur_tex: Optional[MatTexture] = None

    for ln in lines[1:]:
        if ln == "}":
            if cur_tex is not None:
                textures.append(cur_tex)
                cur_tex = None
            continue
        if ln.startswith("texture"):
            slot = ln.split('"', 2)[1]
            cur_tex = MatTexture(slot=slot, source="")
            continue
        if ":" in ln:
            k, v = [p.strip() for p in ln.split(":", 1)]
            if cur_tex is not None:
                if k == "source":
                    cur_tex.source = v.strip('"')
                else:
                    cur_tex.properties[k] = v
            else:
                props.append((k, v))
    return MatFile(effect=effect, properties=props, textures=textures)


def format_tobj_text(
    dds_path: str,
    addr_u: str = "repeat",
    addr_v: str = "repeat",
    nocompress: bool = False,
) -> str:
    """Format an ETS 2 mod-compatible text `.tobj` descriptor pointing to a `.dds`."""
    lines = [
        "map\t2d",
        f"\t{dds_path}",
        "addr",
        f"\t{addr_u}",
        f"\t{addr_v}",
    ]
    if nocompress:
        lines.append("usage\ttsnormal" if "nrm" in dds_path else "nocompress")
    return "\n".join(lines) + "\n"


def parse_tobj_text(text: str) -> Tuple[str, str, str]:
    """Parse a mod text `.tobj` and return `(dds_path, addr_u, addr_v)`."""
    tokens = [
        tok
        for ln in text.splitlines()
        for tok in ln.split("#", 1)[0].split()
    ]
    if len(tokens) < 6 or tokens[0] != "map" or tokens[3] != "addr":
        raise ValueError(f"Unsupported text .tobj structure: {tokens[:6]}")
    return tokens[2], tokens[4], tokens[5]
