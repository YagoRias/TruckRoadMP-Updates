"""
Stage 4 (v4.0 Master SCS Architecture Overhaul):
- 4 Heavy Timber Wooden Bridges ("Odun Köprüler"):
  1. `Wooden_Bridge_Main_Canyon` at (-145, -185) on C-D Road over Main Fjord River
  2. `Wooden_Bridge_Forest_Gorge` at (65, -460) on C-D Road over East Tributary River
  3. `Wooden_Bridge_DirtRoad_Ravine_1` at (-280, -560) on Dirt Mountain Road over SW Tributary River
  4. `Wooden_Bridge_DirtRoad_Gorge_2` at (-780, -210) on Dirt Mountain Road over West Tributary River
- 3 Concrete Arch Viaducts & Grade-Separated Overpass Bridges:
  5. `Bridge_Concrete_Viaduct` on Divided Highway M-1 NW at (-460, 420)
  6. `Bridge_Highway_SW_Viaduct` on Divided Highway M-1 SW at (110, -785)
  7. `Bridge_West_Connector_Girder` (Grade-Separated Highway Overpass Interchange Bridge at (-760, -60))
"""
import bpy
import bmesh
import math
from mathutils import Vector
import stage1_core_terrain_and_sectors as s1
import stage2_roads_and_roundabouts as s2
import stage3_excavated_roadworks_and_bumps as s3

def clear_collection_objects(col):
    for obj in list(col.objects):
        bpy.data.objects.remove(obj, do_unlink=True)

def add_oriented_beam(bm, p_start, p_end, width_y, height_z, up_vec=Vector((0, 0, 1)), mat_idx=0):
    vec = p_end - p_start
    length = vec.length
    if length < 1e-5:
        return
    dir_v = vec / length
    side_v = dir_v.cross(up_vec)
    if side_v.length < 1e-5:
        side_v = Vector((1, 0, 0))
    else:
        side_v.normalize()
    ortho_up = side_v.cross(dir_v).normalized()

    hy = width_y * 0.5
    hz = height_z * 0.5

    offsets = [
        -side_v * hy - ortho_up * hz,
        side_v * hy - ortho_up * hz,
        side_v * hy + ortho_up * hz,
        -side_v * hy + ortho_up * hz,
    ]
    v_start = [bm.verts.new(p_start + off) for off in offsets]
    v_end = [bm.verts.new(p_end + off) for off in offsets]
    verts = v_start + v_end
    faces_idx = [
        (0, 3, 2, 1), (4, 5, 6, 7),
        (0, 1, 5, 4), (1, 2, 6, 5),
        (2, 3, 7, 6), (3, 0, 4, 7)
    ]
    for fi in faces_idx:
        f = bm.faces.new((verts[fi[0]], verts[fi[1]], verts[fi[2]], verts[fi[3]]))
        f.material_index = mat_idx

def add_cylindrical_log(bm, p_start, p_end, radius, segs=10, mat_idx=0):
    vec = p_end - p_start
    length = vec.length
    if length < 1e-5:
        return
    dir_v = vec / length
    up_v = Vector((0, 0, 1)) if abs(dir_v.z) < 0.9 else Vector((1, 0, 0))
    u_v = dir_v.cross(up_v).normalized()
    v_v = u_v.cross(dir_v).normalized()

    ring0, ring1 = [], []
    for s in range(segs):
        ang = (2.0 * math.pi * s) / float(segs)
        off = u_v * (math.cos(ang) * radius) + v_v * (math.sin(ang) * radius)
        ring0.append(bm.verts.new(p_start + off))
        ring1.append(bm.verts.new(p_end + off))
    for s in range(segs):
        nxt = (s + 1) % segs
        f = bm.faces.new((ring0[s], ring0[nxt], ring1[nxt], ring1[s]))
        f.material_index = mat_idx
        f.smooth = True

