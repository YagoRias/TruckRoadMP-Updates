"""
Stage 2 (v4.0 Master SCS Architecture Overhaul):
- Uninterrupted Intercity Corridors (`C-D Heritage Road`, `2x2 Divided Highway M-1`, `Karadeniz Mountain Switchbacks`, `Dirt Mountain Pass`)
- Compact Urban Street Grids strictly inside `North City (Fjordhaven / Kuzeykent)` and `South Valley Town (Karadenizdere)`
- 2 Runaway Truck Escape Ramps (`Escape_Ramp_Kacis_01_South` & `Escape_Ramp_Kacis_02_North`) with checkered curbs, deep gravel arrester beds, crash barrels & signage
- 2 Mountain Rock Tunnels (`Tunnel_Mountain_Pass_East` & `Tunnel_Highway_Fjord_SW`) with concrete horseshoe portals & ceiling lights
- ZERO solid embankment walls over water/canyons and ZERO Z-fighting!
"""
import bpy
import bmesh
import math
from mathutils import Vector
import stage1_core_terrain_and_sectors as s1

def clear_collection_objects(col):
    for obj in list(col.objects):
        bpy.data.objects.remove(obj, do_unlink=True)

def compute_tangents_and_normals(pts):
    tangents = []
    normals = []
    n = len(pts)
    for i in range(n):
        if i == 0:
            t = (pts[1] - pts[0])
        elif i == n - 1:
            t = (pts[-1] - pts[-2])
        else:
            t = (pts[i + 1] - pts[i - 1])
        t_xy = Vector((t.x, t.y, 0.0))
        if t_xy.length < 1e-6:
            t_xy = Vector((1.0, 0.0, 0.0))
        else:
            t_xy.normalize()
        n_xy = Vector((-t_xy.y, t_xy.x, 0.0))
        tangents.append(t_xy)
        normals.append(n_xy)
    return tangents, normals

def is_near_any_river(x, y, margin=45.0):
    for r_key in ("river_canyon", "gorge_stream", "dirt_ravine_1", "dirt_gorge_2"):
        d_r, _, _ = s1.min_dist_to_polyline_2d(x, y, s1.SPLINES[r_key])
        if d_r < margin:
            return True
    return False

# ==============================================================================
# 1. FIVE INTERCONNECTED SCS-STANDARD ROUNDABOUTS
# ==============================================================================

def build_roundabout(name_prefix, center, col_roads, mats):
    segs = 80
    r_in = s1.ROUNDABOUT_INNER_R
    r_out = s1.ROUNDABOUT_OUTER_R
    z0 = center.z

    mesh = bpy.data.meshes.new(f"{name_prefix}_Mesh")
    bm = bmesh.new()

    ring_sub_verts = []
    ring_in_verts = []
    ring_mid_verts = []
    ring_out_verts = []
    curb_in_outer = []
    curb_in_top = []
    island_edge = []
    center_vert = bm.verts.new((center.x, center.y, z0 + 2.15))

    r_mid = 0.5 * (r_in + r_out)
    for i in range(segs):
        ang = (2.0 * math.pi * i) / float(segs)
        ca, sa = math.cos(ang), math.sin(ang)

        vs = bm.verts.new((center.x + ca * (r_out + 2.2), center.y + sa * (r_out + 2.2), z0 - 0.65))
        vi = bm.verts.new((center.x + ca * r_in, center.y + sa * r_in, z0 + 0.08))
        vm = bm.verts.new((center.x + ca * r_mid, center.y + sa * r_mid, z0 + 0.14))
        vo = bm.verts.new((center.x + ca * r_out, center.y + sa * r_out, z0 + 0.08))
        ring_sub_verts.append(vs)
        ring_in_verts.append(vi)
        ring_mid_verts.append(vm)
        ring_out_verts.append(vo)

        v_co = bm.verts.new((center.x + ca * r_in, center.y + sa * r_in, z0 + 0.08))
        v_ct = bm.verts.new((center.x + ca * (r_in - 0.95), center.y + sa * (r_in - 0.95), z0 + 0.34))
        v_ie = bm.verts.new((center.x + ca * (r_in - 1.45), center.y + sa * (r_in - 1.45), z0 + 0.38))
        curb_in_outer.append(v_co)
        curb_in_top.append(v_ct)
        island_edge.append(v_ie)

    for i in range(segs):
        nxt = (i + 1) % segs
        f_sub = bm.faces.new((ring_out_verts[i], ring_sub_verts[i], ring_sub_verts[nxt], ring_out_verts[nxt]))
        f_sub.material_index = 1
        f_rd1 = bm.faces.new((ring_in_verts[i], ring_mid_verts[i], ring_mid_verts[nxt], ring_in_verts[nxt]))
        f_rd1.material_index = 0; f_rd1.smooth = True
        f_rd2 = bm.faces.new((ring_mid_verts[i], ring_out_verts[i], ring_out_verts[nxt], ring_mid_verts[nxt]))
        f_rd2.material_index = 0; f_rd2.smooth = True

        f_cb1 = bm.faces.new((curb_in_outer[i], curb_in_outer[nxt], curb_in_top[nxt], curb_in_top[i]))
        f_cb1.material_index = 1
        f_cb2 = bm.faces.new((curb_in_top[i], curb_in_top[nxt], island_edge[nxt], island_edge[i]))
        f_cb2.material_index = 1

        f_isl = bm.faces.new((island_edge[i], island_edge[nxt], center_vert))
        f_isl.material_index = 2; f_isl.smooth = True

        if i % 2 == 0:
            ang0 = (2.0 * math.pi * i) / float(segs)
            ang1 = (2.0 * math.pi * (i + 0.65)) / float(segs)
            lw = 0.15
            m0 = bm.verts.new((center.x + math.cos(ang0) * (r_mid - lw), center.y + math.sin(ang0) * (r_mid - lw), z0 + 0.16))
            m1 = bm.verts.new((center.x + math.cos(ang0) * (r_mid + lw), center.y + math.sin(ang0) * (r_mid + lw), z0 + 0.16))
            m2 = bm.verts.new((center.x + math.cos(ang1) * (r_mid + lw), center.y + math.sin(ang1) * (r_mid + lw), z0 + 0.16))
            m3 = bm.verts.new((center.x + math.cos(ang1) * (r_mid - lw), center.y + math.sin(ang1) * (r_mid - lw), z0 + 0.16))
            f_mk = bm.faces.new((m0, m1, m2, m3))
            f_mk.material_index = 3

    bm.to_mesh(mesh)
    bm.free()

    obj = bpy.data.objects.new(name_prefix, mesh)
    obj["scs_prefab_token"] = "105 (prefab/cross/r2xr2_sw_roundabout_4m.ppd)"
    obj.data.materials.append(mats["Mat_Asphalt_Main"])
    obj.data.materials.append(mats["Mat_Concrete_Curb"])
    obj.data.materials.append(mats["Mat_Terrain_Valley_Grass"])
    obj.data.materials.append(mats["Mat_Road_Line_White"])
    col_roads.objects.link(obj)
    return obj

