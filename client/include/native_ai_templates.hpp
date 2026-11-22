#pragma once

/// ─────────────────────────────────────────────────────────────────────────────
///  Native 3D Synchronized AI Traffic Templates, Pool Manager & 60 Hz Kinetics
///  (HAT 3 — Phase 3A)
///
///  BINARY-VERIFIED ENGINE FINDING (ETS2 1.62.3.3s & ATS 1.62.2.2s):
///    * `load_unit_tree<vehicle_u>` (ETS2 VA 0x1405CAC30 / ATS 0x1405CB970)
///      strictly loads `vehicle` (`vehicle_u`) units — NOT `traffic_vehicle`.
///    * `game_physics_vehicle` (`physics_vehicle::init` 0x140633EC0,
///      `gpv::pump_a` 0x140635040, `gpv::pump_b` 0x14084F2F0) explicitly
///      queries `accessory_chassis_data` (with `powered_axle[]`,
///      `residual_travel[]`, `kerb_weight[]`), `accessory_cabin_data`,
///      `accessory_interior_data`, `accessory_engine_data`,
///      `accessory_head_lights_data`, and full 4-part wheel stacks
///      (`f_tire`/`f_disc`/`f_hub`/`f_nuts` + `r_tire`/`r_disc`/`r_hub`/`r_nuts`,
///      asserting `"Unable to load wheel model instances. Expect crash!"` at
///      0x14084F40B when incomplete).
///    * Vanilla ETS2 `def/vehicle/ai/*/chassis.sii` traffic car/van/bus files
///      ONLY declare `model`/`lods[]`/`collision`/`shadow_texture` and omit
///      axle/chassis physics arrays, cabin, interior, engine, transmission,
///      headlights, and 4-part wheel definitions — passing them directly into
///      `game_physics_vehicle` is unsafe.
///    * Solution: Every AI vehicle class `0..3` maps to a distinct, complete,
///      zero-DLC SCS-authored base-game `SiiNunit { vehicle : ... }` definition
///      whose EVERY `/def/...` path is verified present in base `def.scs` and
///      whose EVERY transitive `.pmd`/`.pmc` asset is verified present in base
///      `base_vehicle.scs` / `base.scs`:
///        - Type 0 (Car / Light):   `renault.premium` 4x2 (26 accs, 0 DLC)
///        - Type 1 (Truck / Heavy): `scania.r` 4x2        (32 accs, 0 DLC)
///        - Type 2 (Bus / Tall):    `man.tgx` XXL 4x2     (27 accs, 0 DLC)
///        - Type 3 (Van / Medium):  `iveco.hiway` 4x2     (27 accs, 0 DLC)
///
///  Everything in this header is standalone & platform-independent so unit
///  tests (`tools/test_native_ai.cpp`) verify templates, real `def.scs` paths,
///  pool capping/hysteresis, `/nativeai` persistence, and 60 Hz Hermite/SLERP
///  interpolation without linking the game binary.
/// ─────────────────────────────────────────────────────────────────────────────

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "dlc_fallback.hpp"
#include "interp_math.hpp"
#include "sii_sanitize.hpp"