def build_wooden_timber_bridge(obj_name, spline_key, center_xy, cutoff_radius, col_bridges, mats, deck_half_w=5.3):
    pts = s1.SPLINES[spline_key]
    tangents, normals = s2.compute_tangents_and_normals(pts)

    span_indices = []
    for i in range(len(pts) - 1):
        pmid = 0.5 * (pts[i] + pts[i + 1])
        if math.hypot(pmid.x - center_xy[0], pmid.y - center_xy[1]) < cutoff_radius:
            span_indices.append(i)

    i0 = max(0, min(span_indices) - 1)
    i1 = min(len(pts) - 1, max(span_indices) + 2)
    span_pts = pts[i0:i1 + 1]
    span_t = tangents[i0:i1 + 1]
    span_n = normals[i0:i1 + 1]

    mesh = bpy.data.meshes.new(f"{obj_name}_Mesh")
    bm = bmesh.new()

    for end_idx in (0, len(span_pts) - 1):
        p_ab = span_pts[end_idx]
        t_ab = span_t[end_idx]
        ang_ab = math.atan2(t_ab.y, t_ab.x)
        s3.add_box_to_bmesh(bm, p_ab + Vector((0, 0, -2.0)), (3.2, deck_half_w * 2.15, 4.2), ang_ab, mat_idx=3)

    for k in range(len(span_pts) - 1):
        pA, pB = span_pts[k], span_pts[k + 1]
        nA, nB = span_n[k], span_n[k + 1]
        tA = (pB - pA).normalized()
        seg_len = (pB - pA).length
        ang = math.atan2(tA.y, tA.x)

        for lat_s in (-deck_half_w * 0.82, -deck_half_w * 0.30, deck_half_w * 0.30, deck_half_w * 0.82):
            sA = pA + nA * lat_s + Vector((0, 0, -0.28))
            sB = pB + nB * lat_s + Vector((0, 0, -0.28))
            add_oriented_beam(bm, sA, sB, 0.42, 0.52, mat_idx=0)

        for lat_w in (-deck_half_w * 0.64, -deck_half_w * 0.25, deck_half_w * 0.25, deck_half_w * 0.64):
            wA = pA + nA * lat_w + Vector((0, 0, 0.12))
            wB = pB + nB * lat_w + Vector((0, 0, 0.12))
            add_oriented_beam(bm, wA, wB, 0.72, 0.07, mat_idx=2)

        n_planks = max(2, int(seg_len / 0.75))
        for ip in range(n_planks):
            u = (ip + 0.5) / float(n_planks)
            p_plank = pA.lerp(pB, u)
            z_jit = 0.007 * math.sin(k * 7.0 + ip * 2.1)
            plank_center = p_plank + Vector((0, 0, 0.02 + z_jit))
            s3.add_box_to_bmesh(
                bm,
                plank_center,
                ((seg_len / float(n_planks)) * 0.86, deck_half_w * 2.02, 0.16),
                ang,
                mat_idx=1
            )

        for side_sign in (-1.0, 1.0):
            lat_r = side_sign * (deck_half_w - 0.22)
            rA_base = pA + nA * lat_r + Vector((0, 0, 0.08))
            rB_base = pB + nB * lat_r + Vector((0, 0, 0.08))
            rA_top = rA_base + Vector((0, 0, 1.65))
            rB_top = rB_base + Vector((0, 0, 1.65))
            rA_mid = rA_base + Vector((0, 0, 0.82))
            rB_mid = rB_base + Vector((0, 0, 0.82))

            add_cylindrical_log(bm, rA_base - Vector((0, 0, 0.2)), rA_top + Vector((0, 0, 0.15)), 0.16, segs=10, mat_idx=0)
            add_cylindrical_log(bm, rA_top, rB_top, 0.14, segs=10, mat_idx=2)
            add_oriented_beam(bm, rA_mid, rB_mid, 0.20, 0.18, mat_idx=0)
            add_oriented_beam(bm, rA_base, rB_top, 0.16, 0.16, mat_idx=0)
            add_oriented_beam(bm, rB_base, rA_top, 0.16, 0.16, mat_idx=0)

        if k > 0 and k < len(span_pts) - 1:
            z_bed = -16.5
            cap_L = pA + nA * (deck_half_w + 0.3) + Vector((0, 0, -0.68))
            cap_R = pA - nA * (deck_half_w + 0.3) + Vector((0, 0, -0.68))
            add_cylindrical_log(bm, cap_L, cap_R, 0.26, segs=10, mat_idx=0)

            pile_tops, pile_bots = [], []
            for lat_p in (-deck_half_w * 0.85, -deck_half_w * 0.30, deck_half_w * 0.30, deck_half_w * 0.85):
                pt_top = pA + nA * lat_p + Vector((0, 0, -0.68))
                pt_bot = Vector((pA.x + nA.x * (lat_p * 1.12), pA.y + nA.y * (lat_p * 1.12), z_bed))
                add_cylindrical_log(bm, pt_top, pt_bot, 0.25, segs=10, mat_idx=0)
                pile_tops.append(pt_top)
                pile_bots.append(pt_bot)

            z_mid = 0.5 * (pA.z - 0.68 + z_bed)
            sway_L = Vector((pA.x + nA.x * (deck_half_w * 0.92), pA.y + nA.y * (deck_half_w * 0.92), z_mid))
            sway_R = Vector((pA.x - nA.x * (deck_half_w * 0.92), pA.y - nA.y * (deck_half_w * 0.92), z_mid))
            add_oriented_beam(bm, sway_L, sway_R, 0.34, 0.34, mat_idx=0)
            add_oriented_beam(bm, pile_tops[0], sway_R, 0.26, 0.26, mat_idx=0)
            add_oriented_beam(bm, pile_tops[-1], sway_L, 0.26, 0.26, mat_idx=0)
            add_oriented_beam(bm, sway_L, pile_bots[-1], 0.26, 0.26, mat_idx=0)
            add_oriented_beam(bm, sway_R, pile_bots[0], 0.26, 0.26, mat_idx=0)

    bm.to_mesh(mesh)
    bm.free()

    bridge_obj = bpy.data.objects.new(obj_name, mesh)
    bridge_obj.data.materials.append(mats["Mat_Timber_Dark"])
    bridge_obj.data.materials.append(mats["Mat_Timber_Deck"])
    bridge_obj.data.materials.append(mats["Mat_Timber_WheelTrack"])
    bridge_obj.data.materials.append(mats["Mat_Concrete_Bridge"])
    col_bridges.objects.link(bridge_obj)
    return bridge_obj

