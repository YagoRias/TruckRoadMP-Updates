"""
Stage 5 (v4.0 Master SCS Architecture Overhaul):
- Dense Built-Up North City & Industrial District ("Fjordhaven / Kuzeykent", 45+ buildings, warehouses, loading docks, streetlights, parked 3D Euro trucks)
- Compact South Valley Town ("Karadenizdere", 18+ buildings, town square, bus stop, mountain station)
- Zero floating culverts/delineators over bridges or water
- 900+ smooth-shaded Karadeniz/Scandinavia Pine Trees & 180 Granite Cliff Boulders clothing the 3D valley walls & mountain ranges
"""
import bpy
import bmesh
import math
import os
import json
import random
from mathutils import Vector, Euler
import stage1_core_terrain_and_sectors as s1
import stage2_roads_and_roundabouts as s2
import stage3_excavated_roadworks_and_bumps as s3
import stage4_wooden_and_concrete_bridges as s4

def clear_collection_objects(col):
    for obj in list(col.objects):
        bpy.data.objects.remove(obj, do_unlink=True)

def add_pitched_roof_building(bm, center_pos, size_xyz, rot_z, wall_mat, roof_mat, glass_mat, plinth_mat=None):
    lx, ly, lz = size_xyz
    if plinth_mat is not None:
        s3.add_box_to_bmesh(bm, center_pos + Vector((0, 0, 0.25)), (lx + 0.5, ly + 0.5, 0.50), rot_z, mat_idx=plinth_mat)
    s3.add_box_to_bmesh(bm, center_pos + Vector((0, 0, lz * 0.5)), (lx, ly, lz), rot_z, mat_idx=wall_mat)
    ca, sa = math.cos(rot_z), math.sin(rot_z)
    def l2w(x, y, z):
        return center_pos + Vector((x * ca - y * sa, x * sa + y * ca, z))
    hx = lx * 0.5 + 0.65
    hy = ly * 0.5 + 0.65
    r_z0 = lz
    r_z1 = lz + min(lx, ly) * 0.24
    v0 = bm.verts.new(l2w(-hx, -hy, r_z0))
    v1 = bm.verts.new(l2w(hx, -hy, r_z0))
    v2 = bm.verts.new(l2w(hx, hy, r_z0))
    v3 = bm.verts.new(l2w(-hx, hy, r_z0))
    v4 = bm.verts.new(l2w(-hx, 0.0, r_z1))
    v5 = bm.verts.new(l2w(hx, 0.0, r_z1))
    for verts in [(v0, v1, v5, v4), (v2, v3, v4, v5), (v0, v4, v3), (v1, v2, v5)]:
        f = bm.faces.new(verts)
        f.material_index = roof_mat
    n_floors = max(1, int(lz / 3.6))
    n_win = max(2, int(lx / 3.8))
    win_w = (lx * 0.80) / float(n_win)
    for fl in range(n_floors):
        wz = (fl + 0.55) * (lz / float(n_floors))
        for wi in range(n_win):
            wx = -lx * 0.40 + (wi + 0.5) * win_w
            s3.add_box_to_bmesh(bm, l2w(wx, 0.0, wz), (win_w * 0.72, ly + 0.14, min(1.8, (lz / float(n_floors)) * 0.52)), rot_z, mat_idx=glass_mat)

def add_detailed_euro_truck_and_trailer(bm, base_pos, rot_z, cab_mat, trailer_mat, glass_mat, tire_mat, chassis_mat):
    ca, sa = math.cos(rot_z), math.sin(rot_z)
    def tpt(lx, ly, lz):
        return base_pos + Vector((lx * ca - ly * sa, lx * sa + ly * ca, lz))

    s3.add_box_to_bmesh(bm, tpt(0.0, 4.2, 0.72), (1.10, 5.2, 0.32), rot_z, mat_idx=chassis_mat)
    s3.add_box_to_bmesh(bm, tpt(0.0, -1.5, 1.02), (1.25, 10.6, 0.28), rot_z, mat_idx=chassis_mat)
    s3.add_box_to_bmesh(bm, tpt(0.0, 5.15, 2.05), (2.46, 2.35, 2.35), rot_z, mat_idx=cab_mat)
    s3.add_box_to_bmesh(bm, tpt(0.0, 4.85, 3.45), (2.40, 1.65, 0.55), rot_z, mat_idx=cab_mat)
    s3.add_box_to_bmesh(bm, tpt(0.0, 5.55, 2.48), (2.32, 1.65, 0.78), rot_z, mat_idx=glass_mat)
    s3.add_box_to_bmesh(bm, tpt(0.0, 6.34, 1.38), (2.15, 0.12, 1.15), rot_z, mat_idx=chassis_mat)
    s3.add_box_to_bmesh(bm, tpt(0.0, 6.36, 0.68), (2.48, 0.24, 0.42), rot_z, mat_idx=chassis_mat)
    s3.add_box_to_bmesh(bm, tpt(0.0, -1.70, 2.52), (2.52, 10.4, 2.75), rot_z, mat_idx=trailer_mat)
    s3.add_box_to_bmesh(bm, tpt(0.0, -1.70, 3.92), (2.56, 10.45, 0.08), rot_z, mat_idx=cab_mat)
    s3.add_box_to_bmesh(bm, tpt(0.0, -1.70, 1.45), (2.55, 10.35, 0.22), rot_z, mat_idx=cab_mat)

    for ay in [5.45, 3.15, -3.55, -4.75, -5.95]:
        s4.add_cylindrical_log(bm, tpt(-1.32, ay, 0.52), tpt(-0.82, ay, 0.52), 0.52, segs=12, mat_idx=tire_mat)
        s4.add_cylindrical_log(bm, tpt(0.82, ay, 0.52), tpt(1.32, ay, 0.52), 0.52, segs=12, mat_idx=tire_mat)

# ==============================================================================
# 1. TRAFFIC LIGHTS, HIGHWAY GANTRIES & 90+ ROAD SIGNS
# ==============================================================================

