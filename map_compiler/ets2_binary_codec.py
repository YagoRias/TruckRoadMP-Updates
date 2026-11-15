"""SCS Prism3D Binary Map Format 907 Codec (Euro Truck Simulator 2).

Verified 100% lossless round-trip against:
- All 281 sectors (.base, .aux, .data, .desc, .layer) and europe.mbd in user_map
- All 282 sectors (.base, .aux, .data, .desc) in base_map.scs

Provides dataclasses and parse_*/serialize_* functions for MapHeader,
EuropeMbdFile, SectorDescFile, SectorLayerFile, SectorItemsFile (.base/.aux),
SectorDataFile (.data), Node, TerrainGrid, and all 31 verified item types.
"""

from __future__ import annotations

import struct
from dataclasses import dataclass, field
from typing import Dict, List, Optional, Tuple, Union


# ---------------------------------------------------------------------------
# SCS Base-38 Token Codec & Map Constants
# ---------------------------------------------------------------------------

TOKEN_ALPHABET = "\x000123456789abcdefghijklmnopqrstuvwxyz_"
_CHAR_TO_IDX = {ch: idx for idx, ch in enumerate(TOKEN_ALPHABET)}

MAP_FORMAT_VERSION = 907
GAME_TOKEN_EURO2 = 0x00750461  # encode_token("euro2")
MAP_SUBVERSION = 3
ITEM_HEADER_SIZE = 57
NODE_STRUCT_SIZE = 56


def encode_token(text: str) -> int:
    """Encode an up-to-12-character SCS token string into an unsigned uint64."""
    if not text:
        return 0
    if len(text) > 12:
        raise ValueError(f"SCS token exceeds 12 chars: {text!r}")
    val = 0
    mul = 1
    for ch in text:
        idx = _CHAR_TO_IDX.get(ch)
        if idx is None or idx == 0:
            raise ValueError(f"Invalid SCS token character {ch!r} in {text!r}")
        val += idx * mul
        mul *= 38
    return val


def decode_token(val: int) -> str:
    """Decode an unsigned uint64 SCS token back into its ASCII string."""
    if val == 0:
        return ""
    chars: List[str] = []
    v = val
    for _ in range(12):
        rem = v % 38
        v //= 38
        if rem == 0:
            break
        chars.append(TOKEN_ALPHABET[rem])
    return "".join(chars)


# ---------------------------------------------------------------------------
# Item Type Registry
# ---------------------------------------------------------------------------

ITEM_TYPE_NAMES: Dict[int, str] = {
    1: "terrain_item",
    2: "buildings_item",
    3: "road_item",
    4: "prefab_item",
    5: "model_item",
    6: "company_item",
    7: "services_item",
    8: "cut_plane_item",
    9: "mover_item",
    11: "env_area_item",
    12: "city_item",
    13: "hinge_item",
    15: "animated_model_item",
    18: "map_overlay_item",
    19: "ferry_item",
    21: "sound_item",
    22: "garage_item",
    23: "camera_point_item",
    28: "walker_item",
    34: "trigger_item",
    35: "fuel_pump_item",
    36: "sign_item",
    37: "bus_stop_item",
    38: "traffic_area_item",
    39: "bezier_patch_item",
    40: "compound_item",
    41: "trajectory_item",
    42: "map_area_item",
    43: "far_model_item",
    44: "curve_item",
    45: "camera_path_item",
    46: "cutscene_item",
    47: "hookup_item",
    48: "visibility_area_item",
    49: "gate_item",
}


# ---------------------------------------------------------------------------
# Low-level Binary Reader / Writer Helpers
# ---------------------------------------------------------------------------


class _Reader:
    __slots__ = ("buf", "pos")

    def __init__(self, buf: Union[bytes, bytearray, memoryview], pos: int = 0) -> None:
        self.buf = buf
        self.pos = pos

    def unpack(self, fmt: str) -> Tuple[object, ...]:
        sz = struct.calcsize(fmt)
        res = struct.unpack_from(fmt, self.buf, self.pos)
        self.pos += sz
        return res

    def read_u8(self) -> int:
        v = self.buf[self.pos]
        self.pos += 1
        return v

    def read_u16(self) -> int:
        v = struct.unpack_from("<H", self.buf, self.pos)[0]
        self.pos += 2
        return v

    def read_i32(self) -> int:
        v = struct.unpack_from("<i", self.buf, self.pos)[0]
        self.pos += 4
        return v

    def read_u32(self) -> int:
        v = struct.unpack_from("<I", self.buf, self.pos)[0]
        self.pos += 4
        return v

    def read_u64(self) -> int:
        v = struct.unpack_from("<Q", self.buf, self.pos)[0]
        self.pos += 8
        return v

    def read_i64(self) -> int:
        v = struct.unpack_from("<q", self.buf, self.pos)[0]
        self.pos += 8
        return v

    def read_f32(self) -> float:
        v = struct.unpack_from("<f", self.buf, self.pos)[0]
        self.pos += 4
        return v

    def read_bytes(self, n: int) -> bytes:
        out = bytes(self.buf[self.pos : self.pos + n])
        if len(out) != n:
            raise EOFError(f"Unexpected EOF reading {n} bytes at {self.pos:#x}")
        self.pos += n
        return out

    def read_u64_array(self, count: int) -> List[int]:
        if count == 0:
            return []
        vals = list(struct.unpack_from(f"<{count}Q", self.buf, self.pos))
        self.pos += count * 8
        return vals

    def read_u32_array(self, count: int) -> List[int]:
        if count == 0:
            return []
        vals = list(struct.unpack_from(f"<{count}I", self.buf, self.pos))
        self.pos += count * 4
        return vals

    def read_scs_string(self) -> bytes:
        slen = self.read_u64()
        return self.read_bytes(slen)

    @property
    def remaining(self) -> int:
        return len(self.buf) - self.pos


def _write_u64_array(out: bytearray, vals: List[int]) -> None:
    out.extend(struct.pack("<I", len(vals)))
    if vals:
        out.extend(struct.pack(f"<{len(vals)}Q", *vals))


def _write_u32_array(out: bytearray, vals: List[int]) -> None:
    out.extend(struct.pack("<I", len(vals)))
    if vals:
        out.extend(struct.pack(f"<{len(vals)}I", *vals))


def _write_scs_string(out: bytearray, data: bytes) -> None:
    out.extend(struct.pack("<Q", len(data)))
    out.extend(data)


# ---------------------------------------------------------------------------
# Header, Simple Sector Sidecars, and Nodes
# ---------------------------------------------------------------------------


@dataclass
class MapHeader:
    version: int = MAP_FORMAT_VERSION
    game_token: int = GAME_TOKEN_EURO2
    unknown: int = 0
    subversion: int = MAP_SUBVERSION

    def serialize(self) -> bytes:
        return struct.pack(
            "<4I", self.version, self.game_token, self.unknown, self.subversion
        )


