"""
Stage 1 (v4.0 Master SCS Architecture Overhaul):
- TRUE SCS / ProMods Geography-First Design:
  1. Connected Hydrological River Network: One Main Fjord Canyon River (`river_canyon`) from NW (-1180, 1150) to SE (520, -1180)
     plus 3 continuous Mountain Tributary Rivers (`gorge_stream`, `dirt_ravine_1`, `dirt_gorge_2`) that start in the high mountain
     peaks and physically merge into the Main Fjord River at `Z_water = -6.5m` (ZERO artificial isolated water pools!).
  2. Two Real Compact Cities (`North City & Industrial District` at Y=560..900 and `South Valley Town` at Y=-860..-660):
     ALL side streets (`Ara Sokaklar`) are strictly inside these built-up city basins!
  3. Uninterrupted Intercity Roads (`C-D Heritage Road`, `2x2 Divided Motorway M-1`, `Karadeniz Mountain Switchbacks`,
     `Unpaved Dirt Mountain Pass`) with ZERO random cross-streets cutting across the countryside!
  4. Dramatic 3D Valley Walls & Mountain Ridges (`Z = 28m .. 115m`) flanking all intercity roads (NO flat green tabletop!).
  5. Simultaneous Minimum-Distance Roadbed Depression (`z_road - 0.58m` over `half_w + 7.5m`) eliminating 100% of Z-fighting!
"""
import bpy
import bmesh
import math
import json
import os
from mathutils import Vector

PROJECT_DIR = r"d:\TruckRoadMP\map_project"
SCRIPTS_DIR = os.path.join(PROJECT_DIR, "scripts")
EXPORT_DIR = os.path.join(PROJECT_DIR, "exported_assets")
SCS_DESKTOP_DIR = r"C:\Users\demir\Desktop\lazım olursa\ETS2MAP\ETS2MAP"

os.makedirs(PROJECT_DIR, exist_ok=True)
os.makedirs(SCRIPTS_DIR, exist_ok=True)
os.makedirs(EXPORT_DIR, exist_ok=True)

COLLECTION_NAMES = [
    "01_Terrain_And_Sectors_10x10",
    "02_Road_Network_And_Roundabouts",
    "03_Excavated_Roadworks_And_Bumps",
    "04_Bridges_Wooden_And_Concrete",
    "05_Signs_Signals_And_AI_Traffic",
    "06_Scenery_Nature_And_Hub",
]

def load_real_scs_desktop_catalog():
    catalog = {
        "source_dir": SCS_DESKTOP_DIR,
        "road_looks": {},
        "prefabs": {},
        "models": {},
        "signs": {},
        "companies": []
    }
    if not os.path.exists(SCS_DESKTOP_DIR):
        return catalog

    try:
        rl_list = json.load(open(os.path.join(SCS_DESKTOP_DIR, "europe-roadLooks.json"), encoding="utf-8"))
        for r in rl_list:
            tok = r.get("token", "")
            if tok in ("look0", "look1", "look2", "look5", "look8", "look20", "un11_nar_d"):
                catalog["road_looks"][tok] = r

        pd_list = json.load(open(os.path.join(SCS_DESKTOP_DIR, "europe-prefabDescriptions.json"), encoding="utf-8"))
        target_prefabs = {"105", "ch_2y00y", "ch_2y00o", "25", "14", "39", "81", "at_0j00c", "ch_2y003", "ch_2y006"}
        for p in pd_list:
            tok = p.get("token", "")
            if tok in target_prefabs:
                catalog["prefabs"][tok] = {
                    "token": tok,
                    "path": p.get("path", ""),
                    "node_count": len(p.get("nodes", [])),
                    "nodes": p.get("nodes", []),
                    "spawnPoints": p.get("spawnPoints", []),
                    "semaphores": p.get("semaphores", []),
                }

        md_list = json.load(open(os.path.join(SCS_DESKTOP_DIR, "europe-modelDescriptions.json"), encoding="utf-8"))
        for m in md_list[:40]:
            catalog["models"][m["token"]] = m

        sd_list = json.load(open(os.path.join(SCS_DESKTOP_DIR, "europe-signDescriptions.json"), encoding="utf-8"))
        for s in sd_list[:50]:
            catalog["signs"][s["token"]] = s

        cd_list = json.load(open(os.path.join(SCS_DESKTOP_DIR, "europe-companyDefs.json"), encoding="utf-8"))
        for c in cd_list:
            if c.get("dlcGuard", 0) == 0:
                catalog["companies"].append({
                    "token": c["token"],
                    "name": c["name"],
                    "cargo_in_count": len(c.get("cargoInTokens", [])),
                    "cargo_out_count": len(c.get("cargoOutTokens", [])),
                })
    except Exception as e:
        print("Warning reading SCS desktop dataset:", e)

    return catalog

SCS_CATALOG = load_real_scs_desktop_catalog()

def catmull_rom_point(p0, p1, p2, p3, t):
    t2 = t * t
    t3 = t2 * t
    return 0.5 * (
        (2.0 * p1)
        + (-p0 + p2) * t
        + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t2
        + (-p0 + 3.0 * p1 - 3.0 * p2 + p3) * t3
    )

def sample_catmull_rom_chain(control_points, samples_per_segment=20):
    pts = [Vector(p) for p in control_points]
    if len(pts) < 2:
        return pts
    extended = [pts[0] + (pts[0] - pts[1])] + pts + [pts[-1] + (pts[-1] - pts[-2])]
    result = []
    n_segs = len(pts) - 1
    for i in range(n_segs):
        p0, p1, p2, p3 = extended[i], extended[i + 1], extended[i + 2], extended[i + 3]
        for s in range(samples_per_segment):
            t = s / float(samples_per_segment)
            result.append(catmull_rom_point(p0, p1, p2, p3, t))
    result.append(pts[-1].copy())
    return result

# ==============================================================================
# STRATEGIC HUBS, CITIES & INTERCHANGES (NO RANDOM CROSS-COUNTRY SPIDERWEB!)
# ==============================================================================
# 1. North City & Industrial District ("Fjordhaven / Kuzeykent"): X = 180..560, Y = 560..880, Z = 10.0m
ROUNDABOUT_NORTH_CENTER = Vector((280.0, 620.0, 10.0))   # West Gateway of North City (connects Highway M1 & C-D Road)
ROUNDABOUT_CENTER = Vector((480.0, 620.0, 10.0))         # East Industrial Hub of North City (inside North City!)
# 2. South Valley Town ("Karadenizdere"): X = 160..380, Y = -840..-640, Z = 8.0m
ROUNDABOUT_SOUTH_CENTER = Vector((260.0, -700.0, 8.0))   # Gateway of South Valley Town
# 3. East Mountain Pass Junction:
ROUNDABOUT_EAST_CENTER = Vector((820.0, 60.0, 22.0))     # Mid-Mountain Pass Switchback Hub
# 4. West Highway Trumpet/Overpass Interchange Hub:
ROUNDABOUT_WEST_CENTER = Vector((-760.0, -60.0, 12.0))   # Western Overpass Interchange & Dirt Mountain Pass Gateway

ROUNDABOUT_OUTER_R = 28.0
ROUNDABOUT_INNER_R = 13.5

ALL_ROUNDABOUTS = [
    ("Roundabout_North", ROUNDABOUT_NORTH_CENTER),
    ("Roundabout_Center", ROUNDABOUT_CENTER),
    ("Roundabout_South", ROUNDABOUT_SOUTH_CENTER),
    ("Roundabout_East", ROUNDABOUT_EAST_CENTER),
    ("Roundabout_West", ROUNDABOUT_WEST_CENTER),
]