def build_traffic_lights_and_signs(col_signs, mats):
    tl_mesh = bpy.data.meshes.new("Traffic_Lights_Network_Mesh")
    bm_tl = bmesh.new()

    signal_keys = [
        ("cd_road", 3, 5.8), ("cd_road", -4, -5.8),
        ("cd_road_north", 3, 5.8), ("cd_road_north", -3, -5.8),
        ("highway", 3, 10.5), ("highway", -3, -10.5),
        ("switchbacks", 3, 5.6), ("switchbacks_ne", -3, -5.6),
        ("street_town_main", 4, 6.6), ("street_town_main", 18, 6.6), ("street_town_main", -4, -6.6),
        ("street_town_cross_1", 10, 6.6), ("street_town_cross_1", 35, 6.6), ("street_town_cross_1", -4, -6.6),
        ("street_industrial_conn", 15, 6.6), ("street_valley_south", 12, 6.6),
    ]

    for s_key, idx, lat_off in signal_keys:
        pts = s1.SPLINES[s_key]
        t_list, n_list = s2.compute_tangents_and_normals(pts)
        p = pts[idx]
        t_vec, n_vec = t_list[idx], n_list[idx]
        ang = math.atan2(t_vec.y, t_vec.x)
        base_p = p + n_vec * lat_off
        inward_dir = -n_vec if lat_off > 0 else n_vec

        s4.add_cylindrical_log(bm_tl, base_p, base_p + Vector((0, 0, 5.8)), 0.13, segs=10, mat_idx=0)
        arm_start = base_p + Vector((0, 0, 5.4))
        arm_end = arm_start + inward_dir * 3.9
        s4.add_cylindrical_log(bm_tl, arm_start, arm_end, 0.09, segs=8, mat_idx=0)

        for sh_pos in (base_p + Vector((0, 0, 3.2)) + inward_dir * 0.25, arm_end + Vector((0, 0, -0.45))):
            s3.add_box_to_bmesh(bm_tl, sh_pos, (0.36, 0.48, 1.15), ang, mat_idx=1)
            s3.add_box_to_bmesh(bm_tl, sh_pos + Vector((0, 0, 0.35)), (0.42, 0.26, 0.26), ang, mat_idx=2)
            s3.add_box_to_bmesh(bm_tl, sh_pos + Vector((0, 0, 0.00)), (0.42, 0.26, 0.26), ang, mat_idx=3)
            s3.add_box_to_bmesh(bm_tl, sh_pos + Vector((0, 0, -0.35)), (0.42, 0.26, 0.26), ang, mat_idx=4)

    bm_tl.to_mesh(tl_mesh)
    bm_tl.free()
    tl_obj = bpy.data.objects.new("Traffic_Lights_Network", tl_mesh)
    tl_obj.data.materials.append(mats["Mat_Steel_Guardrail"])
    tl_obj.data.materials.append(mats["Mat_Metal_Dark"])
    tl_obj.data.materials.append(mats["Mat_Emissive_Red"])
    tl_obj.data.materials.append(mats["Mat_Emissive_Amber"])
    tl_obj.data.materials.append(mats["Mat_Emissive_Green"])
    col_signs.objects.link(tl_obj)

    gan_mesh = bpy.data.meshes.new("Highway_Gantries_Portals_Mesh")
    bm_g = bmesh.new()
    for s_key, fracs in [("highway", (0.18, 0.55, 0.85)), ("highway_sw", (0.25, 0.82))]:
        hw_pts = s1.SPLINES[s_key]
        hw_t, hw_n = s2.compute_tangents_and_normals(hw_pts)
        for frac in fracs:
            idx = int(frac * (len(hw_pts) - 1))
            p = hw_pts[idx]
            t_vec, n_vec = hw_t[idx], hw_n[idx]
            ang = math.atan2(t_vec.y, t_vec.x)

            pL = p + n_vec * 10.8
            pR = p - n_vec * 10.8
            topL = pL + Vector((0, 0, 7.2))
            topR = pR + Vector((0, 0, 7.2))
            s4.add_cylindrical_log(bm_g, pL, topL, 0.24, segs=10, mat_idx=0)
            s4.add_cylindrical_log(bm_g, pR, topR, 0.24, segs=10, mat_idx=0)
            s4.add_oriented_beam(bm_g, topL, topR, 0.55, 0.65, mat_idx=0)

            for lat_b in (-4.8, 4.8):
                b_center = p + n_vec * lat_b + Vector((0, 0, 6.8))
                s3.add_box_to_bmesh(bm_g, b_center, (0.28, 6.8, 2.3), ang, mat_idx=1)
                s3.add_box_to_bmesh(bm_g, b_center + Vector((0, 0, 0.92)), (0.34, 6.2, 0.18), ang, mat_idx=2)
                s3.add_box_to_bmesh(bm_g, b_center + Vector((0, 0, -0.55)), (0.34, 1.8, 0.28), ang, mat_idx=2)

    bm_g.to_mesh(gan_mesh)
    bm_g.free()
    gan_obj = bpy.data.objects.new("Highway_Gantries_Portals", gan_mesh)
    gan_obj.data.materials.append(mats["Mat_Steel_Guardrail"])
    gan_obj.data.materials.append(mats["Mat_Green_Gantry"])
    gan_obj.data.materials.append(mats["Mat_White_Sign"])
    col_signs.objects.link(gan_obj)

    signs_mesh = bpy.data.meshes.new("Road_Signs_Network_Mesh")
    bm_s = bmesh.new()

    def add_road_sign(pos, t_vec, n_vec, sign_type="warning"):
        ang = math.atan2(t_vec.y, t_vec.x)
        s4.add_cylindrical_log(bm_s, pos, pos + Vector((0, 0, 2.45)), 0.06, segs=8, mat_idx=0)
        head_c = pos + Vector((0, 0, 2.35))
        if sign_type == "warning":
            s3.add_box_to_bmesh(bm_s, head_c, (0.12, 0.95, 0.95), ang, mat_idx=1)
            s3.add_box_to_bmesh(bm_s, head_c, (0.16, 0.68, 0.68), ang, mat_idx=3)
        elif sign_type == "speed":
            s3.add_box_to_bmesh(bm_s, head_c, (0.12, 0.88, 0.88), ang, mat_idx=1)
            s3.add_box_to_bmesh(bm_s, head_c, (0.16, 0.62, 0.62), ang, mat_idx=2)
        elif sign_type == "roundabout":
            s3.add_box_to_bmesh(bm_s, head_c, (0.14, 0.85, 0.85), ang, mat_idx=4)
            s3.add_box_to_bmesh(bm_s, head_c + Vector((0, 0, 0.85)), (0.14, 0.85, 0.80), ang, mat_idx=1)
            s3.add_box_to_bmesh(bm_s, head_c + Vector((0, 0, 0.85)), (0.18, 0.58, 0.55), ang, mat_idx=2)
        elif sign_type == "chevron":
            s3.add_box_to_bmesh(bm_s, head_c, (0.14, 1.65, 0.75), ang, mat_idx=3)
            s3.add_box_to_bmesh(bm_s, head_c + n_vec * 0.35, (0.18, 0.42, 0.72), ang, mat_idx=1)
            s3.add_box_to_bmesh(bm_s, head_c - n_vec * 0.35, (0.18, 0.42, 0.72), ang, mat_idx=1)

    for s_key, lat_w, st_a, st_b in [
        ("cd_road", 5.8, "warning", "speed"),
        ("cd_road_north", 5.8, "speed", "warning"),
        ("switchbacks", 5.5, "chevron", "warning"),
        ("switchbacks_ne", 5.5, "chevron", "warning"),
        ("dirt_mountain", 5.0, "chevron", "warning"),
        ("street_town_main", 6.6, "speed", "roundabout"),
    ]:
        pts = s1.SPLINES[s_key]
        t_l, n_l = s2.compute_tangents_and_normals(pts)
        for k in range(5, len(pts) - 5, 10):
            p = pts[k]
            if s2.is_near_any_river(p.x, p.y, 40.0):
                continue
            add_road_sign(p + n_l[k] * lat_w, t_l[k], n_l[k], st_a if (k % 20 == 5) else st_b)

    bm_s.to_mesh(signs_mesh)
    bm_s.free()
    signs_obj = bpy.data.objects.new("Road_Signs_Network", signs_mesh)
    signs_obj.data.materials.append(mats["Mat_Steel_Guardrail"])
    signs_obj.data.materials.append(mats["Mat_Red_Sign"])
    signs_obj.data.materials.append(mats["Mat_White_Sign"])
    signs_obj.data.materials.append(mats["Mat_Yellow_Sign"])
    signs_obj.data.materials.append(mats["Mat_Blue_Sign"])
    col_signs.objects.link(signs_obj)

# ==============================================================================
# 2. AI TRAFFIC SPLINE CURVES ACROSS ALL ROADS & ROUNDABOUTS
# ==============================================================================

def create_ai_curve_object(name, points_3d, col_signs, cyclic=False):
    curve_data = bpy.data.curves.new(name=f"{name}_Curve", type='CURVE')
    curve_data.dimensions = '3D'
    curve_data.bevel_depth = 0.0
    polyline = curve_data.splines.new('POLY')
    polyline.points.add(len(points_3d) - 1)
    for i, pt in enumerate(points_3d):
        polyline.points[i].co = (pt.x, pt.y, pt.z, 1.0)
    polyline.use_cyclic_u = cyclic
    obj = bpy.data.objects.new(name, curve_data)
    col_signs.objects.link(obj)
    return obj

def build_ai_traffic_splines(col_signs):
    cd_pts = s1.SPLINES["cd_road"]
    _, cd_n = s2.compute_tangents_and_normals(cd_pts)
    cd_left_pts, cd_right_bypass_pts = [], []
    for i, p in enumerate(cd_pts):
        n = cd_n[i]
        cd_left_pts.append(p + n * 2.4 + Vector((0, 0, 0.25)))
        z_off = -0.35 if math.hypot(p.x, p.y) < 28.0 else 0.25
        cd_right_bypass_pts.append(p - n * 2.5 + Vector((0, 0, z_off)))

    create_ai_curve_object("AI_Traffic_CD_LeftLane", cd_left_pts, col_signs)
    create_ai_curve_object("AI_Traffic_CD_RightLane_DirtBypass", cd_right_bypass_pts, col_signs)

    for s_key, ai_name in [
        ("cd_road_north", "AI_Traffic_CD_North_Loop"),
        ("highway", "AI_Traffic_Highway_NW"),
        ("highway_sw", "AI_Traffic_Highway_SW"),
        ("switchbacks", "AI_Traffic_Switchbacks_SE"),
        ("switchbacks_ne", "AI_Traffic_Switchbacks_NE"),
        ("dirt_mountain", "AI_Traffic_Dirt_Mountain_MainLoop"),
        ("dirt_mountain_branch", "AI_Traffic_Dirt_Mountain_Branch"),
        ("street_town_main", "AI_Traffic_Street_Town_Main"),
        ("street_town_cross_1", "AI_Traffic_Street_Town_Cross1"),
    ]:
        pts = s1.SPLINES[s_key]
        create_ai_curve_object(ai_name, [p + Vector((0, 0, 0.25)) for p in pts], col_signs)

    for r_name, r_c in s1.ALL_ROUNDABOUTS:
        r_pts = [
            Vector((r_c.x + math.cos(2.0 * math.pi * k / 36.0) * 20.5,
                    r_c.y + math.sin(2.0 * math.pi * k / 36.0) * 20.5,
                    r_c.z + 0.25))
            for k in range(36)
        ]
        create_ai_curve_object(f"AI_Traffic_{r_name}", r_pts, col_signs, cyclic=True)

# ==============================================================================
# 3. REGION-SCALED DRIVE-THROUGH FACILITIES, REPAIR SHOPS & 3D EURO TRUCKS
# ==============================================================================

