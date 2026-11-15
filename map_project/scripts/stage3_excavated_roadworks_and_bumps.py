"""
Stage 3 (v2 Upgrade): Signature "Eski C-D Yolu Kazılmış Toprağa İniş" (65m Excavated Roadworks & Dirt Bypass Trench),
High-Detail 3D Tracked Excavator, Portable Temporary Traffic Lights, Barriers, Cones,
Damaged/Patched Rough Asphalt Zones, and 10 3D Striped Speed Bumps (Kasisler).
"""
import bpy
import bmesh
import math
from mathutils import Vector
import stage1_core_terrain_and_sectors as s1
import stage2_roads_and_roundabouts as s2

def clear_collection_objects(col):
    for obj in list(col.objects):
        bpy.data.objects.remove(obj, do_unlink=True)

def add_box_to_bmesh(bm, center, size_xyz, rot_z=0.0, mat_idx=0):
    hx, hy, hz = size_xyz[0] * 0.5, size_xyz[1] * 0.5, size_xyz[2] * 0.5
    local_corners = [
        Vector((-hx, -hy, -hz)), Vector((hx, -hy, -hz)),
        Vector((hx, hy, -hz)), Vector((-hx, hy, -hz)),
        Vector((-hx, -hy, hz)), Vector((hx, -hy, hz)),
        Vector((hx, hy, hz)), Vector((-hx, hy, hz)),
    ]
    ca, sa = math.cos(rot_z), math.sin(rot_z)
    verts = []
    for lc in local_corners:
        rx = lc.x * ca - lc.y * sa
        ry = lc.x * sa + lc.y * ca
        verts.append(bm.verts.new(center + Vector((rx, ry, lc.z))))
    faces_idx = [
        (0, 3, 2, 1), (4, 5, 6, 7),
        (0, 1, 5, 4), (1, 2, 6, 5),
        (2, 3, 7, 6), (3, 0, 4, 7)
    ]
    for fi in faces_idx:
        f = bm.faces.new((verts[fi[0]], verts[fi[1]], verts[fi[2]], verts[fi[3]]))
        f.material_index = mat_idx