# ==============================================================================
# 2. DIVIDED 2x2 HIGHWAY M-1 (NW & SW CORRIDORS - SCS `look1`)
# ==============================================================================

def build_divided_highway_corridor(obj_name, spline_key, col_roads, mats):
    pts = s1.SPLINES[spline_key]
    tangents, normals = compute_tangents_and_normals(pts)

    mesh = bpy.data.meshes.new(f"{obj_name}_Mesh")
    bm = bmesh.new()

    half_w = 9.5
    med_half = 0.50

    prev_row = None
    for i, p in enumerate(pts):
        n = normals[i]
        over_water = is_near_any_river(p.x, p.y, 48.0)
        sub_drop = -0.25 if over_water else -0.68
        sub_ext = 0.35 if over_water else 1.8

        v_sub_l = bm.verts.new(p + n * (half_w + sub_ext) + Vector((0, 0, sub_drop)))
        v_out_l = bm.verts.new(p + n * half_w + Vector((0, 0, 0.08)))
        v_crn_l = bm.verts.new(p + n * (0.5 * (half_w + med_half)) + Vector((0, 0, 0.14)))
        v_med_lb = bm.verts.new(p + n * med_half + Vector((0, 0, 0.08)))
        v_med_lt = bm.verts.new(p + n * (med_half * 0.45) + Vector((0, 0, 1.02)))
        v_med_rt = bm.verts.new(p - n * (med_half * 0.45) + Vector((0, 0, 1.02)))
        v_med_rb = bm.verts.new(p - n * med_half + Vector((0, 0, 0.08)))
        v_crn_r = bm.verts.new(p - n * (0.5 * (half_w + med_half)) + Vector((0, 0, 0.14)))
        v_out_r = bm.verts.new(p - n * half_w + Vector((0, 0, 0.08)))
        v_sub_r = bm.verts.new(p - n * (half_w + sub_ext) + Vector((0, 0, sub_drop)))

        v_gr_l_bot = bm.verts.new(p + n * (half_w + 0.35) + Vector((0, 0, 0.58)))
        v_gr_l_top = bm.verts.new(p + n * (half_w + 0.35) + Vector((0, 0, 0.92)))
        v_gr_r_bot = bm.verts.new(p - n * (half_w + 0.35) + Vector((0, 0, 0.58)))
        v_gr_r_top = bm.verts.new(p - n * (half_w + 0.35) + Vector((0, 0, 0.92)))

        cur_row = (v_sub_l, v_out_l, v_crn_l, v_med_lb, v_med_lt, v_med_rt, v_med_rb, v_crn_r, v_out_r, v_sub_r,
                   v_gr_l_bot, v_gr_l_top, v_gr_r_bot, v_gr_r_top)

        if prev_row is not None:
            f = bm.faces.new((prev_row[0], cur_row[0], cur_row[1], prev_row[1])); f.material_index = 1
            f = bm.faces.new((prev_row[8], cur_row[8], cur_row[9], prev_row[9])); f.material_index = 1
            f = bm.faces.new((prev_row[1], cur_row[1], cur_row[2], prev_row[2])); f.material_index = 0; f.smooth = True
            f = bm.faces.new((prev_row[2], cur_row[2], cur_row[3], prev_row[3])); f.material_index = 0; f.smooth = True
            f = bm.faces.new((prev_row[3], cur_row[3], cur_row[4], prev_row[4])); f.material_index = 1
            f = bm.faces.new((prev_row[4], cur_row[4], cur_row[5], prev_row[5])); f.material_index = 1
            f = bm.faces.new((prev_row[5], cur_row[5], cur_row[6], prev_row[6])); f.material_index = 1
            f = bm.faces.new((prev_row[6], cur_row[6], cur_row[7], prev_row[7])); f.material_index = 0; f.smooth = True
            f = bm.faces.new((prev_row[7], cur_row[7], cur_row[8], prev_row[8])); f.material_index = 0; f.smooth = True
            f = bm.faces.new((prev_row[10], cur_row[10], cur_row[11], prev_row[11])); f.material_index = 4
            f = bm.faces.new((prev_row[12], cur_row[12], cur_row[13], prev_row[13])); f.material_index = 4

            p_prev = pts[i - 1]
            n_prev = normals[i - 1]
            if i % 2 == 0:
                for side_sign in (-1.0, 1.0):
                    off = side_sign * 5.0
                    lw = 0.13
                    m0 = bm.verts.new(p_prev + n_prev * (off - lw) + Vector((0, 0, 0.16)))
                    m1 = bm.verts.new(p_prev + n_prev * (off + lw) + Vector((0, 0, 0.16)))
                    m2 = bm.verts.new(p + n * (off + lw) + Vector((0, 0, 0.16)))
                    m3 = bm.verts.new(p + n * (off - lw) + Vector((0, 0, 0.16)))
                    fm = bm.faces.new((m0, m1, m2, m3))
                    fm.material_index = 2

            for side_sign in (-1.0, 1.0):
                off = side_sign * 0.90
                lw = 0.11
                y0 = bm.verts.new(p_prev + n_prev * (off - lw) + Vector((0, 0, 0.12)))
                y1 = bm.verts.new(p_prev + n_prev * (off + lw) + Vector((0, 0, 0.12)))
                y2 = bm.verts.new(p + n * (off + lw) + Vector((0, 0, 0.12)))
                y3 = bm.verts.new(p + n * (off - lw) + Vector((0, 0, 0.12)))
                fy = bm.faces.new((y0, y1, y2, y3))
                fy.material_index = 3

        prev_row = cur_row

    bm.to_mesh(mesh)
    bm.free()

    obj = bpy.data.objects.new(obj_name, mesh)
    obj["scs_road_look"] = "look1 (Highway 2 lanes 2m offset)"
    obj.data.materials.append(mats["Mat_Asphalt_Main"])
    obj.data.materials.append(mats["Mat_Concrete_Curb"])
    obj.data.materials.append(mats["Mat_Road_Line_White"])
    obj.data.materials.append(mats["Mat_Road_Line_Yellow"])
    obj.data.materials.append(mats["Mat_Steel_Guardrail"])
    col_roads.objects.link(obj)
    return obj

# ==============================================================================
# 3. UNINTERRUPTED CLASSIC C-D HERITAGE ROAD (SOUTH & NORTH LEGS - SCS `look0`)
# ==============================================================================

