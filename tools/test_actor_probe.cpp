// Standalone tests for the native vehicle probe (client/include/actor_probe.hpp).
//
// The probe resolves the vehicle manager, its vehicle slots, the grid scale of
// the engine's position type and game_actor_u::init out of the REAL game
// binary - so the test opens eurotrucks2.exe / amtrucks.exe when they are
// installed and verifies the result, without running the game.
//
//   g++ -std=c++17 -I client/include -o test.exe tools/test_actor_probe.cpp

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "actor_probe.hpp"

using namespace TruckRoad::native;

static int g_checks = 0;
static int g_failed = 0;

static void check(bool condition, const char* what) {
    ++g_checks;
    if (!condition) {
        ++g_failed;
        printf("  [FAIL] %s\n", what);
    }
}

// ---------------------------------------------------------------------------
// The position type: three local floats and two grid offsets
// ---------------------------------------------------------------------------

static void test_position_layout() {
    check(sizeof(Position) == 0x10, "a position is 0x10 bytes");
    check(reinterpret_cast<uintptr_t>(&reinterpret_cast<Position*>(0)->local[0]) == 0x00,
          "the local X sits at +0x00");
    check(reinterpret_cast<uintptr_t>(&reinterpret_cast<Position*>(0)->local[1]) == 0x04,
          "the local Y sits at +0x04");
    check(reinterpret_cast<uintptr_t>(&reinterpret_cast<Position*>(0)->local[2]) == 0x08,
          "the local Z sits at +0x08");
    check(reinterpret_cast<uintptr_t>(&reinterpret_cast<Position*>(0)->grid[0]) == 0x0C,
          "the grid X sits at +0x0C");
    check(reinterpret_cast<uintptr_t>(&reinterpret_cast<Position*>(0)->grid[1]) == 0x0E,
          "the grid Z sits at +0x0E");

    printf("  [ok] the position layout\n");
}

// ---------------------------------------------------------------------------
// The pack / unpack round trip - the engine has to read back the same world
// coordinates that were written
// ---------------------------------------------------------------------------

static void test_pack_unpack() {
    const float scale = 512.0f;

    struct Sample {
        double x, y, z;
    };
    const Sample samples[] = {
        {0.0, 0.0, 0.0},
        {1.5, -2.25, 3.75},
        {123456.0, 42.0, -98765.0},
        {16777216.0, 0.0, -16777216.0},   // the edge of the 16 bit grid range
    };

    for (const Sample& sample : samples) {
        const Position packed = pack_position(sample.x, sample.y, sample.z, scale);
        double x = 0.0, y = 0.0, z = 0.0;
        unpack_position(packed, scale, x, y, z);

        char message[256];
        snprintf(message, sizeof(message),
                 "the position (%.1f;%.1f;%.1f) survives the round trip",
                 sample.x, sample.y, sample.z);
        check(std::fabs(x - sample.x) < 0.01 && std::fabs(y - sample.y) < 0.01 &&
                  std::fabs(z - sample.z) < 0.01,
              message);
    }

    // A position without a scale keeps the plain floats.
    const Position plain = pack_position(1.0, 2.0, 3.0, 0.0f);
    check(plain.local[0] == 1.0f && plain.local[1] == 2.0f && plain.local[2] == 3.0f,
          "a position without a scale keeps the plain coordinates");

    // Non-finite inputs must be sanitised to finite zero (never propagate NaN into Bullet/PhysX).
    const double nan_val = std::nan("");
    const Position safe_nan = pack_position(nan_val, INFINITY, -INFINITY, scale);
    check(std::isfinite(safe_nan.local[0]) && std::isfinite(safe_nan.local[1]) &&
              std::isfinite(safe_nan.local[2]) && safe_nan.grid[0] == 0 && safe_nan.grid[1] == 0,
          "pack_position sanitises NaN/Inf inputs to finite zero");

    printf("  [ok] the pack / unpack round trip\n");
}

// ---------------------------------------------------------------------------
// The real game binary
// ---------------------------------------------------------------------------