def parse_map_header(r: _Reader) -> MapHeader:
    ver, game_tok, unk, subver = r.unpack("<4I")
    if ver != MAP_FORMAT_VERSION:
        raise ValueError(f"Unsupported map version {ver} (expected {MAP_FORMAT_VERSION})")
    return MapHeader(version=ver, game_token=game_tok, unknown=unk, subversion=subver)


@dataclass
class EuropeMbdFile:
    header: MapHeader
    seed_or_uid: int
    camera_floats: Tuple[float, ...]
    flag: int

    def serialize(self) -> bytes:
        return (
            self.header.serialize()
            + struct.pack("<Q11fB", self.seed_or_uid, *self.camera_floats, self.flag)
        )


def parse_mbd(data: bytes) -> EuropeMbdFile:
    r = _Reader(data)
    hdr = parse_map_header(r)
    vals = r.unpack("<Q11fB")
    if r.remaining != 0:
        raise ValueError(f"europe.mbd trailing bytes: {r.remaining}")
    return EuropeMbdFile(
        header=hdr, seed_or_uid=vals[0], camera_floats=vals[1:12], flag=vals[12]
    )


def serialize_mbd(mbd: EuropeMbdFile) -> bytes:
    return mbd.serialize()


@dataclass
class SectorDescFile:
    """40-byte sector bounding box descriptor (`.desc`)."""

    version: int
    min_x_raw: int
    min_z_raw: int
    max_x_raw: int
    max_z_raw: int
    unknown: int
    q1: int
    q2: int

    def serialize(self) -> bytes:
        return struct.pack(
            "<6iQQ",
            self.version,
            self.min_x_raw,
            self.min_z_raw,
            self.max_x_raw,
            self.max_z_raw,
            self.unknown,
            self.q1,
            self.q2,
        )


def parse_desc(data: bytes) -> SectorDescFile:
    if len(data) != 40:
        raise ValueError(f"Expected 40-byte .desc, got {len(data)}")
    ver, x0, z0, x1, z1, unk, q1, q2 = struct.unpack("<6iQQ", data)
    return SectorDescFile(ver, x0, z0, x1, z1, unk, q1, q2)


def serialize_desc(desc: SectorDescFile) -> bytes:
    return desc.serialize()


@dataclass
class SectorLayerFile:
    """24-byte editor layer visibility mask (`.layer`)."""

    header: MapHeader
    layer_mask: int = 0xFFFFFFFFFFFFFFFF

    def serialize(self) -> bytes:
        return self.header.serialize() + struct.pack("<Q", self.layer_mask)


def parse_layer(data: bytes) -> SectorLayerFile:
    r = _Reader(data)
    hdr = parse_map_header(r)
    mask = r.read_u64()
    if r.remaining != 0:
        raise ValueError(f".layer trailing bytes: {r.remaining}")
    return SectorLayerFile(header=hdr, layer_mask=mask)


def serialize_layer(layer: SectorLayerFile) -> bytes:
    return layer.serialize()


@dataclass
class Node:
    """56-byte sector graph node (position in 1/256m fixed point)."""

    uid: int
    pos_raw: Tuple[int, int, int]
    rot_raw: bytes  # 16 bytes (4x float32 quaternion; stored raw for NaN-safe exactness)
    backward_item_uid: int
    forward_item_uid: int
    flags: int

    @property
    def pos_meters(self) -> Tuple[float, float, float]:
        return (self.pos_raw[0] / 256.0, self.pos_raw[1] / 256.0, self.pos_raw[2] / 256.0)

    @property
    def rot(self) -> Tuple[float, float, float, float]:
        return struct.unpack("<4f", self.rot_raw)

    @classmethod
    def from_meters(
        cls,
        uid: int,
        x: float,
        y: float,
        z: float,
        rot: Tuple[float, float, float, float] = (1.0, 0.0, 0.0, 0.0),
        backward_item_uid: int = 0,
        forward_item_uid: int = 0,
        flags: int = 0,
    ) -> "Node":
        return cls(
            uid=uid,
            pos_raw=(round(x * 256.0), round(y * 256.0), round(z * 256.0)),
            rot_raw=struct.pack("<4f", *rot),
            backward_item_uid=backward_item_uid,
            forward_item_uid=forward_item_uid,
            flags=flags,
        )

    def serialize(self) -> bytes:
        return (
            struct.pack("<Q3i", self.uid, *self.pos_raw)
            + self.rot_raw
            + struct.pack(
                "<QQI",
                self.backward_item_uid,
                self.forward_item_uid,
                self.flags,
            )
        )


def parse_node(r: _Reader) -> Node:
    uid, x, y, z = r.unpack("<Q3i")
    rot_raw = r.read_bytes(16)
    bw, fw, flags = r.unpack("<QQI")
    return Node(
        uid=uid,
        pos_raw=(x, y, z),
        rot_raw=rot_raw,
        backward_item_uid=bw,
        forward_item_uid=fw,
        flags=flags,
    )


# ---------------------------------------------------------------------------
# TerrainGrid Sub-structure (TerrainItem, BezierPatchItem, .data)
# ---------------------------------------------------------------------------


@dataclass
class TerrainGrid:
    materials_raw: bytes  # mc * 10B: (material_token u64, rot_or_flags u16)
    colors_raw: bytes     # cc * 4B: RGBA uint32 entries
    width: int
    height: int
    quads: List[int]      # qc * u32
    vertices_raw: bytes   # vc * 16B: (u16, u16, 3*f32)
    normals_raw: bytes    # nc * 16B: (u32, 3*f32)

    @property
    def material_count(self) -> int:
        return len(self.materials_raw) // 10

    @property
    def color_count(self) -> int:
        return len(self.colors_raw) // 4

    @property
    def vertex_count(self) -> int:
        return len(self.vertices_raw) // 16

    @property
    def normal_count(self) -> int:
        return len(self.normals_raw) // 16

    def serialize(self) -> bytes:
        out = bytearray()
        out.extend(struct.pack("<H", self.material_count))
        out.extend(self.materials_raw)
        out.extend(struct.pack("<H", self.color_count))
        out.extend(self.colors_raw)
        out.extend(struct.pack("<HH", self.width, self.height))
        _write_u32_array(out, self.quads)
        out.extend(struct.pack("<I", self.vertex_count))
        out.extend(self.vertices_raw)
        out.extend(struct.pack("<I", self.normal_count))
        out.extend(self.normals_raw)
        return bytes(out)