def build_concrete_arch_viaduct(obj_name, spline_key, center_xy, cutoff_r, deck_w, col_bridges, mats):
    pts = s1.SPLINES[spline_key]
    tangents, normals = s2.compute_tangents_and_normals(pts)

    cx, cy = center_xy
    span_indices = [i for i, p in enumerate(pts) if math.hypot(p.x - cx, p.y - cy) < cutoff_r]
    i0 = max(0, min(span_indices) - 1)
    i1 = min(len(pts) - 1, max(span_indices) + 1)
    v_pts = pts[i0:i1 + 1]
    v_n = normals[i0:i1 + 1]

    mesh = bpy.data.meshes.new(f"{obj_name}_Mesh")
    bm = bmesh.new()

    n_seg = len(v_pts) - 1
    lat_half = deck_w * 0.36
    for k in range(n_seg):
        pA, pB = v_pts[k], v_pts[k + 1]
        nA, nB = v_n[k], v_n[k + 1]
        uA = (k / float(n_seg)) * 2.0 - 1.0
        uB = ((k + 1) / float(n_seg)) * 2.0 - 1.0

        add_oriented_beam(bm, pA + Vector((0, 0, -1.1)), pB + Vector((0, 0, -1.1)), deck_w, 2.2, mat_idx=0)

        arch_zA = (pA.z - 2.2) - (uA * uA) * 24.0
        arch_zB = (pB.z - 2.2) - (uB * uB) * 24.0

        for lat_arch in (-lat_half, lat_half):
            aA = Vector((pA.x + nA.x * lat_arch, pA.y + nA.y * lat_arch, arch_zA))
            aB = Vector((pB.x + nB.x * lat_arch, pB.y + nB.y * lat_arch, arch_zB))
            add_oriented_beam(bm, aA, aB, 1.65, 2.2, mat_idx=0)
            top_col = Vector((pA.x + nA.x * lat_arch, pA.y + nA.y * lat_arch, pA.z - 1.0))
            add_oriented_beam(bm, aA, top_col, 1.15, 1.15, mat_idx=1)

        c_left = Vector((pA.x + nA.x * lat_half, pA.y + nA.y * lat_half, arch_zA))
        c_right = Vector((pA.x - nA.x * lat_half, pA.y - nA.y * lat_half, arch_zA))
        add_oriented_beam(bm, c_left, c_right, 0.90, 0.90, mat_idx=1)

    bm.to_mesh(mesh)
    bm.free()

    viaduct_obj = bpy.data.objects.new(obj_name, mesh)
    viaduct_obj.data.materials.append(mats["Mat_Concrete_Bridge"])
    viaduct_obj.data.materials.append(mats["Mat_Concrete_Curb"])
    col_bridges.objects.link(viaduct_obj)
    return viaduct_obj