def build_excavated_roadworks_trench(col_rw, mats):
    pts = s1.SPLINES["cd_road"]
    tangents, normals = s2.compute_tangents_and_normals(pts)

    cut_indices = []
    for i in range(len(pts) - 1):
        pmid = 0.5 * (pts[i] + pts[i + 1])
        if math.hypot(pmid.x, pmid.y) < 32.0:
            cut_indices.append(i)

    i_start = min(cut_indices)
    i_end = max(cut_indices) + 1
    n_trench_verts = i_end - i_start + 1

    mesh = bpy.data.meshes.new("Roadworks_Dirt_Bypass_Trench_Mesh")
    bm = bmesh.new()

    max_drop = -0.58
    prev_row = None
    for k, idx in enumerate(range(i_start, i_end + 1)):
        p = pts[idx]
        n = normals[idx]
        u = k / float(max(1, n_trench_verts - 1))

        if u < 0.18:
            ramp_t = u / 0.18
            drop_z = 0.04 * (1.0 - ramp_t) + max_drop * ramp_t
            is_ramp = True
        elif u > 0.82:
            ramp_t = (1.0 - u) / 0.18
            drop_z = 0.04 * (1.0 - ramp_t) + max_drop * ramp_t
            is_ramp = True
        else:
            bump = 0.055 * math.sin(k * 1.7) + 0.035 * math.cos(k * 2.9)
            drop_z = max_drop + bump
            is_ramp = False

        rut_depth = -0.07 if not is_ramp else 0.0
        crown_h = 0.06 if not is_ramp else 0.0

        v_asph_top = bm.verts.new(p + Vector((0, 0, 0.08)))
        v_cut_bot = bm.verts.new(p - n * 0.18 + Vector((0, 0, drop_z)))
        v_rut1 = bm.verts.new(p - n * 1.45 + Vector((0, 0, drop_z + rut_depth)))
        v_crown = bm.verts.new(p - n * 2.55 + Vector((0, 0, drop_z + crown_h)))
        v_rut2 = bm.verts.new(p - n * 3.65 + Vector((0, 0, drop_z + rut_depth)))
        v_trench_out = bm.verts.new(p - n * 5.40 + Vector((0, 0, drop_z - 0.05)))
        v_bank_top = bm.verts.new(p - n * 6.90 + Vector((0, 0, 0.12)))

        cur_row = (v_asph_top, v_cut_bot, v_rut1, v_crown, v_rut2, v_trench_out, v_bank_top, is_ramp)

        if prev_row is not None:
            f_step = bm.faces.new((prev_row[0], cur_row[0], cur_row[1], prev_row[1])); f_step.material_index = 2
            f_in = bm.faces.new((prev_row[1], cur_row[1], cur_row[2], prev_row[2])); f_in.material_index = 3 if (is_ramp and (u < 0.07 or u > 0.93)) else 0; f_in.smooth = True
            f_r1 = bm.faces.new((prev_row[2], cur_row[2], cur_row[3], prev_row[3])); f_r1.material_index = 1; f_r1.smooth = True
            f_r2 = bm.faces.new((prev_row[3], cur_row[3], cur_row[4], prev_row[4])); f_r2.material_index = 1; f_r2.smooth = True
            f_out = bm.faces.new((prev_row[4], cur_row[4], cur_row[5], prev_row[5])); f_out.material_index = 0; f_out.smooth = True
            f_bank = bm.faces.new((prev_row[5], cur_row[5], cur_row[6], prev_row[6])); f_bank.material_index = 0; f_bank.smooth = True

        prev_row = cur_row

    bm.to_mesh(mesh)
    bm.free()

    trench_obj = bpy.data.objects.new("Roadworks_Dirt_Bypass_Trench", mesh)
    trench_obj.data.materials.append(mats["Mat_Dirt_Excavated"])
    trench_obj.data.materials.append(mats["Mat_Gravel_Trench"])
    trench_obj.data.materials.append(mats["Mat_Asphalt_Worn"])
    trench_obj.data.materials.append(mats["Mat_Asphalt_Patched"])
    col_rw.objects.link(trench_obj)

    return trench_obj