def parse_terrain_grid(r: _Reader) -> TerrainGrid:
    mc = r.read_u16()
    mats = r.read_bytes(mc * 10)
    cc = r.read_u16()
    cols = r.read_bytes(cc * 4)
    w = r.read_u16()
    h = r.read_u16()
    qc = r.read_u32()
    quads = r.read_u32_array(qc)
    vc = r.read_u32()
    verts = r.read_bytes(vc * 16)
    nc = r.read_u32()
    norms = r.read_bytes(nc * 16)
    return TerrainGrid(
        materials_raw=mats,
        colors_raw=cols,
        width=w,
        height=h,
        quads=quads,
        vertices_raw=verts,
        normals_raw=norms,
    )


# ---------------------------------------------------------------------------
# Item Header & Body Structures (.base / .aux)
# ---------------------------------------------------------------------------


@dataclass
class ItemHeader:
    """57-byte common header for every map item."""

    item_type: int
    uid: int
    kdop_raw: bytes  # 40 bytes = 5*f32 kdop_min + 5*f32 kdop_max
    flags: int
    view_dist: int

    @property
    def kdop_min(self) -> Tuple[float, ...]:
        return struct.unpack_from("<5f", self.kdop_raw, 0)

    @property
    def kdop_max(self) -> Tuple[float, ...]:
        return struct.unpack_from("<5f", self.kdop_raw, 20)

    @classmethod
    def make(
        cls,
        item_type: int,
        uid: int,
        kdop_min: Tuple[float, ...] = (0.0, 0.0, 0.0, 0.0, 0.0),
        kdop_max: Tuple[float, ...] = (0.0, 0.0, 0.0, 0.0, 0.0),
        flags: int = 0,
        view_dist: int = 120,
    ) -> "ItemHeader":
        return cls(
            item_type=item_type,
            uid=uid,
            kdop_raw=struct.pack("<5f5f", *kdop_min, *kdop_max),
            flags=flags,
            view_dist=view_dist,
        )

    def serialize(self) -> bytes:
        return (
            struct.pack("<IQ", self.item_type, self.uid)
            + self.kdop_raw
            + struct.pack("<IB", self.flags, self.view_dist)
        )


def parse_item_header(r: _Reader) -> ItemHeader:
    itype, uid = r.unpack("<IQ")
    kdop = r.read_bytes(40)
    flags, vdist = r.unpack("<IB")
    return ItemHeader(itype, uid, kdop, flags, vdist)