namespace TruckRoad {
namespace native_ai {

/// Number of AI traffic vehicle classes sent in `0x0D AiTrafficSync` (`0..3`).
constexpr uint8_t kAiVehicleTypeCount = 4;

/// Default maximum simultaneously mounted native 3D AI actors (nearest-N cap).
constexpr size_t kDefaultMaxNativeAiActors = 16;

/// Hard upper bound for configurable native 3D AI actor pool size.
constexpr size_t kHardMaxNativeAiActors = 20;

/// Default `/nativeai` activation state when neither env var nor config sets it.
constexpr bool kDefaultNativeAiEnabled = true;

/// AOI hysteresis distances (metres) for native 3D AI actor lifecycle.
constexpr double kAiSpawnRadiusMeters = 450.0;
constexpr double kAiDespawnRadiusMeters = 520.0;

/// Swap hysteresis margin (metres): a new nearby AI candidate only evicts an
/// already-mounted AI actor when it is at least this much closer, preventing
/// spawn/despawn churn when driving alongside a platoon of AI vehicles.
constexpr double kAiSwapHysteresisMeters = 35.0;

/// `0x0D AiTrafficVehicleEntry::flags` bit definitions (matches `server/src/world.rs`).
constexpr uint8_t kAiFlagHeadlights   = 1u << 0;
constexpr uint8_t kAiFlagBrakeLights  = 1u << 1;
constexpr uint8_t kAiFlagBlinkerLeft  = 1u << 2;
constexpr uint8_t kAiFlagBlinkerRight = 1u << 3;

enum class AiGameProfile : uint8_t {
    ETS2 = 0,
    ATS  = 1,
};

struct AiTemplateDescriptor {
    uint8_t vehicle_type;         ///< 0=Car, 1=Truck, 2=Bus, 3=Van
    const char* class_label;      ///< Human-readable AI traffic class
    const char* vanilla_model_id; ///< Underlying verified vanilla SCS truck model
    const char* unit_name;        ///< Unique root unit identifier inside SiiNunit
    const char* vfs_path;         ///< Staged Prism3D VFS path `/home/truckroad_ai_type_<N>.sii`
    const char* filename;         ///< Staged filename under game home dir
    const char* sii_text;         ///< Verified zero-DLC multi-block SiiNunit template
};

// ─────────────────────────────────────────────────────────────────────────────
//  Verified Vanilla ETS2 Base-Game Templates (ZERO DLC — 100% in def.scs)
// ─────────────────────────────────────────────────────────────────────────────

inline constexpr const char* kEts2AiType0Sii = R"SII(SiiNunit
{
vehicle : truckroad_ai_type_0
{
	accessories[]: .data
	accessories[]: .chassis
	accessories[]: .cabin
	accessories[]: .interior
	accessories[]: .engine
	accessories[]: .transmission
	accessories[]: .head_light
	accessories[]: .paint_job
	accessories[]: .doorstep
	accessories[]: .doorhndl
	accessories[]: .mirror
	accessories[]: .cab_doorstep
	accessories[]: .sideskirt
	accessories[]: .f_mirror
	accessories[]: .s_mirror
	accessories[]: .sunshld
	accessories[]: .ftire
	accessories[]: .fdisc
	accessories[]: .fhub
	accessories[]: .fnuts
	accessories[]: .rtire
	accessories[]: .rdisc
	accessories[]: .rhub
	accessories[]: .rnuts
	accessories[]: .swheel
	accessories[]: .trlr_cables
}

vehicle_accessory : .data {
	data_path: "/def/vehicle/truck/renault.premium/data.sii"
}
vehicle_accessory : .chassis {
	data_path: "/def/vehicle/truck/renault.premium/chassis/4x2.sii"
}
vehicle_accessory : .cabin {
	data_path: "/def/vehicle/truck/renault.premium/cabin/higher.sii"
}
vehicle_accessory : .interior {
	data_path: "/def/vehicle/truck/renault.premium/interior/expensive.sii"
}
vehicle_accessory : .engine {
	data_path: "/def/vehicle/truck/renault.premium/engine/dxi11_460.sii"
}
vehicle_accessory : .transmission {
	data_path: "/def/vehicle/truck/renault.premium/transmission/12_speed.sii"
}
vehicle_accessory : .head_light {
	data_path: "/def/vehicle/truck/renault.premium/head_light/standard.sii"
}
vehicle_paint_job_accessory : .paint_job {
	mask_r_color: (1.0, 0.0, 0.0)
	mask_g_color: (0.0, 1.0, 0.0)
	mask_b_color: (0.0, 0.0, 1.0)
	base_color: (0.18, 0.28, 0.45)
	data_path: "/def/vehicle/truck/renault.premium/paint_job/color0.sii"
}
vehicle_addon_accessory : .doorstep {
	data_path: "/def/vehicle/truck/renault.premium/accessory/doorstep/shape1.sii"
}
vehicle_addon_accessory : .doorhndl {
	data_path: "/def/vehicle/truck/renault.premium/accessory/doorhndl/shape1.sii"
}
vehicle_addon_accessory : .mirror {
	data_path: "/def/vehicle/truck/renault.premium/accessory/mirror/shape1.sii"
}
vehicle_addon_accessory : .cab_doorstep {
	data_path: "/def/vehicle/truck/renault.premium/accessory/cab_doorstep/shape1.sii"
}
vehicle_addon_accessory : .sideskirt {
	data_path: "/def/vehicle/truck/renault.premium/accessory/sideskirt/shape1.sii"
}
vehicle_addon_accessory : .f_mirror {
	data_path: "/def/vehicle/truck/renault.premium/accessory/f_mirror/shape1.sii"
}
vehicle_addon_accessory : .s_mirror {
	data_path: "/def/vehicle/truck/renault.premium/accessory/s_mirror/shape1.sii"
}
vehicle_addon_accessory : .sunshld {
	data_path: "/def/vehicle/truck/renault.premium/accessory/sunshld/shape2_racing.sii"
}
vehicle_wheel_accessory : .ftire {
	offset: 0
	data_path: "/def/vehicle/f_tire/1.sii"
}
vehicle_wheel_accessory : .fdisc {
	offset: 0
	data_path: "/def/vehicle/f_disc/front_disc_02_matt_gray.sii"
}
vehicle_wheel_accessory : .fhub {
	offset: 0
	data_path: "/def/vehicle/f_hub/front_hub_01.sii"
}
vehicle_wheel_accessory : .fnuts {
	offset: 0
	data_path: "/def/vehicle/f_nuts/front_nuts_01_steel.sii"
}
vehicle_wheel_accessory : .rtire {
	offset: 0
	data_path: "/def/vehicle/r_tire/1.sii"
}
vehicle_wheel_accessory : .rdisc {
	offset: 0
	data_path: "/def/vehicle/r_disc/rear_disc_01_matt_gray.sii"
}
vehicle_wheel_accessory : .rhub {
	offset: 0
	data_path: "/def/vehicle/r_hub/rear_hub_01.sii"
}
vehicle_wheel_accessory : .rnuts {
	offset: 0
	data_path: "/def/vehicle/r_nuts/rear_nuts_01_steel.sii"
}
vehicle_addon_accessory : .swheel {
	data_path: "/def/vehicle/truck/renault.premium/accessory/steering_w/exclusive.sii"
}
vehicle_addon_accessory : .trlr_cables {
	data_path: "/def/vehicle/truck/renault.premium/accessory/trlr_cables/stock.sii"
}
}
)SII";

inline constexpr const char* kEts2AiType1Sii = R"SII(SiiNunit
{
vehicle : truckroad_ai_type_1
{
	accessories[]: .data
	accessories[]: .chassis
	accessories[]: .cabin
	accessories[]: .interior
	accessories[]: .engine
	accessories[]: .transmission
	accessories[]: .head_light
	accessories[]: .paint_job
	accessories[]: .doorstep
	accessories[]: .doorhndl
	accessories[]: .mirror
	accessories[]: .sunshld
	accessories[]: .f_mirror
	accessories[]: .s_mirror
	accessories[]: .sideskirt
	accessories[]: .badge
	accessories[]: .c_badge
	accessories[]: .f_intake_cab
	accessories[]: .f_intake_chs
	accessories[]: .f_badge
	accessories[]: .r_bumper
	accessories[]: .r_mudflap
	accessories[]: .ftire
	accessories[]: .fdisc
	accessories[]: .fhub
	accessories[]: .fnuts
	accessories[]: .rtire
	accessories[]: .rdisc
	accessories[]: .rhub
	accessories[]: .rnuts
	accessories[]: .swheel
	accessories[]: .trlr_cables
}

vehicle_accessory : .data {
	data_path: "/def/vehicle/truck/scania.r/data.sii"
}
vehicle_accessory : .chassis {
	data_path: "/def/vehicle/truck/scania.r/chassis/4x2.sii"
}
vehicle_accessory : .cabin {
	data_path: "/def/vehicle/truck/scania.r/cabin/topline.sii"
}
vehicle_accessory : .interior {
	data_path: "/def/vehicle/truck/scania.r/interior/exclusive.sii"
}
vehicle_accessory : .engine {
	data_path: "/def/vehicle/truck/scania.r/engine/dc16_730.sii"
}
vehicle_accessory : .transmission {
	data_path: "/def/vehicle/truck/scania.r/transmission/12_speed_ret_over.sii"
}
vehicle_accessory : .head_light {
	data_path: "/def/vehicle/truck/scania.r/head_light/standard.sii"
}
vehicle_addon_accessory : .badge {
	data_path: "/def/vehicle/truck/scania.r/badge/r730.sii"
}
vehicle_addon_accessory : .c_badge {
	data_path: "/def/vehicle/truck/scania.r/accessory/c_badge/euro_none.sii"
}
vehicle_addon_accessory : .f_intake_cab {
	data_path: "/def/vehicle/truck/scania.r/accessory/f_intake_cab/front_grid_01_cab.sii"
}
vehicle_addon_accessory : .f_intake_chs {
	data_path: "/def/vehicle/truck/scania.r/accessory/f_intake_chs/front_grid_01.sii"
}
vehicle_addon_accessory : .f_badge {
	data_path: "/def/vehicle/truck/scania.r/accessory/f_badge/frontbadge_01.sii"
}
vehicle_addon_accessory : .r_bumper {
	data_path: "/def/vehicle/truck/scania.r/accessory/r_bumper/shape1.sii"
}
vehicle_addon_accessory : .r_mudflap {
	data_path: "/def/vehicle/truck/scania.r/accessory/r_mudflap/r_mudflap.sii"
}
vehicle_paint_job_accessory : .paint_job {
	mask_r_color: (1.0, 0.0, 0.0)
	mask_g_color: (0.0, 1.0, 0.0)
	mask_b_color: (0.0, 0.0, 1.0)
	base_color: (0.72, 0.72, 0.70)
	data_path: "/def/vehicle/truck/scania.r/paint_job/color0.sii"
}
vehicle_addon_accessory : .doorstep {
	data_path: "/def/vehicle/truck/scania.r/accessory/doorstep/shape1.sii"
}
vehicle_addon_accessory : .doorhndl {
	data_path: "/def/vehicle/truck/scania.r/accessory/doorhndl/shape1.sii"
}
vehicle_addon_accessory : .mirror {
	data_path: "/def/vehicle/truck/scania.r/accessory/mirror/shape1.sii"
}
vehicle_addon_accessory : .sunshld {
	data_path: "/def/vehicle/truck/scania.r/accessory/sunshld/shape1.sii"
}
vehicle_addon_accessory : .f_mirror {
	data_path: "/def/vehicle/truck/scania.r/accessory/f_mirror/shape1.sii"
}
vehicle_addon_accessory : .s_mirror {
	data_path: "/def/vehicle/truck/scania.r/accessory/s_mirror/shape1.sii"
}
vehicle_addon_accessory : .sideskirt {
	data_path: "/def/vehicle/truck/scania.r/accessory/sideskirt/shape1.sii"
}
vehicle_wheel_accessory : .ftire {
	offset: 0
	data_path: "/def/vehicle/f_tire/1.sii"
}
vehicle_wheel_accessory : .fdisc {
	offset: 0
	data_path: "/def/vehicle/f_disc/front_disc_02_matt_gray.sii"
}
vehicle_wheel_accessory : .fhub {
	offset: 0
	data_path: "/def/vehicle/f_hub/front_hub_01.sii"
}
vehicle_wheel_accessory : .fnuts {
	offset: 0
	data_path: "/def/vehicle/f_nuts/front_nuts_01_steel.sii"
}
vehicle_wheel_accessory : .rtire {
	offset: 0
	data_path: "/def/vehicle/r_tire/1.sii"
}
vehicle_wheel_accessory : .rdisc {
	offset: 0
	data_path: "/def/vehicle/r_disc/rear_disc_01_matt_gray.sii"
}
vehicle_wheel_accessory : .rhub {
	offset: 0
	data_path: "/def/vehicle/r_hub/rear_hub_01.sii"
}
vehicle_wheel_accessory : .rnuts {
	offset: 0
	data_path: "/def/vehicle/r_nuts/rear_nuts_01_steel.sii"
}
vehicle_addon_accessory : .swheel {
	data_path: "/def/vehicle/truck/scania.r/accessory/steering_w/exclusive.sii"
}
vehicle_addon_accessory : .trlr_cables {
	data_path: "/def/vehicle/truck/scania.r/accessory/trlr_cables/stock.sii"
}
}
)SII";