def build_excavator_and_trench_props(col_rw, mats):
    pts = s1.SPLINES["cd_road"]
    tangents, normals = s2.compute_tangents_and_normals(pts)
    best_idx = min(range(len(pts)), key=lambda i: math.hypot(pts[i].x, pts[i].y))

    p_center = pts[best_idx]
    t_vec = tangents[best_idx]
    n_vec = normals[best_idx]
    road_angle = math.atan2(t_vec.y, t_vec.x)

    exc_pos = p_center - n_vec * 4.8 + Vector((0, 0, -0.55))
    exc_rot = road_angle + 0.35

    mesh_exc = bpy.data.meshes.new("Roadworks_Excavator_Mesh")
    bm = bmesh.new()

    ca, sa = math.cos(exc_rot), math.sin(exc_rot)
    def local_to_world(lx, ly, lz):
        return exc_pos + Vector((lx * ca - ly * sa, lx * sa + ly * ca, lz))

    add_box_to_bmesh(bm, local_to_world(0.0, 1.15, 0.45), (4.2, 0.65, 0.85), exc_rot, mat_idx=1)
    add_box_to_bmesh(bm, local_to_world(0.0, -1.15, 0.45), (4.2, 0.65, 0.85), exc_rot, mat_idx=1)
    add_box_to_bmesh(bm, local_to_world(0.0, 0.0, 0.55), (2.6, 1.8, 0.45), exc_rot, mat_idx=1)

    turret_rot = exc_rot + 0.45
    ct, st = math.cos(turret_rot), math.sin(turret_rot)
    def turret_to_world(lx, ly, lz):
        return exc_pos + Vector((lx * ct - ly * st, lx * st + ly * ct, lz))

    add_box_to_bmesh(bm, turret_to_world(-0.3, 0.0, 1.55), (3.4, 2.5, 1.35), turret_rot, mat_idx=0)
    add_box_to_bmesh(bm, turret_to_world(-1.85, 0.0, 1.55), (0.65, 2.5, 1.45), turret_rot, mat_idx=1)
    add_box_to_bmesh(bm, turret_to_world(0.55, 0.72, 2.55), (1.65, 1.0, 1.45), turret_rot, mat_idx=1)
    add_box_to_bmesh(bm, turret_to_world(0.55, 0.72, 3.28), (1.72, 1.08, 0.14), turret_rot, mat_idx=0)
    add_box_to_bmesh(bm, turret_to_world(0.1, 0.72, 3.48), (0.28, 0.28, 0.32), turret_rot, mat_idx=2)

    add_box_to_bmesh(bm, turret_to_world(2.1, -0.15, 2.85), (3.4, 0.48, 0.62), turret_rot, mat_idx=0)
    add_box_to_bmesh(bm, turret_to_world(3.8, -0.15, 2.15), (2.4, 0.38, 0.48), turret_rot, mat_idx=0)
    add_box_to_bmesh(bm, turret_to_world(2.0, -0.15, 3.35), (2.2, 0.18, 0.18), turret_rot, mat_idx=1)
    add_box_to_bmesh(bm, turret_to_world(4.55, -0.15, 0.85), (1.15, 1.05, 0.95), turret_rot, mat_idx=1)

    bm.to_mesh(mesh_exc)
    bm.free()

    exc_obj = bpy.data.objects.new("Roadworks_Excavator", mesh_exc)
    exc_obj.data.materials.append(mats["Mat_Yellow_Machinery"])
    exc_obj.data.materials.append(mats["Mat_Metal_Dark"])
    exc_obj.data.materials.append(mats["Mat_Emissive_Amber"])
    col_rw.objects.link(exc_obj)

    mound_mesh = bpy.data.meshes.new("Roadworks_Dirt_Mounds_Mesh")
    bm_m = bmesh.new()
    mound_offsets = [
        (-8.0, -4.6, 2.6, 1.45),
        (-3.5, -5.2, 3.1, 1.75),
        (5.2, -4.8, 2.8, 1.60),
        (11.0, -4.5, 2.4, 1.30),
        (-13.5, -4.2, 2.2, 1.20),
        (16.0, -4.8, 2.1, 1.15),
    ]
    for along_s, lat_off, radius, height in mound_offsets:
        m_pos = p_center + t_vec * along_s + n_vec * lat_off + Vector((0, 0, -0.55))
        segs = 16
        ring1, ring2 = [], []
        top_v = bm_m.verts.new(m_pos + Vector((0, 0, height)))
        for s in range(segs):
            ang = (2.0 * math.pi * s) / float(segs)
            r_var = radius * (0.85 + 0.20 * math.sin(s * 2.3))
            v1 = bm_m.verts.new(m_pos + Vector((math.cos(ang) * r_var, math.sin(ang) * r_var, -0.1)))
            v2 = bm_m.verts.new(m_pos + Vector((math.cos(ang) * r_var * 0.55, math.sin(ang) * r_var * 0.55, height * 0.62)))
            ring1.append(v1)
            ring2.append(v2)
        for s in range(segs):
            nxt = (s + 1) % segs
            f1 = bm_m.faces.new((ring1[s], ring1[nxt], ring2[nxt], ring2[s])); f1.smooth = True
            f2 = bm_m.faces.new((ring2[s], ring2[nxt], top_v)); f2.smooth = True

    bm_m.to_mesh(mound_mesh)
    bm_m.free()
    mounds_obj = bpy.data.objects.new("Roadworks_Excavated_Dirt_Mounds", mound_mesh)
    mounds_obj.data.materials.append(mats["Mat_Dirt_Excavated"])
    col_rw.objects.link(mounds_obj)

    pipes_mesh = bpy.data.meshes.new("Roadworks_Drainage_Pipes_Mesh")
    bm_p = bmesh.new()
    for along_s in [-11.0, 1.5, 9.5]:
        p_pos = p_center + t_vec * along_s - n_vec * 5.8 + Vector((0, 0, -0.10))
        segs = 20
        r_pipe = 0.55
        half_len = 1.6
        r_front, r_back = [], []
        for s in range(segs):
            ang = (2.0 * math.pi * s) / float(segs)
            offset_vec = n_vec * (math.cos(ang) * r_pipe) + Vector((0, 0, math.sin(ang) * r_pipe))
            r_front.append(bm_p.verts.new(p_pos - t_vec * half_len + offset_vec))
            r_back.append(bm_p.verts.new(p_pos + t_vec * half_len + offset_vec))
        for s in range(segs):
            nxt = (s + 1) % segs
            f = bm_p.faces.new((r_front[s], r_front[nxt], r_back[nxt], r_back[s]))
            f.smooth = True
    bm_p.to_mesh(pipes_mesh)
    bm_p.free()
    pipes_obj = bpy.data.objects.new("Roadworks_Drainage_Pipes", pipes_mesh)
    pipes_obj.data.materials.append(mats["Mat_Concrete_Curb"])
    col_rw.objects.link(pipes_obj)

    return exc_obj, mounds_obj, pipes_obj