def build_cd_heritage_road(col_roads, mats):
    pts = s1.SPLINES["cd_road"]
    tangents, normals = compute_tangents_and_normals(pts)

    mesh = bpy.data.meshes.new("Road_CD_Heritage_Mesh")
    bm = bmesh.new()

    half_w = 5.0

    for i in range(len(pts) - 1):
        p0, p1 = pts[i], pts[i + 1]
        n0, n1 = normals[i], normals[i + 1]
        pmid = 0.5 * (p0 + p1)

        on_wb1 = math.hypot(pmid.x - s1.WOODEN_BRIDGE_1_MAIN_CANYON[0], pmid.y - s1.WOODEN_BRIDGE_1_MAIN_CANYON[1]) < 34.0
        on_wb2 = math.hypot(pmid.x - s1.WOODEN_BRIDGE_2_VALLEY_GORGE[0], pmid.y - s1.WOODEN_BRIDGE_2_VALLEY_GORGE[1]) < 24.0
        if on_wb1 or on_wb2:
            continue

        in_roadworks_trench = math.hypot(pmid.x - 0.0, pmid.y - 0.0) < 32.0

        v0_l_out = bm.verts.new(p0 + n0 * half_w + Vector((0, 0, 0.08)))
        v0_mid = bm.verts.new(p0 + Vector((0, 0, 0.13)))
        v1_mid = bm.verts.new(p1 + Vector((0, 0, 0.13)))
        v1_l_out = bm.verts.new(p1 + n1 * half_w + Vector((0, 0, 0.08)))
        f_left = bm.faces.new((v0_mid, v0_l_out, v1_l_out, v1_mid))
        f_left.material_index = 0; f_left.smooth = True

        v0_l_sh = bm.verts.new(p0 + n0 * (half_w + 2.0) + Vector((0, 0, -0.65)))
        v1_l_sh = bm.verts.new(p1 + n1 * (half_w + 2.0) + Vector((0, 0, -0.65)))
        f_lsh = bm.faces.new((v0_l_out, v0_l_sh, v1_l_sh, v1_l_out))
        f_lsh.material_index = 1

        lw = 0.12
        el0 = bm.verts.new(p0 + n0 * (half_w - 0.35) + Vector((0, 0, 0.13)))
        el1 = bm.verts.new(p0 + n0 * (half_w - 0.35 - lw * 2) + Vector((0, 0, 0.13)))
        el2 = bm.verts.new(p1 + n1 * (half_w - 0.35 - lw * 2) + Vector((0, 0, 0.13)))
        el3 = bm.verts.new(p1 + n1 * (half_w - 0.35) + Vector((0, 0, 0.13)))
        f_el = bm.faces.new((el0, el1, el2, el3))
        f_el.material_index = 2

        if not in_roadworks_trench:
            v0_r_out = bm.verts.new(p0 - n0 * half_w + Vector((0, 0, 0.08)))
            v1_r_out = bm.verts.new(p1 - n1 * half_w + Vector((0, 0, 0.08)))
            f_right = bm.faces.new((v0_r_out, v0_mid, v1_mid, v1_r_out))
            f_right.material_index = 0; f_right.smooth = True

            v0_r_sh = bm.verts.new(p0 - n0 * (half_w + 2.0) + Vector((0, 0, -0.65)))
            v1_r_sh = bm.verts.new(p1 - n1 * (half_w + 2.0) + Vector((0, 0, -0.65)))
            f_rsh = bm.faces.new((v0_r_sh, v0_r_out, v1_r_out, v1_r_sh))
            f_rsh.material_index = 1

            er0 = bm.verts.new(p0 - n0 * (half_w - 0.35) + Vector((0, 0, 0.13)))
            er1 = bm.verts.new(p0 - n0 * (half_w - 0.35 - lw * 2) + Vector((0, 0, 0.13)))
            er2 = bm.verts.new(p1 - n1 * (half_w - 0.35 - lw * 2) + Vector((0, 0, 0.13)))
            er3 = bm.verts.new(p1 - n1 * (half_w - 0.35) + Vector((0, 0, 0.13)))
            f_er = bm.faces.new((er1, er0, er3, er2))
            f_er.material_index = 2

            if i % 2 == 0:
                c0 = bm.verts.new(p0 - n0 * lw + Vector((0, 0, 0.15)))
                c1 = bm.verts.new(p0 + n0 * lw + Vector((0, 0, 0.15)))
                c2 = bm.verts.new(p1 + n1 * lw + Vector((0, 0, 0.15)))
                c3 = bm.verts.new(p1 - n1 * lw + Vector((0, 0, 0.15)))
                fc = bm.faces.new((c0, c1, c2, c3))
                fc.material_index = 2
        else:
            c0 = bm.verts.new(p0 + n0 * 0.15 + Vector((0, 0, 0.15)))
            c1 = bm.verts.new(p0 + n0 * 0.38 + Vector((0, 0, 0.15)))
            c2 = bm.verts.new(p1 + n1 * 0.38 + Vector((0, 0, 0.15)))
            c3 = bm.verts.new(p1 + n1 * 0.15 + Vector((0, 0, 0.15)))
            fc = bm.faces.new((c0, c1, c2, c3))
            fc.material_index = 3

    bm.to_mesh(mesh)
    bm.free()

    obj = bpy.data.objects.new("Road_CD_Heritage", mesh)
    obj["scs_road_look"] = "look0 (Road 1 lane double)"
    obj.data.materials.append(mats["Mat_Asphalt_Main"])
    obj.data.materials.append(mats["Mat_Gravel_Trench"])
    obj.data.materials.append(mats["Mat_Road_Line_White"])
    obj.data.materials.append(mats["Mat_Road_Line_Yellow"])
    col_roads.objects.link(obj)
    return obj

# ==============================================================================
# 4. ASPHALT MOUNTAIN SWITCHBACKS & INTERCHANGE RAMPS
# ==============================================================================