inline constexpr const char* kEts2AiType2Sii = R"SII(SiiNunit
{
vehicle : truckroad_ai_type_2
{
	accessories[]: .data
	accessories[]: .chassis
	accessories[]: .cabin
	accessories[]: .interior
	accessories[]: .engine
	accessories[]: .transmission
	accessories[]: .head_light
	accessories[]: .paint_job
	accessories[]: .doorstep
	accessories[]: .doorhndl
	accessories[]: .mirror
	accessories[]: .sunshld
	accessories[]: .f_mirror
	accessories[]: .s_mirror
	accessories[]: .sideskirt
	accessories[]: .badge
	accessories[]: .chs_badges
	accessories[]: .ftire
	accessories[]: .fdisc
	accessories[]: .fhub
	accessories[]: .fnuts
	accessories[]: .rtire
	accessories[]: .rdisc
	accessories[]: .rhub
	accessories[]: .rnuts
	accessories[]: .swheel
	accessories[]: .trlr_cables
}

vehicle_accessory : .data {
	data_path: "/def/vehicle/truck/man.tgx/data.sii"
}
vehicle_accessory : .chassis {
	data_path: "/def/vehicle/truck/man.tgx/chassis/4x2.sii"
}
vehicle_accessory : .cabin {
	data_path: "/def/vehicle/truck/man.tgx/cabin/xxl_cab.sii"
}
vehicle_accessory : .interior {
	data_path: "/def/vehicle/truck/man.tgx/interior/exclusive.sii"
}
vehicle_accessory : .engine {
	data_path: "/def/vehicle/truck/man.tgx/engine/d2868_500.sii"
}
vehicle_addon_accessory : .badge {
	data_path: "/def/vehicle/truck/man.tgx/badge/18680.sii"
}
vehicle_addon_accessory : .chs_badges {
	data_path: "/def/vehicle/truck/man.tgx/chs_badges/chs_badges_18.sii"
}
vehicle_accessory : .transmission {
	data_path: "/def/vehicle/truck/man.tgx/transmission/12_speed.sii"
}
vehicle_accessory : .head_light {
	data_path: "/def/vehicle/truck/man.tgx/head_light/standard.sii"
}
vehicle_paint_job_accessory : .paint_job {
	mask_r_color: (1.0, 0.0, 0.0)
	mask_g_color: (0.0, 1.0, 0.0)
	mask_b_color: (0.0, 0.0, 1.0)
	base_color: (0.08, 0.24, 0.16)
	data_path: "/def/vehicle/truck/man.tgx/paint_job/color0.sii"
}
vehicle_addon_accessory : .doorstep {
	data_path: "/def/vehicle/truck/man.tgx/accessory/doorstep/shape1.sii"
}
vehicle_addon_accessory : .doorhndl {
	data_path: "/def/vehicle/truck/man.tgx/accessory/doorhndl/shape1.sii"
}
vehicle_addon_accessory : .mirror {
	data_path: "/def/vehicle/truck/man.tgx/accessory/mirror/shape1.sii"
}
vehicle_addon_accessory : .sunshld {
	data_path: "/def/vehicle/truck/man.tgx/accessory/sunshld/shape1.sii"
}
vehicle_addon_accessory : .f_mirror {
	data_path: "/def/vehicle/truck/man.tgx/accessory/f_mirror/shape1.sii"
}
vehicle_addon_accessory : .s_mirror {
	data_path: "/def/vehicle/truck/man.tgx/accessory/s_mirror/shape1.sii"
}
vehicle_addon_accessory : .sideskirt {
	data_path: "/def/vehicle/truck/man.tgx/accessory/sideskirt/shape1.sii"
}
vehicle_wheel_accessory : .ftire {
	offset: 0
	data_path: "/def/vehicle/f_tire/1.sii"
}
vehicle_wheel_accessory : .fdisc {
	offset: 0
	data_path: "/def/vehicle/f_disc/front_disc_02_matt_gray.sii"
}
vehicle_wheel_accessory : .fhub {
	offset: 0
	data_path: "/def/vehicle/f_hub/front_hub_01.sii"
}
vehicle_wheel_accessory : .fnuts {
	offset: 0
	data_path: "/def/vehicle/f_nuts/front_nuts_01_steel.sii"
}
vehicle_wheel_accessory : .rtire {
	offset: 0
	data_path: "/def/vehicle/r_tire/1.sii"
}
vehicle_wheel_accessory : .rdisc {
	offset: 0
	data_path: "/def/vehicle/r_disc/rear_disc_01_matt_gray.sii"
}
vehicle_wheel_accessory : .rhub {
	offset: 0
	data_path: "/def/vehicle/r_hub/rear_hub_01.sii"
}
vehicle_wheel_accessory : .rnuts {
	offset: 0
	data_path: "/def/vehicle/r_nuts/rear_nuts_01_steel.sii"
}
vehicle_addon_accessory : .swheel {
	data_path: "/def/vehicle/truck/man.tgx/accessory/steering_w/exclusive.sii"
}
vehicle_addon_accessory : .trlr_cables {
	data_path: "/def/vehicle/truck/man.tgx/accessory/trlr_cables/stock.sii"
}
}
)SII";

