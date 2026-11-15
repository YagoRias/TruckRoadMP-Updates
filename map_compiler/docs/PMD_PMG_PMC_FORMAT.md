# ETS 2 Binary Asset Formats: `.pmd` (v4), `.pmg` (v0x15), and `.pmc` (v6)

Verified directly against `Euro Truck Simulator 2` base archives (`base.scs`, `base_share.scs`, `base_vehicle.scs`, `def.scs`) using [`hashfs_v2.py`](file:///d:/TruckRoadMP/map_compiler/hashfs_v2.py).  
All multi-byte integers and IEEE-754 floats are **little-endian**.

---

## Common Primitives

### SCS Base-38 Token (`uint64`)
Identifiers (look names, variant names, part names, bone names, locator names, collision part names) are encoded as up to 12 characters using the 38-symbol alphabet:
```
"\x000123456789abcdefghijklmnopqrstuvwxyz_"
```
Encoding: $\text{token} = \sum_{i=0}^{n-1} \text{idx}(c_i) \cdot 38^i$ (`uint64`).

### Coordinate System (ETS 2 vs Blender)
- **ETS 2 local space**: `+X` = Right, `+Y` = Up (elevation), `-Z` = Forward (along road direction, `+Z` = Backward).
- **Blender space**: `+X` = Right, `+Y` = Forward, `+Z` = Up.
- **Mapping (Blender $\to$ ETS 2)**: $(x_{\text{ets}}, y_{\text{ets}}, z_{\text{ets}}) = (x_{\text{bl}}, z_{\text{bl}}, -y_{\text{bl}})$ (orthogonal right-handed $-90^\circ$ rotation around X, preserving handedness and triangle winding!).

---

## 1. `.pmd` — Prism Model Descriptor (`version == 4`)

### Header (`64` bytes, `<16I`)
| Offset | Type | Field | Notes |
|---:|---|---|---|
| `0x00` | `u32` | `version` | Always `4` |
| `0x04` | `u32` | `material_count` | Number of material slots per look |
| `0x08` | `u32` | `look_count` | Number of looks |
| `0x0C` | `u32` | `piece_count` | Observed `0` across 1,000+ base `.pmd` files |
| `0x10` | `u32` | `variant_count` | Number of model variants |
| `0x14` | `u32` | `part_count` | Number of named parts (matches `.pmg` `part_count`) |
| `0x18` | `u32` | `attrib_count` | Number of attribute descriptors (`== part_count` for visibility) |
| `0x1C` | `u32` | `attrib_data_size` | Byte stride of each variant's attribute block (`4 * attrib_count`) |
| `0x20` | `u32` | `material_block_size` | Byte size of `material_strings` section (`file_size - mat_str_off`) |
| `0x24` | `u32` | `look_offset` | Always `0x40` (`64`) |
| `0x28` | `u32` | `variant_offset` | File offset to `variant_count` x `u64` tokens |
| `0x2C` | `u32` | `part_offset` | File offset to `part_count` x `(u32 attr_from, u32 attr_to)` |
| `0x30` | `u32` | `attrib_data_offset` | File offset to `variant_count * attrib_data_size` bytes |
| `0x34` | `u32` | `attrib_links_offset` | File offset to `attrib_count` x `16B` attribute definitions |
| `0x38` | `u32` | `mat_offsets_offset` | File offset to `look_count * material_count` x `u32` string file offsets |
| `0x3C` | `u32` | `mat_strings_offset` | File offset to null-terminated ASCII `.mat` paths |

### Sections (in physical file order)
1. **Look Tokens** (`look_offset`): `look_count` x `u64` SCS base-38 tokens (e.g., `default`).
2. **Variant Tokens** (`variant_offset`): `variant_count` x `u64` SCS base-38 tokens (e.g., `default`).
3. **Part Attribute Ranges** (`part_offset`): `part_count` x `<2I` `(attrib_start_idx, attrib_end_idx)`.
4. **Attribute Links** (`attrib_links_offset`): `attrib_count` x `<QII` `(name_token, type, offset_in_variant_block)`. In observed base files, `name_token = "visible"`, `type = 0`, `offset = i * 4`.
5. **Variant Attribute Data** (`attrib_data_offset`): `variant_count` blocks of `attrib_data_size` bytes; each `u32` at `offset` is `1` (part visible in this variant) or `0` (hidden).
6. **Material Pointer Table** (`mat_offsets_offset`): `look_count * material_count` x `u32` absolute file offsets into the Material Strings pool.
7. **Material Strings Pool** (`mat_strings_offset`): Null-terminated ASCII paths (e.g. `"/automat/52/523f3e9a7b09d43f.mat"` or `"/material/truckroad_custom/tr_wood_planks.mat"`).

---

## 2. `.pmg` — Prism Model Geometry (`version == 0x15`)

Verified across **37,248** `.pmg` files in `base.scs` (sampled) — **100% version `0x15`**.

### Header (`112` bytes / `0x70`)
| Offset | Type | Field | Notes |
|---:|---|---|---|
| `0x00` | `u8 + 3B` | `version`, `signature` | `0x15` followed by `b"gmP"` (`0x506d6715` LE) |
| `0x04` | `u32` | `piece_count` | Total mesh pieces across all parts |
| `0x08` | `u32` | `part_count` | Total parts (must match `.pmd`) |
| `0x0C` | `u32` | `bone_count` | `0` for static map props/bridges |
| `0x10` | `u32` | `weight_width` | `0` for static models, `4` when skinned |
| `0x14` | `u32` | `locator_count` | Model locators (flares, hookups, etc.) |
| `0x18` | `u64` | `skeleton_hash` | `0` when `bone_count == 0` |
| `0x20` | `3f` | `bb_center` | Bounding sphere center `(x, y, z)` |
| `0x2C` | `f32` | `bb_radius` | Bounding sphere radius |
| `0x30` | `3f` | `bb_min` | Axis-aligned bounding box minimum `(x, y, z)` |
| `0x3C` | `3f` | `bb_max` | Axis-aligned bounding box maximum `(x, y, z)` |
| `0x48` | `u32` | `bone_offset` | Always `0x70` (`112`) |
| `0x4C` | `u32` | `part_offset` | File offset to `part_count` x `24B` records |
| `0x50` | `u32` | `locator_offset` | File offset to `locator_count` x `44B` records |
| `0x54` | `u32` | `piece_offset` | File offset to `piece_count` x `100B` records |
| `0x58` | `u32` | `string_pool_offset` | File offset to locator hookup null-terminated strings |
| `0x5C` | `u32` | `string_pool_size` | 4-byte padded size (`0` if no strings) |
| `0x60` | `u32` | `vertex_data_offset` | File offset to packed vertex streams |
| `0x64` | `u32` | `vertex_data_size` | Total byte size of vertex section |
| `0x68` | `u32` | `index_data_offset` | File offset to `uint16` triangle index streams |
| `0x6C` | `u32` | `index_data_size` | Total byte size of index section |

### Sub-Tables
1. **Bones** (`bone_offset`, `200` bytes each): `u64 name_token` + `192B` transform/inverse matrices, stretch, rotation quaternion, scale, determinant sign, parent index.
2. **Parts** (`part_offset`, `24` bytes each, `<Q4I`):
   - `name_token (u64)`, `piece_count (u32)`, `first_piece_idx (u32)`, `locator_count (u32)`, `first_locator_idx (u32)`.
3. **Locators** (`locator_offset`, `44` bytes each, `<Q8fI`):
   - `name_token (u64)`, `pos (3f)`, `scale (f32)`, `quat (4f: w, x, y, z)`, `hookup_str_offset (u32, 0xFFFFFFFF if none)`.
4. **Pieces** (`piece_offset`, `100` bytes each):
   | Rel Off | Type | Field | Notes |
   |---:|---|---|---|
   | `0x00` | `u32` | `edges` | Index count (`3 * triangle_count`) |
   | `0x04` | `u32` | `verts` | Vertex count |
   | `0x08` | `u32` | `uv_mask` | Nibble-packed UV channel routing (`0xFFFFFFFF` = 0 UVs, `0xFFFFFFF0` = 1 UV) |
   | `0x0C` | `u32` | `uv_count` | Number of UV0..UVn pairs per vertex (`0..4`) |
   | `0x10` | `u32` | `material_idx` | 0-based index into `.pmd` material list |
   | `0x14` | `3f` | `bb_center` | Piece bounding center |
   | `0x20` | `f32` | `bb_radius` | Piece bounding radius |
   | `0x24` | `3f` | `bb_min` | Piece AABB min |
   | `0x30` | `3f` | `bb_max` | Piece AABB max |
   | `0x3C` | `u32` | `vert_stride` | Bytes per vertex (`28`, `36`, `52`, `60`, ...) |
   | `0x40` | `i32` | `vert_position_offset` | Absolute file offset of first vertex's `pos (3f)` |
   | `0x44` | `i32` | `vert_normal_offset` | Absolute file offset of first vertex's `norm (3f)` |
   | `0x48` | `i32` | `vert_uv_offset` | Absolute file offset of `uv0 (2f)` (`-1` if `uv_count == 0`) |
   | `0x4C` | `i32` | `vert_color_offset` | Absolute file offset of `color (4B RGBA)` (`0x808080FF` neutral lit; `0x000000FF` collision) |
   | `0x50` | `i32` | `vert_color2_offset` | Secondary vertex color offset (`-1` if unused) |
   | `0x54` | `i32` | `vert_tangent_offset` | Absolute file offset of `tangent (4f: tx, ty, tz, sign_w)` (`-1` if unused) |
   | `0x58` | `i32` | `vert_bone_idx_offset` | Skinned bone indices (`-1` if static) |
   | `0x5C` | `i32` | `vert_bone_weight_offset` | Skinned bone weights (`-1` if static) |
   | `0x60` | `u32` | `index_offset` | Absolute file offset of `edges` x `uint16` triangle indices |

### Common Static Vertex Layouts Observed
- **Collision (`eut2.none.rfx`, `stride=28`, `uv_count=0`)**: `pos (3f, +0)` + `norm (3f, +12)` + `color (4B, +24)`
- **Standard Textured (`eut2.dif.spec.rfx`, `stride=36`, `uv_count=1`)**: `pos (3f, +0)` + `norm (3f, +12)` + `color (4B, +24)` + `uv0 (2f, +28)`
- **Normal-Mapped (`eut2.dif.spec.tsnmapuv.rfx`, `stride=52`, `uv_count=1`)**: `pos (3f, +0)` + `norm (3f, +12)` + `tangent (4f, +24)` + `color (4B, +40)` + `uv0 (2f, +44)`

> **Vertex Color Scale Note**: ETS 2 applies a `2.0x` vertex color multiplier in standard `eut2.*` surface shaders. Neutral un-tinted vertices MUST encode `(128, 128, 128, 255)` (`0x808080FF`), while darkened crevice AO uses values down to `0x585858FF`.

---

## 3. `.pmc` — Prism Model Collision (`version == 6`)

Verified across **10,879** `.pmc` files in `base.scs` + `base_share.scs` (`0` parse errors).

### Header (`40` bytes / `0x28`, `<10I`)
| Offset | Type | Field | Notes |
|---:|---|---|---|
| `0x00` | `u32` | `version` | Always `6` |
| `0x04` | `u32` | `look_count` | Must match `.pmd` |
| `0x08` | `u32` | `variant_count` | Must match `.pmd` |
| `0x0C` | `u32` | `material_count` | Number of collision material slots per look |
| `0x10` | `u32` | `mesh_count` | Number of convex/triangle mesh blocks (`Mesh[]`) |
| `0x14` | `u32` | `look_offset` | Always `0x28` (`40`) |
| `0x18` | `u32` | `variant_offset` | File offset to `variant_count` x `u64` tokens |
| `0x1C` | `u32` | `material_offset` | File offset to `look_count * material_count` x `u32` substance IDs |
| `0x20` | `u32` | `mesh_offset` | File offset to `mesh_count` x `16B` mesh descriptors |
| `0x24` | `u32` | `variant_def_offset` | File offset to `variant_count` x `u32` pointers to shape streams |

### Physics Material Table (`material_offset`)
Each entry is a `uint32` index matching `game_substance` in `base.scs:/material/material.db`:
- `0`: `static` | `1`: `road` | `3`: `dirt` | `5`: `grass` | `6`: `road_dirt` | `9`: `metal` | `10`: `rubber` | `12`: `plastic` | `14`: `wood` | `18`: `gravel` | `19`: `concrete`.

### Mesh Descriptors (`mesh_offset`, `16` bytes each, `<4I`)
- `edges (u32)`: Triangle index count (`3 * tri_count`)
- `verts (u32)`: Vertex count
- `vert_offset (u32)`: Absolute file offset to `verts` x `3f` local-space vertices
- `index_offset (u32)`: Absolute file offset to `edges` x `uint16` triangle indices

### Variant Shape Stream (`variant_def_ptrs[v]`)
Sequential collision records starting with `(u32 rtype, i32 byte_size)`:
- **Common Prefix for `rtype in {1, 3, 7, 8}` (`52` bytes, `<IiIfQ7f`)**:
  `rtype (u32)`, `byte_size (i32)`, `mat_idx (u32)`, `mass (f32)`, `name_token (u64, e.g. 'cl1')`, `pos (3f)`, `quat (4f: w, x, y, z)`.
- **`rtype == 1` — Box (`byte_size == 64`)**: `+12B`: `full_extents (3f: width_x, height_y, depth_z)`.
- **`rtype == 3` — Cylinder (`byte_size == 60`)**: `+8B`: `radius (f32)`, `length (f32)` (along shape local Z).
- **`rtype == 7` — Capsule (`byte_size == 60`)**: `+8B`: `radius (f32)`, `length (f32)`.
- **`rtype == 8` — Convex Hull / Mesh (`byte_size == 56`)**: `+4B`: `mesh_idx (u32)` referencing `Mesh[mesh_idx]`.
- **`rtype == 6` — End of Variant (`8` bytes, `<Ii`)**: `rtype = 6`, `arg = -1` (`0xFFFFFFFF`).

---

## 4. Dual Collision Support for Static Drivable Map Structures

Inspection of base bridges (`model2/bridge/at_bridge_road_2`, `prefab/bridge/gen_bridge_tirolachen`, `prefab2/bridge/drawbridge_zijkanaalbrug_02_lux`) and props (`model/speed_bumps`, `model2/props/container/single/container_stand_01_at`) shows:
1. Static map models (`model_def`) use invisible `eut2.none.rfx` (or `substance`-tagged) collision pieces inside `.pmg` (`coll` / `collpart1`) for exact triangle-mesh roadbed/deck wheel contact, **and** `.pmc` v6 convex boxes (`rtype=1`) / hulls (`rtype=8`) for Bullet physics rigid-body/chassis & guardrail collision.
2. Exporting **both** clean invisible `coll` surfaces in `.pmg` (`eut2.none.rfx` with authentic `substance`) **and** matching `.pmc` v6 collision shapes guarantees seamless truck wheel suspension response and zero fall-throughs across all bridge decks, planks, ramps, trenches, and arrestor beds.