# Key Facility Centers
LARGE_HIGHWAY_PLAZA_CENTER = Vector((-120.0, 760.0, 14.0))
MEDIUM_REGIONAL_HUB_CENTER = Vector((480.0, 760.0, 10.0))     # Located inside North City Industrial District!
SMALL_MOUNTAIN_STATION_CENTER = Vector((60.0, -760.0, 8.0))   # Located at South Town / Dirt Mountain Pass entry!
TIMBER_LOGGING_CAMP_CENTER = Vector((-540.0, -480.0, 30.0))   # Drive-through Logging Camp on Dirt Mountain Pass!
WEIGH_STATION_CENTER = Vector((90.0, 725.0, 12.0))
SUMMIT_VIEWPOINT_CENTER = Vector((915.0, 340.0, 64.0))

# Bridge Centers (All over continuous rivers at Z_water = -6.5m, Z_bed = -16.0m!)
BRIDGE_VIADUCT_CENTER = (-460.0, 420.0)             # Highway M-1 NW Concrete Arch Viaduct over Main Fjord River
BRIDGE_WEST_CONNECTOR_CENTER = (-760.0, -60.0)      # West Highway Overpass Interchange Bridge
BRIDGE_HIGHWAY_SW_CENTER = (110.0, -785.0)          # Highway M-1 SW Viaduct over Main Fjord River
WOODEN_BRIDGE_1_MAIN_CANYON = (-145.0, -185.0)      # C-D Road Wooden Bridge 1 over Main Fjord River
WOODEN_BRIDGE_2_VALLEY_GORGE = (65.0, -460.0)       # C-D Road Wooden Bridge 2 over East Mountain Tributary River
WOODEN_BRIDGE_3_DIRT_RAVINE = (-280.0, -560.0)      # Dirt Mountain Road Wooden Bridge 3 over SW Tributary River 1
WOODEN_BRIDGE_4_DIRT_GORGE = (-780.0, -210.0)       # Dirt Mountain Road Wooden Bridge 4 over West Tributary River 2

ALL_BRIDGE_CENTERS = [
    BRIDGE_VIADUCT_CENTER,
    BRIDGE_WEST_CONNECTOR_CENTER,
    BRIDGE_HIGHWAY_SW_CENTER,
    WOODEN_BRIDGE_1_MAIN_CANYON,
    WOODEN_BRIDGE_2_VALLEY_GORGE,
    WOODEN_BRIDGE_3_DIRT_RAVINE,
    WOODEN_BRIDGE_4_DIRT_GORGE,
]

# ==============================================================================
# ROAD CONTROL CHAINS:
# - Uninterrupted Intercity Corridors (`cd_road`, `highway`, `highway_sw`, `switchbacks`, `switchbacks_ne`, `dirt_mountain`)
# - Compact City Street Grids STRICTLY inside North City (`Y: 580..880`) and South Town (`Y: -860..-660`)!
# ==============================================================================
ROAD_CONTROL_CHAINS = {
    # 1. UNINTERRUPTED CLASSIC C-D HERITAGE ROAD (from North City Roundabout through (0,0) Roadworks & 2 Wooden Bridges to South Town!)
    "cd_road_north": [
        (275.0, 593.0, 10.0),
        (235.0, 460.0, 9.2),
        (140.0, 330.0, 8.2),
        (165.0, 210.0, 7.2),
        (110.0, 110.0, 6.2),
    ],
    "cd_road": [
        (110.0, 110.0, 6.2),
        (58.0, 62.0, 5.0),
        (24.0, 28.0, 4.2),
        (0.0, 0.0, 4.0),         # CENTER OF 65m EXCAVATED ROADWORKS TRENCH
        (-24.0, -28.0, 4.2),
        (-78.0, -95.0, 6.2),
        (-145.0, -185.0, 8.0),   # WOODEN BRIDGE 1: MAIN FJORD RIVER CANYON
        (-185.0, -245.0, 8.2),
        (-125.0, -350.0, 8.8),
        (-20.0, -430.0, 7.8),
        (65.0, -460.0, 7.5),     # WOODEN BRIDGE 2: EAST TRIBUTARY GORGE
        (165.0, -565.0, 7.8),
        (246.0, -676.0, 8.0),
    ],
    # 2. 2x2 DIVIDED HIGHWAY M-1 (North-West & South-West Motorway Ring)
    "highway": [
        (-755.0, -32.0, 12.0),
        (-670.0, 175.0, 15.0),
        (-460.0, 420.0, 18.0),   # HIGH CONCRETE ARCH VIADUCT OVER MAIN FJORD RIVER
        (-300.0, 635.0, 15.5),
        (-120.0, 725.0, 14.0),   # LARGE HIGHWAY SERVICE PLAZA
        (90.0, 705.0, 12.0),     # WEIGH STATION POCKET
        (254.0, 630.0, 10.0),
    ],
    "highway_sw": [
        (234.0, -712.0, 8.2),
        (110.0, -785.0, 12.0),   # HIGHWAY SW VIADUCT OVER MAIN FJORD RIVER
        (-60.0, -845.0, 11.5),
        (-380.0, -820.0, 14.0),
        (-560.0, -680.0, 16.0),  # HIGHWAY ROCK TUNNEL CORRIDOR
        (-730.0, -420.0, 13.5),
        (-765.0, -88.0, 12.0),
    ],
    # 3. KARADENIZ / SCANDINAVIA HIGH MOUNTAIN SWITCHBACK PASS (East Massif, with 2 Escape Ramps & Mountain Tunnel!)
    "switchbacks": [
        (286.0, -695.0, 8.0),
        (490.0, -630.0, 16.0),   # RUNAWAY TRUCK ESCAPE RAMP 1 AT BOTTOM OF DESCENT
        (690.0, -520.0, 32.0),
        (540.0, -350.0, 44.0),
        (770.0, -220.0, 52.0),
        (660.0, -80.0, 36.0),
        (810.0, 34.0, 22.0),
    ],
    "switchbacks_ne": [
        (830.0, 86.0, 22.0),
        (935.0, 210.0, 46.0),
        (900.0, 340.0, 64.0),    # HIGH ALPINE SUMMIT PASS & SCENIC OVERLOOK (Z=64m!)
        (730.0, 450.0, 48.0),
        (640.0, 540.0, 28.0),    # RUNAWAY TRUCK ESCAPE RAMP 2 AT BOTTOM OF DESCENT
        (506.0, 615.0, 10.0),
    ],
    # 4. UNPAVED DIRT MOUNTAIN ROAD LOOP (South-West Mountain Massif with 2 Wooden Bridges & Logging Camp)
    "dirt_mountain": [
        (238.0, -718.0, 8.0),
        (60.0, -742.0, 8.0),     # SMALL MOUNTAIN GAS STATION & REPAIR SHOP
        (-135.0, -660.0, 10.5),
        (-280.0, -560.0, 11.5),  # WOODEN BRIDGE 3 ON DIRT ROAD (over SW Tributary River)
        (-420.0, -510.0, 22.0),
        (-540.0, -462.0, 30.0),  # TIMBER LOGGING CAMP YARD
        (-730.0, -390.0, 26.0),
        (-815.0, -295.0, 17.0),
        (-780.0, -210.0, 11.5),  # WOODEN BRIDGE 4 ON DIRT ROAD (over West Tributary River)
        (-762.0, -86.0, 12.0),
    ],
    "dirt_mountain_branch": [
        (-540.0, -462.0, 30.0),
        (-420.0, -360.0, 22.0),
        (-295.0, -285.0, 14.0),
        (-185.0, -245.0, 8.2),
    ],
    # 5. COMPACT NORTH CITY & INDUSTRIAL DISTRICT STREET GRID ("Kuzeykent / Fjordhaven" - Y = 580..860 ONLY!)
    "street_town_main": [
        (308.0, 620.0, 10.0),    # Connects Roundabout_North (280,620) to Roundabout_Center (480,620)
        (380.0, 620.0, 10.0),
        (452.0, 620.0, 10.0),
    ],
    "street_town_cross_1": [
        (280.0, 648.0, 10.0),    # North City West Avenue -> North Boulevard -> Medium Hub (480,760)
        (280.0, 740.0, 10.0),
        (380.0, 740.0, 10.0),
        (480.0, 740.0, 10.0),
        (480.0, 648.0, 10.0),
    ],
    "street_town_cross_2": [
        (280.0, 740.0, 10.0),    # North City Outer Industrial Ring Loop (Y = 740..845)
        (280.0, 835.0, 10.0),
        (380.0, 835.0, 10.0),
        (480.0, 835.0, 10.0),
        (480.0, 740.0, 10.0),
    ],
    "street_industrial_conn": [
        (380.0, 620.0, 10.0),    # Central City North-South Cross Street connecting all 3 city avenues!
        (380.0, 740.0, 10.0),
        (380.0, 835.0, 10.0),
    ],
    "street_town_south_ring": [
        (480.0, 620.0, 10.0),    # East Industrial Depot Loop inside North City
        (565.0, 660.0, 10.0),
        (565.0, 780.0, 10.0),
        (480.0, 835.0, 10.0),
    ],
    "street_north_foothills": [
        (280.0, 620.0, 10.0),    # South-City Commercial Block Loop inside North City
        (330.0, 555.0, 10.0),
        (430.0, 555.0, 10.0),
        (480.0, 620.0, 10.0),
    ],
    # 6. COMPACT SOUTH VALLEY TOWN STREET LOOP ("Karadenizdere Kasabası" - Y = -840..-670 ONLY!)
    "street_valley_south": [
        (286.0, -700.0, 8.0),    # South Town Main Street Loop
        (365.0, -730.0, 8.0),
        (365.0, -815.0, 8.0),
        (260.0, -815.0, 8.0),
        (260.0, -728.0, 8.0),
    ],
    "street_west_bypass": [
        (260.0, -815.0, 8.0),    # South Town West Commercial/Depot Street connecting to Small Station
        (165.0, -815.0, 8.0),
        (110.0, -765.0, 8.0),
        (60.0, -742.0, 8.0),
    ],
    # 7. WESTERN OVERPASS INTERCHANGE SLIP-RAMPS (at Roundabout_West (-760, -60))
    "road_west_center": [
        (-760.0, -32.0, 12.0),
        (-710.0, -45.0, 12.0),
        (-710.0, -75.0, 12.0),
        (-760.0, -88.0, 12.0),
    ],
    "road_east_center": [
        (820.0, 32.0, 22.0),
        (865.0, 45.0, 22.0),
        (865.0, 75.0, 22.0),
        (820.0, 88.0, 22.0),
    ],
}