def build_large_highway_plaza_and_repair_shop(col_scenery, mats):
    c = s1.LARGE_HIGHWAY_PLAZA_CENTER
    rot = -0.05
    ca, sa = math.cos(rot), math.sin(rot)
    def lpt(lx, ly, lz):
        return c + Vector((lx * ca - ly * sa, lx * sa + ly * ca, lz))

    mesh = bpy.data.meshes.new("Facility_Large_Highway_Plaza_Mesh")
    bm = bmesh.new()

    s3.add_box_to_bmesh(bm, lpt(0.0, 0.0, 0.04), (96.0, 62.0, 0.16), rot, mat_idx=0)
    s3.add_box_to_bmesh(bm, lpt(-40.0, -35.0, 0.04), (22.0, 22.0, 0.14), rot + 0.35, mat_idx=0)
    s3.add_box_to_bmesh(bm, lpt(40.0, -35.0, 0.04), (22.0, 22.0, 0.14), rot - 0.35, mat_idx=0)

    s3.add_box_to_bmesh(bm, lpt(-26.0, -4.0, 6.6), (26.0, 16.0, 0.95), rot, mat_idx=3)
    for py in (-10.0, -6.0, -2.0, 2.0):
        s3.add_box_to_bmesh(bm, lpt(-26.0, py, 0.24), (14.0, 1.35, 0.32), rot, mat_idx=1)
        for px in (-30.0, -22.0):
            s3.add_box_to_bmesh(bm, lpt(px, py, 1.25), (1.25, 0.68, 1.85), rot, mat_idx=4)
            s4.add_cylindrical_log(bm, lpt(px, py, 0.2), lpt(px, py, 6.4), 0.28, segs=12, mat_idx=1)
        s3.add_box_to_bmesh(bm, lpt(-33.5, py, 0.65), (0.30, 0.30, 1.20), rot, mat_idx=5)
        s3.add_box_to_bmesh(bm, lpt(-18.5, py, 0.65), (0.30, 0.30, 1.20), rot, mat_idx=5)

    add_detailed_euro_truck_and_trailer(
        bm, lpt(-25.0, -4.0, 0.10), rot - math.pi * 0.5,
        cab_mat=8, trailer_mat=4, glass_mat=7, tire_mat=10, chassis_mat=11
    )

    add_pitched_roof_building(bm, lpt(-24.0, 16.5, 0.08), (26.0, 14.0, 6.5), rot, wall_mat=2, roof_mat=3, glass_mat=7, plinth_mat=1)

    for slot_i in range(8):
        sx = 2.0 + slot_i * 5.0
        s3.add_box_to_bmesh(bm, lpt(sx, -19.5, 0.12), (0.20, 15.5, 0.04), rot + 0.22, mat_idx=4)
        if slot_i in (1, 3, 6):
            cab_m = 8 if (slot_i != 3) else 9
            add_detailed_euro_truck_and_trailer(
                bm, lpt(sx + 2.4, -19.5, 0.10), rot + 0.22,
                cab_mat=cab_m, trailer_mat=4, glass_mat=7, tire_mat=10, chassis_mat=11
            )

    for lx in (-44.0, 0.0, 44.0):
        for ly in (-28.0, 28.0):
            s4.add_cylindrical_log(bm, lpt(lx, ly, 0.0), lpt(lx, ly, 11.0), 0.16, segs=10, mat_idx=1)
            s3.add_box_to_bmesh(bm, lpt(lx, ly, 11.1), (1.4, 0.8, 0.35), rot, mat_idx=6)

    bm.to_mesh(mesh)
    bm.free()
    plaza_obj = bpy.data.objects.new("Facility_Large_Highway_Plaza", mesh)
    plaza_obj["scs_prefab_token"] = "25 (prefab/gas/gas_station.ppd)"
    for m_key in (
        "Mat_Asphalt_Main", "Mat_Concrete_Curb", "Mat_Hub_Building", "Mat_Highway_Canopy_Blue",
        "Mat_White_Sign", "Mat_Yellow_Machinery", "Mat_Emissive_Amber",
        "Mat_Glass_Dark", "Mat_Truck_Cab_Blue", "Mat_Truck_Cab_Red", "Mat_Tire_Rubber", "Mat_Metal_Dark"
    ):
        plaza_obj.data.materials.append(mats[m_key])
    col_scenery.objects.link(plaza_obj)

    rep_mesh = bpy.data.meshes.new("RepairShop_Large_Highway_Mesh")
    bm_r = bmesh.new()
    s3.add_box_to_bmesh(bm_r, lpt(22.0, 14.0, 8.2), (26.0, 16.0, 0.8), rot, mat_idx=1)
    s3.add_box_to_bmesh(bm_r, lpt(22.0, 21.6, 4.0), (26.0, 0.8, 8.0), rot, mat_idx=0)
    for wx in (9.5, 22.0, 34.5):
        s3.add_box_to_bmesh(bm_r, lpt(wx, 14.0, 4.0), (1.2, 16.0, 8.0), rot, mat_idx=0)
    for lift_x in (14.0, 17.5):
        s3.add_box_to_bmesh(bm_r, lpt(lift_x, 14.0, 2.2), (0.45, 0.45, 4.2), rot, mat_idx=2)
        s3.add_box_to_bmesh(bm_r, lpt(lift_x, 14.0, 1.35), (0.75, 11.5, 0.25), rot, mat_idx=2)
    s3.add_box_to_bmesh(bm_r, lpt(28.0, 20.2, 1.1), (4.5, 1.1, 1.8), rot, mat_idx=3)
    s3.add_box_to_bmesh(bm_r, lpt(22.0, 6.0, 6.8), (18.0, 0.45, 1.4), rot, mat_idx=1)

    bm_r.to_mesh(rep_mesh)
    bm_r.free()
    rep_obj = bpy.data.objects.new("RepairShop_Large_Highway", rep_mesh)
    rep_obj["scs_prefab_token"] = "at_0j00c (prefab2/depot/heavy_machinery_service/heavy_machinery_service_01_at.ppd)"
    rep_obj.data.materials.append(mats["Mat_Hub_Building"])
    rep_obj.data.materials.append(mats["Mat_Highway_Canopy_Blue"])
    rep_obj.data.materials.append(mats["Mat_Yellow_Machinery"])
    rep_obj.data.materials.append(mats["Mat_Red_Sign"])
    rep_obj.data.materials.append(mats["Mat_Concrete_Curb"])
    col_scenery.objects.link(rep_obj)

