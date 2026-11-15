# Official SCS Asset & Zero-DLC Catalog Report (`scs_verified_catalog.json`)

- **ETS2 Game Data Version**: `1.59.1.3` (`europe-version.txt`)
- **Output Catalog**: [`scs_verified_catalog.json`](file:///d:/TruckRoadMP/map_compiler/data/scs_verified_catalog.json) (`28,066,864` bytes / `26.77 MB`)
- **Builder Script**: [`catalog_builder.py`](file:///d:/TruckRoadMP/map_compiler/catalog_builder.py) (`56,725` bytes)
- **Archive Reader**: [`hashfs_v2.py`](file:///d:/TruckRoadMP/map_compiler/hashfs_v2.py) (`13,803` bytes)
- **Local Base Archives Mounted (Zero DLC)**: `def.scs`, `base.scs`, `base_share.scs`, `base_map.scs`, `base_vehicle.scs` (`dlc_archives_mounted: []`)

---

## 1. Zero-DLC Policy & Transitive Verification Methodology

Inspection of the read-only `ETS2MAP` JSON datasets (`C:\Users\demir\Desktop\lazım olursa\ETS2MAP\ETS2MAP\`) revealed that `europe-models.json` and `europe-signs.json` do **not** store a `dlcGuard` field, and `europe-prefabDescriptions.json` leaves `dlcGuard` unset (`0` across all `2,200` entries). Relying solely on a per-record `dlcGuard` filter would leak DLC-only models, signs, or prefabs.

To guarantee **100% base-game compatibility with zero DLC dependencies**, [`catalog_builder.py`](file:///d:/TruckRoadMP/map_compiler/catalog_builder.py) enforces a multi-stage verification pipeline:

1. **Placement Cross-Filtering (`dlcGuard == 0`)**:
   - `europe-roads.json` (`112,492` items) and `europe-prefabs.json` (`30,584` items) are filtered to `dlcGuard == 0` placements only, computing `ets2map_c0_usage_count` vs `ets2map_dlc_usage_count`.
   - `europe-cities.json` (`144` -> `76` cities, `dlcGuard == 0`) and `europe-countries.json` (`36` -> `12` countries) are cross-checked against `def/city/*.sui` and `def/country/*.sui` in `def.scs`.
   - `europe-companyDefs.json` (`159` -> `66` companies) retains only companies placed on `dlcGuard == 0` base-game cities and base-game company prefabs via `prefabUid` joins in `europe-companies.json` (`797` items).
2. **Base-Game `.sii` Whitelisting**:
   - Only base/rework `def/world/*.sii` definition files in `def.scs` (e.g., `road_look.sii`, `road_look.template.sii`, `road_look.template.mod_universal_roads.sii`, `prefab.sii`, `prefab.mod_*_reskin.sii`, `model*.sii`, `building_model*.sii`, `curve_model*.sii`, `railing.sii`, `sign*.sii`, `vegetation*.sii`) are mounted; all `*.dlc_*.sii` definition files are excluded.
3. **Transitive HashFS v2 Asset Chain Verification**:
   - Using `HashFSv2Archive` directly against the five base `.scs` archives (with zero `dlc_*.scs` mounted), every asset is verified end-to-end: `.ppd` / `.pmd` -> `.pmg` (v0x14/v0x15 bounding box extracted from byte offsets `48..72`) -> `.mat` -> `.tobj` (resolving both `/automat/*.mat` absolute `.tobj` paths and relative `/material/road/*.mat` `.tobj` references).
   - **Verification Exclusion Counts**:
     - `road_looks`: `0` failures (`220` verified out of `335` raw ETS2MAP road looks)
     - `prefabs`: `0` failures (`1,535` verified out of `2,200` raw ETS2MAP prefab descriptions)
     - `scenery_and_models`: `0` failures (`7,649` verified across `model`, `curve_model`, `building_model`, `railing`)
     - `ets2map_buildings`: `784` excluded (not in allowed base `.sii` or missing `.pmd`; `868` verified out of `1,652` raw)
     - `vegetation_models`: `1` excluded (`2,709` verified)
     - `signs`: `0` failures (`6,237` `def_signs` verified; `458` out of `508` `ets2map_navigation_signs` verified)
   - Across the entire catalog, `archives_used` resolves exclusively within `['base.scs', 'base_share.scs', 'base_vehicle.scs', 'def.scs']`.

---

## 2. Observed Source & Output Schemas

### 2.1 `ETS2MAP` Raw JSON Schemas (`1.59.1.3`)

| Dataset File | Raw Count | Key Schema |
|---|---:|---|
| `europe-countries.json` | 36 | `token, name, id, x, y, code, fuelPrice, timeZone, timeZoneName, secondaryTimeZones, truckSpeedLimits` |
| `europe-cities.json` | 144 | `token, name, countryToken, population, dlcGuard, x, y, areas` |
| `europe-companyDefs.json` | 159 | `token, name, cityTokens, cargoInTokens, cargoOutTokens, dlcGuard` |
| `europe-roadLooks.json` | 335 | `token, name, lanesLeft, lanesRight, offset, shoulderSpaceLeft, shoulderSpaceRight` |
| `europe-prefabDescriptions.json` | 2,200 | `token, path, nodes, spawnPoints, mapPoints, triggerPoints, navCurves, navNodes, signs, semaphores` |
| `europe-modelDescriptions.json` | 1,652 | `token, path, center, start, end, height` |
| `europe-signDescriptions.json` | 508 | `token, name, modelDesc, category, editable` |
| `europe-roads.json` | 112,492 | `uid, type, x, y, dlcGuard, roadLookToken, startNodeUid, endNodeUid, length` |
| `europe-prefabs.json` | 30,584 | `uid, type, x, y, dlcGuard, token, nodeUids, originNodeIndex` |
| `europe-models.json` | 64,601 | `uid, type, x, y, token, nodeUid, scale` *(no `dlcGuard`)* |
| `europe-signs.json` | 11,408 | `uid, type, x, y, token, nodeUid, textItems` *(no `dlcGuard`)* |
| `europe-companies.json` | 797 | `uid, type, x, y, token, cityToken, prefabUid, nodeUid` |
| `europe-pois.json` | 11,465 | `prefabUid, prefabPath, x, y, type, icon` |
| `europe-triggers.json` | 1,362 | `uid, type, x, y, dlcGuard, actions, nodeUids` |
| `europe-mapAreas.json` | 3,977 | `uid, type, x, y, dlcGuard, nodeUids, color` |
| `europe-dividers.json` | 459 | `uid, type, x, y, scheme, startNodeUid, endNodeUid` |

### 2.2 `def.scs` Definition Schemas (`def/world/*.sii`)

- **`road_look.sii`** (`32` units raw): `name, road_size_left, road_size_right, road_offset, shoulder_size_left, shoulder_size_right, shoulder_space_left, shoulder_space_right, lanes_left[], lanes_right[], center_line_*, inner_line_style, outer_line_style, tex*, shoulder_tex*, trans_tex*, slow_time`.
- **`road_look.template*.sii`** (`262` in `road_look.template.sii`, `41` in `road_look.template.mod_universal_roads.sii`): `name, template_right, template_left, template_repeat, road_offset, shoulder_space_left, shoulder_space_right, lanes_left[], lanes_right[], lane_offsets_left[], lane_offsets_right[], compatible_edges_left[], compatible_edges_right[], add_parts_left/right, invisible, lane_direction, overlay_schemes, variant_names, ui_map_median_width`. Note that template looks omit `road_size_left/right` in `.sii`; physical half-widths are extracted directly from the `.pmg` bounding box (`template_width_left_m` / `template_width_right_m`).
- **`traffic_lane.sii`** (`41` units): `speed_class, rank, traffic_rules[], is_ai_active`.
- **`road_material.sii`** (`32` units): `road_material, kerb, road_material_id` + `.tobj` resolution inside `/material/road/`.

### 2.3 Output Schema (`scs_verified_catalog.json`)

Top-level keys (`11`): `['metadata', 'countries', 'cities', 'companies', 'traffic_lanes', 'road_materials', 'road_looks', 'prefabs', 'models', 'vegetation', 'signs']`.

- `countries` (`list[12]`): `token, name, id, x, y, code, fuelPrice, timeZone, timeZoneName, secondaryTimeZones, truckSpeedLimits, def_sui, verified_in_def`
- `cities` (`list[76]`): `token, name, countryToken, population, dlcGuard, x, y, areas, def_sui, verified_in_def`
- `companies` (`dict`: `.items[66]`, `.by_industry[10]`): `token, name, industry_category, ets2map_c0_placement_count, base_city_tokens, base_prefab_tokens, base_prefab_paths, cargoInTokens, cargoOutTokens, def_dir, verified_base_only`
- `traffic_lanes` (`dict[41]`): `speed_class, rank, traffic_rules, is_ai_active`
- `road_materials` (`list[32]`): `unit, token, path, kerb, tobjs, archive`
- `road_looks` (`dict`: `.items[220]`, `.by_category[9]`): includes `road_size_left`, `road_size_right`, `template_width_left_m`, `template_width_right_m`, `road_offset`, `sii_road_offset_raw`, `ets2map_offset`, `shoulder_size_left/right`, `shoulder_space_left/right`, `lanes_left`, `lanes_right`, `lane_count_left`, `lane_count_right`, `ai_active_lanes_left`, `ai_active_lanes_right`, `ai_active_lane_count`, `is_ai_active`, `is_one_way`, `is_invisible`, `template_right`, `template_left`, `template_pmg_bounds`, `lane_offsets_left/right`, `compatible_edges_left/right`, `archives_used`, `verified_base_chain`
- `prefabs` (`dict`: `.items[1535]`, `.by_category_continental[24]`, `.by_category_uk[13]`): includes `token, path, source_sii, model_desc, prefab_desc, ets2map_c0_usage_count, ets2map_dlc_usage_count, is_uk, has_dlc_prefix, categories, node_count, spawn_point_types, spawn_point_type_names, semaphore_count, trigger_point_count, nav_curve_count, map_point_count, pmg_bbox, nodes, spawnPoints, semaphores, triggerPoints, mapPoints, navCurves, navNodes, signs, archives_used, verified_base_chain`
- `models` (`dict`: `.ets2map_buildings[868]`, `.scenery_and_props[7649]`, `.by_category[10]`)
- `vegetation` (`dict`: `.presets[449]`, `.models[2709]`)
- `signs` (`dict`: `.def_signs[6237]`, `.by_category[11]`, `.ets2map_navigation_signs[458]`)

---

## 3. Verified Asset Counts by Section & Category

| Catalog Section / Category | Verified Count | Notes |
|---|---:|---|
| **Countries** | **12** | `austria, belgium, czech, france, germany, italy, luxembourg, netherlands, poland, slovakia, switzerland, uk` |
| **Cities** | **76** | DE: 22, GB: 18, FR: 8, AT: 6, IT: 5, NL: 4, BE: 3, PL: 3, CH: 3, CZ: 2, L: 1, SK: 1 |
| **Companies** | **66** | Logistics: 9, Manufacturing: 16, Port/Maritime: 10, Agriculture: 6, Construction: 6, Retail: 6, Oil/Chem: 4, Quarry/Concrete: 4, Truck Dealer: 3, Forestry/Sawmill: 2 |
| **Traffic Lanes** | **41** | Defined in `def/world/traffic_lane.sii` |
| **Road Materials** | **32** | Defined in `def/world/road_material.sii` |
| **Road Looks (Total / AI-Active)** | **220 / 155** | `road_look.template.sii`: 164, `road_look.template.mod_universal_roads.sii`: 30, `road_look.sii`: 26 |
| — `level1_motorway_divided` | 24 | Divided 2x2 / 3x3 motorways (`road_offset > 0`) |
| — `level1_motorway_oneway_or_ramp` | 33 | Single-carriageway motorways & on/off ramps (`is_one_way: true`) |
| — `level2_regional_1x1_asphalt` | 30 | Standard 1x1 rural & intercity asphalt |
| — `level2_asymmetric_passing` | 9 | 2+1 / 1+2 / 2+3 climbing & passing lanes |
| — `level3_city_boulevard_2x2_plus` | 39 | Urban 2x2 / one-way multi-lane / tram corridors |
| — `level4_narrow_urban_1lane` | 13 | Narrow streets, one-way alleys, gas access roads |
| — `level4_unpaved_dirt_ai_active` | 3 | Dirt/ground roads with `is_ai_active == true` (`lane_count >= 1`) |
| — `invisible_ai_bypass` | 4 | Invisible AI connectors (`is_invisible == true`) |
| — `non_ai_or_rail` | 65 | `no_vehicles` minim roads, sidewalks, train/tram rails |
| **Prefabs (Total / Continental / UK)** | **1,535 / 1,454 / 81** | **CRITICAL**: Continental prefabs (`is_uk: false`) MUST be used for RHD Europe; UK prefabs (`is_uk: true`) are LHD |
| — `highway_fork_split_merge` | 356 (UK: 7) | Slip-road forks, exits, entries, carriageway merges |
| — `highway_interchange_3_4_way` | 11 (UK: 12) | Full cloverleaf, 3-way T-interchange, diamond/city crossings |
| — `roundabout` | 87 (UK: 4) | 1x1, 2x2, multi-arm, curved merge/divide roundabouts |
| — `signalized_intersection_3_4_way` | 257 (UK: 14) | Signalized T/X/Y urban junctions (`semaphores > 0`) |
| — `unsignalized_t_y_cross_junction` | 355 (UK: 20) | Unsignalized T/Y/sidewalk junctions & transitions |
| — `bridge_tunnel_ecoduct` | 23 (UK: 6) | Bridges, ecoducts, draw/swing bridges |
| — `tollgate_border` | 32 (UK: 0) | Border crossings & tollgate plazas |
| — `gas_station_large_plaza` | 7 (UK: 4) | Highway plazas & multi-pump plazas |
| — `gas_station_medium` | 25 (UK: 1) | Regional & truck fuel stations |
| — `gas_station_small` | 13 (UK: 1) | Small 1-2 pump country/mountain gas stations & garage pumps |
| — `repair_service` | 16 (UK: 0) | Truck service bays & dealer service buildings |
| — `garage` | 2 (UK: 0) | Ownable garages (`prefab.81`, `prefab.280`) |
| — `weigh_station` | 4 (UK: 0) | Weigh stations & truck weigh borders |
| — `rest_parking_area` | 27 (UK: 2) | Truck parking bays, hotels, rest plazas |
| — `bus_station` | 16 (UK: 4) | Bus terminals (`spawn_point_types: [18]`) |
| — `truck_dealer` | 19 (UK: 0) | Base-game truck dealerships |
| — `roadwork_construction` | 12 (UK: 3) | Roadwork & building construction sites |
| — `company_depot_customs_logistics_warehouse` | 22 (UK: 0) | Logistics hubs, warehouses, customs, rail terminals |
| — `company_depot_factory_industrial` | 33 (UK: 0) | Car/light/steel/chemical plants, construction sites |
| — `company_depot_port_container` | 11 (UK: 0) | River port, container plazas, marina, airport cargo |
| — `company_depot_sawmill_timber_logging` | 5 (UK: 0) | Sawmills & wood logging sites |
| — `company_depot_quarry_mine` | 5 (UK: 0) | Quarry, deposit, cement works |
| — `company_depot_farm_food_chemical_other` | 22 (UK: 0) | Farms, supermarkets, SellPlan, NBFC |
| — `other_misc` | 149 (UK: 7) | Lane transitions, dead-ends, gas forks |
| **Scenery & Models (`scenery_and_props`)** | **7,649** | `model: 4802`, `curve_model: 1543`, `building_model: 933`, `railing: 371` |
| — `urban_and_industrial_buildings` | 1,429 | Warehouses, factories, houses, lighthouses |
| — `guardrails_and_barriers` | 766 | Metal/concrete crash barriers, noise walls, fences |
| — `rocks_boulders_cliffs_quarry` | 501 | Roadcut bedrock curves, sandstone cliffs, stone walls |
| — `bridges_and_viaducts` | 434 | Steel, stone, railway, highway & footbridges |
| — `tunnels_and_portals` | 166 | Rock & concrete tunnel curves, underpasses |
| — `port_cranes_and_containers` | 124 | Port cranes, container stacks, ships, crane rails |
| — `street_lamps_and_lights` | 87 | Curve lamps & `fill_light` fill emitters |
| — `roadworks_cones_barriers_excavators_flashers` | 31 | Excavators, traffic cones, formwork, construction props |
| — `speed_bumps` | 9 | Curve & static speed bump meshes |
| — `other_prop` | 4,381 | General environment props (`ets2map_buildings`: 868 verified separately) |
| **Vegetation (`presets` / `models`)** | **449 / 2,709** | Verified in `def/world/vegetation*.sii` |
| **Signs (`def_signs` / `ets2map_navigation_signs`)** | **6,237 / 458** | `def/world/sign*.sii` (`sign.sii`: 5,699; `mod_benelux_reskin`: 398; `mod_switzerland_reskin`: 127; `base_share`: 13) |
| — `directional_and_navigation` | 1,563 | Highway/regional directional & motorway boards |
| — `warning_and_priority` | 511 | Stop, no overtaking, falling rocks, bump ahead, barriers |
| — `speed_limits` | 412 | 30–130 km/h + roadwork 30/50/70/80 signs |
| — `chevrons_and_curves` | 222 | Single/multi-panel chevrons, dangerous turns, curve signs |
| — `city_limits` | 196 | City enter/exit limits (`Berlin`, `Munich`, `Frankfurt`, etc.) |
| — `street_lamps` | 154 | Street, bridge, quarry, tollgate & omni light fixtures |
| — `roadworks_and_cones` | 71 | Roadworks ahead, traffic cones, lit cones, barrels |
| — `steep_slope_and_hill` | 37 | Steep ascent / descent / hill signs (DE/AT/CH/BE/LU/NL/FR/PL/UK) |
| — `highway_gantries_and_portals` | 36 | Multi-lane overhead highway portals/gantries |
| — `runaway_emergency_and_escape` | 4 | Escape lane (`pt`) & emergency stop (`be`) signs |
| — `other_sign` | 3,249 | Speed cameras, border speeds, bend signs, miscellaneous |

---

## 4. Curated Base-Game Reference Tokens

### 4.1 Countries & Port Cities (`countries` & `cities`)

All `12` verified base-game countries and their ETS2 truck speed limits (km/h, where stored in JSON):

- `austria` (`id=1`, `code=A`), `belgium` (`id=2`, `code=B`), `czech` (`id=3`, `code=CZ`), `france` (`id=4`, `code=F`), `germany` (`id=5`, `code=D`), `italy` (`id=6`, `code=I`), `luxembourg` (`id=12`, `code=L`), `netherlands` (`id=7`, `code=NL`), `poland` (`id=8`, `code=PL`), `slovakia` (`id=11`, `code=SK`), `switzerland` (`id=9`, `code=CH`), `uk` (`id=10`, `code=GB`).
- Note on `def/city/*.sui`: `def.scs` contains `80` `city.*.sui` files (`75` direct token matches + `venice.sui` defining `city.venezia` = `76` cities in `europe-cities.json`, plus `4` zero-population ferry ports in `def/city/*.sui`: `europoort`, `harwich`, `hull`, `ijmuiden`).

### 4.2 Road Looks (Levels 1–4, Unpaved Dirt, Bypass & Materials)

> **Width Note**: Legacy `road_look.sii` units specify `road_size_left` / `road_size_right`. Template looks (`road_look.template*.sii`) leave `road_size_*` as `null` in `.sii` and derive exact physical widths (`template_width_left_m` / `template_width_right_m`) from `.pmg` bounding boxes.

| Tier | Token | `c0` Usage | L / R Lanes | Width (m/side) | `road_offset` | Shoulder L/R | AI Lane Types (Right) | Name / Role |
|---|---|---:|---:|---:|---:|---:|---|---|
| **L1 Divided** | `ger11` | 753 | 2 / 2 | `12.5` (`tmpl`) | `2.0` | `3.5 / 3.5` | `traffic_lane.road.motorway` x2 | `ger hw 2 lanes 2m offset tmpl` |
| **L1 Divided** | `look1` | 568 | 2 / 2 | `12.5` (`size`) | `2.0` | `3.5 / 3.5` | `traffic_lane.road.motorway` x2 | `Highway 2 lanes 2m offset` |
| **L1 Divided** | `template15` | 481 | 2 / 2 | `12.5` (`tmpl`) | `2.0` | `3.5 / 3.5` | `traffic_lane.road.motorway` x2 | `fr hw 2 lanes 2m offset tmpl` |
| **L1 Divided** | `ger14` | 462 | 3 / 3 | `17.014` (`tmpl`) | `2.0` | `3.5 / 3.5` | `traffic_lane.road.motorway` x3 | `ger hw 3 lanes 2m offset tmpl` |
| **L1 Divided** | `look3` | 448 | 3 / 3 | `17.0` (`size`) | `2.0` | `3.5 / 3.5` | `traffic_lane.road.motorway` x3 | `Highway 3 lanes 2m offset` |
| **L1 Divided** | `ger12` | 37 | 2 / 2 | `12.5` (`tmpl`) | `5.0` | `3.5 / 3.5` | `traffic_lane.road.motorway` x2 | `ger hw 2 lanes 5m offset tmpl` |
| **L1 One-Way / Ramp** | `ger2` | 3,657 | 0 / 1 | `8.483` (`tmpl`) | `0.0` | `1.0 / 2.5` | `traffic_lane.road.motorway.low_density` | `ger hw exit one lane` |
| **L1 One-Way / Ramp** | `ger13` | 3,064 | 0 / 2 | `12.5` (`tmpl`) | `0.0` | `0.0 / 3.5` | `traffic_lane.road.motorway` x2 | `ger hw 2 lanes one way tmpl` |
| **L1 One-Way / Ramp** | `ger16` | 1,322 | 0 / 3 | `17.001` (`tmpl`) | `0.0` | `0.0 / 3.5` | `traffic_lane.road.motorway` x3 | `ger hw 3 lanes one way tmpl` |
| **L2 Regional 1x1** | `ger1` | 9,576 | 1 / 1 | `10.519` (`tmpl`) | `0.0` | `0.75 / 0.75` | `traffic_lane.road.local` | `ger road 1 tmpl` |
| **L2 Regional 1x1** | `un11` | 2,002 | 1 / 1 | `9.9` (`tmpl`) | `0.0` | `0.25 / 0.25` | `traffic_lane.road.local.overtake` | `un 1-1` |
| **L2 Regional 1x1** | `look6` | 1,344 | 1 / 1 | `4.5` (`size`) | `0.0` | `1.25 / 1.25` | `traffic_lane.road.local.overtake` | `Road 1 lane broken` |
| **L2 Regional 1x1** | `look0` | 887 | 1 / 1 | `4.5` (`size`) | `0.0` | `1.25 / 1.25` | `traffic_lane.road.local` | `Road 1 lane double` |
| **L2 Passing 2+1** | `ger25` | 59 | 1 / 2 | `14.25` (`tmpl`) | `0.0` | `0.25 / 0.5` | `traffic_lane.road.local` x2 | `ger road 1 plus 2 tmpl` |
| **L2 Passing 2+1** | `ger24` | 58 | 2 / 1 | `14.25` (`tmpl`) | `0.0` | `0.5 / 0.25` | `traffic_lane.road.local` | `ger road 2 plus 1 tmpl` |
| **L3 City Boulevard** | `un02` | 1,828 | 0 / 2 | `9.9` (`tmpl`) | `0.0` | `0.25 / 0.25` | `traffic_lane.road.local.high_density` x2 | `un 0-2` |
| **L3 City Boulevard** | `ger9` | 1,781 | 0 / 2 | `9.515` (`tmpl`) | `0.0` | `0.25 / 0.25` | `traffic_lane.road.expressway` x2 | `ger road 2 narrow one way tmpl` |
| **L3 City Boulevard** | `look8` | 1,022 | 2 / 2 | `8.0` (`size`) | `1.0` | `0.25 / 0.25` | `traffic_lane.road.expressway` x2 | `City 2 lanes 1m offset` |
| **L3 City Boulevard** | `ger7` | 477 | 2 / 2 | `9.515` (`tmpl`) | `1.0` | `0.5 / 0.5` | `traffic_lane.road.expressway` x2 | `ger road 2 city narrow tmpl` |
| **L3 City Tram** | `ger30` | 174 | 2 / 2 | `9.515` (`tmpl`) | `4.75` | `0.5 / 0.5` | `traffic_lane.road.expressway.tram` + `.expressway` | `ger road 2 no offset tram tmpl` |
| **L4 Narrow Urban** | `un01` | 1,750 | 0 / 1 | `5.4` (`tmpl`) | `0.0` | `0.25 / 0.25` | `traffic_lane.road.local` | `un 0-1` (one-way side street) |
| **L4 Narrow Urban** | `un11_nar` | 305 | 1 / 1 | `7.899` (`tmpl`) | `0.0` | `0.25 / 0.25` | `traffic_lane.road.local.narrow` | `un 1-1 narrow` (two-way narrow street) |
| **L4 Narrow Urban** | `blkw1n` | 77 | 1 / 1 | `7.612` (`tmpl`) | `0.0` | `0.25 / 0.25` | `traffic_lane.road.local.narrow.full_in_out` | `blkw road 1 narrow tmpl` |
| **L4 Unpaved Dirt (AI!)** | `look12` | 122 | 1 / 1 | `4.5` (`size`) | `0.0` | `2.0 / 1.25` | `traffic_lane.road.local.overtake` | `Ground road (ground texture only)` — pairs with ground/cobble `road_material` |
| **L4 Unpaved Dirt (AI!)** | `un11_nar_d` | 10 | 1 / 1 | `7.499` (`tmpl`) | `0.0` | `0.25 / 0.25` | `traffic_lane.road.local.dust` | `un 1-1 narrow dirt` (ideal 400m excavated dirt bypass / mountain gravel!) |
| **L4 Unpaved Dirt (AI!)** | `balt43` | 9 | 1 / 1 | `10.5` (`tmpl`) | `0.0` | `-1.0 / -1.0` | `traffic_lane.road.local` | `balt road 1 dirt tmpl` |
| **Invisible AI Bypass** | `blke_40` | 951 | 0 / 1 | `10.5` (`tmpl`) | `0.0` | `None / -1.0` | `traffic_lane.slow_road` | `invis road 1 one way` |
| **Invisible AI Bypass** | `blke40` | 268 | 1 / 1 | `10.5` (`tmpl`) | `0.0` | `-1.0 / -1.0` | `traffic_lane.slow_road` | `invis road 1` |

- **Key AI Lane Semantics (`traffic_lanes`)**:
  - `traffic_lane.road.local.dust`: `is_ai_active=True`, `speed_class='local_road'`, `rank=30`, includes `traffic_rule.uneven_road` and `traffic_rule.overtake_alw`.
  - `traffic_lane.road.local.narrow` / `.narrow.full_in_out`: `is_ai_active=True`, `speed_class='local_road'`, `rank=30`, `traffic_rule.narrow_road`.
  - `traffic_lane.slow_road`: `is_ai_active=True`, `speed_class='slow_road'`.
  - `traffic_lane.no_vehicles` / `traffic_lane.no_vehicles.dirt`: `is_ai_active=False` (do **not** use `ger4`, `un11_min_d`, `ger37`, etc. on AI-active routes; `look12`, `un11_nar_d`, or `balt43` all have `ai_active_lane_count == 2`).
- **Highlighted `road_materials` (applied to legacy `road_look.sii` looks like `look6`, `look0`, `look8`, `look12`)**:
  - Worn / Patched Asphalt: `road_mat.8` (`/material/road/asphalt_old.mat`), `road_mat.10` (`/material/road/asphalt_dusty.mat`), `road_mat.11` (`/material/road/asphalt_dusty2.mat`), `road_mat.9` (`/material/road/asphalt_ground_curb.mat`), `road_mat.3` (`/material/road/asphalt2_plates.mat`).
  - Cobblestone / Historic Town Street: `road_mat.30` (`/material/road/old_city_road.mat`).
  - Unpaved Ground / Gravel: `road_mat.7` (`/material/road/ground_path1.mat`), `road_mat.28` (`/material/road/y_ground_path3.mat`), `road_mat.29` (`/material/road/y_ground_path4.mat`), `road_mat.31` (`/material/road/y_ground_path5.mat`), `road_mat.32` (`/material/road/ground_poland.mat`).

---

### 4.3 Prefabs — Continental Base-Game Samples (`is_uk == false`)

> **Geometry Note**: All prefab coordinates are local `(x, y, z)` meters (`y` = elevation in ETS2 `.ppd`, stored as `(n.x, n.y, n.z, n.rotation)` in `nodes[]`), `sem` = `semaphore_count`, `trig` = `trigger_point_count`, `sp` = `spawn_point_type_names`. In ETS2, road segments natively elevate bridges/overpasses too; dedicated bridge prefabs supplement special spans.

#### A. Highway Interchanges & Motorway Slip Forks (On-Ramp / Off-Ramp Connectors)
- `130` (`prefab/fork/hw2-2_x_hw2-2_full.ppd`, `c0=3`, 4-way full cloverleaf): `nodes=4`, `sem=0`, `trig=0`, `mapPts=28`, `navC=172`, `bbox=[-181.0,-5.02,-85.0]..[181.0,4.86,85.0]`. Nodes: `0:(-181,0,3,rot=0)`, `1:(0,-85,-5,rot=1.5708)`, `2:(181,0,3,rot=-3.1416)`, `3:(0,85,-5,rot=-1.5708)`.
- `89` (`prefab/cross/hw2-2_x_hw2-2_t.ppd`, `c0=4`, 3-way Trumpet / T-interchange): `nodes=3`, `sem=0`, `trig=0`, `mapPts=36`, `navC=141`, `bbox=[-235.69,-10.93,-126.53]..[245.0,1.51,196.13]`. Nodes: `0:(-235.5,0,0,rot=0)`, `1:(245,0,0,rot=-3.1416)`, `2:(-50.5,195.5,-9.12,rot=-1.5708)`.
- `86` (`prefab/cross/hw2-2_x_road1_t.ppd`, `c0=4`, 3-way Motorway-to-Regional T): `nodes=3`, `sem=0`, `trig=0`, `mapPts=36`, `navC=126`, Nodes: `0:(-145,0,5,rot=0)`, `1:(0,-80.82,-3.75,rot=1.5708)`, `2:(145,0,5,rot=3.1416)`.
- `134` (`prefab/cross/hw2-2_x_city2-2.ppd`, `c0=4`, 4-way Signalized Diamond/City Interchange): `nodes=4`, `sem=8`, `trig=0`, `mapPts=60`, `navC=494`.
- Other verified `highway_interchange_3_4_way` tokens: `147`, `150`, `152`, `160`, `163`, `164`, `178`.
- **Modular Motorway On/Off-Ramp Forks** (`356` continental tokens in `highway_fork_split_merge`):
  - `mod_ger_17` (`prefab2/fork_temp/ger/ger_hw2_exit_joint_mirrored_tmpl.ppd`, `c0=289`): `nodes=3` (`0:(4.5,0,0,rot=-1.5708)`, `1:(0,-40,0,rot=1.5708)`, `2:(15.21,-38.08,0,rot=1.8708)`).
  - `mod_ger_18` (`prefab2/fork_temp/ger/ger_hw2_exit_joint_tmpl.ppd`, `c0=276`): `nodes=3` (`0:(0,-40,0,rot=1.5708)`, `1:(-4.5,0,0,rot=-1.5708)`, `2:(-15.21,-38.08,0,rot=1.2708)`).
  - `mod_ger_28` (`prefab2/fork_temp/ger/ger_hw2-hw2_exit_tmpl.ppd`, `c0=251`): `nodes=2` (`0:(-4.5,-59,0,rot=1.5708)`, `1:(0,0,0,rot=-1.5708)`).
  - Plus `mod_ger_27` (`c0=245`), `mod_ger_20` (`c0=215`), `mod_ger_38` (`c0=155`), `369` (`c0=147`), `370` (`c0=146`), `mod_ger_33` (`c0=145`), `mod_ger_21` (`c0=134`).

#### B. Roundabouts, Signalized & Unsignalized Junctions
- **Roundabouts (`87`)**:
  - `mod_ger_65` (`prefab2/cross_temp/ger/ger_r1_x_r1_sw_round_narrow_tmpl.ppd`, `c0=21`): `nodes=4` (`±36.17m`), `mapPts=32`, `navC=28`.
  - `un_14001` (`prefab2/round_temp/un/un_round_1-1_x_1-1_40m.ppd`, `c0=8`): `nodes=4` (`±36.0m`), `mapPts=20`, `navC=36`.
  - Plus `mod_ger_71` (`c0=20`, 3-arm), `un_1406i` / `un_1406j` (`c0=20`, modular 50m roundabout divide/merge), `at_2i04j` (`c0=14`), `404` (`c0=14`), `un_14078` / `un_1402j` (80m `0-2` divide/merge), `mod_ger_64` (`r1_x_r1_r2`).
- **Signalized 3-Way / 4-Way Intersections (`257`)**:
  - `mod_ger_67` (`prefab2/cross_temp/ger/ger_r1_x_r1_t_narrow_tmpl.ppd`, `c0=665`): `nodes=3`, `sem=10`, `navC=26`.
  - `387` (`fr_r1_x_r1_t_narrow_tmpl.ppd`, `c0=142`, `sem=3`), `un_14009` (`un_cross_1-1_t_1-1.ppd`, `c0=92`, `sem=30`), `mod_ger_63` (`c0=87`, `nodes=4`, `sem=16`), `mod_ger_75` (`c0=84`, `nodes=3`, `sem=9`), `mod_ger_49` (`c0=59`, `nodes=4`, `sem=21`), `mod_ger_88` (`c0=42`, `r2_x_r2_t`, `sem=15`).
- **Unsignalized T / Y / Side-Street Junctions (`355`)**:
  - `mod_ger_42` (`ger_r1_minim_x_r1_t_minim_tmpl.ppd`, `c0=194`), `mod_ger_45` (`c0=164`), `mod_ger_47` (`c0=141`), `un_1404b` (`c0=102`), `un_1403t` (`c0=86`), `un_1403f` (`c0=49`).

#### C. Bridges, Gas Stations, Services, Garages, Weigh Stations, Rest & Toll
- **Bridge / Tunnel / Ecoduct Prefabs (`23`)**: `87` (`prefab/bridge/highway_bridge_2_2.ppd`, `c0=28`), `53` (`bridge_short.ppd`, `c0=13`), `65` (`highway_bridge.ppd`, `c0=10`), `113` (`gen_bridge_tirolachen.ppd`, `c0=4`), `177` (`ecoduct_hw2_onearc.ppd`, `c0=3`), `lux_4f002` (`swingbridge`, `c0=4`), `lux_4f000` (`drawbridge`, `c0=2`).
- **Gas Stations — Large Highway Plaza (`7`)**: `mod_ger_83` (`gas_parking_big_01_mirrored_ger.ppd`, `c0=29`, `nodes=2`, `trig=4`), `14` (`prefab/gas_small/gasstation_small_2_2.ppd`, `c0=4`, `sem=4`, `trig=8`, `sp=['gas_pump']`), `176` (`prefab/gas_big/gas_big.ppd`, `c0=2`, `sem=6`, `trig=28`, `sp=['gas_pump']`, `bbox=[-227.35,-0.08,-96.68]..[255.62,9.30,109.24]`).
- **Gas Stations — Medium (`25`)**: `4l001` (`c0=71`, `sp=['gas_pump']`), `at_07001` (`c0=54`), `3m002` (`c0=52`), `at_07002` (`c0=45`), `3v00a` (`c0=23`, truck station), `25` (`prefab/gas/gas_station.ppd`, `c0=8`, `trig=10`, `sp=['gas_pump']`).
- **Gas Stations — Small 1–2 Pump (`13`)**: `441` (`gas_hw_small_01_fr.ppd`, `c0=49`, `sem=4`, `trig=5`, `sp=['gas_pump', 'rest_parking']`), `07008` (`gas_station_01_mixed_at.ppd`, `c0=17`), `59` (`gasstation_small_road.ppd`, `c0=9`, `sem=2`, `trig=4`, `sp=['gas_pump', 'rest_parking']`), `440` (`c0=4`), `46` (`prefab/gas_small/gasstation_small.ppd`, `c0=1`).
- **Repair / Service (`16`)**: `39` (`prefab/service/service.ppd`, `c0=23`, `trig=4`, `sp=['service_repair', 'rest_parking']`), `287` (`service_sc.ppd`, `c0=7`), plus service-enabled dealers (`dealer25`, `dealer27`, `dealer5`, `dealer28`, `dealer21`).
- **Garages (`2`)**: `280` (`prefab/garage_scandinavia/garage_sc.ppd`, `c0=54`, `trig=8`, `sp=['gas_pump', 'garage_buy_point', 'garage_truck_spawn', 'garage_or_dealer_exit_spawn']`), `81` (`prefab/garage/garage.ppd`, `c0=18`).
- **Weigh Stations (`4`)**: `at_2k001` (`weight_station_at.ppd`, `c0=5`), `ch_2x006` (`weigh_station_01_ch.ppd`, `c0=4`, `sp=['unknown_6']`), `blkw_2x01c` (`c0=2`), `rus_0j00j` (`c0=1`).
- **Rest / Parking Areas (`27`)**: `239` (`prefab/parking/parking_trucks.ppd`, `c0=24`, `trig=4`), `70` (`hotel_b.ppd`, `c0=18`, `sp=['rest_parking']`), `69` (`hotel_a.ppd`, `c0=10`).
- **Roadwork Prefabs (`12`)**: `138` (`roadwork_small.ppd`), `139` (`roadwork_small_2.ppd`), `140` (`roadwork_highway.ppd`), `143` (`roadwork_hw_new.ppd`), `149` (`roadwork_hw_hole.ppd`).
- **Tollgate / Border (`32`)**: `94` (`de_at_03.ppd`, `c0=6`, `trig=16`), `ch_2x001` (`border_gate_02_ch.ppd`, `c0=5`), `104` (`tollgate.ppd`, `c0=2`, `sem=8`, `trig=16`), `de_2x00a` (`tollgate_hw2_01_de.ppd`).

#### D. Company Depots (`companies` + Base Depot Prefabs)
All `66` verified base companies carry full `company_unload_or_dock`, `company_trailer_spawn`, `company_entrance_trigger`, `company_load_easy`, `company_load_hard` spawn points in their depot prefabs:
- **Customs / Logistics / Warehouse (`22`)**: `at_0j009` (`logistic_01_at.ppd`, `c0=16`, `nodes=4`), `32` (`warehouse_orange.ppd`, `c0=16`), `31` (`tradeaux.ppd`, `c0=15`), `at_0j004` (`generic_warehouse_01_at.ppd`, `c0=11`), `d_cust_1w1` / `d_cust_1` (`custom_depot_base_un_0-1` / `1-1`). Companies: `eurogoodies, rt_log, stokes, transinet, tradeaux, posped, han_expo, cargotras, lisette_log`.
- **Port / Container Terminal (`11`)**: `blkw_1a001` (`river_port_01_blkw.ppd`, `c0=8`, `nodes=3`), `de_2x005` (`container_plaza_01_de.ppd`, `c0=3`, `nodes=4`), `454` (`marina_plaza_01_fr.ppd`, `c0=2`), `de_2x001` (`frankfurt_airport_cargo_01_de.ppd`). Companies: `lkwlog, dfh, fle, cont_port, marina, euroflow, ocean_sol, polarislines, cont_port_it, aci`.
- **Sawmill / Timber / Logging (`5`)**: `203` (`prefab/sawmill/sawmill_02.ppd`, `c0=8`), `rus_0j00a` (`wood_logging_rus.ppd`), `d_wd_saw3` (`sawmill_01_poc.ppd`). Companies: `tree_et, tree_et_log`.
- **Quarry / Mine / Cement (`5`)**: `13` (`prefab/quarry/quarry.ppd`, `c0=7`, `trig=10`, `bbox=[-383.72,-66.46,-353.81]..[182.00,59.22,329.66]`), `at_0j00b` (`deposit_01_at.ppd`, `c0=6`), `d_min_plnt2` (`cement_works_01_de.ppd`, `c0=3`). Companies: `quarry, steinbr_str, sanbuild_cem, stronghold`.
- **Factory / Industrial / Construction / Farm (`55`)**: `68` (`light_factory.ppd`), `80` (`car_factory.ppd`), `at_0j006` (`steel_works_factory_01_at.ppd`), `d_che_plant3` (`chemical_plant_de.ppd`), `29` (`sellplan.ppd`), `44` (`nbfc.ppd`), `41` (`farm.ppd`), `200` (`farm_2.ppd`).

---

### 4.4 Verified Scenery Models, Vegetation & Signs

- **Bridges & Viaducts (`434` models)**: `bld_model.34` (`/model/bridge/footbridge_l.pmd`), `bld_model.85`/`88` (`/model/bridge/dresden_bridge.pmd` / `_no_arc.pmd`), `bld_model.112`/`113`/`114` (`/model/bridge/2_railway_bridge_metal.pmd` / `_stone.pmd` / `railway_viaduct.pmd`), `bld_model.168` (`netherland_bridge_01.pmd`), `model.483` (`railway_bridge_linz_landmark.pmd`), `model.520` (`green_bridge.pmd`), `model.690` (`a7_bridge_over_hw.pmd`), `model.741` (`bridge_eisenbahn.pmd`).
- **Speed Bumps (`9` models)**: `model.1047` (`/model/speed_bumps.pmd`), `curve.2t012` (`/asset/props/road/speed_bump_01_de.pmd`), `curve.luxbmp01`/`luxbmp02` (`speed_bump_01/02_be_lu.pmd`), `curve.rus_14019` (`speed_bump_01_ru.pmd`), `curve.dlc_blke_66`. *(Warning signs: `sign.lux_5g01h` `bump_ahead_be`, `sign.1797`/`1798` `speedbump_far_fr`/`speedbump_fr`).*
- **Roadworks Cones, Barriers, Excavators & Flashers**:
  - Excavators: `model.57` (`/model/vehicle/excavator.pmd`), `model.1079` (`excavator_hi_lod1.pmd`), `model.1080` (`excavator_hi_lod2.pmd`).
  - Cones & Lights: `curve.2x002` (`traffic_cone_02_fr.pmd`), `sign.1573` (`road_block_cone_01.pmd`), `sign.1825` (`traffic_cone_light.pmd` — flashing cone), `sign.403` (`traffic_barrier_light.pmd`), `sign.289`/`294`/`295` (`traffic_barrier*.pmd`), `sign.1827` (`warning_triangle.pmd`), `sign.30..38` (`barrel_*.pmd`).
  - Roadworks Signs: `sign.727` (`road_works_de`), `sign.634` (`road_works_fr`), `sign.809` (`road_works_it`), `sign.873` (`road_works_sw`), `sign.504` (`road_works_pl`), `sign.1768`/`1769`/`1800`/`1801` (`roadwork_speedlimit_30/50/70/80_fr`).
- **Runaway Truck / Escape & Steep Slope Signs**:
  - Runaway / Emergency: `sign.lux_5g083` (`emergency_stop_be`), `sign.ibe_14027`/`ibe_14028`/`ibe_14029` (`escape_lane_sign_v1/v2/v3_pt`).
  - Steep Slope (`37`): `sign.88` (`hill_road_de`), `sign.151`/`158` (`steep_ascend_de`/`steep_descend_de`), `sign.261`/`262` (`steep_ascend_at`/`steep_descend_at`), `sign.ch_2y022`/`2y023` (`steep_descent_ch`/`steep_ascent_ch`), `sign.lux_5g01r/s`, `sign.lux_5g05y/z`.
- **Chevrons, Curves & Speed Limits**:
  - Chevrons & Curves (`222`): `sign.ch_42001`/`42002` (`chevron_left_ch`/`right_ch`), `sign.ch_2k00e..h` (`ch_stand_chevrons_1x..4x`), `sign.lux_5g07t..w` (`stand_chevron_v01_*_nl`), `sign.159` (`dangerous_turn`), `sign.728` (`dangerous_turn_left`), `sign.84..87` (`bend_left/right/road_*_de`).
  - Speed Limits (`412`): `sign.482` (`speedlimit_30_de`), `sign.1841` (`speedlimit_50_de`), `sign.1823` (`speedlimit_80_de`), `sign.93` (`speedlimit_90_de`), `sign.1824` (`speedlimit_100_de`), `sign.lux_5g002..009` (`30..100 be`), `sign.lux_5g01w..026` (`30..130 lu`).
- **Highway Gantries, Lamps, Guardrails, Rocks, Port Cranes & Buildings**:
  - Highway Gantries (`36`): `sign.ch_2k001..2k008` (`ch_stand_portal_v01_road2/hw2/hw3/hw4`), `sign.lux_5g08v`/`5g08w` (`portal_gantry_v01_hw2/3_lu`), `sign.lux_2p00g` (`be`), `sign.lux_2p00h..y` (`stand_portal_v05_hw2..5_nl`).
  - Street Lamps & Emitters: `sign.11` (`gas_st_lamp`), `sign.12` (`street_lamp_curved`), `sign.13` (`t_shaped_lamp`), `sign.213` (`port_lamp`), `sign.1007` (`quarry_lamp_single`), `sign.1838`/`1848` (`omni_neutral_50m`/`25m`), `model.0j005..007` (`fill_light_60m/40m/20m`), `curve.0z00j/r/s/t`.
  - Guardrails & Concrete Barriers (`766`): `bld_model.62`/`63` (`crash_barrier_nosidecoll`, `center_crash_barrier_2m`), `bld_model.77` (`conc_barrier`), `bld_model.49` (`barrier1`), `bld_model.73` (`wall/concrete`), `curve.3w003`/`3w004` (`crash_barrier_concrete_01/02_de`).
  - Rocks & Cliffs (`501`): `curve.1n001..003` (`rock_bedrock_roadcut_01_8m/16m/32m`), `curve.shr_1n001..003` (`rock_big_sandstone_03_*`), `bld_model.143` (`stone_wall`).
  - Port Cranes & Containers (`124`): `model.715..717` (`calais_crane_1..3`), `model.17..19` (`crane/tall`, `industrial_medium/heavy`), `model.180`/`192` (`container_model`/`long`), `model.shr_1j001` (`iso_container_stack_01`), `model.319..327` (`containers/heap_001..009`), `model.1085..1088` (`container_ship_01/02`).
  - Urban/Industrial Buildings (`1,429` scenery + `868` `ets2map_buildings`) & Vegetation (`449` presets e.g. `veg.2at`..`veg.7at`, `veg.nm_35`..`38`; `2,709` models).