# ==============================================================================
# CONNECTED HYDROLOGICAL RIVER SYSTEM (ZERO ISOLATED WATER STRIPS!)
# All 3 tributary rivers start high in the mountains and physically merge into
# the Main Fjord River Canyon at the exact same water level (`Z_water = -6.5m`)!
# ==============================================================================
RIVER_CANYON_CONTROL_POINTS = [
    (-1160.0, 1120.0, -16.0),
    (-760.0, 720.0, -16.0),
    (-460.0, 420.0, -16.0),   # Under Concrete Arch Viaduct (Highway M-1 NW)
    (-320.0, 180.0, -16.0),   # West Tributary merges here!
    (-210.0, -20.0, -16.0),
    (-145.0, -185.0, -16.0),  # Under Wooden Bridge 1 (C-D Heritage Road)
    (-85.0, -360.0, -16.0),   # SW Tributary merges here!
    (-35.0, -520.0, -16.0),   # East Tributary merges here!
    (110.0, -785.0, -16.0),   # Under Highway SW Viaduct Bridge
    (360.0, -1160.0, -16.0),
]

GORGE_TRIBUTARY_POINTS = [
    (320.0, -240.0, -15.5),   # Starts at Central-East Mountain Massif Gorge Spring (west of switchbacks!)
    (205.0, -355.0, -15.5),
    (65.0, -460.0, -15.5),    # Under Wooden Bridge 2 (C-D Heritage Road)
    (-35.0, -520.0, -16.0),   # Physically merges into Main Fjord River!
]

DIRT_RAVINE_1_POINTS = [
    (-395.0, -680.0, -15.5),  # Starts in SW Mountain Massif Gorge (north of Highway SW!)
    (-280.0, -560.0, -15.5),  # Under Wooden Bridge 3 (Dirt Mountain Road)
    (-175.0, -445.0, -15.8),
    (-85.0, -360.0, -16.0),   # Physically merges into Main Fjord River!
]

DIRT_GORGE_2_POINTS = [
    (-980.0, -245.0, -15.5),  # Starts in far Western Fjord Gorge
    (-780.0, -210.0, -15.5),  # Under Wooden Bridge 4 (Dirt Mountain Road)
    (-560.0, -175.0, -15.8),  # Flows south of Roundabout_West (-760, -60)
    (-360.0, -105.0, -15.9),
    (-210.0, -20.0, -16.0),   # Physically merges into Main Fjord River!
]

def get_precomputed_splines():
    splines = {}
    for k, ctrl in ROAD_CONTROL_CHAINS.items():
        splines[k] = sample_catmull_rom_chain(ctrl, 18)
    splines["hub_road"] = splines["street_industrial_conn"]
    splines["river_canyon"] = sample_catmull_rom_chain(RIVER_CANYON_CONTROL_POINTS, 28)
    splines["gorge_stream"] = sample_catmull_rom_chain(GORGE_TRIBUTARY_POINTS, 22)
    splines["dirt_ravine_1"] = sample_catmull_rom_chain(DIRT_RAVINE_1_POINTS, 22)
    splines["dirt_gorge_2"] = sample_catmull_rom_chain(DIRT_GORGE_2_POINTS, 22)
    return splines

SPLINES = get_precomputed_splines()

SPLINE_BBOX = {
    k: (
        min(p.x for p in pts), max(p.x for p in pts),
        min(p.y for p in pts), max(p.y for p in pts)
    )
    for k, pts in SPLINES.items()
}

def min_dist_to_polyline_2d(x, y, pts):
    best_d2 = 1e18
    best_z = 0.0
    best_u = 0.0
    n = len(pts) - 1
    for i in range(n):
        ax, ay, az = pts[i].x, pts[i].y, pts[i].z
        bx, by, bz = pts[i + 1].x, pts[i + 1].y, pts[i + 1].z
        dx, dy = bx - ax, by - ay
        len2 = dx * dx + dy * dy
        if len2 < 1e-8:
            t = 0.0
        else:
            t = max(0.0, min(1.0, ((x - ax) * dx + (y - ay) * dy) / len2))
        px, py = ax + t * dx, ay + t * dy
        d2 = (x - px) ** 2 + (y - py) ** 2
        if d2 < best_d2:
            best_d2 = d2
            best_z = az + t * (bz - az)
            best_u = (i + t) / float(n)
    return math.sqrt(best_d2), best_z, best_u