static void test_real_binary(const char* path, const char* label, bool exact_values) {
    TruckRoad::cheat::PeFileReader reader;
    if (!reader.open(path)) {
        printf("  [skip] %s is not installed (%s)\n", label, path);
        return;
    }

    const NativeVehicleProbe probe = probe_native_vehicle(reader);

    char message[256];
    snprintf(message, sizeof(message), "the probe succeeds in %s", label);
    check(probe.valid, message);
    if (!probe.valid) {
        printf("         reason: %s\n", probe.error.c_str());
        return;
    }

    // The vehicle manager is a global in a writable section.
    bool writable = false;
    for (const TruckRoad::cheat::PeRegion& region : reader.regions()) {
        if (!region.writable) continue;
        if (probe.manager_global_va >= region.va &&
            probe.manager_global_va < region.va + region.size) {
            writable = true;
        }
    }
    snprintf(message, sizeof(message), "the vehicle manager global is writable in %s", label);
    check(writable, message);

    // The slots have to be plausible offsets inside their object.
    snprintf(message, sizeof(message), "the active vehicle slot is a sane offset in %s", label);
    check(probe.manager_active_slot > 0 && probe.manager_active_slot < 0x10000, message);
    snprintf(message, sizeof(message), "the loaded vehicle slot is a sane offset in %s", label);
    check(probe.unit_loaded_slot > 0 && probe.unit_loaded_slot < 0x10000, message);

    // The grid scale of the position type.
    snprintf(message, sizeof(message), "the grid scale is positive in %s", label);
    check(probe.grid_scale > 0.0f, message);
    snprintf(message, sizeof(message), "the grid scale is 512.0 in %s", label);
    check(std::fabs(probe.grid_scale - 512.0f) < 0.0001f, message);

    // game_actor_u::init has to be inside the code section.
    bool in_code = false;
    for (const TruckRoad::cheat::PeRegion& region : reader.regions()) {
        if (!region.executable) continue;
        if (probe.actor_init_ref_va >= region.va &&
            probe.actor_init_ref_va < region.va + region.size) {
            in_code = true;
        }
    }
    snprintf(message, sizeof(message), "game_actor_u::init is inside the code section in %s",
             label);
    check(in_code, message);

    if (exact_values) {
        // The measured values of the 13.11.2026 build of ETS2.
        snprintf(message, sizeof(message), "the vehicle manager global is the measured one in %s",
                 label);
        check(probe.manager_global_va == 0x143715020, message);
        snprintf(message, sizeof(message), "the active vehicle slot is the measured one in %s",
                 label);
        check(probe.manager_active_slot == 0x350, message);
        snprintf(message, sizeof(message), "the loaded vehicle slot is the measured one in %s",
                 label);
        check(probe.unit_loaded_slot == 0xF00, message);
    }

    printf("  [ok] %s (manager=0x%llX active=0x%X loaded=0x%X scale=%.1f init=0x%llX)\n",
           label, static_cast<unsigned long long>(probe.manager_global_va),
           probe.manager_active_slot, probe.unit_loaded_slot,
           static_cast<double>(probe.grid_scale),
           static_cast<unsigned long long>(probe.actor_init_ref_va));

    // Verify ALL Hat C §1.4 engine-native 3D spawn, 60 Hz placement, Ghost/NCZ,
    // trailer chain, lights, and despawn bindings uniquely resolve in this binary.
    const NativeActorBindings b = probe_native_actor_bindings(reader);
    snprintf(message, sizeof(message), "native actor bindings resolve uniquely (%d/%d) in %s",
             b.resolved_count, b.total_count, label);
    check(b.valid, message);
    if (!b.valid) {
        printf("         reason: %s\n", b.error.c_str());
        return;
    }

    if (exact_values) {
        // Exact ETS2 1.62.3.3s verified VAs
        check(b.g_world_va == 0x143714FB0ULL, "ETS2 g_world_va == 0x143714FB0");
        check(b.g_default_unit_sys_idx_va == 0x142794AE8ULL, "ETS2 g_default_unit_sys_idx_va == 0x142794AE8");
        check(b.g_unit_sys_table_va == 0x1436E4CF0ULL, "ETS2 g_unit_sys_table_va == 0x1436E4CF0");
        check(b.load_unit_tree_vehicle_va == 0x1405CAC30ULL, "ETS2 load_unit_tree<vehicle_u> == 0x1405CAC30");
        check(b.load_unit_tree_trailer_va == 0x1404E8950ULL, "ETS2 load_unit_tree<trailer_u> == 0x1404E8950");
        check(b.gpv_factory_va == 0x140974820ULL, "ETS2 gpv::factory == 0x140974820");
        check(b.gpv_set_placement_va == 0x140641E90ULL, "ETS2 gpv::set_placement == 0x140641E90");
        check(b.gpv_couple_trailer_va == 0x1406420B0ULL, "ETS2 gpv::couple_trailer == 0x1406420B0");
        check(b.gpv_set_coll_layer_va == 0x140643C00ULL, "ETS2 gpv::set_coll_layer == 0x140643C00");
        check(b.gpv_set_sim_active_va == 0x14063EA30ULL, "ETS2 gpv::set_sim_active == 0x14063EA30");
        check(b.gpv_apply_lights_va == 0x140975F80ULL, "ETS2 gpv::apply_lights == 0x140975F80");
        check(b.gta_factory_va == 0x14062A330ULL, "ETS2 gta::factory == 0x14062A330");
        check(b.gta_set_placement_va == 0x140771C60ULL, "ETS2 gta::set_placement == 0x140771C60");
        check(b.scene_add_va == 0x1415B0800ULL, "ETS2 scene_add == 0x1415B0800");
        check(b.scene_remove_va == 0x1415B08F0ULL, "ETS2 scene_remove == 0x1415B08F0");
        check(b.unit_destroy_free_va == 0x1400FF360ULL, "ETS2 unit_destroy_free == 0x1400FF360");
        check(b.phys_actor_set_coll_layer_va == 0x141689620ULL, "ETS2 physics_actor::set_coll_layer == 0x141689620");
        check(b.game_actor_teleport_va == 0x1405DCAF0ULL, "ETS2 game_actor_u::teleport == 0x1405DCAF0");
        check(b.game_actor_init_va == 0x1405D6260ULL, "ETS2 game_actor_u::init == 0x1405D6260");
        check(b.wipers_valid, "ETS2 exterior wiper bindings valid");
        check(b.gpv_set_ext_anim_phase_va == 0x140643650ULL, "ETS2 gpv::set_ext_anim_phase == 0x140643650");
        check(b.get_cabin_data_va == 0x1408E2F20ULL, "ETS2 get_cabin_data == 0x1408E2F20");
        check(b.model_inst_add_anim_va == 0x141611AC0ULL, "ETS2 model_inst::add_anim == 0x141611AC0");
        check(b.setup_ext_anims_ref_va == 0x1405E5B60ULL, "ETS2 setup_ext_anims_ref == 0x1405E5B60");
        check(b.interior_type_desc_va == 0x141E52210ULL, "ETS2 interior_type_desc == 0x141E52210");
        check(b.find_accessory_by_type_va == 0x14065C1F0ULL, "ETS2 find_accessory_by_type == 0x14065C1F0");
        check(b.load_anim_pma_va == 0x14160F600ULL, "ETS2 load_anim_pma == 0x14160F600");
    } else {
        // Exact ATS 1.62.2.2s verified VAs
        check(b.g_world_va == 0x14371BD28ULL, "ATS g_world_va == 0x14371BD28");
        check(b.g_default_unit_sys_idx_va == 0x14279B848ULL, "ATS g_default_unit_sys_idx_va == 0x14279B848");
        check(b.g_unit_sys_table_va == 0x1436EBA70ULL, "ATS g_unit_sys_table_va == 0x1436EBA70");
        check(b.load_unit_tree_vehicle_va == 0x1405CB970ULL, "ATS load_unit_tree<vehicle_u> == 0x1405CB970");
        check(b.load_unit_tree_trailer_va == 0x1404E9690ULL, "ATS load_unit_tree<trailer_u> == 0x1404E9690");
        check(b.gpv_factory_va == 0x140975560ULL, "ATS gpv::factory == 0x140975560");
        check(b.gpv_set_placement_va == 0x140642BD0ULL, "ATS gpv::set_placement == 0x140642BD0");
        check(b.scene_add_va == 0x1415B1380ULL, "ATS scene_add == 0x1415B1380");
        check(b.scene_remove_va == 0x1415B1470ULL, "ATS scene_remove == 0x1415B1470");
        check(b.phys_actor_set_coll_layer_va == 0x1416B9080ULL, "ATS physics_actor::set_coll_layer == 0x1416B9080");
        check(b.wipers_valid, "ATS exterior wiper bindings valid");
        check(b.gpv_set_ext_anim_phase_va == 0x140644390ULL, "ATS gpv::set_ext_anim_phase == 0x140644390");
        check(b.get_cabin_data_va == 0x1408E3C60ULL, "ATS get_cabin_data == 0x1408E3C60");
        check(b.model_inst_add_anim_va == 0x141612640ULL, "ATS model_inst::add_anim == 0x141612640");
        check(b.setup_ext_anims_ref_va == 0x1405E68A0ULL, "ATS setup_ext_anims_ref == 0x1405E68A0");
        check(b.interior_type_desc_va == 0x141E534C0ULL, "ATS interior_type_desc == 0x141E534C0");
        check(b.find_accessory_by_type_va == 0x14065CF30ULL, "ATS find_accessory_by_type == 0x14065CF30");
        check(b.load_anim_pma_va == 0x141610180ULL, "ATS load_anim_pma == 0x141610180");
    }

    printf("  [ok] %s native 3D bindings: %d/%d uniquely resolved (world=0x%llX, gpv=0x%llX, set_pl=0x%llX, scene_add=0x%llX)\n",
           label, b.resolved_count, b.total_count,
           static_cast<unsigned long long>(b.g_world_va),
           static_cast<unsigned long long>(b.gpv_factory_va),
           static_cast<unsigned long long>(b.gpv_set_placement_va),
           static_cast<unsigned long long>(b.scene_add_va));
}