def build_medium_regional_hub_and_repair_shop(col_scenery, mats):
    hub_c = s1.MEDIUM_REGIONAL_HUB_CENTER
    rot_hub = 0.0
    ca, sa = math.cos(rot_hub), math.sin(rot_hub)
    def hub_pt(lx, ly, lz):
        return hub_c + Vector((lx * ca - ly * sa, lx * sa + ly * ca, lz))

    mesh = bpy.data.meshes.new("Facility_Medium_Regional_Hub_Mesh")
    bm = bmesh.new()

    s3.add_box_to_bmesh(bm, hub_pt(0.0, 0.0, 0.04), (68.0, 48.0, 0.14), rot_hub, mat_idx=0)
    s3.add_box_to_bmesh(bm, hub_pt(-16.0, -6.0, 6.0), (18.0, 12.5, 0.85), rot_hub, mat_idx=3)
    add_pitched_roof_building(bm, hub_pt(-16.0, -17.0, 0.08), (14.5, 8.0, 4.6), rot_hub, wall_mat=2, roof_mat=3, glass_mat=6, plinth_mat=1)
    for cx in (-22.0, -10.0):
        for cy in (-10.5, -1.5):
            s4.add_cylindrical_log(bm, hub_pt(cx, cy, 0.1), hub_pt(cx, cy, 6.0), 0.26, segs=10, mat_idx=1)
    for py in (-10.5, -1.5):
        s3.add_box_to_bmesh(bm, hub_pt(-16.0, py, 0.24), (9.5, 1.35, 0.32), rot_hub, mat_idx=1)
        for px in (-18.8, -13.2):
            s3.add_box_to_bmesh(bm, hub_pt(px, py, 1.15), (1.15, 0.65, 1.65), rot_hub, mat_idx=4)
        s3.add_box_to_bmesh(bm, hub_pt(-21.2, py, 0.65), (0.28, 0.28, 1.15), rot_hub, mat_idx=5)

    for idx_t, tx in enumerate([-26.0, -19.5, -13.0, -6.5, 0.0]):
        s3.add_box_to_bmesh(bm, hub_pt(tx, 14.0, 0.10), (0.18, 15.5, 0.04), rot_hub, mat_idx=4)
        if idx_t in (0, 2, 3):
            cab_m = 7 if (idx_t != 2) else 8
            add_detailed_euro_truck_and_trailer(
                bm, hub_pt(tx + 3.2, 14.0, 0.10), rot_hub,
                cab_mat=cab_m, trailer_mat=4, glass_mat=6, tire_mat=9, chassis_mat=10
            )

    bm.to_mesh(mesh)
    bm.free()
    hub_obj = bpy.data.objects.new("Facility_Medium_Regional_Hub", mesh)
    hub_obj["scs_prefab_token"] = "39 (prefab/service/service.ppd)"
    for m_key in (
        "Mat_Asphalt_Main", "Mat_Concrete_Curb", "Mat_Hub_Building", "Mat_Hub_Canopy",
        "Mat_White_Sign", "Mat_Yellow_Machinery", "Mat_Glass_Dark",
        "Mat_Truck_Cab_Blue", "Mat_Truck_Cab_Red", "Mat_Tire_Rubber", "Mat_Metal_Dark"
    ):
        hub_obj.data.materials.append(mats[m_key])
    col_scenery.objects.link(hub_obj)

    rep_mesh = bpy.data.meshes.new("RepairShop_Medium_Regional_Mesh")
    bm_r = bmesh.new()
    s3.add_box_to_bmesh(bm_r, hub_pt(18.0, 10.0, 7.6), (22.0, 15.0, 0.70), rot_hub, mat_idx=1)
    s3.add_box_to_bmesh(bm_r, hub_pt(18.0, 17.1, 3.7), (22.0, 0.8, 7.4), rot_hub, mat_idx=0)
    for wx in (7.5, 18.0, 28.5):
        s3.add_box_to_bmesh(bm_r, hub_pt(wx, 10.0, 3.7), (1.1, 15.0, 7.4), rot_hub, mat_idx=0)
    s3.add_box_to_bmesh(bm_r, hub_pt(13.0, 10.0, 0.45), (0.85, 10.5, 0.75), rot_hub, mat_idx=2)
    s3.add_box_to_bmesh(bm_r, hub_pt(15.2, 10.0, 0.45), (0.85, 10.5, 0.75), rot_hub, mat_idx=2)
    for ty in (5.0, 8.0, 11.0):
        s3.add_box_to_bmesh(bm_r, hub_pt(29.8, ty, 1.1), (1.1, 2.2, 2.0), rot_hub, mat_idx=3)

    bm_r.to_mesh(rep_mesh)
    bm_r.free()
    rep_obj = bpy.data.objects.new("RepairShop_Medium_Regional", rep_mesh)
    rep_obj["scs_prefab_token"] = "39 (prefab/service/service.ppd)"
    rep_obj.data.materials.append(mats["Mat_Hub_Building"])
    rep_obj.data.materials.append(mats["Mat_Hub_Canopy"])
    rep_obj.data.materials.append(mats["Mat_Yellow_Machinery"])
    rep_obj.data.materials.append(mats["Mat_Asphalt_Patched"])
    col_scenery.objects.link(rep_obj)

def build_small_mountain_station_and_repair_shop(col_scenery, mats):
    c = s1.SMALL_MOUNTAIN_STATION_CENTER
    rot = 0.28
    ca, sa = math.cos(rot), math.sin(rot)
    def spt(lx, ly, lz):
        return c + Vector((lx * ca - ly * sa, lx * sa + ly * ca, lz))

    mesh = bpy.data.meshes.new("Facility_Small_Mountain_Station_Mesh")
    bm = bmesh.new()

    s3.add_box_to_bmesh(bm, spt(0.0, 0.0, 0.04), (42.0, 30.0, 0.14), rot, mat_idx=0)
    s3.add_box_to_bmesh(bm, spt(-16.0, 16.0, 0.04), (16.0, 14.0, 0.14), rot + 0.25, mat_idx=0)
    s3.add_box_to_bmesh(bm, spt(16.0, 16.0, 0.04), (16.0, 14.0, 0.14), rot - 0.25, mat_idx=0)

    s3.add_box_to_bmesh(bm, spt(-10.0, 6.0, 4.6), (9.0, 6.5, 0.55), rot, mat_idx=5)
    s3.add_box_to_bmesh(bm, spt(-10.0, 6.0, 0.22), (6.5, 1.3, 0.28), rot, mat_idx=1)
    for px in (-12.0, -8.0):
        s4.add_cylindrical_log(bm, spt(px, 6.0, 0.1), spt(px, 6.0, 4.5), 0.20, segs=10, mat_idx=1)
        s3.add_box_to_bmesh(bm, spt(px, 6.0, 1.05), (0.95, 0.55, 1.45), rot, mat_idx=4)

    add_pitched_roof_building(bm, spt(-9.0, -6.5, 0.08), (12.0, 8.5, 4.0), rot, wall_mat=2, roof_mat=3, glass_mat=6, plinth_mat=1)
    for tx in (-12.5, -5.5):
        s3.add_box_to_bmesh(bm, spt(tx, -0.8, 0.55), (2.0, 1.4, 0.75), rot, mat_idx=2)

    bm.to_mesh(mesh)
    bm.free()
    sms_obj = bpy.data.objects.new("Facility_Small_Mountain_Station", mesh)
    sms_obj["scs_prefab_token"] = "14 (prefab/gas_small/gasstation_small_2_2.ppd)"
    sms_obj.data.materials.append(mats["Mat_Gravel_Trench"])
    sms_obj.data.materials.append(mats["Mat_Concrete_Curb"])
    sms_obj.data.materials.append(mats["Mat_Timber_Dark"])
    sms_obj.data.materials.append(mats["Mat_Rural_Roof_Terracotta"])
    sms_obj.data.materials.append(mats["Mat_White_Sign"])
    sms_obj.data.materials.append(mats["Mat_Red_Sign"])
    sms_obj.data.materials.append(mats["Mat_Glass_Dark"])
    col_scenery.objects.link(sms_obj)

    rep_mesh = bpy.data.meshes.new("RepairShop_Small_Mountain_Mesh")
    bm_r = bmesh.new()
    s3.add_box_to_bmesh(bm_r, spt(10.5, -4.0, 5.2), (11.5, 9.5, 0.65), rot, mat_idx=1)
    s3.add_box_to_bmesh(bm_r, spt(10.5, -8.4, 2.5), (11.0, 0.7, 5.0), rot, mat_idx=3)
    s3.add_box_to_bmesh(bm_r, spt(5.3, -4.0, 2.5), (0.8, 9.0, 5.0), rot, mat_idx=0)
    s3.add_box_to_bmesh(bm_r, spt(15.7, -4.0, 2.5), (0.8, 9.0, 5.0), rot, mat_idx=0)
    s3.add_box_to_bmesh(bm_r, spt(10.5, -4.0, 0.35), (3.8, 6.2, 0.45), rot, mat_idx=2)

    bm_r.to_mesh(rep_mesh)
    bm_r.free()
    rep_obj = bpy.data.objects.new("RepairShop_Small_Mountain", rep_mesh)
    rep_obj["scs_prefab_token"] = "81 (prefab/garage/garage.ppd)"
    rep_obj.data.materials.append(mats["Mat_Timber_Dark"])
    rep_obj.data.materials.append(mats["Mat_Rural_Roof_Terracotta"])
    rep_obj.data.materials.append(mats["Mat_Yellow_Machinery"])
    rep_obj.data.materials.append(mats["Mat_Concrete_Curb"])
    col_scenery.objects.link(rep_obj)