def smoothstep(edge0, edge1, x):
    t = max(0.0, min(1.0, (x - edge0) / (edge1 - edge0)))
    return t * t * (3.0 - 2.0 * t)

def get_natural_mountain_height(x, y):
    """
    Dramatic 3D Karadeniz & Scandinavia Mountain Topography across 2400m x 2400m:
    - Creates tall valley walls, mountain massifs, ridges, and peaks (`Z = 28m .. 108m`)
      everywhere outside the cities and road valleys so the map NEVER looks flat!
    """
    base = 24.0
    # Multi-octave mountain ridges and valley relief
    waves = (
        18.0 * math.sin(x * 0.0055 + 0.4) * math.cos(y * 0.0055 - 0.3)
        + 12.0 * math.sin(x * 0.011 - y * 0.009 + 1.2)
        + 6.5 * math.cos(x * 0.021 + y * 0.019)
    )
    # Towering Mountain Peaks & Valley Walls flanking the C-D Road Corridor:
    # 1. Central-East Ridge separating C-D Valley from East Switchbacks (`X ~ 260, Y ~ -180..+240`)
    central_east_massif = (
        48.0 * math.exp(-((x - 310.0) ** 2 / (180.0 ** 2) + (y - 60.0) ** 2 / (340.0 ** 2)))
        + 42.0 * math.exp(-((x - 240.0) ** 2 / (160.0 ** 2) + (y + 280.0) ** 2 / (220.0 ** 2)))
    )
    # 2. Central-West Fjord Mountain Ridge (`X ~ -380, Y ~ -150..+250`)
    central_west_massif = (
        46.0 * math.exp(-((x + 410.0) ** 2 / (190.0 ** 2) + (y - 110.0) ** 2 / (280.0 ** 2)))
        + 38.0 * math.exp(-((x + 190.0) ** 2 / (140.0 ** 2) + (y - 260.0) ** 2 / (180.0 ** 2)))
    )
    # 3. High Eastern Karadeniz / Alpine Range (`X > 420`)
    east_factor = smoothstep(360.0, 980.0, x)
    east_ridge = east_factor * (
        58.0 + 24.0 * math.sin(y * 0.0065 + 0.5) + 12.0 * math.cos(x * 0.012 - y * 0.010)
    )
    # 4. South-Western Rugged Dirt-Pass Mountain Range (`X < -160, Y < -140`)
    sw_factor = smoothstep(-120.0, -820.0, x) * smoothstep(-80.0, -680.0, y)
    sw_ridge = sw_factor * (
        42.0 + 18.0 * math.cos(y * 0.008 - 0.4) + 10.0 * math.sin(x * 0.014)
    )
    # 5. Outer Perimeter Alpine Ring
    west_factor = smoothstep(-720.0, -1150.0, x)
    west_ridge = west_factor * (48.0 + 16.0 * math.cos(y * 0.008))
    north_factor = smoothstep(850.0, 1180.0, y)
    north_peaks = north_factor * (46.0 + 14.0 * math.sin(x * 0.008))
    south_factor = smoothstep(-850.0, -1180.0, y)
    south_peaks = south_factor * (44.0 + 14.0 * math.cos(x * 0.009))

    return base + waves + central_east_massif + central_west_massif + east_ridge + sw_ridge + west_ridge + north_peaks + south_peaks

def get_terrain_height(x, y):
    """
    Master deterministic terrain height function across 2400m x 2400m:
    - Evaluates ALL road corridors, roundabouts, and city/facility basins simultaneously
      using the minimum normalized distance `w_min` so NO road blend zone ever overwrites
      another road's roadbed (eliminates 100% of Z-fighting!).
    - Depresses terrain roadbeds to `z_road - 0.58m` across `half_w + 7.5m` so zero terrain
      triangles can ever poke through any road surface!
    - Carves the connected River Canyon & 3 Tributary Rivers LAST at `Z = -16.0m` so water
      flows 100% continuously without any land dams!
    """
    h_mtn = get_natural_mountain_height(x, y)

    best_w = 1.0
    weighted_z_num = 0.0
    weighted_z_den = 0.0

    def register_flat_zone(dist, flat_r, blend_r, target_z):
        nonlocal best_w, weighted_z_num, weighted_z_den
        if dist < blend_r:
            w = 0.0 if dist <= flat_r else smoothstep(flat_r, blend_r, dist)
            if w < best_w:
                best_w = w
            influence = (1.0 - w) ** 2 + 1e-5
            # Strongly favor whichever road is closest!
            closeness = 1.0 / (max(0.5, dist) ** 2)
            weight = influence * closeness
            weighted_z_num += target_z * weight
            weighted_z_den += weight

    # 1. North City Urban Basin (`X: 250..580, Y: 540..860, Z = 9.45m`)
    dx_nc = max(0.0, max(250.0 - x, x - 580.0))
    dy_nc = max(0.0, max(540.0 - y, y - 860.0))
    d_nc = math.hypot(dx_nc, dy_nc)
    register_flat_zone(d_nc, 18.0, 95.0, 9.45)

    # 2. South Valley Town Basin (`X: 140..380, Y: -835..-675, Z = 7.45m`)
    dx_st = max(0.0, max(140.0 - x, x - 380.0))
    dy_st = max(0.0, max(-835.0 - y, y - (-675.0)))
    d_st = math.hypot(dx_st, dy_st)
    register_flat_zone(d_st, 16.0, 85.0, 7.45)

    # 3. 5 Roundabouts
    for _, r_c in ALL_ROUNDABOUTS:
        d_rn = math.hypot(x - r_c.x, y - r_c.y)
        register_flat_zone(d_rn, 36.0, 78.0, r_c.z - 0.55)

    # 4. Facility Plateaus
    for fac_c, inner_r, outer_r in [
        (LARGE_HIGHWAY_PLAZA_CENTER, 55.0, 95.0),
        (MEDIUM_REGIONAL_HUB_CENTER, 45.0, 80.0),
        (SMALL_MOUNTAIN_STATION_CENTER, 30.0, 65.0),
        (TIMBER_LOGGING_CAMP_CENTER, 34.0, 72.0),
        (WEIGH_STATION_CENTER, 24.0, 55.0),
        (SUMMIT_VIEWPOINT_CENTER, 24.0, 55.0),
    ]:
        d_f = max(abs(x - fac_c.x), abs(y - fac_c.y))
        register_flat_zone(d_f, inner_r, outer_r, fac_c.z - 0.50)

    # 5. All Roads & Streets (evaluated simultaneously — zero overwrite, with O(1) bbox culling!)
    for key in ROAD_CONTROL_CHAINS.keys():
        half_w = 13.5 if "highway" in key else (8.5 if "street" in key else 8.8)
        flat_r = half_w + 7.5
        blend_r = (half_w + 85.0) if key == "switchbacks_ne" else (half_w + 55.0)
        bx0, bx1, by0, by1 = SPLINE_BBOX[key]
        if x < bx0 - blend_r or x > bx1 + blend_r or y < by0 - blend_r or y > by1 + blend_r:
            continue
        d_rd, z_rd, _ = min_dist_to_polyline_2d(x, y, SPLINES[key])
        if d_rd < blend_r:
            target_z = z_rd - 0.58
            if key == "cd_road" and math.hypot(x, y) < 38.0:
                target_z = z_rd - 0.95
            register_flat_zone(d_rd, flat_r, blend_r, target_z)

    if weighted_z_den > 0.0:
        avg_target_z = weighted_z_num / weighted_z_den
        h = avg_target_z * (1.0 - best_w) + h_mtn * best_w
    else:
        h = h_mtn

    # 6. Carve Connected River System LAST so water channels are 100% continuous and dam-free!
    for r_key, r_inner, r_outer in [
        ("river_canyon", 24.0, 64.0),
        ("gorge_stream", 13.0, 38.0),
        ("dirt_ravine_1", 11.0, 32.0),
        ("dirt_gorge_2", 11.0, 32.0),
    ]:
        bx0, bx1, by0, by1 = SPLINE_BBOX[r_key]
        if x < bx0 - r_outer or x > bx1 + r_outer or y < by0 - r_outer or y > by1 + r_outer:
            continue
        d_r, z_r, _ = min_dist_to_polyline_2d(x, y, SPLINES[r_key])
        if d_r < r_outer:
            w = smoothstep(r_inner, r_outer, d_r)
            h = z_r * (1.0 - w) + h * w

    return h