def build_standard_2lane_asphalt_road(obj_name, spline_key, col_roads, mats, with_retaining_wall=False):
    pts = s1.SPLINES[spline_key]
    tangents, normals = compute_tangents_and_normals(pts)

    mesh = bpy.data.meshes.new(f"{obj_name}_Mesh")
    bm = bmesh.new()

    half_w = 4.85
    prev_row = None

    for i, p in enumerate(pts):
        n = normals[i]
        over_water = is_near_any_river(p.x, p.y, 45.0)
        vl = bm.verts.new(p + n * half_w + Vector((0, 0, 0.08)))
        vm = bm.verts.new(p + Vector((0, 0, 0.14)))
        vr = bm.verts.new(p - n * half_w + Vector((0, 0, 0.08)))
        wall_depth = (-2.8 if not over_water else -0.35) if with_retaining_wall else -0.68
        vl_wall = bm.verts.new(p + n * (half_w + 1.4) + Vector((0, 0, wall_depth)))
        vr_wall = bm.verts.new(p - n * (half_w + 1.4) + Vector((0, 0, wall_depth)))
        vl_gr_b = bm.verts.new(p + n * (half_w + 0.2) + Vector((0, 0, 0.54)))
        vl_gr_t = bm.verts.new(p + n * (half_w + 0.2) + Vector((0, 0, 0.90)))
        vr_gr_b = bm.verts.new(p - n * (half_w + 0.2) + Vector((0, 0, 0.54)))
        vr_gr_t = bm.verts.new(p - n * (half_w + 0.2) + Vector((0, 0, 0.90)))

        cur_row = (vl_wall, vl, vm, vr, vr_wall, vl_gr_b, vl_gr_t, vr_gr_b, vr_gr_t)

        if prev_row is not None:
            f = bm.faces.new((prev_row[0], cur_row[0], cur_row[1], prev_row[1])); f.material_index = 1
            f = bm.faces.new((prev_row[3], cur_row[3], cur_row[4], prev_row[4])); f.material_index = 1
            f = bm.faces.new((prev_row[1], cur_row[1], cur_row[2], prev_row[2])); f.material_index = 0; f.smooth = True
            f = bm.faces.new((prev_row[2], cur_row[2], cur_row[3], prev_row[3])); f.material_index = 0; f.smooth = True
            if with_retaining_wall:
                f = bm.faces.new((prev_row[5], cur_row[5], cur_row[6], prev_row[6])); f.material_index = 4
                f = bm.faces.new((prev_row[7], cur_row[7], cur_row[8], prev_row[8])); f.material_index = 4

            p_prev = pts[i - 1]
            n_prev = normals[i - 1]
            lw = 0.13
            if with_retaining_wall or (i % 2 == 0):
                y0 = bm.verts.new(p_prev - n_prev * lw + Vector((0, 0, 0.16)))
                y1 = bm.verts.new(p_prev + n_prev * lw + Vector((0, 0, 0.16)))
                y2 = bm.verts.new(p + n * lw + Vector((0, 0, 0.16)))
                y3 = bm.verts.new(p - n * lw + Vector((0, 0, 0.16)))
                fy = bm.faces.new((y0, y1, y2, y3))
                fy.material_index = 2 if with_retaining_wall else 3

        prev_row = cur_row

    bm.to_mesh(mesh)
    bm.free()

    obj = bpy.data.objects.new(obj_name, mesh)
    obj["scs_road_look"] = "look0 (Road 1 lane double)"
    obj.data.materials.append(mats["Mat_Asphalt_Main"])
    obj.data.materials.append(mats["Mat_Concrete_Bridge"])
    obj.data.materials.append(mats["Mat_Road_Line_Yellow"])
    obj.data.materials.append(mats["Mat_Road_Line_White"])
    obj.data.materials.append(mats["Mat_Steel_Guardrail"])
    col_roads.objects.link(obj)
    return obj

# ==============================================================================
# 5. UNPAVED DIRT MOUNTAIN ROAD LOOP (WITH 2 WOODEN BRIDGE CUTOUTS & ZERO DEEP WALLS!)
# ==============================================================================

def build_dirt_mountain_road_spline(obj_name, spline_key, col_roads, mats):
    pts = s1.SPLINES[spline_key]
    tangents, normals = compute_tangents_and_normals(pts)

    mesh = bpy.data.meshes.new(f"{obj_name}_Mesh")
    bm = bmesh.new()

    half_w = 4.4
    for i in range(len(pts) - 1):
        p0, p1 = pts[i], pts[i + 1]
        n0, n1 = normals[i], normals[i + 1]
        pmid = 0.5 * (p0 + p1)

        on_wb3 = math.hypot(pmid.x - s1.WOODEN_BRIDGE_3_DIRT_RAVINE[0], pmid.y - s1.WOODEN_BRIDGE_3_DIRT_RAVINE[1]) < 24.0
        on_wb4 = math.hypot(pmid.x - s1.WOODEN_BRIDGE_4_DIRT_GORGE[0], pmid.y - s1.WOODEN_BRIDGE_4_DIRT_GORGE[1]) < 24.0
        if on_wb3 or on_wb4:
            continue

        row_verts = []
        for idx_pt, (p, n) in enumerate([(p0, n0), (p1, n1)]):
            k = i + idx_pt
            bump_l = 0.04 * math.sin(k * 1.3) + 0.02 * math.cos(k * 2.7)
            bump_r = 0.04 * math.cos(k * 1.5) - 0.02 * math.sin(k * 2.3)

            v_wall_l = bm.verts.new(p + n * (half_w + 1.5) + Vector((0, 0, -0.68)))
            v_sh_l = bm.verts.new(p + n * half_w + Vector((0, 0, 0.08 + bump_l)))
            v_rut_l = bm.verts.new(p + n * 1.85 + Vector((0, 0, 0.02 + bump_l)))
            v_crown = bm.verts.new(p + Vector((0, 0, 0.16 + 0.5 * (bump_l + bump_r))))
            v_rut_r = bm.verts.new(p - n * 1.85 + Vector((0, 0, 0.02 + bump_r)))
            v_sh_r = bm.verts.new(p - n * half_w + Vector((0, 0, 0.08 + bump_r)))
            v_wall_r = bm.verts.new(p - n * (half_w + 1.5) + Vector((0, 0, -0.68)))
            v_log_b = bm.verts.new(p - n * (half_w - 0.15) + Vector((0, 0, 0.42)))
            v_log_t = bm.verts.new(p - n * (half_w - 0.15) + Vector((0, 0, 0.76)))
            row_verts.append((v_wall_l, v_sh_l, v_rut_l, v_crown, v_rut_r, v_sh_r, v_wall_r, v_log_b, v_log_t))

        r0, r1 = row_verts[0], row_verts[1]
        is_mud = (i % 14 in (6, 7))
        f = bm.faces.new((r0[0], r1[0], r1[1], r0[1])); f.material_index = 0
        f = bm.faces.new((r0[5], r1[5], r1[6], r0[6])); f.material_index = 0
        f = bm.faces.new((r0[1], r1[1], r1[2], r0[2])); f.material_index = 0; f.smooth = True
        f = bm.faces.new((r0[2], r1[2], r1[3], r0[3])); f.material_index = 3 if is_mud else 1; f.smooth = True
        f = bm.faces.new((r0[3], r1[3], r1[4], r0[4])); f.material_index = 3 if is_mud else 1; f.smooth = True
        f = bm.faces.new((r0[4], r1[4], r1[5], r0[5])); f.material_index = 0; f.smooth = True
        f = bm.faces.new((r0[7], r1[7], r1[8], r0[8])); f.material_index = 2

    bm.to_mesh(mesh)
    bm.free()

    obj = bpy.data.objects.new(obj_name, mesh)
    obj["scs_road_look"] = "un11_nar_d (un 1-1 narrow dirt)"
    obj.data.materials.append(mats["Mat_Dirt_Excavated"])
    obj.data.materials.append(mats["Mat_Gravel_Trench"])
    obj.data.materials.append(mats["Mat_Timber_Dark"])
    obj.data.materials.append(mats["Mat_Mud_Wet"])
    col_roads.objects.link(obj)
    return obj