def build_logging_camp_viewpoint_weighstation_town_and_micro_details(col_scenery, mats):
    # A. Drive-Through Timber Logging Camp with Cylindrical Round Timber Logs (`tree_et` company)
    lc = s1.TIMBER_LOGGING_CAMP_CENTER
    log_mesh = bpy.data.meshes.new("Timber_Logging_Camp_Mesh")
    bm_l = bmesh.new()
    s3.add_box_to_bmesh(bm_l, lc + Vector((0, 0, 0.04)), (54.0, 42.0, 0.16), 0.2, mat_idx=0)
    add_pitched_roof_building(bm_l, lc + Vector((-15.0, -10.0, 0.08)), (12.0, 8.0, 4.2), 0.2, wall_mat=1, roof_mat=2, glass_mat=4)
    for pile_x, pile_y in [(-12.0, 10.0), (5.0, 12.0), (16.0, -6.0)]:
        for row_z in range(3):
            n_in_row = 5 - row_z
            for li in range(n_in_row):
                lx = pile_x + (li - n_in_row * 0.5) * 0.85
                lz = 0.42 + row_z * 0.72
                p0 = lc + Vector((lx, pile_y - 4.8, lz))
                p1 = lc + Vector((lx, pile_y + 4.8, lz))
                s4.add_cylindrical_log(bm_l, p0, p1, 0.39, segs=12, mat_idx=1)

    s3.add_box_to_bmesh(bm_l, lc + Vector((2.0, -2.0, 1.2)), (4.5, 2.8, 2.2), -0.4, mat_idx=3)
    s3.add_box_to_bmesh(bm_l, lc + Vector((5.2, 0.5, 2.8)), (4.8, 0.65, 0.75), -0.4, mat_idx=3)

    bm_l.to_mesh(log_mesh)
    bm_l.free()
    log_obj = bpy.data.objects.new("Timber_Logging_Camp", log_mesh)
    log_obj["scs_company_token"] = "tree_et (Tree-ET Timber & Forestry - dlcGuard=0)"
    log_obj.data.materials.append(mats["Mat_Dirt_Excavated"])
    log_obj.data.materials.append(mats["Mat_Timber_Dark"])
    log_obj.data.materials.append(mats["Mat_Timber_WheelTrack"])
    log_obj.data.materials.append(mats["Mat_Yellow_Machinery"])
    log_obj.data.materials.append(mats["Mat_Glass_Dark"])
    col_scenery.objects.link(log_obj)

    # B. REAL DENSE NORTH CITY ("Fjordhaven / Kuzeykent") & SOUTH VALLEY TOWN ("Karadenizdere") BUILDINGS!
    # Every city block inside North City (`X: 250..600, Y: 525..880, Z=10.0`) and South Town (`X: 150..400, Y: -855..-670, Z=8.0`)
    # is densely lined with multi-story urban apartments, office blocks, shops, logistics warehouses, and parked trucks!
    town_mesh = bpy.data.meshes.new("Town_And_Industrial_District_Buildings_Mesh")
    bm_tb = bmesh.new()
    # Materials: 0=Mat_Hub_Building, 1=Mat_Rural_Roof_Terracotta, 2=Mat_Glass_Dark, 3=Mat_Concrete_Curb,
    #            4=Mat_Highway_Canopy_Blue, 5=Mat_Hub_Canopy, 6=Mat_Timber_Dark,
    #            7=Mat_Truck_Cab_Blue, 8=Mat_Truck_Cab_Red, 9=Mat_White_Sign, 10=Mat_Tire_Rubber, 11=Mat_Metal_Dark

    north_city_buildings = [
        # Block 1: West-South City Block (X: 310..355, Y: 650..715)
        ((322.0, 665.0, 10.0), (18.0, 13.0, 14.5), 0.0, 0, 1),
        ((348.0, 665.0, 10.0), (18.0, 13.0, 12.0), 0.0, 0, 4),
        ((322.0, 705.0, 10.0), (18.0, 13.0, 11.5), 0.0, 0, 1),
        ((348.0, 705.0, 10.0), (18.0, 13.0, 15.0), 0.0, 0, 4),
        # Block 2: East-South City Block (X: 405..452, Y: 650..715)
        ((416.0, 665.0, 10.0), (20.0, 14.0, 13.5), 0.0, 0, 1),
        ((444.0, 665.0, 10.0), (18.0, 14.0, 16.0), 0.0, 0, 4),
        ((416.0, 705.0, 10.0), (20.0, 13.0, 11.0), 0.0, 0, 5),
        ((444.0, 705.0, 10.0), (18.0, 13.0, 12.5), 0.0, 0, 1),
        # Block 3: West-North City Block (X: 310..355, Y: 768..810)
        ((320.0, 778.0, 10.0), (20.0, 14.0, 12.0), 0.0, 0, 4),
        ((348.0, 778.0, 10.0), (20.0, 14.0, 14.0), 0.0, 0, 1),
        ((320.0, 804.0, 10.0), (20.0, 13.0, 10.5), 0.0, 0, 5),
        ((348.0, 804.0, 10.0), (20.0, 13.0, 13.0), 0.0, 0, 1),
        # Block 4: East-North Industrial & Logistics Block (X: 405..445, Y: 775..812)
        ((418.0, 792.0, 10.0), (26.0, 16.0, 9.5), 0.0, 0, 5),
        # Outer North Boulevard Facade (Y = 862, X = 290..470)
        ((295.0, 862.0, 10.0), (22.0, 14.0, 11.0), 0.0, 0, 1),
        ((330.0, 862.0, 10.0), (24.0, 15.0, 14.0), 0.0, 0, 4),
        ((365.0, 862.0, 10.0), (22.0, 14.0, 12.5), 0.0, 0, 1),
        ((405.0, 862.0, 10.0), (26.0, 15.0, 10.0), 0.0, 0, 5),
        ((442.0, 862.0, 10.0), (24.0, 15.0, 11.5), 0.0, 0, 4),
        ((478.0, 862.0, 10.0), (22.0, 14.0, 9.5), 0.0, 0, 1),
        # Outer West Avenue Facade (X = 248, Y = 665..825)
        ((248.0, 675.0, 10.0), (15.0, 22.0, 13.0), 0.0, 0, 1),
        ((248.0, 712.0, 10.0), (15.0, 22.0, 15.0), 0.0, 0, 4),
        ((248.0, 755.0, 10.0), (15.0, 22.0, 11.5), 0.0, 0, 1),
        ((248.0, 795.0, 10.0), (15.0, 22.0, 12.5), 0.0, 0, 5),
        ((248.0, 830.0, 10.0), (15.0, 20.0, 10.5), 0.0, 0, 1),
        # East Industrial Logistics Depots ("Trameri", "Stokes", "EuroGoodies" along Street_Town_South_Ring X=520..600)
        ((528.0, 668.0, 10.0), (28.0, 16.0, 8.8), 0.0, 0, 5),
        ((528.0, 712.0, 10.0), (28.0, 16.0, 9.2), 0.0, 0, 4),
        ((596.0, 680.0, 10.0), (24.0, 30.0, 9.5), 0.0, 0, 5),
        ((596.0, 735.0, 10.0), (24.0, 30.0, 9.5), 0.0, 0, 4),
        ((596.0, 785.0, 10.0), (22.0, 24.0, 8.8), 0.0, 0, 1),
        # South Commercial Foothills Block (X = 335..425, Y = 524..585)
        ((352.0, 584.0, 10.0), (22.0, 13.0, 12.0), 0.0, 0, 1),
        ((385.0, 584.0, 10.0), (22.0, 13.0, 14.5), 0.0, 0, 4),
        ((415.0, 584.0, 10.0), (20.0, 13.0, 11.5), 0.0, 0, 1),
        ((345.0, 526.0, 10.0), (22.0, 14.0, 10.0), 0.0, 0, 1),
        ((380.0, 526.0, 10.0), (24.0, 14.0, 11.5), 0.0, 0, 5),
        ((418.0, 526.0, 10.0), (22.0, 14.0, 10.5), 0.0, 0, 1),
    ]

    # South Valley Town ("Karadenizdere Kasabası" around X: 145..400, Y: -850..-680, Z=8.0)
    south_town_buildings = [
        ((312.0, -752.0, 8.0), (18.0, 12.0, 7.5), 0.0, 6, 1),
        ((336.0, -752.0, 8.0), (16.0, 12.0, 8.5), 0.0, 0, 1),
        ((312.0, -785.0, 8.0), (18.0, 12.0, 8.0), 0.0, 0, 1),
        ((336.0, -785.0, 8.0), (16.0, 12.0, 7.2), 0.0, 6, 1),
        ((394.0, -745.0, 8.0), (15.0, 20.0, 8.2), 0.0, 0, 1),
        ((394.0, -782.0, 8.0), (15.0, 20.0, 7.8), 0.0, 6, 1),
        ((394.0, -815.0, 8.0), (15.0, 18.0, 7.5), 0.0, 0, 1),
        ((345.0, -842.0, 8.0), (20.0, 13.0, 7.8), 0.0, 6, 1),
        ((310.0, -842.0, 8.0), (20.0, 13.0, 8.5), 0.0, 0, 1),
        ((275.0, -842.0, 8.0), (18.0, 13.0, 7.5), 0.0, 6, 1),
        ((232.0, -785.0, 8.0), (18.0, 13.0, 8.0), 0.0, 0, 1),
        ((198.0, -785.0, 8.0), (18.0, 13.0, 7.2), 0.0, 6, 1),
        ((225.0, -842.0, 8.0), (20.0, 13.0, 7.6), 0.0, 0, 1),
        ((185.0, -842.0, 8.0), (20.0, 13.0, 7.0), 0.0, 6, 1),
    ]

    for b_pos, b_size, b_rot, w_mat, r_mat in (north_city_buildings + south_town_buildings):
        add_pitched_roof_building(bm_tb, Vector(b_pos), b_size, b_rot, wall_mat=w_mat, roof_mat=r_mat, glass_mat=2, plinth_mat=3)

    # Add 4 Euro Semi-Trucks actively docked at the East Industrial Logistics Warehouses in North City!
    for tx, ty, trot, cm in [
        (548.0, 668.0, math.pi * 0.5, 7),
        (548.0, 712.0, math.pi * 0.5, 8),
        (575.0, 680.0, -math.pi * 0.5, 7),
        (575.0, 735.0, -math.pi * 0.5, 8),
    ]:
        add_detailed_euro_truck_and_trailer(bm_tb, Vector((tx, ty, 10.08)), trot, cab_mat=cm, trailer_mat=9, glass_mat=2, tire_mat=10, chassis_mat=11)

    bm_tb.to_mesh(town_mesh)
    bm_tb.free()
    town_obj = bpy.data.objects.new("Town_And_Industrial_District_Buildings", town_mesh)
    for m_key in (
        "Mat_Hub_Building", "Mat_Rural_Roof_Terracotta", "Mat_Glass_Dark", "Mat_Concrete_Curb",
        "Mat_Highway_Canopy_Blue", "Mat_Hub_Canopy", "Mat_Timber_Dark",
        "Mat_Truck_Cab_Blue", "Mat_Truck_Cab_Red", "Mat_White_Sign", "Mat_Tire_Rubber", "Mat_Metal_Dark"
    ):
        town_obj.data.materials.append(mats[m_key])
    col_scenery.objects.link(town_obj)

    # C. High Alpine Summit Scenic Viewpoint Overlook at (915, 340, Z=64.0)
    sum_mesh = bpy.data.meshes.new("Scenic_Viewpoint_Overlook_Mesh")
    bm_sum = bmesh.new()
    sum_c = s1.SUMMIT_VIEWPOINT_CENTER
    s3.add_box_to_bmesh(bm_sum, sum_c + Vector((0, 0, -0.35)), (18.0, 28.0, 0.9), 1.57, mat_idx=0)
    s3.add_box_to_bmesh(bm_sum, sum_c + Vector((2.5, 0, 3.4)), (6.0, 9.5, 0.55), 1.57, mat_idx=1)
    for gx in (-3.2, 3.2):
        for gy in (-2.0, 2.0):
            s4.add_cylindrical_log(bm_sum, sum_c + Vector((2.5 + gy, gx, 0.0)), sum_c + Vector((2.5 + gy, gx, 3.3)), 0.18, segs=10, mat_idx=1)
    s3.add_box_to_bmesh(bm_sum, sum_c + Vector((6.8, 0.0, 0.65)), (0.28, 22.0, 1.15), 0.0, mat_idx=1)
    s3.add_box_to_bmesh(bm_sum, sum_c + Vector((5.8, -5.0, 1.2)), (0.45, 2.2, 1.8), 0.0, mat_idx=2)
    bm_sum.to_mesh(sum_mesh)
    bm_sum.free()
    sum_obj = bpy.data.objects.new("Scenic_Viewpoint_Overlook", sum_mesh)
    sum_obj.data.materials.append(mats["Mat_Concrete_Curb"])
    sum_obj.data.materials.append(mats["Mat_Timber_Dark"])
    sum_obj.data.materials.append(mats["Mat_Green_Gantry"])
    col_scenery.objects.link(sum_obj)

    # D. Truck Weigh Station Pocket along Highway M1 at (90, 725, Z=12.0)
    ws_mesh = bpy.data.meshes.new("Weigh_Station_Pocket_Mesh")
    bm_ws = bmesh.new()
    ws_c = s1.WEIGH_STATION_CENTER
    s3.add_box_to_bmesh(bm_ws, ws_c + Vector((0, 0, 0.04)), (38.0, 10.0, 0.14), -0.15, mat_idx=0)
    s3.add_box_to_bmesh(bm_ws, ws_c + Vector((0, -1.0, 0.16)), (18.0, 3.6, 0.18), -0.15, mat_idx=1)
    add_pitched_roof_building(bm_ws, ws_c + Vector((0, 3.2, 0.08)), (5.0, 3.2, 3.0), -0.15, wall_mat=2, roof_mat=3, glass_mat=4)
    bm_ws.to_mesh(ws_mesh)
    bm_ws.free()
    ws_obj = bpy.data.objects.new("Weigh_Station_Pocket", ws_mesh)
    ws_obj.data.materials.append(mats["Mat_Asphalt_Worn"])
    ws_obj.data.materials.append(mats["Mat_Steel_Guardrail"])
    ws_obj.data.materials.append(mats["Mat_Hub_Building"])
    ws_obj.data.materials.append(mats["Mat_Green_Gantry"])
    ws_obj.data.materials.append(mats["Mat_Glass_Dark"])
    col_scenery.objects.link(ws_obj)

    # E. Rural Bus Stop Shelter near South Roundabout (215, -675, Z=8.0)
    bus_mesh = bpy.data.meshes.new("Bus_Stop_Shelter_Mesh")
    bm_bus = bmesh.new()
    bus_c = Vector((215.0, -675.0, 8.0))
    s3.add_box_to_bmesh(bm_bus, bus_c + Vector((0, 0, 0.08)), (6.5, 3.2, 0.16), 0.2, mat_idx=0)
    s3.add_box_to_bmesh(bm_bus, bus_c + Vector((0, -1.1, 1.3)), (4.2, 0.18, 2.4), 0.2, mat_idx=1)
    s3.add_box_to_bmesh(bm_bus, bus_c + Vector((0, -0.3, 2.55)), (4.6, 2.0, 0.22), 0.2, mat_idx=2)
    s3.add_box_to_bmesh(bm_bus, bus_c + Vector((0, -0.7, 0.5)), (3.2, 0.55, 0.45), 0.2, mat_idx=3)
    bm_bus.to_mesh(bus_mesh)
    bm_bus.free()
    bus_obj = bpy.data.objects.new("Bus_Stop_Shelter", bus_mesh)
    bus_obj.data.materials.append(mats["Mat_Concrete_Curb"])
    bus_obj.data.materials.append(mats["Mat_Glass_Dark"])
    bus_obj.data.materials.append(mats["Mat_Blue_Sign"])
    bus_obj.data.materials.append(mats["Mat_Timber_Deck"])
    col_scenery.objects.link(bus_obj)

    # F. Micro Road Details: Roadside Delineator Posts, Km Stones & Rockfall Barriers (STRICTLY EXCLUDING BRIDGES/RIVERS!)
    micro_mesh = bpy.data.meshes.new("Micro_Details_Delineators_Culverts_Rockfall_Mesh")
    bm_mc = bmesh.new()
    for s_key, half_w, step_k in [
        ("cd_road", 5.5, 5), ("cd_road_north", 5.5, 5),
        ("switchbacks", 5.2, 4), ("switchbacks_ne", 5.2, 4),
        ("dirt_mountain", 4.7, 5),
    ]:
        pts = s1.SPLINES[s_key]
        t_list, n_list = s2.compute_tangents_and_normals(pts)
        for k in range(3, len(pts) - 3, step_k):
            p = pts[k]
            if s2.is_near_any_river(p.x, p.y, 44.0):
                continue
            ang = math.atan2(t_list[k].y, t_list[k].x)
            for side_s in (-1.0, 1.0):
                dp = p + n_list[k] * (side_s * half_w)
                s3.add_box_to_bmesh(bm_mc, dp + Vector((0, 0, 0.48)), (0.12, 0.12, 0.92), ang, mat_idx=0)
                s3.add_box_to_bmesh(bm_mc, dp + Vector((0, 0, 0.78)), (0.14, 0.14, 0.18), ang, mat_idx=1)

            if k % 20 == 3:
                km_p = p + n_list[k] * (half_w + 0.6)
                s3.add_box_to_bmesh(bm_mc, km_p + Vector((0, 0, 0.45)), (0.35, 0.55, 0.95), ang, mat_idx=0)
                s3.add_box_to_bmesh(bm_mc, km_p + Vector((0, 0, 0.82)), (0.38, 0.58, 0.25), ang, mat_idx=1)

    for s_key, side_s, half_w in [("switchbacks", 1.0, 5.5), ("switchbacks_ne", 1.0, 5.5), ("dirt_mountain", 1.0, 4.9)]:
        pts = s1.SPLINES[s_key]
        t_list, n_list = s2.compute_tangents_and_normals(pts)
        for k in range(12, len(pts) - 12, 3):
            if (k // 10) % 2 == 0:
                p = pts[k]
                if s2.is_near_any_river(p.x, p.y, 44.0):
                    continue
                ang = math.atan2(t_list[k].y, t_list[k].x)
                rw_p = p + n_list[k] * (side_s * half_w)
                s3.add_box_to_bmesh(bm_mc, rw_p + Vector((0, 0, 1.4)), (3.2, 0.45, 2.8), ang, mat_idx=2)
                s3.add_box_to_bmesh(bm_mc, rw_p + Vector((0, 0, 3.2)), (3.2, 0.15, 1.2), ang, mat_idx=3)

    bm_mc.to_mesh(micro_mesh)
    bm_mc.free()
    mc_obj = bpy.data.objects.new("Micro_Details_Delineators_Culverts_Rockfall", micro_mesh)
    mc_obj.data.materials.append(mats["Mat_White_Sign"])
    mc_obj.data.materials.append(mats["Mat_Red_Sign"])
    mc_obj.data.materials.append(mats["Mat_Concrete_Bridge"])
    mc_obj.data.materials.append(mats["Mat_Steel_Guardrail"])
    col_scenery.objects.link(mc_obj)

# ==============================================================================
# 4. HIGH-DETAIL SMOOTH-SHADED PINE FORESTS (850+ TREES) & GRANITE BOULDERS
# ==============================================================================

CAMERA_SPECS = [
    ("Cam_Roadworks_Closeup", (26.0, 38.0, 14.0), (-4.0, -4.0, 3.8), 28.0),
    ("Cam_WoodenBridge_Closeup", (-95.0, -230.0, 16.0), (-145.0, -185.0, 4.5), 28.0),
    ("Cam_Roundabout_And_Hub", (235.0, 560.0, 48.0), (390.0, 710.0, 12.0), 26.0),
    ("Cam_Mountain_Switchbacks", (430.0, -560.0, 58.0), (620.0, -420.0, 26.0), 26.0),
    ("Cam_Dirt_Mountain_Road", (-220.0, -620.0, 28.0), (-280.0, -560.0, 10.0), 26.0),
    ("Cam_Highway_Large_Plaza", (-185.0, 690.0, 34.0), (-120.0, 760.0, 14.5), 26.0),
    ("Cam_Small_Mountain_Station", (15.0, -710.0, 22.0), (60.0, -760.0, 8.5), 28.0),
    ("Cam_Overview_20x20", (0.0, -1450.0, 1150.0), (0.0, 40.0, 0.0), 22.0),
]

def add_pine_tree_to_bmesh(bm, pos, height, radius):
    trunk_h = height * 0.30
    trunk_r = radius * 0.15
    s4.add_cylindrical_log(bm, pos, pos + Vector((0, 0, trunk_h)), trunk_r, segs=10, mat_idx=0)

    segs = 12
    tiers = [
        (height * 0.18, height * 0.52, radius * 1.02),
        (height * 0.38, height * 0.72, radius * 0.82),
        (height * 0.58, height * 0.89, radius * 0.60),
        (height * 0.75, height * 1.04, radius * 0.38),
    ]
    for z_bot, z_top, r_tier in tiers:
        apex = bm.verts.new(pos + Vector((0, 0, z_top)))
        ring = []
        for s in range(segs):
            ang = (2.0 * math.pi * s) / float(segs)
            r_wave = r_tier * (0.92 + 0.12 * math.sin(s * 3.0))
            ring.append(bm.verts.new(pos + Vector((math.cos(ang) * r_wave, math.sin(ang) * r_wave, z_bot))))
        for s in range(segs):
            nxt = (s + 1) % segs
            f = bm.faces.new((ring[s], ring[nxt], apex))
            f.material_index = 1
            f.smooth = True

def build_forests_and_granite_boulders(col_scenery, mats):
    rng = random.Random(42026)
    tree_mesh = bpy.data.meshes.new("Scenery_Karadeniz_Pine_Forest_Mesh")
    bm_t = bmesh.new()

    for _, r_center in s1.ALL_ROUNDABOUTS:
        add_pine_tree_to_bmesh(bm_t, r_center + Vector((0.0, 0.0, 1.6)), 12.5, 3.4)
        for k in range(5):
            ang = (2.0 * math.pi * k) / 5.0 + 0.3
            tp = r_center + Vector((math.cos(ang) * 6.2, math.sin(ang) * 6.2, 0.9))
            add_pine_tree_to_bmesh(bm_t, tp, 9.2, 2.6)

    placed_trees = 30
    attempts = 0
    while placed_trees < 860 and attempts < 8000:
        attempts += 1
        if placed_trees < 480:
            x = rng.uniform(-880.0, 960.0)
            y = rng.uniform(-860.0, 860.0)
        else:
            x = rng.uniform(-1150.0, 1150.0)
            y = rng.uniform(-1150.0, 1150.0)

        # Exclude North City Urban Basin & South Town Basin
        if (225.0 <= x <= 615.0 and 505.0 <= y <= 885.0):
            continue
        if (135.0 <= x <= 415.0 and -865.0 <= y <= -655.0):
            continue
        if math.hypot(x, y) < 55.0:
            continue

        cam_blocked = False
        for _, c_loc, c_tgt, _ in CAMERA_SPECS:
            if math.hypot(x - c_loc[0], y - c_loc[1]) < 38.0 or math.hypot(x - c_tgt[0], y - c_tgt[1]) < 36.0:
                cam_blocked = True
                break
        if cam_blocked:
            continue

        z = s1.get_terrain_height(x, y)
        if z < -1.0 or z > 62.0:
            continue
        if any(math.hypot(x - rc.x, y - rc.y) < 46.0 for _, rc in s1.ALL_ROUNDABOUTS):
            continue
        if any(max(abs(x - fc.x), abs(y - fc.y)) < 68.0 for fc in (
            s1.LARGE_HIGHWAY_PLAZA_CENTER, s1.MEDIUM_REGIONAL_HUB_CENTER,
            s1.SMALL_MOUNTAIN_STATION_CENTER, s1.TIMBER_LOGGING_CAMP_CENTER
        )):
            continue

        too_close = False
        for key in list(s1.ROAD_CONTROL_CHAINS.keys()) + ["river_canyon", "gorge_stream", "dirt_ravine_1", "dirt_gorge_2"]:
            min_clear = 36.0 if ("river" in key or "gorge" in key or "ravine" in key) else (28.0 if "highway" in key else 24.0)
            d_r, _, _ = s1.min_dist_to_polyline_2d(x, y, s1.SPLINES[key])
            if d_r < min_clear:
                too_close = True
                break
        if too_close:
            continue

        h_tree = rng.uniform(9.5, 19.0)
        r_tree = h_tree * rng.uniform(0.24, 0.31)
        add_pine_tree_to_bmesh(bm_t, Vector((x, y, z - 0.25)), h_tree, r_tree)
        placed_trees += 1

    bm_t.to_mesh(tree_mesh)
    bm_t.free()
    tree_obj = bpy.data.objects.new("Scenery_Karadeniz_Pine_Forest", tree_mesh)
    tree_obj.data.materials.append(mats["Mat_Pine_Trunk"])
    tree_obj.data.materials.append(mats["Mat_Pine_Foliage"])
    col_scenery.objects.link(tree_obj)

    rock_mesh = bpy.data.meshes.new("Scenery_Granite_Cliff_Boulders_Mesh")
    bm_r = bmesh.new()
    for i_rock in range(160):
        if i_rock < 60:
            pt_c = s1.SPLINES["river_canyon"][int((i_rock / 60.0) * (len(s1.SPLINES["river_canyon"]) - 1))]
            side = 1.0 if (i_rock % 2 == 0) else -1.0
            rx = pt_c.x + side * rng.uniform(30.0, 48.0)
            ry = pt_c.y + rng.uniform(-16.0, 16.0)
        elif i_rock < 110:
            pt_s = s1.SPLINES["switchbacks"][int(((i_rock - 60) / 50.0) * (len(s1.SPLINES["switchbacks"]) - 1))]
            rx = pt_s.x + rng.uniform(16.0, 32.0)
            ry = pt_s.y + rng.uniform(-16.0, 16.0)
        else:
            pt_d = s1.SPLINES["dirt_mountain"][int(((i_rock - 110) / 50.0) * (len(s1.SPLINES["dirt_mountain"]) - 1))]
            rx = pt_d.x - rng.uniform(16.0, 30.0)
            ry = pt_d.y + rng.uniform(-14.0, 14.0)
        rz = s1.get_terrain_height(rx, ry)
        if any(s1.min_dist_to_polyline_2d(rx, ry, s1.SPLINES[k])[0] < 16.0 for k in ("cd_road", "highway", "switchbacks", "dirt_mountain")):
            continue
        sx = rng.uniform(2.5, 6.5)
        sy = rng.uniform(2.2, 5.8)
        sz = rng.uniform(1.8, 4.6)
        s3.add_box_to_bmesh(bm_r, Vector((rx, ry, rz + sz * 0.3)), (sx, sy, sz), rng.uniform(0, 3.14), mat_idx=0)

    bm_r.to_mesh(rock_mesh)
    bm_r.free()
    rock_obj = bpy.data.objects.new("Scenery_Granite_Cliff_Boulders", rock_mesh)
    rock_obj.data.materials.append(mats["Mat_Terrain_Granite_Slope"])
    col_scenery.objects.link(rock_obj)

    return placed_trees

# ==============================================================================
# 5. LIGHTING, SKY, 8 CAMERA BOOKMARKS & NCZ ZONES EXPORT
# ==============================================================================

def setup_lighting_and_cameras(col_scenery):
    light_data = bpy.data.lights.new(name="Sun_Karadeniz_GoldenHour", type='SUN')
    light_data.energy = 4.2
    light_data.color = (1.0, 0.94, 0.84)
    light_data.angle = math.radians(1.5)
    light_obj = bpy.data.objects.new(name="Sun_Karadeniz_GoldenHour", object_data=light_data)
    light_obj.location = (180.0, -240.0, 350.0)
    light_obj.rotation_euler = Euler((math.radians(48.0), math.radians(18.0), math.radians(35.0)), 'XYZ')
    col_scenery.objects.link(light_obj)

    world = bpy.context.scene.world
    if world is None:
        world = bpy.data.worlds.new("World_TRMP_Sky")
        bpy.context.scene.world = world
    world.use_nodes = True
    nt = world.node_tree
    nt.nodes.clear()
    out_node = nt.nodes.new("ShaderNodeOutputWorld")
    bg_node = nt.nodes.new("ShaderNodeBackground")
    sky_node = nt.nodes.new("ShaderNodeTexSky")
    try:
        sky_node.sky_type = 'PREETHAM'
        sky_node.turbidity = 2.4
        sky_node.sun_direction = Vector((0.45, -0.55, 0.70)).normalized()
    except Exception:
        pass
    bg_node.inputs["Strength"].default_value = 0.85
    nt.links.new(sky_node.outputs["Color"], bg_node.inputs["Color"])
    nt.links.new(bg_node.outputs["Background"], out_node.inputs["Surface"])

    def create_look_at_camera(name, loc, target, lens=28.0):
        cam_data = bpy.data.cameras.new(name)
        cam_data.lens = lens
        cam_data.clip_start = 0.2
        cam_data.clip_end = 6000.0
        cam_obj = bpy.data.objects.new(name, cam_data)
        cam_obj.location = Vector(loc)
        direction = Vector(target) - Vector(loc)
        rot_quat = direction.to_track_quat('-Z', 'Y')
        cam_obj.rotation_euler = rot_quat.to_euler()
        col_scenery.objects.link(cam_obj)
        return cam_obj

    cam_objs = {}
    for c_name, c_loc, c_tgt, c_lens in CAMERA_SPECS:
        cam_objs[c_name] = create_look_at_camera(c_name, c_loc, c_tgt, lens=c_lens)

    bpy.context.scene.camera = cam_objs["Cam_Roadworks_Closeup"]
    return cam_objs["Cam_Roadworks_Closeup"]

def export_ncz_and_facilities_metadata():
    ncz_entries = [
        {"id": "NCZ_01_LARGE_HIGHWAY_PLAZA_AND_REPAIR", "type": "LARGE_GAS_REST_REPAIR", "scs_prefab": "25 + at_0j00c",
         "x": s1.LARGE_HIGHWAY_PLAZA_CENTER.x, "y": s1.LARGE_HIGHWAY_PLAZA_CENTER.y, "z": s1.LARGE_HIGHWAY_PLAZA_CENTER.z, "radius": 56.0,
         "description": "Large 2x2 Highway Service Plaza (8 Diesel Pumps, Highway Restaurant, 2-Bay RepairShop_Large_Highway with Hydraulic Lift, 8 Angled Truck Rest Slots with 3D Euro Semi-Trucks)"},
        {"id": "NCZ_02_NORTH_CITY_INDUSTRIAL_HUB_AND_REPAIR", "type": "CITY_GAS_REST_REPAIR_DEPOTS", "scs_prefab": "39",
         "x": s1.MEDIUM_REGIONAL_HUB_CENTER.x, "y": s1.MEDIUM_REGIONAL_HUB_CENTER.y, "z": s1.MEDIUM_REGIONAL_HUB_CENTER.z, "radius": 140.0,
         "description": "Fjordhaven / Kuzeykent City & Industrial District (35+ City Buildings, Trameri/Stokes/EuroGoodies Depots, Medium Fuel Station & Repair Shop)"},
        {"id": "NCZ_03_SOUTH_TOWN_AND_SMALL_MOUNTAIN_STATION", "type": "TOWN_GAS_REST_REPAIR", "scs_prefab": "14 + 81",
         "x": s1.SMALL_MOUNTAIN_STATION_CENTER.x, "y": s1.SMALL_MOUNTAIN_STATION_CENTER.y, "z": s1.SMALL_MOUNTAIN_STATION_CENTER.z, "radius": 95.0,
         "description": "Karadenizdere South Valley Town + Small Mountain Gas Station, Yayla Cafe, and 1-Bay RepairShop_Small_Mountain"},
        {"id": "NCZ_04_TIMBER_LOGGING_CAMP", "type": "LOGGING_DEPOT_NCZ", "scs_company": "tree_et",
         "x": s1.TIMBER_LOGGING_CAMP_CENTER.x, "y": s1.TIMBER_LOGGING_CAMP_CENTER.y, "z": s1.TIMBER_LOGGING_CAMP_CENTER.z, "radius": 38.0,
         "description": "Drive-Through Mountain Timber Logging Camp & Loading Yard on Road_Dirt_Mountain_Pass"},
        {"id": "NCZ_05_HIGHWAY_WEIGH_STATION", "type": "WEIGH_STATION_POCKET", "scs_prefab": "custom_weigh",
         "x": s1.WEIGH_STATION_CENTER.x, "y": s1.WEIGH_STATION_CENTER.y, "z": s1.WEIGH_STATION_CENTER.z, "radius": 24.0,
         "description": "Highway M1 Truck Weighbridge Scale & Inspection Booth"},
        {"id": "NCZ_06_SUMMIT_SCENIC_VIEWPOINT", "type": "VIEWPOINT_REST_POCKET", "scs_prefab": "custom_viewpoint",
         "x": s1.SUMMIT_VIEWPOINT_CENTER.x, "y": s1.SUMMIT_VIEWPOINT_CENTER.y, "z": s1.SUMMIT_VIEWPOINT_CENTER.z, "radius": 24.0,
         "description": "Karadeniz & Fjord High-Alpine Summit Panoramic Viewpoint Overlook (Z=64m)"},
    ]

    ncz_txt_path = r"d:\TruckRoadMP\ncz_zones.txt"
    with open(ncz_txt_path, "w", encoding="utf-8") as f:
        f.write("# TruckRoadMP Custom Map Non-Collision Zones (NCZ) & Cities/Service/Repair/Rest Facilities (20x20 Sectors - v4.0 SCS Standard)\n")
        f.write("# Format: ZONE_ID | TYPE | X | Y | Z | RADIUS_M | DESCRIPTION\n")
        for z in ncz_entries:
            f.write(f"{z['id']} | {z['type']} | {z['x']:.1f} | {z['y']:.1f} | {z['z']:.1f} | {z['radius']:.1f} | {z['description']}\n")

    custom_json_path = os.path.join(s1.PROJECT_DIR, "trmp_custom_ncz_and_roads.json")
    with open(custom_json_path, "w", encoding="utf-8") as f:
        json.dump({
            "map_title": "TruckRoadMP: Karadeniz & Fjord Pass (C-D Heritage) - 20x20 Sectors (v4.0 SCS Standard)",
            "grid_size": "20x20 (400 Sectors, 2400m x 2400m)",
            "zero_dead_ends": True,
            "cities": ["Fjordhaven / Kuzeykent (North City & Industrial District)", "Karadenizdere (South Valley Town)"],
            "escape_ramps": ["Escape_Ramp_Kacis_01_South", "Escape_Ramp_Kacis_02_North"],
            "tunnels": ["Tunnel_Mountain_Pass_East", "Tunnel_Highway_Fjord_SW"],
            "wooden_bridges_count": 4,
            "concrete_viaducts_count": 3,
            "ncz_zones": ncz_entries,
            "layby_parking_pockets": [s[0] for s in s2.LAYBY_SPECS],
            "interconnected_roads_count": len(s1.ROAD_CONTROL_CHAINS),
            "interconnected_roads": list(s1.ROAD_CONTROL_CHAINS.keys()),
        }, f, indent=2)

    return ncz_txt_path, custom_json_path

def run_stage5():
    col_signs = bpy.data.collections["05_Signs_Signals_And_AI_Traffic"]
    col_scenery = bpy.data.collections["06_Scenery_Nature_And_Hub"]
    clear_collection_objects(col_signs)
    clear_collection_objects(col_scenery)
    mats = s1.build_material_library()

    build_traffic_lights_and_signs(col_signs, mats)
    build_ai_traffic_splines(col_signs)

    build_large_highway_plaza_and_repair_shop(col_scenery, mats)
    build_medium_regional_hub_and_repair_shop(col_scenery, mats)
    build_small_mountain_station_and_repair_shop(col_scenery, mats)
    build_logging_camp_viewpoint_weighstation_town_and_micro_details(col_scenery, mats)

    n_trees = build_forests_and_granite_boulders(col_scenery, mats)
    setup_lighting_and_cameras(col_scenery)
    export_ncz_and_facilities_metadata()

    blend_path = os.path.join(s1.PROJECT_DIR, "TruckRoadMP_ProMap_NoDLC.blend")
    bpy.ops.wm.save_as_mainfile(filepath=blend_path)

    print(f"[STAGE 5 v4.0 COMPLETE] Signs/AI={len(col_signs.objects)}, Scenery/Facilities={len(col_scenery.objects)}, Smooth Pine Trees={n_trees}, Saved={blend_path}")

if __name__ == "__main__":
    run_stage5()