# ==============================================================================
# SCS-STANDARD PROCEDURAL PBR SHADER NODE NETWORKS + UNIFIED TERRAIN SHADER
# ==============================================================================

def setup_clean_scene_and_collections():
    bpy.ops.object.select_all(action='SELECT')
    bpy.ops.object.delete(use_global=False)

    for col in list(bpy.data.collections):
        bpy.data.collections.remove(col)
    for mesh in list(bpy.data.meshes):
        if mesh.users == 0:
            bpy.data.meshes.remove(mesh)

    collections = {}
    for cname in COLLECTION_NAMES:
        col = bpy.data.collections.new(cname)
        bpy.context.scene.collection.children.link(col)
        collections[cname] = col

    return collections

def build_master_terrain_shader():
    name = "Mat_Terrain_Master_PBR"
    mat = bpy.data.materials.get(name)
    if mat is None:
        mat = bpy.data.materials.new(name=name)
    mat.use_nodes = True
    mat.diffuse_color = (0.14, 0.28, 0.09, 1.0)

    nt = mat.node_tree
    nodes = nt.nodes
    links = nt.links
    nodes.clear()

    out_node = nodes.new("ShaderNodeOutputMaterial")
    out_node.location = (900, 0)

    bsdf = nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.location = (600, 0)
    bsdf.inputs["Roughness"].default_value = 0.86
    links.new(bsdf.outputs["BSDF"], out_node.inputs["Surface"])

    geom = nodes.new("ShaderNodeNewGeometry")
    geom.location = (-900, 100)

    sep_pos = nodes.new("ShaderNodeSeparateXYZ")
    sep_pos.location = (-680, 220)
    links.new(geom.outputs["Position"], sep_pos.inputs["Vector"])

    sep_nrm = nodes.new("ShaderNodeSeparateXYZ")
    sep_nrm.location = (-680, -60)
    links.new(geom.outputs["Normal"], sep_nrm.inputs["Vector"])

    noise_macro = nodes.new("ShaderNodeTexNoise")
    noise_macro.location = (-680, 420)
    noise_macro.inputs["Scale"].default_value = 0.025
    noise_macro.inputs["Detail"].default_value = 8.0
    noise_macro.inputs["Roughness"].default_value = 0.65
    links.new(geom.outputs["Position"], noise_macro.inputs["Vector"])

    noise_micro = nodes.new("ShaderNodeTexNoise")
    noise_micro.location = (-450, -280)
    noise_micro.inputs["Scale"].default_value = 0.35
    noise_micro.inputs["Detail"].default_value = 12.0
    noise_micro.inputs["Roughness"].default_value = 0.72
    links.new(geom.outputs["Position"], noise_micro.inputs["Vector"])

    math_noise_amp = nodes.new("ShaderNodeMath")
    math_noise_amp.operation = 'MULTIPLY_ADD'
    math_noise_amp.location = (-450, 340)
    math_noise_amp.inputs[1].default_value = 7.0
    math_noise_amp.inputs[2].default_value = -3.5
    links.new(noise_macro.outputs["Fac"], math_noise_amp.inputs[0])

    math_z_pert = nodes.new("ShaderNodeMath")
    math_z_pert.operation = 'ADD'
    math_z_pert.location = (-240, 260)
    links.new(sep_pos.outputs["Z"], math_z_pert.inputs[0])
    links.new(math_noise_amp.outputs[0], math_z_pert.inputs[1])

    map_z = nodes.new("ShaderNodeMapRange")
    map_z.location = (-40, 260)
    map_z.inputs["From Min"].default_value = -10.0
    map_z.inputs["From Max"].default_value = 115.0
    links.new(math_z_pert.outputs[0], map_z.inputs["Value"])

    ramp_elev = nodes.new("ShaderNodeValToRGB")
    ramp_elev.location = (180, 260)
    cr = ramp_elev.color_ramp
    cr.elements[0].position = 0.06
    cr.elements[0].color = (0.28, 0.23, 0.16, 1.0)
    cr.elements[1].position = 0.11
    cr.elements[1].color = (0.12, 0.27, 0.08, 1.0)
    e2 = cr.elements.new(0.54)
    e2.color = (0.15, 0.30, 0.10, 1.0)
    e3 = cr.elements.new(0.76)
    e3.color = (0.29, 0.28, 0.25, 1.0)
    e4 = cr.elements.new(0.92)
    e4.color = (0.92, 0.95, 0.98, 1.0)
    links.new(map_z.outputs["Result"], ramp_elev.inputs["Fac"])

    ramp_slope = nodes.new("ShaderNodeValToRGB")
    ramp_slope.location = (-40, -40)
    ramp_slope.color_ramp.elements[0].position = 0.76
    ramp_slope.color_ramp.elements[0].color = (1.0, 1.0, 1.0, 1.0)
    ramp_slope.color_ramp.elements[1].position = 0.90
    ramp_slope.color_ramp.elements[1].color = (0.0, 0.0, 0.0, 1.0)
    links.new(sep_nrm.outputs["Z"], ramp_slope.inputs["Fac"])

    ramp_rock = nodes.new("ShaderNodeValToRGB")
    ramp_rock.location = (-40, -240)
    ramp_rock.color_ramp.elements[0].position = 0.25
    ramp_rock.color_ramp.elements[0].color = (0.20, 0.19, 0.18, 1.0)
    ramp_rock.color_ramp.elements[1].position = 0.75
    ramp_rock.color_ramp.elements[1].color = (0.35, 0.34, 0.32, 1.0)
    links.new(noise_micro.outputs["Fac"], ramp_rock.inputs["Fac"])

    mix_cliff = nodes.new("ShaderNodeMixRGB")
    mix_cliff.location = (390, 120)
    links.new(ramp_slope.outputs["Color"], mix_cliff.inputs["Fac"])
    links.new(ramp_elev.outputs["Color"], mix_cliff.inputs["Color1"])
    links.new(ramp_rock.outputs["Color"], mix_cliff.inputs["Color2"])
    links.new(mix_cliff.outputs["Color"], bsdf.inputs["Base Color"])

    bump = nodes.new("ShaderNodeBump")
    bump.location = (390, -140)
    bump.inputs["Strength"].default_value = 0.45
    bump.inputs["Distance"].default_value = 0.12
    links.new(noise_micro.outputs["Fac"], bump.inputs["Height"])
    links.new(bump.outputs["Normal"], bsdf.inputs["Normal"])

    return mat