inline constexpr const char* kEts2AiType3Sii = R"SII(SiiNunit
{
vehicle : truckroad_ai_type_3
{
	accessories[]: .data
	accessories[]: .chassis
	accessories[]: .cabin
	accessories[]: .interior
	accessories[]: .engine
	accessories[]: .transmission
	accessories[]: .head_light
	accessories[]: .paint_job
	accessories[]: .doorstep
	accessories[]: .doorhndl
	accessories[]: .mirror
	accessories[]: .sideskirt
	accessories[]: .sunshld
	accessories[]: .f_mirror
	accessories[]: .s_mirror
	accessories[]: .badge
	accessories[]: .exhaust_l
	accessories[]: .ftire
	accessories[]: .fdisc
	accessories[]: .fhub
	accessories[]: .fnuts
	accessories[]: .rtire
	accessories[]: .rdisc
	accessories[]: .rhub
	accessories[]: .rnuts
	accessories[]: .swheel
	accessories[]: .trlr_cables
}

vehicle_accessory : .data {
	data_path: "/def/vehicle/truck/iveco.hiway/data.sii"
}
vehicle_accessory : .chassis {
	data_path: "/def/vehicle/truck/iveco.hiway/chassis/4x2.sii"
}
vehicle_accessory : .cabin {
	data_path: "/def/vehicle/truck/iveco.hiway/cabin/hiway_cab.sii"
}
vehicle_accessory : .interior {
	data_path: "/def/vehicle/truck/iveco.hiway/interior/standard.sii"
}
vehicle_accessory : .engine {
	data_path: "/def/vehicle/truck/iveco.hiway/engine/cursor13_560hp.sii"
}
vehicle_accessory : .transmission {
	data_path: "/def/vehicle/truck/iveco.hiway/transmission/12_speed_r.sii"
}
vehicle_accessory : .head_light {
	data_path: "/def/vehicle/truck/iveco.hiway/head_light/standard.sii"
}
vehicle_paint_job_accessory : .paint_job {
	mask_r_color: (1.0, 0.0, 0.0)
	mask_g_color: (0.0, 1.0, 0.0)
	mask_b_color: (0.0, 0.0, 1.0)
	base_color: (0.58, 0.14, 0.06)
	data_path: "/def/vehicle/truck/iveco.hiway/paint_job/color0.sii"
}
vehicle_addon_accessory : .doorstep {
	data_path: "/def/vehicle/truck/iveco.hiway/accessory/doorstep/shape1.sii"
}
vehicle_addon_accessory : .doorhndl {
	data_path: "/def/vehicle/truck/iveco.hiway/accessory/doorhndl/shape1.sii"
}
vehicle_addon_accessory : .mirror {
	data_path: "/def/vehicle/truck/iveco.hiway/accessory/mirror/shape3.sii"
}
vehicle_addon_accessory : .sideskirt {
	data_path: "/def/vehicle/truck/iveco.hiway/accessory/sideskirt/shape1.sii"
}
vehicle_addon_accessory : .sunshld {
	data_path: "/def/vehicle/truck/iveco.hiway/accessory/sunshld/shape1.sii"
}
vehicle_addon_accessory : .f_mirror {
	data_path: "/def/vehicle/truck/iveco.hiway/accessory/f_mirror/shape1.sii"
}
vehicle_addon_accessory : .s_mirror {
	data_path: "/def/vehicle/truck/iveco.hiway/accessory/s_mirror/shape1.sii"
}
vehicle_addon_accessory : .badge {
	data_path: "/def/vehicle/truck/iveco.hiway/badge/badge_560.sii"
}
vehicle_addon_accessory : .exhaust_l {
	data_path: "/def/vehicle/truck/iveco.hiway/accessory/exhaust_l/shape14.sii"
}
vehicle_wheel_accessory : .ftire {
	offset: 0
	data_path: "/def/vehicle/f_tire/1.sii"
}
vehicle_wheel_accessory : .fdisc {
	offset: 0
	data_path: "/def/vehicle/f_disc/front_disc_02_matt_gray.sii"
}
vehicle_wheel_accessory : .fhub {
	offset: 0
	data_path: "/def/vehicle/f_hub/front_hub_01.sii"
}
vehicle_wheel_accessory : .fnuts {
	offset: 0
	data_path: "/def/vehicle/f_nuts/front_nuts_01_steel.sii"
}
vehicle_wheel_accessory : .rtire {
	offset: 0
	data_path: "/def/vehicle/r_tire/1.sii"
}
vehicle_wheel_accessory : .rdisc {
	offset: 0
	data_path: "/def/vehicle/r_disc/rear_disc_01_matt_gray.sii"
}
vehicle_wheel_accessory : .rhub {
	offset: 0
	data_path: "/def/vehicle/r_hub/rear_hub_01.sii"
}
vehicle_wheel_accessory : .rnuts {
	offset: 0
	data_path: "/def/vehicle/r_nuts/rear_nuts_01_steel.sii"
}
vehicle_addon_accessory : .swheel {
	data_path: "/def/vehicle/truck/iveco.hiway/accessory/steering_w/standard.sii"
}
vehicle_addon_accessory : .trlr_cables {
	data_path: "/def/vehicle/truck/iveco.hiway/accessory/trlr_cables/stock.sii"
}
}
)SII";