def build_west_highway_overpass_interchange(col_bridges, mats):
    """
    Builds a Grade-Separated Concrete Overpass Interchange Bridge (`Bridge_West_Connector_Girder`)
    at `Roundabout_West (-760, -60, Z=12.0)` with an elevated 2-lane concrete flyover bridge deck (`Z=19.2m`),
    approach ramps, cylindrical concrete bridge piers, and steel guardrails!
    """
    c = s1.ROUNDABOUT_WEST_CENTER
    mesh = bpy.data.meshes.new("Bridge_West_Connector_Girder_Mesh")
    bm = bmesh.new()
    # Materials: 0=Mat_Concrete_Bridge, 1=Mat_Asphalt_Main, 2=Mat_Steel_Guardrail, 3=Mat_Road_Line_White
    overpass_pts = []
    for k in range(25):
        u = (k / 24.0) * 2.0 - 1.0  # -1 .. +1
        y = c.y + u * 88.0
        x = c.x - 4.0 * (1.0 - u * u)
        # Smooth arch ramp from Z=12.0m at ends up to Z=19.4m over the roundabout!
        arch = math.cos(u * math.pi * 0.5) ** 1.6
        z = c.z + 0.15 + arch * 7.4
        overpass_pts.append(Vector((x, y, z)))

    half_w = 5.6
    for k in range(len(overpass_pts) - 1):
        pA, pB = overpass_pts[k], overpass_pts[k + 1]
        add_oriented_beam(bm, pA + Vector((0, 0, -0.65)), pB + Vector((0, 0, -0.65)), half_w * 2.05, 1.25, mat_idx=0)
        add_oriented_beam(bm, pA + Vector((0, 0, 0.05)), pB + Vector((0, 0, 0.05)), half_w * 1.90, 0.16, mat_idx=1)
        for s_side in (-1.0, 1.0):
            gA = pA + Vector((s_side * half_w, 0, 0.55))
            gB = pB + Vector((s_side * half_w, 0, 0.55))
            add_oriented_beam(bm, gA, gB, 0.25, 0.75, mat_idx=2)
        if k in (5, 9, 15, 19):
            for s_side in (-3.6, 3.6):
                p_top = pA + Vector((s_side, 0, -0.8))
                p_bot = Vector((p_top.x, p_top.y, c.z - 0.5))
                add_cylindrical_log(bm, p_top, p_bot, 0.65, segs=12, mat_idx=0)

    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new("Bridge_West_Connector_Girder", mesh)
    obj["scs_feature"] = "Grade-Separated Highway Flyover Interchange Bridge"
    obj.data.materials.append(mats["Mat_Concrete_Bridge"])
    obj.data.materials.append(mats["Mat_Asphalt_Main"])
    obj.data.materials.append(mats["Mat_Steel_Guardrail"])
    obj.data.materials.append(mats["Mat_Road_Line_White"])
    col_bridges.objects.link(obj)
    return obj

def run_stage4():
    col_bridges = bpy.data.collections["04_Bridges_Wooden_And_Concrete"]
    clear_collection_objects(col_bridges)
    mats = s1.build_material_library()

    wb1 = build_wooden_timber_bridge("Wooden_Bridge_Main_Canyon", "cd_road", s1.WOODEN_BRIDGE_1_MAIN_CANYON, 34.0, col_bridges, mats, deck_half_w=5.3)
    wb2 = build_wooden_timber_bridge("Wooden_Bridge_Forest_Gorge", "cd_road", s1.WOODEN_BRIDGE_2_VALLEY_GORGE, 24.0, col_bridges, mats, deck_half_w=5.3)
    wb3 = build_wooden_timber_bridge("Wooden_Bridge_DirtRoad_Ravine_1", "dirt_mountain", s1.WOODEN_BRIDGE_3_DIRT_RAVINE, 24.0, col_bridges, mats, deck_half_w=4.7)
    wb4 = build_wooden_timber_bridge("Wooden_Bridge_DirtRoad_Gorge_2", "dirt_mountain", s1.WOODEN_BRIDGE_4_DIRT_GORGE, 24.0, col_bridges, mats, deck_half_w=4.7)

    viaduct_nw = build_concrete_arch_viaduct("Bridge_Concrete_Viaduct", "highway", s1.BRIDGE_VIADUCT_CENTER, 58.0, 16.5, col_bridges, mats)
    viaduct_sw = build_concrete_arch_viaduct("Bridge_Highway_SW_Viaduct", "highway_sw", s1.BRIDGE_HIGHWAY_SW_CENTER, 56.0, 16.5, col_bridges, mats)
    overpass_w = build_west_highway_overpass_interchange(col_bridges, mats)

    print(f"[STAGE 4 v4.0 COMPLETE] Created {len(col_bridges.objects)} bridges (4 Wooden Bridges + 2 Concrete Arch Viaducts + 1 Highway Overpass Interchange): {[o.name for o in col_bridges.objects]}")

if __name__ == "__main__":
    run_stage4()