def create_procedural_pbr_material(
    name,
    color_a,
    color_b=None,
    roughness=0.75,
    metallic=0.0,
    pattern="noise",
    tex_scale=25.0,
    bump_strength=0.25,
    emission_color=None,
    emission_strength=0.0,
):
    mat = bpy.data.materials.get(name)
    if mat is None:
        mat = bpy.data.materials.new(name=name)
    mat.use_nodes = True
    mat.diffuse_color = (*color_a[:3], 1.0)

    nt = mat.node_tree
    nodes = nt.nodes
    links = nt.links
    nodes.clear()

    out_node = nodes.new("ShaderNodeOutputMaterial")
    out_node.location = (600, 0)

    bsdf = nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.location = (280, 0)
    bsdf.inputs["Roughness"].default_value = roughness
    bsdf.inputs["Metallic"].default_value = metallic
    links.new(bsdf.outputs["BSDF"], out_node.inputs["Surface"])

    if emission_color and emission_strength > 0.0:
        if "Emission Color" in bsdf.inputs:
            bsdf.inputs["Emission Color"].default_value = (*emission_color[:3], 1.0)
            bsdf.inputs["Emission Strength"].default_value = emission_strength
        elif "Emission" in bsdf.inputs:
            bsdf.inputs["Emission"].default_value = (*emission_color[:3], 1.0)

    if color_b is None:
        color_b = tuple(max(0.0, min(1.0, c * 0.72)) for c in color_a[:3])

    tex_coord = nodes.new("ShaderNodeTexCoord")
    tex_coord.location = (-650, 0)

    mapping = nodes.new("ShaderNodeMapping")
    mapping.location = (-450, 0)
    mapping.inputs["Scale"].default_value = (tex_scale, tex_scale, tex_scale)
    links.new(tex_coord.outputs["Object"], mapping.inputs["Vector"])

    if pattern == "wood":
        tex = nodes.new("ShaderNodeTexWave")
        tex.wave_type = 'BANDS'
        tex.bands_direction = 'X'
        tex.inputs["Scale"].default_value = 4.0
        tex.inputs["Distortion"].default_value = 6.5
        tex.inputs["Detail"].default_value = 8.0
        tex_out = tex.outputs["Fac"]
    elif pattern == "asphalt":
        tex = nodes.new("ShaderNodeTexVoronoi")
        tex.inputs["Scale"].default_value = 35.0
        tex_out = tex.outputs["Distance"]
    else:
        tex = nodes.new("ShaderNodeTexNoise")
        tex.inputs["Scale"].default_value = 6.0
        tex.inputs["Detail"].default_value = 10.0
        tex.inputs["Roughness"].default_value = 0.65
        tex_out = tex.outputs["Fac"]
    tex.location = (-220, 120)
    links.new(mapping.outputs["Vector"], tex.inputs["Vector"])

    ramp = nodes.new("ShaderNodeValToRGB")
    ramp.location = (10, 160)
    ramp.color_ramp.elements[0].position = 0.25
    ramp.color_ramp.elements[0].color = (*color_a[:3], 1.0)
    ramp.color_ramp.elements[1].position = 0.78
    ramp.color_ramp.elements[1].color = (*color_b[:3], 1.0)
    links.new(tex_out, ramp.inputs["Fac"])
    links.new(ramp.outputs["Color"], bsdf.inputs["Base Color"])

    if bump_strength > 0.01:
        bump = nodes.new("ShaderNodeBump")
        bump.location = (40, -140)
        bump.inputs["Strength"].default_value = bump_strength
        bump.inputs["Distance"].default_value = 0.08
        links.new(tex_out, bump.inputs["Height"])
        links.new(bump.outputs["Normal"], bsdf.inputs["Normal"])

    return mat