/// Returns the verified template descriptor for AI vehicle class `vehicle_type` (`0..3`).
/// Out-of-range values wrap safely modulo 4.
inline const AiTemplateDescriptor& get_ai_template(uint8_t vehicle_type) {
    static const AiTemplateDescriptor kEts2Templates[kAiVehicleTypeCount] = {
        {
            0, "Car", "renault.premium", "truckroad_ai_type_0",
            "/home/truckroad_ai_type_0.sii", "truckroad_ai_type_0.sii", kEts2AiType0Sii
        },
        {
            1, "Truck", "scania.r", "truckroad_ai_type_1",
            "/home/truckroad_ai_type_1.sii", "truckroad_ai_type_1.sii", kEts2AiType1Sii
        },
        {
            2, "Bus", "man.tgx", "truckroad_ai_type_2",
            "/home/truckroad_ai_type_2.sii", "truckroad_ai_type_2.sii", kEts2AiType2Sii
        },
        {
            3, "Van", "iveco.hiway", "truckroad_ai_type_3",
            "/home/truckroad_ai_type_3.sii", "truckroad_ai_type_3.sii", kEts2AiType3Sii
        },
    };
    return kEts2Templates[vehicle_type % kAiVehicleTypeCount];
}

/// Returns the Prism3D VFS path `"/home/truckroad_ai_type_<0..3>.sii"` for an AI vehicle type.
inline const char* ai_template_vfs_path(uint8_t vehicle_type) {
    return get_ai_template(vehicle_type).vfs_path;
}

/// Result of staging `/home/truckroad_ai_type_<0..3>.sii` onto disk.
struct AiStageResult {
    bool ok = false;
    size_t staged_count = 0;
    std::string staged_paths[kAiVehicleTypeCount];
    std::string error;
};