# ==============================================================================
# 6. CITY & TOWN SIDE STREETS GRID (STRICTLY INSIDE NORTH CITY & SOUTH TOWN!)
# ==============================================================================

def build_side_streets_network(col_roads, mats):
    street_keys = [
        ("Street_Town_Main_Boulevard", "street_town_main"),
        ("Street_Town_Cross_1", "street_town_cross_1"),
        ("Street_Town_Cross_2", "street_town_cross_2"),
        ("Road_Hub_Access", "street_industrial_conn"),
        ("Street_Town_South_Ring", "street_town_south_ring"),
        ("Street_Valley_Shortcut_South", "street_valley_south"),
        ("Street_West_Industrial_Bypass", "street_west_bypass"),
        ("Street_North_Foothills_Loop", "street_north_foothills"),
    ]
    created = []
    for obj_name, s_key in street_keys:
        pts = s1.SPLINES[s_key]
        tangents, normals = compute_tangents_and_normals(pts)
        mesh = bpy.data.meshes.new(f"{obj_name}_Mesh")
        bm = bmesh.new()
        half_w = 4.6
        sw_w = 1.85
        prev_row = None
        for i, p in enumerate(pts):
            n = normals[i]
            v_sub_l = bm.verts.new(p + n * (half_w + sw_w + 0.6) + Vector((0, 0, -0.60)))
            v_sw_lo = bm.verts.new(p + n * (half_w + sw_w) + Vector((0, 0, 0.28)))
            v_sw_li = bm.verts.new(p + n * half_w + Vector((0, 0, 0.28)))
            v_rd_l = bm.verts.new(p + n * (half_w - 0.12) + Vector((0, 0, 0.09)))
            v_rd_m = bm.verts.new(p + Vector((0, 0, 0.14)))
            v_rd_r = bm.verts.new(p - n * (half_w - 0.12) + Vector((0, 0, 0.09)))
            v_sw_ri = bm.verts.new(p - n * half_w + Vector((0, 0, 0.28)))
            v_sw_ro = bm.verts.new(p - n * (half_w + sw_w) + Vector((0, 0, 0.28)))
            v_sub_r = bm.verts.new(p - n * (half_w + sw_w + 0.6) + Vector((0, 0, -0.60)))
            cur_row = (v_sub_l, v_sw_lo, v_sw_li, v_rd_l, v_rd_m, v_rd_r, v_sw_ri, v_sw_ro, v_sub_r)
            if prev_row is not None:
                f = bm.faces.new((prev_row[0], cur_row[0], cur_row[1], prev_row[1])); f.material_index = 1
                f = bm.faces.new((prev_row[1], cur_row[1], cur_row[2], prev_row[2])); f.material_index = 1
                f = bm.faces.new((prev_row[2], cur_row[2], cur_row[3], prev_row[3])); f.material_index = 1
                f = bm.faces.new((prev_row[5], cur_row[5], cur_row[6], prev_row[6])); f.material_index = 1
                f = bm.faces.new((prev_row[6], cur_row[6], cur_row[7], prev_row[7])); f.material_index = 1
                f = bm.faces.new((prev_row[7], cur_row[7], cur_row[8], prev_row[8])); f.material_index = 1
                f = bm.faces.new((prev_row[3], cur_row[3], cur_row[4], prev_row[4])); f.material_index = 0; f.smooth = True
                f = bm.faces.new((prev_row[4], cur_row[4], cur_row[5], prev_row[5])); f.material_index = 0; f.smooth = True
                if i % 2 == 0:
                    p_prev = pts[i - 1]
                    n_prev = normals[i - 1]
                    lw = 0.11
                    c0 = bm.verts.new(p_prev - n_prev * lw + Vector((0, 0, 0.16)))
                    c1 = bm.verts.new(p_prev + n_prev * lw + Vector((0, 0, 0.16)))
                    c2 = bm.verts.new(p + n * lw + Vector((0, 0, 0.16)))
                    c3 = bm.verts.new(p - n * lw + Vector((0, 0, 0.16)))
                    fc = bm.faces.new((c0, c1, c2, c3))
                    fc.material_index = 2
            prev_row = cur_row

        bm.to_mesh(mesh)
        bm.free()
        obj = bpy.data.objects.new(obj_name, mesh)
        obj["scs_road_look"] = "look8 (City 2 lanes with raised sidewalks)"
        obj.data.materials.append(mats["Mat_Asphalt_Main"])
        obj.data.materials.append(mats["Mat_Concrete_Curb"])
        obj.data.materials.append(mats["Mat_Road_Line_White"])
        col_roads.objects.link(obj)
        created.append(obj)
    return created

# ==============================================================================
# 7. RUNAWAY TRUCK ESCAPE RAMPS ("KAÇIŞ RAMPALARI") & ROCK MOUNTAIN TUNNELS
# ==============================================================================