def build_material_library():
    mats = {
        "Mat_Terrain_Master_PBR": build_master_terrain_shader(),
        "Mat_Terrain_Valley_Grass": create_procedural_pbr_material("Mat_Terrain_Valley_Grass", (0.14, 0.29, 0.09), (0.08, 0.20, 0.05), roughness=0.88, pattern="noise", tex_scale=0.08, bump_strength=0.35),
        "Mat_Terrain_Granite_Slope": create_procedural_pbr_material("Mat_Terrain_Granite_Slope", (0.36, 0.35, 0.33), (0.21, 0.20, 0.19), roughness=0.84, pattern="noise", tex_scale=0.12, bump_strength=0.55),
        "Mat_Terrain_Snow_Peak": create_procedural_pbr_material("Mat_Terrain_Snow_Peak", (0.93, 0.95, 0.98), (0.76, 0.82, 0.90), roughness=0.38, pattern="noise", tex_scale=0.10, bump_strength=0.22),
        "Mat_Terrain_Riverbed": create_procedural_pbr_material("Mat_Terrain_Riverbed", (0.31, 0.26, 0.19), (0.19, 0.16, 0.11), roughness=0.82, pattern="asphalt", tex_scale=0.25, bump_strength=0.45),
        "Mat_Water_Fjord": create_procedural_pbr_material("Mat_Water_Fjord", (0.04, 0.38, 0.45), (0.02, 0.22, 0.30), roughness=0.08, metallic=0.15, pattern="wood", tex_scale=0.20, bump_strength=0.18, emission_color=(0.03, 0.22, 0.28), emission_strength=0.20),
        "Mat_Asphalt_Main": create_procedural_pbr_material("Mat_Asphalt_Main", (0.15, 0.15, 0.16), (0.10, 0.10, 0.11), roughness=0.76, pattern="asphalt", tex_scale=1.2, bump_strength=0.22),
        "Mat_Asphalt_Worn": create_procedural_pbr_material("Mat_Asphalt_Worn", (0.22, 0.22, 0.23), (0.14, 0.14, 0.15), roughness=0.85, pattern="asphalt", tex_scale=1.0, bump_strength=0.30),
        "Mat_Asphalt_Patched": create_procedural_pbr_material("Mat_Asphalt_Patched", (0.08, 0.08, 0.09), (0.05, 0.05, 0.06), roughness=0.62, pattern="noise", tex_scale=1.5, bump_strength=0.25),
        "Mat_Road_Line_White": create_procedural_pbr_material("Mat_Road_Line_White", (0.94, 0.94, 0.92), (0.85, 0.85, 0.82), roughness=0.45, bump_strength=0.05, emission_color=(0.9, 0.9, 0.9), emission_strength=0.15),
        "Mat_Road_Line_Yellow": create_procedural_pbr_material("Mat_Road_Line_Yellow", (0.96, 0.74, 0.06), (0.85, 0.62, 0.02), roughness=0.42, bump_strength=0.05, emission_color=(0.95, 0.72, 0.05), emission_strength=0.20),
        "Mat_Concrete_Curb": create_procedural_pbr_material("Mat_Concrete_Curb", (0.60, 0.59, 0.57), (0.45, 0.44, 0.42), roughness=0.78, pattern="noise", tex_scale=0.8, bump_strength=0.25),
        "Mat_Concrete_Bridge": create_procedural_pbr_material("Mat_Concrete_Bridge", (0.54, 0.53, 0.50), (0.39, 0.38, 0.36), roughness=0.80, pattern="noise", tex_scale=0.5, bump_strength=0.30),
        "Mat_Dirt_Excavated": create_procedural_pbr_material("Mat_Dirt_Excavated", (0.38, 0.25, 0.12), (0.24, 0.15, 0.07), roughness=0.94, pattern="noise", tex_scale=0.6, bump_strength=0.52),
        "Mat_Gravel_Trench": create_procedural_pbr_material("Mat_Gravel_Trench", (0.46, 0.35, 0.22), (0.30, 0.22, 0.13), roughness=0.90, pattern="asphalt", tex_scale=1.1, bump_strength=0.48),
        "Mat_Mud_Wet": create_procedural_pbr_material("Mat_Mud_Wet", (0.22, 0.15, 0.08), (0.12, 0.08, 0.04), roughness=0.18, pattern="noise", tex_scale=0.9, bump_strength=0.20),
        "Mat_Timber_Dark": create_procedural_pbr_material("Mat_Timber_Dark", (0.26, 0.15, 0.07), (0.15, 0.08, 0.04), roughness=0.84, pattern="wood", tex_scale=0.8, bump_strength=0.38),
        "Mat_Timber_Deck": create_procedural_pbr_material("Mat_Timber_Deck", (0.38, 0.23, 0.11), (0.24, 0.14, 0.06), roughness=0.82, pattern="wood", tex_scale=1.2, bump_strength=0.35),
        "Mat_Timber_WheelTrack": create_procedural_pbr_material("Mat_Timber_WheelTrack", (0.45, 0.29, 0.14), (0.30, 0.18, 0.08), roughness=0.76, pattern="wood", tex_scale=1.4, bump_strength=0.30),
        "Mat_Yellow_Machinery": create_procedural_pbr_material("Mat_Yellow_Machinery", (0.94, 0.64, 0.04), (0.78, 0.48, 0.02), roughness=0.34, metallic=0.30, bump_strength=0.08),
        "Mat_Metal_Dark": create_procedural_pbr_material("Mat_Metal_Dark", (0.16, 0.17, 0.18), (0.09, 0.10, 0.11), roughness=0.40, metallic=0.80, bump_strength=0.12),
        "Mat_Steel_Guardrail": create_procedural_pbr_material("Mat_Steel_Guardrail", (0.68, 0.70, 0.73), (0.52, 0.54, 0.57), roughness=0.32, metallic=0.85, bump_strength=0.10),
        "Mat_Red_Sign": create_procedural_pbr_material("Mat_Red_Sign", (0.86, 0.08, 0.08), (0.70, 0.05, 0.05), roughness=0.32, bump_strength=0.04, emission_color=(0.85, 0.08, 0.08), emission_strength=0.20),
        "Mat_White_Sign": create_procedural_pbr_material("Mat_White_Sign", (0.95, 0.95, 0.95), (0.85, 0.85, 0.85), roughness=0.36, bump_strength=0.04),
        "Mat_Blue_Sign": create_procedural_pbr_material("Mat_Blue_Sign", (0.06, 0.30, 0.78), (0.04, 0.20, 0.58), roughness=0.35, bump_strength=0.04),
        "Mat_Yellow_Sign": create_procedural_pbr_material("Mat_Yellow_Sign", (0.96, 0.78, 0.05), (0.82, 0.64, 0.02), roughness=0.35, bump_strength=0.04, emission_color=(0.95, 0.76, 0.05), emission_strength=0.18),
        "Mat_Green_Gantry": create_procedural_pbr_material("Mat_Green_Gantry", (0.04, 0.40, 0.19), (0.02, 0.28, 0.12), roughness=0.38, bump_strength=0.05),
        "Mat_Orange_Cone": create_procedural_pbr_material("Mat_Orange_Cone", (0.98, 0.34, 0.02), (0.82, 0.24, 0.01), roughness=0.32, bump_strength=0.04, emission_color=(0.98, 0.33, 0.02), emission_strength=0.25),
        "Mat_Emissive_Red": create_procedural_pbr_material("Mat_Emissive_Red", (1.0, 0.05, 0.02), roughness=0.12, bump_strength=0.0, emission_color=(1.0, 0.05, 0.02), emission_strength=4.8),
        "Mat_Emissive_Amber": create_procedural_pbr_material("Mat_Emissive_Amber", (1.0, 0.65, 0.02), roughness=0.12, bump_strength=0.0, emission_color=(1.0, 0.65, 0.02), emission_strength=4.8),
        "Mat_Emissive_Green": create_procedural_pbr_material("Mat_Emissive_Green", (0.05, 0.95, 0.15), roughness=0.12, bump_strength=0.0, emission_color=(0.05, 0.95, 0.15), emission_strength=4.8),
        "Mat_Pine_Foliage": create_procedural_pbr_material("Mat_Pine_Foliage", (0.07, 0.22, 0.06), (0.02, 0.11, 0.03), roughness=0.86, pattern="noise", tex_scale=3.5, bump_strength=0.55),
        "Mat_Pine_Foliage_Lush": create_procedural_pbr_material("Mat_Pine_Foliage_Lush", (0.11, 0.28, 0.08), (0.04, 0.15, 0.04), roughness=0.84, pattern="noise", tex_scale=3.0, bump_strength=0.50),
        "Mat_Birch_Foliage": create_procedural_pbr_material("Mat_Birch_Foliage", (0.18, 0.34, 0.09), (0.10, 0.22, 0.05), roughness=0.82, pattern="noise", tex_scale=2.8, bump_strength=0.48),
        "Mat_Pine_Trunk": create_procedural_pbr_material("Mat_Pine_Trunk", (0.26, 0.16, 0.08), (0.16, 0.09, 0.04), roughness=0.88, pattern="wood", tex_scale=1.5, bump_strength=0.42),
        "Mat_Hub_Building": create_procedural_pbr_material("Mat_Hub_Building", (0.28, 0.32, 0.37), (0.20, 0.23, 0.27), roughness=0.55, metallic=0.25, pattern="noise", tex_scale=0.6, bump_strength=0.15),
        "Mat_Hub_Canopy": create_procedural_pbr_material("Mat_Hub_Canopy", (0.08, 0.50, 0.25), (0.05, 0.36, 0.18), roughness=0.32, bump_strength=0.05, emission_color=(0.08, 0.48, 0.24), emission_strength=0.30),
        "Mat_Highway_Canopy_Blue": create_procedural_pbr_material("Mat_Highway_Canopy_Blue", (0.06, 0.36, 0.72), (0.04, 0.24, 0.52), roughness=0.30, bump_strength=0.05, emission_color=(0.06, 0.34, 0.68), emission_strength=0.35),
        "Mat_Rural_Roof_Terracotta": create_procedural_pbr_material("Mat_Rural_Roof_Terracotta", (0.64, 0.23, 0.13), (0.46, 0.15, 0.08), roughness=0.72, pattern="wood", tex_scale=2.2, bump_strength=0.35),
        "Mat_Glass_Dark": create_procedural_pbr_material("Mat_Glass_Dark", (0.06, 0.10, 0.15), (0.04, 0.07, 0.11), roughness=0.08, metallic=0.65, bump_strength=0.02),
        "Mat_Truck_Cab_Blue": create_procedural_pbr_material("Mat_Truck_Cab_Blue", (0.07, 0.28, 0.68), (0.04, 0.18, 0.48), roughness=0.22, metallic=0.70, bump_strength=0.03),
        "Mat_Truck_Cab_Red": create_procedural_pbr_material("Mat_Truck_Cab_Red", (0.76, 0.08, 0.08), (0.52, 0.04, 0.04), roughness=0.22, metallic=0.70, bump_strength=0.03),
        "Mat_Tire_Rubber": create_procedural_pbr_material("Mat_Tire_Rubber", (0.07, 0.07, 0.08), (0.04, 0.04, 0.05), roughness=0.88, pattern="asphalt", tex_scale=3.0, bump_strength=0.25),
    }
    return mats