/// Sanitizes and stages `/home/truckroad_ai_type_<0..3>.sii` into `game_home_dir`
/// (e.g. `%USERPROFILE%\Documents\Euro Truck Simulator 2`).
/// Every template is validated through `sanitize_sii_definition()` before writing,
/// and files are only rewritten when absent or different to avoid needless disk I/O.
inline AiStageResult stage_ai_vehicle_templates(const std::filesystem::path& game_home_dir) {
    AiStageResult res;
    if (game_home_dir.empty()) {
        res.error = "game_home_dir is empty";
        return res;
    }

    std::error_code ec;
    std::filesystem::create_directories(game_home_dir, ec);
    if (ec) {
        res.error = "failed to create home directory: " + ec.message();
        return res;
    }

    for (uint8_t t = 0; t < kAiVehicleTypeCount; ++t) {
        const AiTemplateDescriptor& desc = get_ai_template(t);
        const SiiDefinition clean = sanitize_sii_definition(desc.sii_text, desc.unit_name);
        if (!clean.ok) {
            res.error = std::string("template type ") + std::to_string(t) +
                        " failed sanitize_sii_definition: " + clean.reason;
            return res;
        }

        const std::filesystem::path dst = game_home_dir / desc.filename;
        bool needs_write = true;
        if (std::filesystem::exists(dst, ec)) {
            std::ifstream ifs(dst, std::ios::binary);
            if (ifs.is_open()) {
                std::ostringstream oss;
                oss << ifs.rdbuf();
                if (oss.str() == clean.text) {
                    needs_write = false;
                }
            }
        }

        if (needs_write) {
            std::ofstream ofs(dst, std::ios::binary | std::ios::trunc);
            if (!ofs.is_open()) {
                res.error = "failed to write staged AI template: " + dst.string();
                return res;
            }
            ofs.write(clean.text.data(), static_cast<std::streamsize>(clean.text.size()));
            if (!ofs.good()) {
                res.error = "I/O error writing staged AI template: " + dst.string();
                return res;
            }
        }

        res.staged_paths[t] = dst.string();
        ++res.staged_count;
    }

    res.ok = (res.staged_count == kAiVehicleTypeCount);
    return res;
}

// ─────────────────────────────────────────────────────────────────────────────
//  `/nativeai on|off|status` Configuration Persistence (`native_ai.cfg`)
// ─────────────────────────────────────────────────────────────────────────────

inline std::string default_native_ai_config_path() {
    const char* app_data = std::getenv("APPDATA");
    if (!app_data || !*app_data) return std::string();
    return std::string(app_data) + "\\truckroad-launcher\\native_ai.cfg";
}

inline bool parse_toggle_token(const std::string& raw, bool& out_value) {
    std::string s = vrm::to_lower_ascii(sii::trim_ascii(raw));
    if (s == "1" || s == "on" || s == "true" || s == "yes" || s == "enable" || s == "enabled") {
        out_value = true;
        return true;
    }
    if (s == "0" || s == "off" || s == "false" || s == "no" || s == "disable" || s == "disabled") {
        out_value = false;
        return true;
    }
    return false;
}

/// Manages `/nativeai` toggle state with env-var override (`TRMP_NATIVE_AI`)
/// and persistent `%APPDATA%\truckroad-launcher\native_ai.cfg` storage (default ON).
class NativeAiToggleConfig {
public:
    explicit NativeAiToggleConfig(std::string config_path = default_native_ai_config_path())
        : m_config_path(std::move(config_path)) {}

    /// Loads initial state: Priority 1 = `TRMP_NATIVE_AI` env var (when `allow_env` is true),
    /// Priority 2 = `native_ai.cfg`, Priority 3 = `kDefaultNativeAiEnabled` (true).
    bool load(bool allow_env = true) {
        if (allow_env) {
            const char* env_val = std::getenv("TRMP_NATIVE_AI");
            if (env_val && *env_val) {
                bool parsed = kDefaultNativeAiEnabled;
                if (parse_toggle_token(env_val, parsed)) {
                    m_enabled = parsed;
                    return m_enabled;
                }
            }
        }
        if (!m_config_path.empty()) {
            std::ifstream ifs(m_config_path);
            if (ifs.is_open()) {
                std::string token;
                ifs >> token;
                bool parsed = kDefaultNativeAiEnabled;
                if (parse_toggle_token(token, parsed)) {
                    m_enabled = parsed;
                    return m_enabled;
                }
            }
        }
        m_enabled = kDefaultNativeAiEnabled;
        return m_enabled;
    }

    bool is_enabled() const { return m_enabled; }

    /// Updates state and optionally persists to `native_ai.cfg`.
    bool set_enabled(bool enabled, bool persist = true) {
        m_enabled = enabled;
        if (!persist || m_config_path.empty()) return true;
        try {
            const std::filesystem::path p(m_config_path);
            if (p.has_parent_path()) {
                std::filesystem::create_directories(p.parent_path());
            }
            std::ofstream ofs(p, std::ios::trunc);
            if (!ofs.is_open()) return false;
            ofs << (m_enabled ? "1\n" : "0\n");
            return ofs.good();
        } catch (...) {
            return false;
        }
    }

    /// Parses and executes `/nativeai [on|off|status]`, returning a concise user-facing response.
    std::string handle_command(const std::string& arg, size_t active_ai_count, size_t max_pool_cap) {
        const std::string clean = vrm::to_lower_ascii(sii::trim_ascii(arg));
        if (clean.empty() || clean == "status") {
            char buf[160];
            std::snprintf(buf, sizeof(buf),
                          "Native3D AI Traffic: %s | Active=%zu/%zu",
                          m_enabled ? "ON" : "OFF",
                          active_ai_count, max_pool_cap);
            return std::string(buf);
        }
        bool next_val = m_enabled;
        if (parse_toggle_token(clean, next_val)) {
            set_enabled(next_val, /*persist=*/true);
            return std::string("Native3D AI Traffic switched ") + (m_enabled ? "ON" : "OFF") + ".";
        }
        return "Usage: /nativeai <on|off|status>";
    }

    const std::string& config_path() const { return m_config_path; }

private:
    std::string m_config_path;
    bool m_enabled = kDefaultNativeAiEnabled;
};

// ─────────────────────────────────────────────────────────────────────────────
//  AI Pool Selection & Capping Manager (Nearest-N <= 16..20 + AOI Hysteresis)
// ─────────────────────────────────────────────────────────────────────────────

struct AiCandidate {
    uint32_t ai_id = 0;
    uint8_t  vehicle_type = 0;
    double   pos_x = 0.0;
    double   pos_y = 0.0;
    double   pos_z = 0.0;
};