@dataclass
class TerrainItemBody:
    """Type 1: TerrainItem."""

    pre_data: bytes       # 238 bytes (0xee): nodes, step, side terrain configs, etc.
    stamps_raw: bytes     # sc * 20B
    grid_left: TerrainGrid
    grid_right: TerrainGrid
    tail_data: bytes      # 32 bytes

    @property
    def node0_uid(self) -> int:
        return struct.unpack_from("<Q", self.pre_data, 0)[0]

    @property
    def node1_uid(self) -> int:
        return struct.unpack_from("<Q", self.pre_data, 8)[0]

    def serialize(self) -> bytes:
        if len(self.pre_data) != 0xEE:
            raise ValueError("TerrainItemBody.pre_data must be 238 bytes")
        if len(self.stamps_raw) % 20 != 0:
            raise ValueError("TerrainItemBody.stamps_raw must be multiple of 20 bytes")
        if len(self.tail_data) != 32:
            raise ValueError("TerrainItemBody.tail_data must be 32 bytes")
        return (
            self.pre_data
            + struct.pack("<I", len(self.stamps_raw) // 20)
            + self.stamps_raw
            + self.grid_left.serialize()
            + self.grid_right.serialize()
            + self.tail_data
        )


@dataclass
class BuildingsItemBody:
    """Type 2: BuildingsItem."""

    scheme: int
    look_override: int
    node0_uid: int
    node1_uid: int
    length: float
    seed: int
    stretch: float
    counts: List[int]

    def serialize(self) -> bytes:
        out = bytearray(
            struct.pack(
                "<QQQQfIf",
                self.scheme,
                self.look_override,
                self.node0_uid,
                self.node1_uid,
                self.length,
                self.seed,
                self.stretch,
            )
        )
        _write_u32_array(out, self.counts)
        return bytes(out)


@dataclass
class RoadItemBody:
    """Type 3: RoadItem fixed 212-byte body (variable terrain grids live in `.data`)."""

    raw: bytes  # 212 bytes exact

    @property
    def road_flags(self) -> int:
        return struct.unpack_from("<I", self.raw, 0)[0]

    @property
    def road_look(self) -> int:
        return struct.unpack_from("<Q", self.raw, 4)[0]

    @property
    def node0_uid(self) -> int:
        return struct.unpack_from("<Q", self.raw, 0xC0)[0]

    @property
    def node1_uid(self) -> int:
        return struct.unpack_from("<Q", self.raw, 0xC8)[0]

    @property
    def length(self) -> float:
        return struct.unpack_from("<f", self.raw, 0xD0)[0]

    def serialize(self) -> bytes:
        if len(self.raw) != 212:
            raise ValueError(f"RoadItemBody.raw must be 212 bytes, got {len(self.raw)}")
        return self.raw


@dataclass
class PrefabItemBody:
    """Type 4: PrefabItem."""

    model: int
    variant: int
    add_parts: List[int]
    nodes: List[int]
    slave_items: List[int]
    tail_data: bytes  # 18 + 12 * len(nodes) bytes

    def serialize(self) -> bytes:
        out = bytearray(struct.pack("<QQ", self.model, self.variant))
        _write_u64_array(out, self.add_parts)
        _write_u64_array(out, self.nodes)
        _write_u64_array(out, self.slave_items)
        out.extend(self.tail_data)
        return bytes(out)


@dataclass
class ModelItemBody:
    """Type 5: ModelItem."""

    model: int
    look: int
    variant: int
    add_parts: List[int]
    tail_data: bytes  # 36 bytes: node_uid(Q), scale(3f), material(Q), color(I), rot_terrain(f)

    @property
    def node_uid(self) -> int:
        return struct.unpack_from("<Q", self.tail_data, 0)[0]

    @property
    def scale(self) -> Tuple[float, float, float]:
        return struct.unpack_from("<3f", self.tail_data, 8)

    def serialize(self) -> bytes:
        if len(self.tail_data) != 36:
            raise ValueError("ModelItemBody.tail_data must be 36 bytes")
        out = bytearray(struct.pack("<QQQ", self.model, self.look, self.variant))
        _write_u64_array(out, self.add_parts)
        out.extend(self.tail_data)
        return bytes(out)


@dataclass
class CompanyItemBody:
    """Type 6: CompanyItem."""

    city_token: int
    prefab_uid: int
    overlay_token: int
    node_uid: int
    spawn_points_raw: bytes  # cnt * 12B: (node_uid u64, flag_type u32)

    def serialize(self) -> bytes:
        return (
            struct.pack(
                "<QQQQI",
                self.city_token,
                self.prefab_uid,
                self.overlay_token,
                self.node_uid,
                len(self.spawn_points_raw) // 12,
            )
            + self.spawn_points_raw
        )


@dataclass
class ServicesItemBody:
    """Types 7 (ServicesItem) & 35 (FuelPumpItem)."""

    node_uid: int
    prefab_uid: int
    sub_items: List[int]

    def serialize(self) -> bytes:
        out = bytearray(struct.pack("<QQ", self.node_uid, self.prefab_uid))
        _write_u64_array(out, self.sub_items)
        return bytes(out)


@dataclass
class CutPlaneItemBody:
    """Type 8: CutPlaneItem."""

    nodes: List[int]

    def serialize(self) -> bytes:
        out = bytearray()
        _write_u64_array(out, self.nodes)
        return bytes(out)


@dataclass
class MoverItemBody:
    """Type 9: MoverItem."""

    tags: List[int]
    body_fixed: bytes  # 40 bytes: model, look, var, 3f, u32
    lengths_raw: bytes  # lc * 4B
    nodes: List[int]

    def serialize(self) -> bytes:
        if len(self.body_fixed) != 40:
            raise ValueError("MoverItemBody.body_fixed must be 40 bytes")
        out = bytearray()
        _write_u64_array(out, self.tags)
        out.extend(self.body_fixed)
        out.extend(struct.pack("<I", len(self.lengths_raw) // 4))
        out.extend(self.lengths_raw)
        _write_u64_array(out, self.nodes)
        return bytes(out)


@dataclass
class EnvAreaItemBody:
    """Type 11: EnvAreaItem."""

    raw: bytes  # 36 bytes

    def serialize(self) -> bytes:
        return self.raw


@dataclass
class CityItemBody:
    """Type 12: CityItem."""

    city_token: int
    width: float
    height: float
    node_uid: int

    def serialize(self) -> bytes:
        return struct.pack("<QffQ", self.city_token, self.width, self.height, self.node_uid)


@dataclass
class MapOverlayItemBody:
    """Type 18: MapOverlayItem."""

    name_token: int
    node_uid: int

    def serialize(self) -> bytes:
        return struct.pack("<QQ", self.name_token, self.node_uid)


@dataclass
class FerryItemBody:
    """Type 19: FerryItem."""

    ferry_port: int
    prefab_uid: int
    node_uid: int
    unload_offset_raw: bytes  # 12 bytes (3*f32)

    def serialize(self) -> bytes:
        return struct.pack("<QQQ", self.ferry_port, self.prefab_uid, self.node_uid) + self.unload_offset_raw


@dataclass
class GarageItemBody:
    """Type 22: GarageItem."""

    city_token: int
    garage_type: int
    node_uid: int
    prefab_uid: int
    children: List[int]

    def serialize(self) -> bytes:
        out = bytearray(
            struct.pack("<QIQQ", self.city_token, self.garage_type, self.node_uid, self.prefab_uid)
        )
        _write_u64_array(out, self.children)
        return bytes(out)


@dataclass
class CameraPointItemBody:
    """Type 23: CameraPointItem."""

    tags: List[int]
    node_uid: int

    def serialize(self) -> bytes:
        out = bytearray()
        _write_u64_array(out, self.tags)
        out.extend(struct.pack("<Q", self.node_uid))
        return bytes(out)


@dataclass
class TriggerAction:
    action_token: int
    has_params: int
    params_raw: bytes = b""
    strings: List[bytes] = field(default_factory=list)
    target_tags: List[int] = field(default_factory=list)
    tail_data: bytes = b""  # 8 bytes when has_params >= 0

    def serialize(self) -> bytes:
        out = bytearray(struct.pack("<Qi", self.action_token, self.has_params))
        if self.has_params >= 0:
            out.extend(self.params_raw)
            out.extend(struct.pack("<I", len(self.strings)))
            for s in self.strings:
                _write_scs_string(out, s)
            _write_u64_array(out, self.target_tags)
            out.extend(self.tail_data)
        return bytes(out)


@dataclass
class TriggerItemBody:
    """Type 34: TriggerItem."""

    tags: List[int]
    nodes: List[int]
    actions: List[TriggerAction]
    radius_raw: Optional[bytes] = None  # 4 bytes present iff len(nodes) == 1

    def serialize(self) -> bytes:
        out = bytearray()
        _write_u64_array(out, self.tags)
        _write_u64_array(out, self.nodes)
        out.extend(struct.pack("<I", len(self.actions)))
        for act in self.actions:
            out.extend(act.serialize())
        if len(self.nodes) == 1:
            assert self.radius_raw is not None
            out.extend(self.radius_raw)
        return bytes(out)


@dataclass
class SignOverrideEntry:
    token: int
    kind: int
    u16_val: Optional[int] = None
    u64_val: Optional[int] = None

    def serialize(self) -> bytes:
        out = bytearray(struct.pack("<QB", self.token, self.kind))
        if self.kind & 1:
            assert self.u16_val is not None
            out.extend(struct.pack("<H", self.u16_val))
        if self.kind & 2:
            assert self.u64_val is not None
            out.extend(struct.pack("<Q", self.u64_val))
        return bytes(out)


@dataclass
class SignBoardAttr:
    attr_type: int
    payload: bytes  # 5B (t=1), 8B (t in 2,3,4), 12B (t=6), or 4B + scs_str (t=5)

    def serialize(self) -> bytes:
        return struct.pack("<H", self.attr_type) + self.payload


@dataclass
class SignBoardOverride:
    header_data: bytes  # 12 bytes
    attrs: List[SignBoardAttr]

    def serialize(self) -> bytes:
        out = bytearray(self.header_data)
        out.extend(struct.pack("<I", len(self.attrs)))
        for a in self.attrs:
            out.extend(a.serialize())
        return bytes(out)


@dataclass
class SignItemBody:
    """Type 36: SignItem."""

    model: int
    node_uid: int
    look: int
    variant: int
    boards_raw: bytes  # board_cnt * 24B
    template_name: bytes
    c1_entries: List[SignOverrideEntry] = field(default_factory=list)
    c2_boards: List[SignBoardOverride] = field(default_factory=list)

    def serialize(self) -> bytes:
        board_cnt = len(self.boards_raw) // 24
        out = bytearray(
            struct.pack(
                "<QQQQB",
                self.model,
                self.node_uid,
                self.look,
                self.variant,
                board_cnt,
            )
        )
        out.extend(self.boards_raw)
        _write_scs_string(out, self.template_name)
        if len(self.template_name) > 0:
            out.extend(struct.pack("<I", len(self.c1_entries)))
            for e in self.c1_entries:
                out.extend(e.serialize())
            out.extend(struct.pack("<I", len(self.c2_boards)))
            for b in self.c2_boards:
                out.extend(b.serialize())
        return bytes(out)


@dataclass
class BusStopItemBody:
    """Type 37: BusStopItem."""

    city_token: int
    prefab_uid: int
    node_uid: int

    def serialize(self) -> bytes:
        return struct.pack("<QQQ", self.city_token, self.prefab_uid, self.node_uid)


@dataclass
class TrafficAreaItemBody:
    """Type 38: TrafficAreaItem."""

    tags: List[int]
    nodes: List[int]
    rule_and_tail: bytes  # 12 bytes: traffic_rule(8) + 4B

    def serialize(self) -> bytes:
        out = bytearray()
        _write_u64_array(out, self.tags)
        _write_u64_array(out, self.nodes)
        out.extend(self.rule_and_tail)
        return bytes(out)


@dataclass
class BezierPatchItemBody:
    """Type 39: BezierPatchItem."""

    header_raw: bytes  # 241 bytes
    stamps_raw: bytes  # sc * 20B
    grid: TerrainGrid

    def serialize(self) -> bytes:
        return (
            self.header_raw
            + struct.pack("<I", len(self.stamps_raw) // 20)
            + self.stamps_raw
            + self.grid.serialize()
        )


@dataclass
class CompoundItemBody:
    """Type 40: CompoundItem."""

    node_uid: int
    sub_items: List["MapItem"]
    sub_nodes: List[Node]

    def serialize(self) -> bytes:
        out = bytearray(struct.pack("<QI", self.node_uid, len(self.sub_items)))
        for it in self.sub_items:
            out.extend(it.serialize())
        out.extend(struct.pack("<I", len(self.sub_nodes)))
        for nd in self.sub_nodes:
            out.extend(nd.serialize())
        return bytes(out)


@dataclass
class TrajectoryItemBody:
    """Type 41: TrajectoryItem."""

    nodes: List[int]
    route_token: int
    checkpoints_raw: bytes  # chk_cnt * 28B
    rules_raw: bytes        # rc * 16B
    tags: List[int]

    def serialize(self) -> bytes:
        out = bytearray()
        _write_u64_array(out, self.nodes)
        out.extend(struct.pack("<QI", self.route_token, len(self.checkpoints_raw) // 28))
        out.extend(self.checkpoints_raw)
        out.extend(struct.pack("<I", len(self.rules_raw) // 16))
        out.extend(self.rules_raw)
        _write_u64_array(out, self.tags)
        return bytes(out)


@dataclass
class MapAreaItemBody:
    """Type 42: MapAreaItem."""

    nodes: List[int]
    color_index: int

    def serialize(self) -> bytes:
        out = bytearray()
        _write_u64_array(out, self.nodes)
        out.extend(struct.pack("<I", self.color_index))
        return bytes(out)


@dataclass
class FarModelItemBody:
    """Type 43: FarModelItem."""

    width_raw: bytes  # 8 bytes (2*f32)
    models_raw: bytes  # c0 * 20B
    children: List[int]
    nodes: List[int]

    def serialize(self) -> bytes:
        out = bytearray(self.width_raw)
        out.extend(struct.pack("<I", len(self.models_raw) // 20))
        out.extend(self.models_raw)
        _write_u64_array(out, self.children)
        _write_u64_array(out, self.nodes)
        return bytes(out)


@dataclass
class CurveLayer:
    header_raw: bytes  # 76 bytes
    counts: List[int]
    tail_raw: bytes    # 20 bytes

    def serialize(self) -> bytes:
        out = bytearray(self.header_raw)
        _write_u32_array(out, self.counts)
        out.extend(self.tail_raw)
        return bytes(out)


@dataclass
class CurveItemBody:
    """Type 44: CurveItem."""

    header_raw: bytes  # 36 bytes
    mask: int
    layers: List[CurveLayer]

    def serialize(self) -> bytes:
        out = bytearray(self.header_raw)
        out.extend(struct.pack("<I", self.mask))
        for lay in self.layers:
            out.extend(lay.serialize())
        return bytes(out)


@dataclass
class CameraPathItemBody:
    """Type 45: CameraPathItem."""

    tags: List[int]
    nodes: List[int]
    u0: List[int]
    c1: List[int]
    c2: int
    c2_data: bytes
    tail_raw: bytes  # 28 bytes

    def serialize(self) -> bytes:
        out = bytearray()
        _write_u64_array(out, self.tags)
        _write_u64_array(out, self.nodes)
        _write_u64_array(out, self.u0)
        _write_u64_array(out, self.c1)
        out.extend(struct.pack("<I", self.c2))
        out.extend(self.c2_data)
        out.extend(self.tail_raw)
        return bytes(out)


@dataclass
class CutsceneItemBody:
    """Type 46: CutsceneItem."""

    tags: List[int]
    node_uid: int
    u1: int
    vals: List[int]
    strings: List[bytes]
    c1_raw: bytes  # c1 * 16B
    u3: int
    entries: List[Tuple[bytes, bytes]]  # (str, c3 * 16B)

    def serialize(self) -> bytes:
        out = bytearray()
        _write_u64_array(out, self.tags)
        out.extend(struct.pack("<QI", self.node_uid, self.u1))
        _write_u32_array(out, self.vals)
        out.extend(struct.pack("<I", len(self.strings)))
        for s in self.strings:
            _write_scs_string(out, s)
        out.extend(struct.pack("<I", len(self.c1_raw) // 16))
        out.extend(self.c1_raw)
        out.extend(struct.pack("<II", self.u3, len(self.entries)))
        for s, blk in self.entries:
            _write_scs_string(out, s)
            out.extend(struct.pack("<I", len(blk) // 16))
            out.extend(blk)
        return bytes(out)


@dataclass
class HookupItemBody:
    """Type 47: HookupItem."""

    name: bytes
    node_uid: int

    def serialize(self) -> bytes:
        out = bytearray()
        _write_scs_string(out, self.name)
        out.extend(struct.pack("<Q", self.node_uid))
        return bytes(out)


@dataclass
class VisibilityAreaItemBody:
    """Type 48: VisibilityAreaItem."""

    header_raw: bytes  # 16 bytes: node_uid(Q), w(f), h(f)
    children: List[int]

    def serialize(self) -> bytes:
        out = bytearray(self.header_raw)
        _write_u64_array(out, self.children)
        return bytes(out)


@dataclass
class GateItemBody:
    """Type 49: GateItem."""

    model: int
    nodes: List[int]
    activation0: Tuple[bytes, int]
    activation1: Tuple[bytes, int]

    def serialize(self) -> bytes:
        out = bytearray(struct.pack("<Q", self.model))
        _write_u64_array(out, self.nodes)
        for s, val in (self.activation0, self.activation1):
            _write_scs_string(out, s)
            out.extend(struct.pack("<i", val))
        return bytes(out)


ItemBody = Union[
    TerrainItemBody,
    BuildingsItemBody,
    RoadItemBody,
    PrefabItemBody,
    ModelItemBody,
    CompanyItemBody,
    ServicesItemBody,
    CutPlaneItemBody,
    MoverItemBody,
    EnvAreaItemBody,
    CityItemBody,
    MapOverlayItemBody,
    FerryItemBody,
    GarageItemBody,
    CameraPointItemBody,
    TriggerItemBody,
    SignItemBody,
    BusStopItemBody,
    TrafficAreaItemBody,
    BezierPatchItemBody,
    CompoundItemBody,
    TrajectoryItemBody,
    MapAreaItemBody,
    FarModelItemBody,
    CurveItemBody,
    CameraPathItemBody,
    CutsceneItemBody,
    HookupItemBody,
    VisibilityAreaItemBody,
    GateItemBody,
]


@dataclass
class MapItem:
    header: ItemHeader
    body: ItemBody

    @property
    def item_type(self) -> int:
        return self.header.item_type

    @property
    def uid(self) -> int:
        return self.header.uid

    def serialize(self) -> bytes:
        return self.header.serialize() + self.body.serialize()


def parse_item(r: _Reader) -> MapItem:
    hdr = parse_item_header(r)
    t = hdr.item_type

    if t == 1:
        pre = r.read_bytes(0xEE)
        sc = r.read_u32()
        stamps = r.read_bytes(sc * 20)
        g0 = parse_terrain_grid(r)
        g1 = parse_terrain_grid(r)
        tail = r.read_bytes(32)
        body: ItemBody = TerrainItemBody(pre, stamps, g0, g1, tail)
    elif t == 2:
        scheme, look_ov, n0, n1, length, seed, stretch, cnt = r.unpack("<QQQQfIfI")
        counts = r.read_u32_array(cnt)
        body = BuildingsItemBody(scheme, look_ov, n0, n1, length, seed, stretch, counts)
    elif t == 3:
        body = RoadItemBody(r.read_bytes(212))
    elif t == 4:
        model, var = r.unpack("<QQ")
        add_parts = r.read_u64_array(r.read_u32())
        nodes = r.read_u64_array(r.read_u32())
        slaves = r.read_u64_array(r.read_u32())
        tail = r.read_bytes(18 + 12 * len(nodes))
        body = PrefabItemBody(model, var, add_parts, nodes, slaves, tail)
    elif t == 5:
        model, look, var = r.unpack("<QQQ")
        add_parts = r.read_u64_array(r.read_u32())
        tail = r.read_bytes(36)
        body = ModelItemBody(model, look, var, add_parts, tail)
    elif t == 6:
        city, pref, ov, node, cnt = r.unpack("<QQQQI")
        body = CompanyItemBody(city, pref, ov, node, r.read_bytes(cnt * 12))
    elif t in (7, 35):
        node, pref = r.unpack("<QQ")
        subs = r.read_u64_array(r.read_u32())
        body = ServicesItemBody(node, pref, subs)
    elif t == 8:
        body = CutPlaneItemBody(r.read_u64_array(r.read_u32()))
    elif t == 9:
        tags = r.read_u64_array(r.read_u32())
        bf = r.read_bytes(40)
        lc = r.read_u32()
        lens = r.read_bytes(lc * 4)
        nodes = r.read_u64_array(r.read_u32())
        body = MoverItemBody(tags, bf, lens, nodes)
    elif t == 11:
        body = EnvAreaItemBody(r.read_bytes(36))
    elif t == 12:
        city_tok, w, h, nuid = r.unpack("<QffQ")
        body = CityItemBody(city_tok, w, h, nuid)
    elif t == 18:
        name, nuid = r.unpack("<QQ")
        body = MapOverlayItemBody(name, nuid)
    elif t == 19:
        fp, pref, nuid = r.unpack("<QQQ")
        body = FerryItemBody(fp, pref, nuid, r.read_bytes(12))
    elif t == 22:
        city, gt, nuid, pref = r.unpack("<QIQQ")
        children = r.read_u64_array(r.read_u32())
        body = GarageItemBody(city, gt, nuid, pref, children)
    elif t == 23:
        tags = r.read_u64_array(r.read_u32())
        body = CameraPointItemBody(tags, r.read_u64())
    elif t == 34:
        tags = r.read_u64_array(r.read_u32())
        nodes = r.read_u64_array(r.read_u32())
        ac = r.read_u32()
        actions: List[TriggerAction] = []
        for _ in range(ac):
            tok, has_p = r.unpack("<Qi")
            if has_p == -1:
                actions.append(TriggerAction(tok, has_p))
            elif has_p >= 0:
                p_raw = r.read_bytes(4 * has_p)
                sc = r.read_u32()
                strs = [r.read_scs_string() for _ in range(sc)]
                ttags = r.read_u64_array(r.read_u32())
                td = r.read_bytes(8)
                actions.append(TriggerAction(tok, has_p, p_raw, strs, ttags, td))
            else:
                raise ValueError(f"Unexpected TriggerAction has_p={has_p}")
        rad = r.read_bytes(4) if len(nodes) == 1 else None
        body = TriggerItemBody(tags, nodes, actions, rad)
    elif t == 36:
        model, nuid, look, var, bcnt = r.unpack("<QQQQB")
        boards = r.read_bytes(bcnt * 24)
        tmpl = r.read_scs_string()
        c1_list: List[SignOverrideEntry] = []
        c2_list: List[SignBoardOverride] = []
        if len(tmpl) > 0:
            c1 = r.read_u32()
            for _ in range(c1):
                tok, kind = r.unpack("<QB")
                u16v = r.read_u16() if (kind & 1) else None
                u64v = r.read_u64() if (kind & 2) else None
                c1_list.append(SignOverrideEntry(tok, kind, u16v, u64v))
            c2 = r.read_u32()
            for _ in range(c2):
                h12 = r.read_bytes(12)
                ac = r.read_u32()
                attrs: List[SignBoardAttr] = []
                for _ in range(ac):
                    at = r.read_u16()
                    if at == 1:
                        pl = r.read_bytes(5)
                    elif at in (2, 3, 4):
                        pl = r.read_bytes(8)
                    elif at == 6:
                        pl = r.read_bytes(12)
                    elif at == 5:
                        idx_b = r.read_bytes(4)
                        slen_b = r.read_bytes(8)
                        sl = struct.unpack("<Q", slen_b)[0]
                        pl = idx_b + slen_b + r.read_bytes(sl)
                    else:
                        raise ValueError(f"Unknown SignBoardAttr type={at}")
                    attrs.append(SignBoardAttr(at, pl))
                c2_list.append(SignBoardOverride(h12, attrs))
        body = SignItemBody(model, nuid, look, var, boards, tmpl, c1_list, c2_list)
    elif t == 37:
        city, pref, nuid = r.unpack("<QQQ")
        body = BusStopItemBody(city, pref, nuid)
    elif t == 38:
        tags = r.read_u64_array(r.read_u32())
        nodes = r.read_u64_array(r.read_u32())
        body = TrafficAreaItemBody(tags, nodes, r.read_bytes(12))
    elif t == 39:
        hdr_raw = r.read_bytes(241)
        sc = r.read_u32()
        stamps = r.read_bytes(sc * 20)
        grid = parse_terrain_grid(r)
        body = BezierPatchItemBody(hdr_raw, stamps, grid)
    elif t == 40:
        nuid = r.read_u64()
        sub_ic = r.read_u32()
        sub_items = [parse_item(r) for _ in range(sub_ic)]
        sub_nc = r.read_u32()
        sub_nodes = [parse_node(r) for _ in range(sub_nc)]
        body = CompoundItemBody(nuid, sub_items, sub_nodes)
    elif t == 41:
        nodes = r.read_u64_array(r.read_u32())
        rt = r.read_u64()
        chks = r.read_bytes(r.read_u32() * 28)
        rules = r.read_bytes(r.read_u32() * 16)
        tags = r.read_u64_array(r.read_u32())
        body = TrajectoryItemBody(nodes, rt, chks, rules, tags)
    elif t == 42:
        nodes = r.read_u64_array(r.read_u32())
        body = MapAreaItemBody(nodes, r.read_u32())
    elif t == 43:
        wh = r.read_bytes(8)
        models = r.read_bytes(r.read_u32() * 20)
        children = r.read_u64_array(r.read_u32())
        nodes = r.read_u64_array(r.read_u32())
        body = FarModelItemBody(wh, models, children, nodes)
    elif t == 44:
        hdr_raw = r.read_bytes(36)
        mask = r.read_u32()
        layers = []
        for _ in range(mask.bit_count()):
            lh = r.read_bytes(76)
            cnts = r.read_u32_array(r.read_u32())
            lt = r.read_bytes(20)
            layers.append(CurveLayer(lh, cnts, lt))
        body = CurveItemBody(hdr_raw, mask, layers)
    elif t == 45:
        tags = r.read_u64_array(r.read_u32())
        nodes = r.read_u64_array(r.read_u32())
        u0 = r.read_u64_array(r.read_u32())
        c1 = r.read_u64_array(r.read_u32())
        c2 = r.read_u32()
        if c2 == 0:
            c2_data = b""
        elif c2 == 1:
            c2_data = r.read_bytes(16)
        else:
            c2_data = r.read_bytes(16 + (c2 - 1) * 40)
        tail = r.read_bytes(28)
        body = CameraPathItemBody(tags, nodes, u0, c1, c2, c2_data, tail)
    elif t == 46:
        tags = r.read_u64_array(r.read_u32())
        nuid, u1 = r.unpack("<QI")
        vals = r.read_u32_array(r.read_u32())
        strs = [r.read_scs_string() for _ in range(r.read_u32())]
        c1_raw = r.read_bytes(r.read_u32() * 16)
        u3, c2 = r.unpack("<II")
        entries: List[Tuple[bytes, bytes]] = []
        for _ in range(c2):
            s = r.read_scs_string()
            blk = r.read_bytes(r.read_u32() * 16)
            entries.append((s, blk))
        body = CutsceneItemBody(tags, nuid, u1, vals, strs, c1_raw, u3, entries)
    elif t == 47:
        body = HookupItemBody(r.read_scs_string(), r.read_u64())
    elif t == 48:
        hr = r.read_bytes(16)
        children = r.read_u64_array(r.read_u32())
        body = VisibilityAreaItemBody(hr, children)
    elif t == 49:
        model = r.read_u64()
        nodes = r.read_u64_array(r.read_u32())
        a0 = (r.read_scs_string(), r.read_i32())
        a1 = (r.read_scs_string(), r.read_i32())
        body = GateItemBody(model, nodes, a0, a1)
    else:
        raise KeyError(f"Unsupported item_type={t} at uid={hdr.uid:#x}")

    return MapItem(hdr, body)


# ---------------------------------------------------------------------------
# .base / .aux Container File
# ---------------------------------------------------------------------------


@dataclass
class SectorItemsFile:
    header: MapHeader
    items: List[MapItem]
    nodes: List[Node]
    vis_children: List[int]

    def serialize(self) -> bytes:
        out = bytearray(self.header.serialize())
        out.extend(struct.pack("<I", len(self.items)))
        for item in self.items:
            out.extend(item.serialize())
        out.extend(struct.pack("<I", len(self.nodes)))
        for node in self.nodes:
            out.extend(node.serialize())
        _write_u64_array(out, self.vis_children)
        return bytes(out)


def parse_sector_items(data: bytes) -> SectorItemsFile:
    r = _Reader(data)
    hdr = parse_map_header(r)
    item_count = r.read_u32()
    items = [parse_item(r) for _ in range(item_count)]
    node_count = r.read_u32()
    nodes = [parse_node(r) for _ in range(node_count)]
    vis_children = r.read_u64_array(r.read_u32())
    if r.remaining != 0:
        raise ValueError(f"Sector container unparsed trailing bytes: {r.remaining}")
    return SectorItemsFile(hdr, items, nodes, vis_children)


def serialize_sector_items(sec: SectorItemsFile) -> bytes:
    return sec.serialize()


# ---------------------------------------------------------------------------
# .data Sector Geometry & Terrain Cache File
# ---------------------------------------------------------------------------


@dataclass
class RoadDataRecord:
    """Variable terrain/stamp/edge geometry record for RoadItem (type 3) in `.data`."""

    uid: int
    pre_left: bytes         # 90 bytes (0x5a)
    grid_left: TerrainGrid
    pre_right: bytes        # 82 bytes
    grid_right: TerrainGrid
    mid_header: bytes       # 42 bytes
    stamps_raw: bytes       # sc * 20B
    side_uids_0: List[int]  # cnt0 * u64
    side_uids_1: List[int]  # cnt1 * u64
    edges_a_raw: bytes      # cA * 20B
    edges_b_raw: bytes      # cB * 20B
    edges_c_raw: bytes      # cC * 12B
    edges_d_raw: bytes      # cD * 12B
    tail_tokens: Tuple[int, int, int, int]  # 32 bytes (4*u64 edge/railing tokens)

    def serialize(self) -> bytes:
        out = bytearray(struct.pack("<Q", self.uid))
        out.extend(self.pre_left)
        out.extend(self.grid_left.serialize())
        out.extend(self.pre_right)
        out.extend(self.grid_right.serialize())
        out.extend(self.mid_header)
        out.extend(struct.pack("<I", len(self.stamps_raw) // 20))
        out.extend(self.stamps_raw)
        _write_u64_array(out, self.side_uids_0)
        _write_u64_array(out, self.side_uids_1)
        out.extend(struct.pack("<I", len(self.edges_a_raw) // 20))
        out.extend(self.edges_a_raw)
        out.extend(struct.pack("<I", len(self.edges_b_raw) // 20))
        out.extend(self.edges_b_raw)
        out.extend(struct.pack("<I", len(self.edges_c_raw) // 12))
        out.extend(self.edges_c_raw)
        out.extend(struct.pack("<I", len(self.edges_d_raw) // 12))
        out.extend(self.edges_d_raw)
        out.extend(struct.pack("<4Q", *self.tail_tokens))
        return bytes(out)


@dataclass
class PrefabDataRecord:
    """Variable terrain/corner geometry record for PrefabItem (type 4) in `.data`."""

    uid: int
    corners_hdr: bytes                  # 236 bytes (0xec = 0xf4 - 8)
    extra_32_raw: bytes                 # c0 * 32B
    seed_or_flags: int                  # u32
    extra_20_raw: bytes                 # c1 * 20B
    corner_looks_raw: bytes             # 144 bytes (6 corners * 3 u64 tokens)
    corner_grids: Tuple[
        TerrainGrid, TerrainGrid, TerrainGrid, TerrainGrid, TerrainGrid, TerrainGrid
    ]

    def serialize(self) -> bytes:
        out = bytearray(struct.pack("<Q", self.uid))
        out.extend(self.corners_hdr)
        out.extend(struct.pack("<I", len(self.extra_32_raw) // 32))
        out.extend(self.extra_32_raw)
        out.extend(struct.pack("<II", self.seed_or_flags, len(self.extra_20_raw) // 20))
        out.extend(self.extra_20_raw)
        out.extend(self.corner_looks_raw)
        for grid in self.corner_grids:
            out.extend(grid.serialize())
        return bytes(out)


@dataclass
class SectorDataFile:
    header: MapHeader
    records: List[Union[RoadDataRecord, PrefabDataRecord]]
    eof_marker: int = -1

    def serialize(self) -> bytes:
        out = bytearray(self.header.serialize())
        for rec in self.records:
            out.extend(rec.serialize())
        out.extend(struct.pack("<q", self.eof_marker))
        return bytes(out)


def parse_sector_data(data: bytes, item_types_by_uid: Dict[int, int]) -> SectorDataFile:
    """Parse `.data` stream using UID -> item_type lookup from `.base`/`.aux`."""
    r = _Reader(data)
    hdr = parse_map_header(r)
    records: List[Union[RoadDataRecord, PrefabDataRecord]] = []
    eof_marker = -1

    while r.remaining > 0:
        uid = r.read_u64()
        if uid == 0xFFFFFFFFFFFFFFFF:
            eof_marker = -1
            break
        itype = item_types_by_uid.get(uid)
        if itype is None:
            raise KeyError(f"UID {uid:#x} in .data not found in .base/.aux")

        if itype == 3:
            pre_left = r.read_bytes(0x5A)
            g0 = parse_terrain_grid(r)
            pre_right = r.read_bytes(82)
            g1 = parse_terrain_grid(r)
            mid_hdr = r.read_bytes(42)
            sc = r.read_u32()
            stamps = r.read_bytes(sc * 20)
            s0 = r.read_u64_array(r.read_u32())
            s1 = r.read_u64_array(r.read_u32())
            ea = r.read_bytes(r.read_u32() * 20)
            eb = r.read_bytes(r.read_u32() * 20)
            ec = r.read_bytes(r.read_u32() * 12)
            ed = r.read_bytes(r.read_u32() * 12)
            tail = r.unpack("<4Q")
            records.append(
                RoadDataRecord(
                    uid=uid,
                    pre_left=pre_left,
                    grid_left=g0,
                    pre_right=pre_right,
                    grid_right=g1,
                    mid_header=mid_hdr,
                    stamps_raw=stamps,
                    side_uids_0=s0,
                    side_uids_1=s1,
                    edges_a_raw=ea,
                    edges_b_raw=eb,
                    edges_c_raw=ec,
                    edges_d_raw=ed,
                    tail_tokens=(tail[0], tail[1], tail[2], tail[3]),  # type: ignore[arg-type]
                )
            )
        elif itype == 4:
            chdr = r.read_bytes(0xEC)
            e32 = r.read_bytes(r.read_u32() * 32)
            seed_flags = r.read_u32()
            e20 = r.read_bytes(r.read_u32() * 20)
            looks = r.read_bytes(144)
            grids = tuple(parse_terrain_grid(r) for _ in range(6))
            records.append(
                PrefabDataRecord(
                    uid=uid,
                    corners_hdr=chdr,
                    extra_32_raw=e32,
                    seed_or_flags=seed_flags,
                    extra_20_raw=e20,
                    corner_looks_raw=looks,
                    corner_grids=grids,  # type: ignore[arg-type]
                )
            )
        else:
            raise KeyError(f"Unsupported item_type={itype} in .data (uid={uid:#x})")
    else:
        raise EOFError("Missing 0xFFFFFFFFFFFFFFFF EOF sentinel in .data")

    if r.remaining != 0:
        raise ValueError(f".data trailing bytes after EOF sentinel: {r.remaining}")
    return SectorDataFile(hdr, records, eof_marker)


def serialize_sector_data(sec_data: SectorDataFile) -> bytes:
    return sec_data.serialize()


# ---------------------------------------------------------------------------
# High-Level Sector Bundle Helper
# ---------------------------------------------------------------------------


@dataclass
class SectorBundle:
    name: str
    base: SectorItemsFile
    aux: SectorItemsFile
    data: SectorDataFile
    desc: SectorDescFile
    layer: Optional[SectorLayerFile] = None

    def item_type_map(self) -> Dict[int, int]:
        mapping: Dict[int, int] = {}
        for item in self.base.items:
            mapping[item.uid] = item.item_type
        for item in self.aux.items:
            mapping[item.uid] = item.item_type
        return mapping


def parse_sector_bytes(
    name: str,
    base_bytes: bytes,
    aux_bytes: bytes,
    data_bytes: bytes,
    desc_bytes: bytes,
    layer_bytes: Optional[bytes] = None,
) -> SectorBundle:
    base_file = parse_sector_items(base_bytes)
    aux_file = parse_sector_items(aux_bytes)
    uid_map = {it.uid: it.item_type for it in base_file.items}
    uid_map.update({it.uid: it.item_type for it in aux_file.items})
    data_file = parse_sector_data(data_bytes, uid_map)
    desc_file = parse_desc(desc_bytes)
    layer_file = parse_layer(layer_bytes) if layer_bytes is not None else None
    return SectorBundle(name, base_file, aux_file, data_file, desc_file, layer_file)