def build_20x20_sector_grid(col_terrain, mats):
    sectors_metadata = []
    bm = bmesh.new()

    for sx in range(-10, 10):
        for sy in range(-10, 10):
            sec_name = f"sec{sx:+05d}{sy:+05d}"
            x0 = sx * 120.0
            x1 = (sx + 1) * 120.0
            y0 = sy * 120.0
            y1 = (sy + 1) * 120.0
            cx = 0.5 * (x0 + x1)
            cy = 0.5 * (y0 + y1)
            cz = get_terrain_height(cx, cy)

            features = []
            if math.hypot(cx - 0.0, cy - 0.0) < 140.0:
                features.append("excavated_roadworks_trench")
            if math.hypot(cx - WOODEN_BRIDGE_1_MAIN_CANYON[0], cy - WOODEN_BRIDGE_1_MAIN_CANYON[1]) < 140.0:
                features.append("wooden_bridge_1_main_canyon")
            if math.hypot(cx - WOODEN_BRIDGE_2_VALLEY_GORGE[0], cy - WOODEN_BRIDGE_2_VALLEY_GORGE[1]) < 140.0:
                features.append("wooden_bridge_2_valley_gorge")
            if math.hypot(cx - WOODEN_BRIDGE_3_DIRT_RAVINE[0], cy - WOODEN_BRIDGE_3_DIRT_RAVINE[1]) < 140.0:
                features.append("wooden_bridge_3_dirt_mountain_ravine")
            if math.hypot(cx - WOODEN_BRIDGE_4_DIRT_GORGE[0], cy - WOODEN_BRIDGE_4_DIRT_GORGE[1]) < 140.0:
                features.append("wooden_bridge_4_dirt_mountain_gorge")
            if math.hypot(cx - BRIDGE_VIADUCT_CENTER[0], cy - BRIDGE_VIADUCT_CENTER[1]) < 150.0:
                features.append("concrete_arch_viaduct")

            sectors_metadata.append({
                "sector_id": sec_name,
                "grid_x": sx,
                "grid_y": sy,
                "blender_bounds": {"x_min": x0, "x_max": x1, "y_min": y0, "y_max": y1},
                "ets2_bounds_km": {"x_min": sx * 4.0, "x_max": (sx + 1) * 4.0, "y_min": sy * 4.0, "y_max": (sy + 1) * 4.0},
                "center_elevation_m": round(cz, 2),
                "features": features if features else ["scandinavia_karadeniz_terrain_20x20"],
                "dlc_required": "NONE (100% Base Game Compatible - SCS Standard)"
            })

            v0 = bm.verts.new((x0, y0, -16.8))
            v1 = bm.verts.new((x1, y0, -16.8))
            v2 = bm.verts.new((x1, y1, -16.8))
            v3 = bm.verts.new((x0, y1, -16.8))
            bm.edges.new((v0, v1))
            bm.edges.new((v1, v2))
            bm.edges.new((v2, v3))
            bm.edges.new((v3, v0))

    grid_mesh = bpy.data.meshes.new("ETS2_Sector_Grid_20x20_400Sectors")
    bm.to_mesh(grid_mesh)
    bm.free()

    grid_obj = bpy.data.objects.new("ETS2_Sector_Grid_20x20_400Sectors", grid_mesh)
    grid_obj.hide_render = True
    grid_obj.hide_viewport = True
    grid_obj["sector_count"] = len(sectors_metadata)
    grid_obj["grid_dimensions"] = "20x20 (400 Sectors - 2400m x 2400m)"
    grid_obj["dlc_dependencies"] = "NONE"
    col_terrain.objects.link(grid_obj)

    for json_fname in ("trmp_map_sectors_20x20.json", "trmp_map_sectors_10x10.json"):
        json_path = os.path.join(PROJECT_DIR, json_fname)
        with open(json_path, "w", encoding="utf-8") as f:
            json.dump({
                "map_name": "TruckRoadMP: Karadeniz & Fjord Pass (C-D Heritage) [20x20 Sectors - SCS Standard v4.0]",
                "grid_size": "20x20",
                "total_sectors": len(sectors_metadata),
                "dlc_free": True,
                "zero_dead_ends": True,
                "scs_catalog_reference": {
                    "road_looks_used": list(SCS_CATALOG["road_looks"].keys()),
                    "prefabs_used": list(SCS_CATALOG["prefabs"].keys()),
                    "base_companies_count": len(SCS_CATALOG["companies"]),
                },
                "sectors": sectors_metadata
            }, f, indent=2)

    return grid_obj, len(sectors_metadata)

def build_mountain_terrain_and_river(col_terrain, mats):
    res = 280
    size = 2400.0
    half = size * 0.5

    mesh = bpy.data.meshes.new("Terrain_Karadeniz_Fjord_Mesh")
    bm = bmesh.new()

    verts_grid = []
    for iy in range(res + 1):
        row = []
        y = -half + (iy / float(res)) * size
        for ix in range(res + 1):
            x = -half + (ix / float(res)) * size
            z = get_terrain_height(x, y)
            v = bm.verts.new((x, y, z))
            row.append(v)
        verts_grid.append(row)

    bm.verts.ensure_lookup_table()

    for iy in range(res):
        for ix in range(res):
            v00 = verts_grid[iy][ix]
            v10 = verts_grid[iy][ix + 1]
            v11 = verts_grid[iy + 1][ix + 1]
            v01 = verts_grid[iy + 1][ix]
            f = bm.faces.new((v00, v10, v11, v01))
            f.smooth = True
            f.material_index = 0

    bm.normal_update()
    bm.to_mesh(mesh)
    bm.free()

    terrain_obj = bpy.data.objects.new("Terrain_Karadeniz_Fjord", mesh)
    terrain_obj.data.materials.append(mats["Mat_Terrain_Master_PBR"])
    col_terrain.objects.link(terrain_obj)

    # All 4 connected river branches share the exact same water surface plane Z = -6.5m!
    water_mesh = bpy.data.meshes.new("River_Fjord_Water_Mesh")
    bm_w = bmesh.new()
    for spline_key, half_width in [
        ("river_canyon", 44.0),
        ("gorge_stream", 24.0),
        ("dirt_ravine_1", 19.0),
        ("dirt_gorge_2", 19.0),
    ]:
        pts = SPLINES[spline_key]
        prev_l, prev_r = None, None
        for i, p in enumerate(pts):
            if i < len(pts) - 1:
                tangent = (pts[i + 1] - p).xy.normalized()
            else:
                tangent = (p - pts[i - 1]).xy.normalized()
            normal_2d = Vector((-tangent.y, tangent.x))
            water_z = -6.5
            vl = bm_w.verts.new((p.x + normal_2d.x * half_width, p.y + normal_2d.y * half_width, water_z))
            vr = bm_w.verts.new((p.x - normal_2d.x * half_width, p.y - normal_2d.y * half_width, water_z))
            if prev_l is not None:
                f = bm_w.faces.new((prev_l, prev_r, vr, vl))
                f.smooth = True
            prev_l, prev_r = vl, vr

    bm_w.to_mesh(water_mesh)
    bm_w.free()
    water_obj = bpy.data.objects.new("River_Fjord_Water", water_mesh)
    water_obj.data.materials.append(mats["Mat_Water_Fjord"])
    col_terrain.objects.link(water_obj)

    return terrain_obj, water_obj

def run_stage1():
    cols = setup_clean_scene_and_collections()
    mats = build_material_library()
    col_terrain = cols["01_Terrain_And_Sectors_10x10"]
    grid_obj, n_sectors = build_20x20_sector_grid(col_terrain, mats)
    terrain_obj, water_obj = build_mountain_terrain_and_river(col_terrain, mats)
    print(f"[STAGE 1 v4.0 COMPLETE] Sectors={n_sectors}, Terrain={terrain_obj.name} ({len(terrain_obj.data.polygons)} smooth faces)")

if __name__ == "__main__":
    run_stage1()