struct AiPoolDecision {
    /// AI IDs that should remain or become mounted as native 3D actors (size <= max_actors).
    std::vector<uint32_t> selected_ids;
    /// Newly promoted AI IDs (not previously in active set).
    std::vector<uint32_t> to_spawn;
    /// Previously active AI IDs that must be despawned (left 520 m AOI or evicted by closer AI).
    std::vector<uint32_t> to_despawn;
};

class NativeAiPoolManager {
public:
    explicit NativeAiPoolManager(size_t max_actors = kDefaultMaxNativeAiActors)
        : m_max_actors(clamp_pool_cap(max_actors)) {}

    static size_t clamp_pool_cap(size_t n) {
        if (n < 1) return 1;
        if (n > kHardMaxNativeAiActors) return kHardMaxNativeAiActors;
        return n;
    }

    size_t max_actors() const { return m_max_actors; }
    void set_max_actors(size_t n) { m_max_actors = clamp_pool_cap(n); }

    double spawn_radius_m() const { return m_spawn_radius_m; }
    double despawn_radius_m() const { return m_despawn_radius_m; }
    double swap_hysteresis_m() const { return m_swap_hysteresis_m; }

    void set_hysteresis(double spawn_r_m, double despawn_r_m, double swap_margin_m) {
        m_spawn_radius_m = (std::max)(50.0, spawn_r_m);
        m_despawn_radius_m = (std::max)(m_spawn_radius_m + 10.0, despawn_r_m);
        m_swap_hysteresis_m = (std::max)(0.0, swap_margin_m);
    }

    const std::unordered_set<uint32_t>& active_ids() const { return m_active_ids; }
    size_t active_count() const { return m_active_ids.size(); }

    void clear() { m_active_ids.clear(); }

    /// Evaluates which AI vehicles should be mounted as native 3D actors this tick:
    ///   1. When `enabled == false`, despawns all active AI actors cleanly.
    ///   2. Keeps active actors that remain present and within `despawn_radius_m` (520 m).
    ///   3. Admits new candidates within `spawn_radius_m` (450 m) in nearest-first order
    ///      up to `m_max_actors` (default 16, max 20).
    ///   4. When full, only evicts the farthest active actor if a waiting candidate is at
    ///      least `swap_hysteresis_m` (35 m) closer.
    AiPoolDecision update(double local_x, double local_y, double local_z,
                          const std::vector<AiCandidate>& candidates,
                          bool enabled) {
        AiPoolDecision out;

        if (!enabled) {
            out.to_despawn.assign(m_active_ids.begin(), m_active_ids.end());
            std::sort(out.to_despawn.begin(), out.to_despawn.end());
            m_active_ids.clear();
            return out;
        }

        // Map candidates -> 3D Euclidean distance from local player
        struct Scored {
            uint32_t id;
            double dist_m;
        };
        std::unordered_map<uint32_t, double> dist_by_id;
        dist_by_id.reserve(candidates.size());
        for (const AiCandidate& c : candidates) {
            if (c.ai_id == 0) continue;
            if (!std::isfinite(c.pos_x) || !std::isfinite(c.pos_y) || !std::isfinite(c.pos_z)) {
                continue;
            }
            const double dx = c.pos_x - local_x;
            const double dy = c.pos_y - local_y;
            const double dz = c.pos_z - local_z;
            const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
            dist_by_id[c.ai_id] = d;
        }

        // Step 1: Retain currently active actors still present & inside despawn_radius_m (520 m)
        std::vector<Scored> retained;
        retained.reserve(m_active_ids.size());
        for (uint32_t id : m_active_ids) {
            auto it = dist_by_id.find(id);
            if (it == dist_by_id.end() || it->second > m_despawn_radius_m) {
                out.to_despawn.push_back(id);
            } else {
                retained.push_back(Scored{id, it->second});
            }
        }

        // Sort retained nearest-first; if max_actors was lowered dynamically, evict farthest extras
        std::sort(retained.begin(), retained.end(), [](const Scored& a, const Scored& b) {
            if (a.dist_m != b.dist_m) return a.dist_m < b.dist_m;
            return a.id < b.id;
        });
        while (retained.size() > m_max_actors) {
            out.to_despawn.push_back(retained.back().id);
            retained.pop_back();
        }

        // Step 2: Gather eligible non-active candidates inside spawn_radius_m (450 m)
        std::vector<Scored> waiting;
        waiting.reserve(dist_by_id.size());
        for (const auto& kv : dist_by_id) {
            if (m_active_ids.count(kv.first) == 0 && kv.second <= m_spawn_radius_m) {
                waiting.push_back(Scored{kv.first, kv.second});
            }
        }
        std::sort(waiting.begin(), waiting.end(), [](const Scored& a, const Scored& b) {
            if (a.dist_m != b.dist_m) return a.dist_m < b.dist_m;
            return a.id < b.id;
        });

        // Step 3: Fill open slots first, then apply swap-hysteresis eviction if full
        for (const Scored& cand : waiting) {
            if (retained.size() < m_max_actors) {
                retained.push_back(cand);
                out.to_spawn.push_back(cand.id);
                continue;
            }
            // Pool full: find farthest currently retained actor
            auto farthest_it = std::max_element(
                retained.begin(), retained.end(),
                [](const Scored& a, const Scored& b) {
                    if (a.dist_m != b.dist_m) return a.dist_m < b.dist_m;
                    return a.id < b.id;
                });
            if (farthest_it != retained.end() &&
                (cand.dist_m + m_swap_hysteresis_m) < farthest_it->dist_m) {
                const uint32_t evicted_id = farthest_it->id;
                // Only add to_despawn if it was already mounted previously
                if (m_active_ids.count(evicted_id) > 0) {
                    out.to_despawn.push_back(evicted_id);
                } else {
                    out.to_spawn.erase(
                        std::remove(out.to_spawn.begin(), out.to_spawn.end(), evicted_id),
                        out.to_spawn.end());
                }
                *farthest_it = cand;
                out.to_spawn.push_back(cand.id);
            } else {
                // Remaining waiting candidates are even farther -> stop early
                break;
            }
        }

        // Finalize deterministic nearest-first selection and update active set
        std::sort(retained.begin(), retained.end(), [](const Scored& a, const Scored& b) {
            if (a.dist_m != b.dist_m) return a.dist_m < b.dist_m;
            return a.id < b.id;
        });
        std::sort(out.to_despawn.begin(), out.to_despawn.end());

        m_active_ids.clear();
        out.selected_ids.reserve(retained.size());
        for (const Scored& s : retained) {
            m_active_ids.insert(s.id);
            out.selected_ids.push_back(s.id);
        }
        return out;
    }

private:
    size_t m_max_actors = kDefaultMaxNativeAiActors;
    double m_spawn_radius_m = kAiSpawnRadiusMeters;
    double m_despawn_radius_m = kAiDespawnRadiusMeters;
    double m_swap_hysteresis_m = kAiSwapHysteresisMeters;
    std::unordered_set<uint32_t> m_active_ids;
};