def build_roadworks_barriers_cones_and_temp_lights(col_rw, mats):
    pts = s1.SPLINES["cd_road"]
    tangents, normals = s2.compute_tangents_and_normals(pts)
    best_idx = min(range(len(pts)), key=lambda i: math.hypot(pts[i].x, pts[i].y))
    p_center = pts[best_idx]
    t_vec = tangents[best_idx]
    n_vec = normals[best_idx]
    road_angle = math.atan2(t_vec.y, t_vec.x)

    bar_mesh = bpy.data.meshes.new("Roadworks_Barriers_Mesh")
    bm_b = bmesh.new()
    for i, s_off in enumerate(range(-28, 30, 3)):
        lat = -0.15 if abs(s_off) > 12 else -3.85
        z_base = 0.05 if lat > -0.5 else -0.55
        b_pos = p_center + t_vec * float(s_off) + n_vec * lat + Vector((0, 0, z_base))
        add_box_to_bmesh(bm_b, b_pos + Vector((0, 0, 0.45)), (1.1, 0.35, 0.85), road_angle, mat_idx=0)
        add_box_to_bmesh(bm_b, b_pos + t_vec * 0.55 + Vector((0, 0, 0.45)), (1.1, 0.35, 0.85), road_angle, mat_idx=1)
        if i % 2 == 0:
            add_box_to_bmesh(bm_b, b_pos + Vector((0, 0, 0.98)), (0.22, 0.22, 0.24), road_angle, mat_idx=3)

    bm_b.to_mesh(bar_mesh)
    bm_b.free()
    bar_obj = bpy.data.objects.new("Roadworks_Barriers_And_Beacons", bar_mesh)
    bar_obj.data.materials.append(mats["Mat_Red_Sign"])
    bar_obj.data.materials.append(mats["Mat_White_Sign"])
    bar_obj.data.materials.append(mats["Mat_Metal_Dark"])
    bar_obj.data.materials.append(mats["Mat_Emissive_Amber"])
    col_rw.objects.link(bar_obj)

    cone_mesh = bpy.data.meshes.new("Roadworks_Traffic_Cones_Mesh")
    bm_c = bmesh.new()
    for s_off in range(-36, 38, 2):
        if s_off < -26:
            lat = -4.5 + (s_off + 36) * 0.42
            z_b = 0.04
        elif s_off > 26:
            lat = -0.3 - (s_off - 26) * 0.42
            z_b = 0.04
        else:
            lat = 0.15
            z_b = 0.05
        c_pos = p_center + t_vec * float(s_off) + n_vec * lat + Vector((0, 0, z_b))
        add_box_to_bmesh(bm_c, c_pos + Vector((0, 0, 0.04)), (0.42, 0.42, 0.08), road_angle, mat_idx=0)
        add_box_to_bmesh(bm_c, c_pos + Vector((0, 0, 0.28)), (0.26, 0.26, 0.42), road_angle, mat_idx=0)
        add_box_to_bmesh(bm_c, c_pos + Vector((0, 0, 0.52)), (0.18, 0.18, 0.18), road_angle, mat_idx=1)
        add_box_to_bmesh(bm_c, c_pos + Vector((0, 0, 0.68)), (0.12, 0.12, 0.16), road_angle, mat_idx=0)

    bm_c.to_mesh(cone_mesh)
    bm_c.free()
    cone_obj = bpy.data.objects.new("Roadworks_Traffic_Cones", cone_mesh)
    cone_obj.data.materials.append(mats["Mat_Orange_Cone"])
    cone_obj.data.materials.append(mats["Mat_White_Sign"])
    col_rw.objects.link(cone_obj)

    for idx_tl, (s_off, lat_off) in enumerate([(-34.0, -5.6), (34.0, 5.6)], start=1):
        tl_pos = p_center + t_vec * s_off + n_vec * lat_off + Vector((0, 0, 0.04))
        tl_mesh = bpy.data.meshes.new(f"TrafficLight_Temp_Roadworks_{idx_tl}_Mesh")
        bm_tl = bmesh.new()
        add_box_to_bmesh(bm_tl, tl_pos + Vector((0, 0, 0.45)), (1.35, 0.95, 0.75), road_angle, mat_idx=0)
        add_box_to_bmesh(bm_tl, tl_pos + Vector((0, 0, 0.18)), (0.45, 1.15, 0.36), road_angle, mat_idx=1)
        add_box_to_bmesh(bm_tl, tl_pos + Vector((0, 0, 1.95)), (0.14, 0.14, 2.40), road_angle, mat_idx=1)
        add_box_to_bmesh(bm_tl, tl_pos + Vector((0, 0, 3.25)), (0.38, 0.48, 1.15), road_angle, mat_idx=1)
        add_box_to_bmesh(bm_tl, tl_pos + Vector((0, 0, 3.60)), (0.44, 0.26, 0.26), road_angle, mat_idx=2)
        add_box_to_bmesh(bm_tl, tl_pos + Vector((0, 0, 3.25)), (0.44, 0.26, 0.26), road_angle, mat_idx=3)
        add_box_to_bmesh(bm_tl, tl_pos + Vector((0, 0, 2.90)), (0.44, 0.26, 0.26), road_angle, mat_idx=4)

        bm_tl.to_mesh(tl_mesh)
        bm_tl.free()
        tl_obj = bpy.data.objects.new(f"TrafficLight_Temp_Roadworks_{idx_tl}", tl_mesh)
        tl_obj.data.materials.append(mats["Mat_Yellow_Machinery"])
        tl_obj.data.materials.append(mats["Mat_Metal_Dark"])
        tl_obj.data.materials.append(mats["Mat_Emissive_Red"])
        tl_obj.data.materials.append(mats["Mat_Emissive_Amber"])
        tl_obj.data.materials.append(mats["Mat_Emissive_Green"])
        col_rw.objects.link(tl_obj)