static void test_placement_and_lights() {
    check(sizeof(Quat) == 0x10, "Quat is 0x10 bytes");
    check(sizeof(Placement) == 0x20, "Placement is 0x20 bytes");
    const Quat id = euler_deg_to_quat(0.0f, 0.0f, 0.0f);
    check(std::fabs(id.w - 1.0f) < 1e-5f && std::fabs(id.x) < 1e-5f &&
              std::fabs(id.y) < 1e-5f && std::fabs(id.z) < 1e-5f,
          "0/0/0 heading gives identity quat {1,0,0,0}");
    const Quat east = euler_deg_to_quat(90.0f, 0.0f, 0.0f);
    check(std::fabs(east.w - 0.70710678f) < 1e-4f && std::fabs(east.y + 0.70710678f) < 1e-4f,
          "90 deg East heading rotates -Z to +X");
    const Quat mid = quat_slerp(euler_deg_to_quat(350.0f, 0.0f, 0.0f),
                                euler_deg_to_quat(10.0f, 0.0f, 0.0f), 0.5f);
    check(std::fabs(std::fabs(mid.w) - 1.0f) < 1e-4f && std::fabs(mid.y) < 1e-4f,
          "SLERP 350 -> 10 deg crosses North (0 deg) via shortest arc");

    // Exact round-trip through ETS2 1.62.3.3s `quat_to_mat4` (0x140167720) ->
    // `quat_to_euler` (0x1413CF580) -> SCS telemetry turns (0x141694B00) ->
    // TruckRoadMP telemetry.cpp degrees:
    //   M[0][2] = 2(wy + xz), M[1][0] = 2(xy + wz), M[1][1] = 1 - 2(x^2 + z^2),
    //   M[1][2] = 2(yz - wx), M[2][2] = 1 - 2(x^2 + y^2)
    //   pitch = asin(-M[1][2]), roll = atan2(M[1][0], M[1][1]),
    //   heading_ccw = -atan2(-M[0][2], M[2][2])
    auto ets2_quat_to_trmp_deg = [](const Quat& q, float& h_out, float& p_out, float& r_out) {
        constexpr float kRadToDeg = 180.0f / 3.14159265358979323846f;
        const float m02 = 2.0f * (q.w * q.y + q.x * q.z);
        const float m10 = 2.0f * (q.x * q.y + q.w * q.z);
        const float m11 = 1.0f - 2.0f * (q.x * q.x + q.z * q.z);
        const float m12 = 2.0f * (q.y * q.z - q.w * q.x);
        const float m22 = 1.0f - 2.0f * (q.x * q.x + q.y * q.y);
        float s = -m12;
        if (s < -1.0f) s = -1.0f;
        if (s >  1.0f) s =  1.0f;
        const float pitch_rad = std::asin(s);
        const float roll_rad  = std::atan2(m10, m11);
        float yaw_ccw = -std::atan2(-m02, m22);
        constexpr float kTwoPi = 6.28318530717958647692f;
        yaw_ccw = std::fmod(yaw_ccw, kTwoPi);
        if (yaw_ccw < 0.0f) yaw_ccw += kTwoPi;
        const float scs_heading_turns = yaw_ccw / kTwoPi;
        h_out = std::fmod((1.0f - scs_heading_turns) * 360.0f, 360.0f);
        if (h_out < 0.0f) h_out += 360.0f;
        p_out = pitch_rad * kRadToDeg;
        r_out = roll_rad  * kRadToDeg;
    };

    struct EulerCase { float h, p, r; };
    const EulerCase cases[] = {
        {0.0f,   0.0f,   0.0f},
        {90.0f,  0.0f,   0.0f},
        {180.0f, 0.0f,   0.0f},
        {270.0f, 0.0f,   0.0f},
        {45.0f,  10.0f,  0.0f},
        {45.0f,  0.0f,   15.0f},
        {215.5f, -6.25f, -12.75f},
        {123.4f, -7.5f,  12.3f},
    };
    for (const EulerCase& tc : cases) {
        const Quat q = euler_deg_to_quat(tc.h, tc.p, tc.r);
        float rh = 0.0f, rp = 0.0f, rr = 0.0f;
        ets2_quat_to_trmp_deg(q, rh, rp, rr);
        float dh = std::fabs(rh - tc.h);
        if (dh > 180.0f) dh = 360.0f - dh;
        char msg[160];
        snprintf(msg, sizeof(msg),
                 "ETS2 quat_to_euler round-trip (h=%.1f, p=%.2f, r=%.2f) matches exact signs",
                 tc.h, tc.p, tc.r);
        check(dh < 0.05f && std::fabs(rp - tc.p) < 0.05f && std::fabs(rr - tc.r) < 0.05f, msg);
    }

    // Non-finite euler angles degrade safely to identity quaternion.
    const Quat safe_q = euler_deg_to_quat(std::nanf(""), INFINITY, -INFINITY);
    check(std::fabs(safe_q.w - 1.0f) < 1e-5f && std::fabs(safe_q.x) < 1e-5f &&
              std::fabs(safe_q.y) < 1e-5f && std::fabs(safe_q.z) < 1e-5f,
          "euler_deg_to_quat sanitises NaN/Inf to identity quat");

    // protocol.hpp: FLAG_LIGHTS_BEAM_LOW (1<<3), FLAG_LIGHTS_BRAKE (1<<6),
    // LSTATE_BLINKER_LEFT_TRL (1<<3), LSTATE_BEACON_ON (1<<0)
    const uint32_t lm = map_trmp_lights_to_prism((1u << 3) | (1u << 6), (1u << 3) | (1u << 0), true);
    check((lm & offsets::kPrismLightLowBeam) != 0, "low beam mapped");
    check((lm & offsets::kPrismLightParking) != 0, "parking mapped alongside low beam");
    check((lm & offsets::kPrismLightBrake) != 0, "brake light mapped");
    check((lm & offsets::kPrismLightBlinkerL) != 0, "left blinker mapped when blink_on=true");
    check((lm & offsets::kPrismLightBeacon) != 0, "beacon mapped");
    const uint32_t lm_off = map_trmp_lights_to_prism((1u << 0), 0, false);
    check((lm_off & offsets::kPrismLightBlinkerL) == 0, "left blinker off during dark phase");
    const uint32_t lm_haz = map_trmp_lights_to_prism((1u << 8), (1u << 2), true);
    check((lm_haz & offsets::kPrismLightBlinkerL) != 0 &&
              (lm_haz & offsets::kPrismLightBlinkerR) != 0 &&
              (lm_haz & offsets::kPrismLightReverse) != 0,
          "hazard + reverse mapped accurately");
    printf("  [ok] placement_t, SLERP, and Prism3D light mapping\n");
}

int main() {
    printf("actor_probe tests\n");
    test_position_layout();
    test_pack_unpack();
    test_placement_and_lights();

    const char* ets2 = "D:\\Steam\\steamapps\\common\\Euro Truck Simulator 2\\bin\\win_x64\\eurotrucks2.exe";
    const char* ats = "D:\\Steam\\steamapps\\common\\American Truck Simulator\\bin\\win_x64\\amtrucks.exe";
    test_real_binary(ets2, "ETS2", true);
    test_real_binary(ats, "ATS", false);

    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