// ─────────────────────────────────────────────────────────────────────────────
//  60 Hz Hermite/SLERP Interpolation Track for `0x0D` AI Traffic Updates
// ─────────────────────────────────────────────────────────────────────────────

struct AiKinematicPose {
    double pos_x = 0.0;
    double pos_y = 0.0;
    double pos_z = 0.0;
    float  heading_deg = 0.0f;
    float  pitch_deg = 0.0f;
    float  roll_deg = 0.0f;
    float  speed_kph = 0.0f;
    uint8_t ai_flags = 0;         ///< Raw `0x0D` flags (bit0=headlight, bit1=brake, bit2=L, bit3=R)
    interp::Quat4 orientation{};  ///< Unit quaternion from SLERP
    int    dead_reckon_ms = 0;
    bool   stale_ghost = false;
};

/// Maintains a per-AI 60 Hz Hermite + SLERP + 250 ms Bounded Dead Reckoning
/// state track fed by 20 Hz server `0x0D AiTrafficSync` packets.
class AiKinematicTrack {
public:
    void clear() {
        m_history.clear();
        m_has_prev = false;
        m_last_pitch_deg = 0.0f;
    }

    size_t sample_count() const { return m_history.size(); }

    /// Pushes one `0x0D` server AI traffic sample and smoothly estimates road
    /// slope pitch (`dy / ds`) when elevation changes across updates.
    void push_ai_update(double pos_x, double pos_y, double pos_z,
                        float heading_deg, float speed_kph, uint8_t ai_flags,
                        std::chrono::steady_clock::time_point recv_time) {
        if (!std::isfinite(pos_x) || !std::isfinite(pos_y) || !std::isfinite(pos_z) ||
            !std::isfinite(heading_deg) || !std::isfinite(speed_kph)) {
            return;
        }

        float pitch_deg = m_last_pitch_deg;
        if (m_has_prev) {
            const double dx = pos_x - m_prev_x;
            const double dy = pos_y - m_prev_y;
            const double dz = pos_z - m_prev_z;
            const double ds = std::hypot(dx, dz);
            if (ds > 0.25 && ds < 30.0) {
                constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;
                const float raw_pitch = static_cast<float>(
                    std::clamp(std::atan2(dy, ds) * kRadToDeg, -18.0, 18.0));
                pitch_deg = m_last_pitch_deg * 0.65f + raw_pitch * 0.35f;
            } else if (ds >= 30.0) {
                // Teleport / reset -> clear stale history so Hermite doesn't swoop across map
                m_history.clear();
                pitch_deg = 0.0f;
            }
        }

        m_prev_x = pos_x;
        m_prev_y = pos_y;
        m_prev_z = pos_z;
        m_has_prev = true;
        m_last_pitch_deg = pitch_deg;

        interp::Sample s;
        s.pos_x = pos_x;
        s.pos_y = pos_y;
        s.pos_z = pos_z;
        s.heading = std::fmod(heading_deg, 360.0f);
        if (s.heading < 0.0f) s.heading += 360.0f;
        s.pitch = pitch_deg;
        s.roll = 0.0f;
        s.speed_kph = speed_kph;
        s.steer_angle = 0.0f;
        s.flags = static_cast<uint32_t>(ai_flags);
        s.stamp = recv_time;
        m_history.push(s);
    }

    /// Evaluates the 60 Hz interpolated pose at `now - kInterpolationDelayMs` (80 ms).
    bool evaluate_at(std::chrono::steady_clock::time_point now,
                     AiKinematicPose& out,
                     int interp_delay_ms = interp::kInterpolationDelayMs) const {
        if (m_history.empty()) return false;
        const auto render_time = now - std::chrono::milliseconds(interp_delay_ms);
        interp::KinematicPose kp;
        if (!m_history.sample_kinematic(render_time, kp, /*enable_bounded_dr=*/true)) {
            return false;
        }
        out.pos_x = kp.sample.pos_x;
        out.pos_y = kp.sample.pos_y;
        out.pos_z = kp.sample.pos_z;
        out.heading_deg = kp.sample.heading;
        out.pitch_deg = kp.sample.pitch;
        out.roll_deg = kp.sample.roll;
        out.speed_kph = kp.sample.speed_kph;
        out.ai_flags = static_cast<uint8_t>(kp.sample.flags & 0xFFu);
        out.orientation = kp.orientation;
        out.dead_reckon_ms = kp.dead_reckon_ms;
        out.stale_ghost = kp.desync_ghost;
        return true;
    }

private:
    interp::History m_history;
    bool   m_has_prev = false;
    double m_prev_x = 0.0;
    double m_prev_y = 0.0;
    double m_prev_z = 0.0;
    float  m_last_pitch_deg = 0.0f;
};

} // namespace native_ai
} // namespace TruckRoad