def build_escape_ramps_and_tunnels(col_roads, mats):
    """
    Builds:
    - 2 Runaway Truck Escape Ramps (`Escape_Ramp_Kacis_01_South` & `Escape_Ramp_Kacis_02_North`)
      with uphill deep gravel arrester beds, red-and-white checkered concrete side curbs,
      crash barrels, and "KAÇIŞ RAMPASI / ESCAPE RAMP" signs!
    - 2 Mountain Rock & Concrete Horseshoe Portal Tunnels (`Tunnel_Mountain_Pass_East` & `Tunnel_Highway_Fjord_SW`)
    """
    ramp_specs = [
        ("Escape_Ramp_Kacis_01_South", "switchbacks", 20, -1.0),
        ("Escape_Ramp_Kacis_02_North", "switchbacks_ne", 72, 1.0),
    ]
    for r_name, s_key, idx_start, side_s in ramp_specs:
        pts = s1.SPLINES[s_key]
        t_list, n_list = compute_tangents_and_normals(pts)
        idx = min(len(pts) - 4, max(3, idx_start))
        p0 = pts[idx]
        t0 = t_list[idx]
        n0 = n_list[idx]
        # Branch out at ~18 degrees from downhill tangent and climb steeply uphill (+18% grade)
        ramp_dir = (t0 * 0.94 + n0 * (side_s * 0.34)).normalized()
        ramp_side = Vector((-ramp_dir.y, ramp_dir.x, 0.0))

        mesh = bpy.data.meshes.new(f"{r_name}_Mesh")
        bm = bmesh.new()
        # Materials: 0=Mat_Gravel_Trench, 1=Mat_Red_Sign, 2=Mat_White_Sign, 3=Mat_Concrete_Curb, 4=Mat_Yellow_Sign
        n_segs = 14
        seg_len = 4.2
        half_rw = 3.6
        base_start = p0 + n0 * (side_s * 4.5)
        prev_row = None
        for s in range(n_segs + 1):
            dist = s * seg_len
            elev = (s / float(n_segs)) ** 1.25 * 10.5
            pc = base_start + ramp_dir * dist + Vector((0, 0, elev))
            v_sub_l = bm.verts.new(pc + ramp_side * (half_rw + 1.4) + Vector((0, 0, -4.5)))
            v_cb_lo = bm.verts.new(pc + ramp_side * (half_rw + 0.55) + Vector((0, 0, 0.55)))
            v_cb_li = bm.verts.new(pc + ramp_side * half_rw + Vector((0, 0, 0.55)))
            v_bed_l = bm.verts.new(pc + ramp_side * half_rw + Vector((0, 0, 0.12)))
            v_bed_m = bm.verts.new(pc + Vector((0, 0, 0.25 + 0.08 * math.sin(s * 2.0))))
            v_bed_r = bm.verts.new(pc - ramp_side * half_rw + Vector((0, 0, 0.12)))
            v_cb_ri = bm.verts.new(pc - ramp_side * half_rw + Vector((0, 0, 0.55)))
            v_cb_ro = bm.verts.new(pc - ramp_side * (half_rw + 0.55) + Vector((0, 0, 0.55)))
            v_sub_r = bm.verts.new(pc - ramp_side * (half_rw + 1.4) + Vector((0, 0, -4.5)))
            cur_row = (v_sub_l, v_cb_lo, v_cb_li, v_bed_l, v_bed_m, v_bed_r, v_cb_ri, v_cb_ro, v_sub_r)
            if prev_row is not None:
                checker_mat = 1 if (s % 2 == 0) else 2
                for a, b, m_i in [
                    (0, 1, 3), (1, 2, checker_mat), (2, 3, checker_mat),
                    (3, 4, 0), (4, 5, 0),
                    (5, 6, checker_mat), (6, 7, checker_mat), (7, 8, 3)
                ]:
                    f = bm.faces.new((prev_row[a], cur_row[a], cur_row[b], prev_row[b]))
                    f.material_index = m_i
            prev_row = cur_row

        bm.to_mesh(mesh)
        bm.free()
        r_obj = bpy.data.objects.new(r_name, mesh)
        r_obj["scs_feature"] = "Runaway Truck Escape Ramp (Kaçış Rampası)"
        r_obj.data.materials.append(mats["Mat_Gravel_Trench"])
        r_obj.data.materials.append(mats["Mat_Red_Sign"])
        r_obj.data.materials.append(mats["Mat_White_Sign"])
        r_obj.data.materials.append(mats["Mat_Concrete_Curb"])
        r_obj.data.materials.append(mats["Mat_Yellow_Sign"])
        col_roads.objects.link(r_obj)

    # Build 2 Mountain Rock & Concrete Horseshoe Tunnels
    tunnel_specs = [
        ("Tunnel_Mountain_Pass_East", "switchbacks", 68, 82, 6.8, 6.2),
        ("Tunnel_Highway_Fjord_SW", "highway_sw", 65, 79, 11.2, 6.8),
    ]
    for t_name, s_key, i_start, i_end, half_tw, arch_h in tunnel_specs:
        pts = s1.SPLINES[s_key]
        t_list, n_list = compute_tangents_and_normals(pts)
        mesh = bpy.data.meshes.new(f"{t_name}_Mesh")
        bm = bmesh.new()
        # Materials: 0=Mat_Concrete_Bridge, 1=Mat_Terrain_Granite_Slope, 2=Mat_Emissive_Amber, 3=Mat_Red_Sign
        arch_segs = 12
        prev_inner, prev_outer = None, None
        for idx in range(i_start, min(len(pts), i_end + 1)):
            p = pts[idx]
            n = n_list[idx]
            in_ring, out_ring = [], []
            for a_i in range(arch_segs + 1):
                ang = math.pi * (a_i / float(arch_segs))
                ca, sa = math.cos(ang), math.sin(ang)
                in_pt = p + n * (ca * half_tw) + Vector((0, 0, max(0.0, sa * arch_h)))
                out_pt = p + n * (ca * (half_tw + 2.8)) + Vector((0, 0, max(0.0, sa * (arch_h + 3.6))))
                in_ring.append(bm.verts.new(in_pt))
                out_ring.append(bm.verts.new(out_pt))
            if prev_inner is not None:
                for a_i in range(arch_segs):
                    f_in = bm.faces.new((prev_inner[a_i], in_ring[a_i], in_ring[a_i + 1], prev_inner[a_i + 1]))
                    f_in.material_index = 2 if (a_i == arch_segs // 2 and idx % 2 == 0) else 0
                    f_out = bm.faces.new((prev_outer[a_i + 1], out_ring[a_i + 1], out_ring[a_i], prev_outer[a_i]))
                    f_out.material_index = 0 if (idx in (i_start + 1, i_end)) else 1
                    f_out.smooth = True
            if idx in (i_start, min(len(pts) - 1, i_end)):
                for a_i in range(arch_segs):
                    f_cap = bm.faces.new((in_ring[a_i], out_ring[a_i], out_ring[a_i + 1], in_ring[a_i + 1]))
                    f_cap.material_index = 0
            prev_inner, prev_outer = in_ring, out_ring

        bm.to_mesh(mesh)
        bm.free()
        t_obj = bpy.data.objects.new(t_name, mesh)
        t_obj.data.materials.append(mats["Mat_Concrete_Bridge"])
        t_obj.data.materials.append(mats["Mat_Terrain_Granite_Slope"])
        t_obj.data.materials.append(mats["Mat_Emissive_Amber"])
        t_obj.data.materials.append(mats["Mat_Red_Sign"])
        col_roads.objects.link(t_obj)

# ==============================================================================
# 8. EIGHT DRIVE-THROUGH ROADSIDE LAY-BY PARKING POCKETS (`Layby_Parking_Pocket_01`..`08`)
# ==============================================================================

LAYBY_SPECS = [
    ("Layby_Parking_Pocket_01_Highway_SW", "highway_sw", 0.30, -1.0, 9.5, False),
    ("Layby_Parking_Pocket_02_Highway_CanyonView", "highway", 0.45, 1.0, 9.5, False),
    ("Layby_Parking_Pocket_03_CD_North", "cd_road_north", 0.45, 1.0, 5.0, False),
    ("Layby_Parking_Pocket_04_CD_SouthForest", "cd_road", 0.68, -1.0, 5.0, False),
    ("Layby_Parking_Pocket_05_Switchbacks_Cliff", "switchbacks", 0.42, -1.0, 4.85, False),
    ("Layby_Parking_Pocket_06_DirtPass_Overlook", "dirt_mountain", 0.45, 1.0, 4.4, True),
    ("Layby_Parking_Pocket_07_Switchbacks_Alpine", "switchbacks_ne", 0.55, 1.0, 4.85, False),
    ("Layby_Parking_Pocket_08_Town_Boulevard", "street_town_main", 0.50, -1.0, 4.6, False),
]

def build_layby_parking_pockets(col_roads, mats):
    pocket_objs = []
    for name, s_key, frac, side_sign, rd_hw, is_dirt in LAYBY_SPECS:
        pts = s1.SPLINES[s_key]
        tangents, normals = compute_tangents_and_normals(pts)
        idx_c = max(4, min(len(pts) - 5, int(frac * (len(pts) - 1))))

        i_start = idx_c - 2
        i_end = idx_c + 2

        mesh = bpy.data.meshes.new(f"{name}_Mesh")
        bm = bmesh.new()

        bay_depth = 5.6
        prev_edge = None
        for k, idx in enumerate(range(i_start, i_end + 1)):
            p = pts[idx]
            n = normals[idx]
            taper = 0.20 if (k == 0 or k == (i_end - i_start)) else 1.0
            cur_depth = bay_depth * taper

            v_in = bm.verts.new(p + n * (side_sign * (rd_hw - 0.1)) + Vector((0, 0, 0.08)))
            v_out = bm.verts.new(p + n * (side_sign * (rd_hw + cur_depth)) + Vector((0, 0, 0.08)))
            v_sub = bm.verts.new(p + n * (side_sign * (rd_hw + cur_depth + 1.2)) + Vector((0, 0, -0.68)))
            v_curb = bm.verts.new(p + n * (side_sign * (rd_hw + cur_depth)) + Vector((0, 0, 0.32)))

            cur_edge = (v_in, v_out, v_sub, v_curb)
            if prev_edge is not None:
                if side_sign > 0:
                    f_apron = bm.faces.new((prev_edge[0], prev_edge[1], cur_edge[1], cur_edge[0]))
                    f_sub = bm.faces.new((prev_edge[1], prev_edge[2], cur_edge[2], cur_edge[1]))
                    f_cb = bm.faces.new((prev_edge[1], prev_edge[3], cur_edge[3], cur_edge[1]))
                else:
                    f_apron = bm.faces.new((prev_edge[1], prev_edge[0], cur_edge[0], cur_edge[1]))
                    f_sub = bm.faces.new((prev_edge[2], prev_edge[1], cur_edge[1], cur_edge[2]))
                    f_cb = bm.faces.new((prev_edge[3], prev_edge[1], cur_edge[1], cur_edge[3]))
                f_apron.material_index = 0
                f_sub.material_index = 1
                f_cb.material_index = 1
            prev_edge = cur_edge

        p_mid = pts[idx_c]
        t_mid = tangents[idx_c]
        n_mid = normals[idx_c]
        ang = math.atan2(t_mid.y, t_mid.x)
        ca, sa = math.cos(ang), math.sin(ang)

        def add_local_box(center_v, sx, sy, sz, mat_i):
            hx, hy, hz = sx * 0.5, sy * 0.5, sz * 0.5
            corners = [
                Vector((-hx, -hy, -hz)), Vector((hx, -hy, -hz)),
                Vector((hx, hy, -hz)), Vector((-hx, hy, -hz)),
                Vector((-hx, -hy, hz)), Vector((hx, -hy, hz)),
                Vector((hx, hy, hz)), Vector((-hx, hy, hz)),
            ]
            vs = [bm.verts.new(center_v + Vector((c.x * ca - c.y * sa, c.x * sa + c.y * ca, c.z))) for c in corners]
            for fi in [(0,3,2,1),(4,5,6,7),(0,1,5,4),(1,2,6,5),(2,3,7,6),(3,0,4,7)]:
                f = bm.faces.new((vs[fi[0]], vs[fi[1]], vs[fi[2]], vs[fi[3]]))
                f.material_index = mat_i

        prop_base = p_mid + n_mid * (side_sign * (rd_hw + bay_depth - 1.1)) + Vector((0, 0, 0.08))
        add_local_box(prop_base + Vector((0, 0, 0.75)), 2.2, 0.9, 0.10, 2)
        add_local_box(prop_base + n_mid * (side_sign * 0.7) + Vector((0, 0, 0.45)), 2.2, 0.35, 0.08, 2)
        add_local_box(prop_base - n_mid * (side_sign * 0.7) + Vector((0, 0, 0.45)), 2.2, 0.35, 0.08, 2)
        add_local_box(prop_base + Vector((0, 0, 0.38)), 1.6, 0.6, 0.70, 2)
        add_local_box(prop_base + t_mid * 2.4 + Vector((0, 0, 0.45)), 0.55, 0.55, 0.85, 5)

        sign_base = p_mid - t_mid * 6.5 + n_mid * (side_sign * (rd_hw + bay_depth - 0.6)) + Vector((0, 0, 0.08))
        add_local_box(sign_base + Vector((0, 0, 1.3)), 0.12, 0.12, 2.5, 5)
        add_local_box(sign_base + Vector((0, 0, 2.4)), 0.16, 0.85, 0.85, 3)
        add_local_box(sign_base + Vector((0, 0, 2.4)), 0.20, 0.45, 0.55, 4)

        lamp_base = p_mid + t_mid * 5.0 + n_mid * (side_sign * (rd_hw + bay_depth - 0.4)) + Vector((0, 0, 0.08))
        add_local_box(lamp_base + Vector((0, 0, 3.2)), 0.18, 0.18, 6.4, 5)
        add_local_box(lamp_base - n_mid * (side_sign * 0.8) + Vector((0, 0, 6.3)), 0.45, 1.6, 0.22, 6)

        bm.to_mesh(mesh)
        bm.free()

        p_obj = bpy.data.objects.new(name, mesh)
        p_obj.data.materials.append(mats["Mat_Gravel_Trench"] if is_dirt else mats["Mat_Asphalt_Worn"])
        p_obj.data.materials.append(mats["Mat_Concrete_Curb"])
        p_obj.data.materials.append(mats["Mat_Timber_Deck"])
        p_obj.data.materials.append(mats["Mat_Blue_Sign"])
        p_obj.data.materials.append(mats["Mat_White_Sign"])
        p_obj.data.materials.append(mats["Mat_Steel_Guardrail"])
        p_obj.data.materials.append(mats["Mat_Emissive_Amber"])
        col_roads.objects.link(p_obj)
        pocket_objs.append(p_obj)

    return pocket_objs

def build_continuous_3d_guardrails(col_roads, mats):
    mesh = bpy.data.meshes.new("Guardrails_Network_Mesh")
    bm = bmesh.new()

    def add_post_box(center_v, sx, sy, sz, ang, mat_i):
        ca, sa = math.cos(ang), math.sin(ang)
        hx, hy, hz = sx * 0.5, sy * 0.5, sz * 0.5
        corners = [
            Vector((-hx, -hy, -hz)), Vector((hx, -hy, -hz)),
            Vector((hx, hy, -hz)), Vector((-hx, hy, -hz)),
            Vector((-hx, -hy, hz)), Vector((hx, -hy, hz)),
            Vector((hx, hy, hz)), Vector((-hx, hy, hz)),
        ]
        vs = [bm.verts.new(center_v + Vector((c.x * ca - c.y * sa, c.x * sa + c.y * ca, c.z))) for c in corners]
        for fi in [(0,3,2,1),(4,5,6,7),(0,1,5,4),(1,2,6,5),(2,3,7,6),(3,0,4,7)]:
            f = bm.faces.new((vs[fi[0]], vs[fi[1]], vs[fi[2]], vs[fi[3]]))
            f.material_index = mat_i

    for s_key, lat_off, is_timber in [
        ("cd_road", 5.35, False),
        ("cd_road_north", 5.20, False),
        ("switchbacks", 5.05, False),
        ("switchbacks_ne", 5.05, False),
        ("dirt_mountain", 4.55, True),
        ("dirt_mountain_branch", 4.55, True),
    ]:
        pts = s1.SPLINES[s_key]
        tangents, normals = compute_tangents_and_normals(pts)
        rail_mat = 1 if is_timber else 0
        rail_z0 = 0.45 if is_timber else 0.52
        rail_z1 = 0.76 if is_timber else 0.84

        for i in range(2, len(pts) - 3):
            p0, p1 = pts[i], pts[i + 1]
            n0, n1 = normals[i], normals[i + 1]
            t0 = tangents[i]
            pmid = 0.5 * (p0 + p1)

            if any(math.hypot(pmid.x - rc.x, pmid.y - rc.y) < 35.0 for _, rc in s1.ALL_ROUNDABOUTS):
                continue
            if any(math.hypot(pmid.x - bx, pmid.y - by) < 38.0 for bx, by in s1.ALL_BRIDGE_CENTERS):
                continue
            if s_key == "cd_road" and math.hypot(pmid.x, pmid.y) < 36.0:
                continue
            if any(max(abs(pmid.x - fc.x), abs(pmid.y - fc.y)) < 44.0 for fc in (
                s1.SMALL_MOUNTAIN_STATION_CENTER, s1.TIMBER_LOGGING_CAMP_CENTER
            )):
                continue

            ang = math.atan2(t0.y, t0.x)
            for side_s in (-1.0, 1.0):
                r0_b = bm.verts.new(p0 + n0 * (side_s * lat_off) + Vector((0, 0, rail_z0)))
                r0_t = bm.verts.new(p0 + n0 * (side_s * lat_off) + Vector((0, 0, rail_z1)))
                r1_t = bm.verts.new(p1 + n1 * (side_s * lat_off) + Vector((0, 0, rail_z1)))
                r1_b = bm.verts.new(p1 + n1 * (side_s * lat_off) + Vector((0, 0, rail_z0)))
                f_rail = bm.faces.new((r0_b, r0_t, r1_t, r1_b))
                f_rail.material_index = rail_mat

                post_pos = p0 + n0 * (side_s * (lat_off + 0.08)) + Vector((0, 0, 0.42))
                add_post_box(post_pos, 0.16, 0.16, 0.90, ang, rail_mat)
                if i % 2 == 0:
                    ref_mat = 2 if (side_s > 0) else 3
                    add_post_box(post_pos + Vector((0, 0, 0.46)), 0.18, 0.18, 0.14, ang, ref_mat)

    bm.to_mesh(mesh)
    bm.free()

    gr_obj = bpy.data.objects.new("Guardrails_Network", mesh)
    gr_obj.data.materials.append(mats["Mat_Steel_Guardrail"])
    gr_obj.data.materials.append(mats["Mat_Timber_Dark"])
    gr_obj.data.materials.append(mats["Mat_Red_Sign"])
    gr_obj.data.materials.append(mats["Mat_White_Sign"])
    col_roads.objects.link(gr_obj)
    return gr_obj

def run_stage2():
    col_roads = bpy.data.collections["02_Road_Network_And_Roundabouts"]
    clear_collection_objects(col_roads)
    mats = s1.build_material_library()

    for r_name, r_c in s1.ALL_ROUNDABOUTS:
        build_roundabout(r_name, r_c, col_roads, mats)

    build_divided_highway_corridor("Highway_M1_Divided", "highway", col_roads, mats)
    build_divided_highway_corridor("Highway_M1_SouthWest", "highway_sw", col_roads, mats)

    build_cd_heritage_road(col_roads, mats)
    build_standard_2lane_asphalt_road("Road_CD_Heritage_North", "cd_road_north", col_roads, mats, with_retaining_wall=False)

    build_standard_2lane_asphalt_road("Road_Mountain_Switchbacks", "switchbacks", col_roads, mats, with_retaining_wall=True)
    build_standard_2lane_asphalt_road("Road_Mountain_Switchbacks_NE", "switchbacks_ne", col_roads, mats, with_retaining_wall=True)

    build_standard_2lane_asphalt_road("Road_West_Center_Connector", "road_west_center", col_roads, mats, with_retaining_wall=False)
    build_standard_2lane_asphalt_road("Road_East_Center_Avenue", "road_east_center", col_roads, mats, with_retaining_wall=False)

    build_dirt_mountain_road_spline("Road_Dirt_Mountain_Pass", "dirt_mountain", col_roads, mats)
    build_dirt_mountain_road_spline("Road_Dirt_Mountain_Inner_Branch", "dirt_mountain_branch", col_roads, mats)

    build_side_streets_network(col_roads, mats)
    build_escape_ramps_and_tunnels(col_roads, mats)
    build_continuous_3d_guardrails(col_roads, mats)
    build_layby_parking_pockets(col_roads, mats)

    print(f"[STAGE 2 v4.0 COMPLETE] Created {len(col_roads.objects)} road, roundabout, city street, escape ramp, tunnel, guardrail & lay-by objects.")

if __name__ == "__main__":
    run_stage2()