def build_speed_bumps_and_damaged_asphalt(col_rw, mats):
    pts = s1.SPLINES["cd_road"]
    tangents, normals = s2.compute_tangents_and_normals(pts)
    n_pts = len(pts)

    kasis_fractions = [0.06, 0.15, 0.34, 0.41, 0.56, 0.72, 0.88, 0.95]
    kasis_objs = []

    for idx_k, frac in enumerate(kasis_fractions, start=1):
        pt_idx = max(1, min(n_pts - 2, int(frac * n_pts)))
        p = pts[pt_idx]
        t_vec = tangents[pt_idx]
        n_vec = normals[pt_idx]
        ang = math.atan2(t_vec.y, t_vec.x)

        k_mesh = bpy.data.meshes.new(f"SpeedBump_Kasis_{idx_k:02d}_Mesh")
        bm_k = bmesh.new()

        n_stripes = 10
        total_w = 9.2
        stripe_w = total_w / float(n_stripes)
        bump_len = 0.85
        bump_height = 0.13

        for s in range(n_stripes):
            lat0 = -total_w * 0.5 + s * stripe_w
            lat1 = lat0 + stripe_w * 0.96
            lat_mid = 0.5 * (lat0 + lat1)
            seg_center = p + n_vec * lat_mid + Vector((0, 0, 0.04 + bump_height * 0.5))
            mat_i = 0 if (s % 2 == 0) else 1
            add_box_to_bmesh(bm_k, seg_center, (bump_len, stripe_w * 0.94, bump_height), ang, mat_idx=mat_i)

        bm_k.to_mesh(k_mesh)
        bm_k.free()
        k_obj = bpy.data.objects.new(f"SpeedBump_Kasis_{idx_k:02d}", k_mesh)
        k_obj.data.materials.append(mats["Mat_Road_Line_Yellow"])
        k_obj.data.materials.append(mats["Mat_Asphalt_Patched"])
        col_rw.objects.link(k_obj)
        kasis_objs.append(k_obj)

    patch_fractions = [0.10, 0.14, 0.36, 0.43, 0.62, 0.76, 0.90, 0.93]
    patch_mesh = bpy.data.meshes.new("Damaged_Asphalt_Patches_And_Potholes_Mesh")
    bm_pa = bmesh.new()

    for idx_p, frac in enumerate(patch_fractions, start=1):
        pt_idx = max(2, min(n_pts - 3, int(frac * n_pts)))
        p = pts[pt_idx]
        t_vec = tangents[pt_idx]
        n_vec = normals[pt_idx]
        ang = math.atan2(t_vec.y, t_vec.x)

        add_box_to_bmesh(bm_pa, p + n_vec * 1.8 + Vector((0, 0, 0.065)), (4.8, 2.2, 0.03), ang + 0.08, mat_idx=0)
        add_box_to_bmesh(bm_pa, p - n_vec * 1.5 + t_vec * 2.5 + Vector((0, 0, 0.062)), (3.6, 1.9, 0.03), ang - 0.06, mat_idx=1)
        add_box_to_bmesh(bm_pa, p - n_vec * 2.1 - t_vec * 1.4 + Vector((0, 0, 0.07)), (1.3, 1.1, 0.035), ang, mat_idx=1)
        add_box_to_bmesh(bm_pa, p - n_vec * 2.1 - t_vec * 1.4 + Vector((0, 0, 0.08)), (0.75, 0.65, 0.04), ang, mat_idx=2)

    bm_pa.to_mesh(patch_mesh)
    bm_pa.free()
    patch_obj = bpy.data.objects.new("Damaged_Asphalt_Patches_And_Potholes", patch_mesh)
    patch_obj.data.materials.append(mats["Mat_Asphalt_Patched"])
    patch_obj.data.materials.append(mats["Mat_Asphalt_Worn"])
    patch_obj.data.materials.append(mats["Mat_Dirt_Excavated"])
    col_rw.objects.link(patch_obj)

    return kasis_objs, patch_obj

def run_stage3():
    col_rw = bpy.data.collections["03_Excavated_Roadworks_And_Bumps"]
    clear_collection_objects(col_rw)
    mats = s1.build_material_library()

    build_excavated_roadworks_trench(col_rw, mats)
    build_excavator_and_trench_props(col_rw, mats)
    build_roadworks_barriers_cones_and_temp_lights(col_rw, mats)
    build_speed_bumps_and_damaged_asphalt(col_rw, mats)

    print(f"[STAGE 3 v2 COMPLETE] Created {len(col_rw.objects)} roadworks & speed bump objects in 03_Excavated_Roadworks_And_Bumps.")

if __name__ == "__main__":
    run_stage3()
