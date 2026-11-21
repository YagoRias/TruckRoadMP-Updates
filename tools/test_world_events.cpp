// Standalone unit tests for HAT 2 — WORLD:
//   - Wire layout sizes (0x14 = 335 B, 0x15 = 21 B, StormCellNet = 56 B, 0x16 = 469 B)
//   - Security sanitization (ROAD_EVENTS_DESIGN.md §8) & 16-event cap
//   - 2D deterministic storm-cell advection, raised-cosine kernel & Rust/C++ parity
//   - Strictly-binary g_bad_weather_factor (0.0 / 1.0 ONLY — NEVER fractional!) + hysteresis
//   - Wiper sync decoding (FLAG_WIPERS / LSTATE_WIPERS) & animated 3D wiper blades
//   - 3D world-space road-event cones, striped barriers, beacons & chevron sign geometry
//
// Build & run:
//   g++ -std=c++17 -I client/include -o tools/test_world_events.exe tools/test_world_events.cpp

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_map>

#include "protocol.hpp"
#include "actor_probe.hpp"
#include "world_events.hpp"
#include "vehicle_render_math.hpp"

using namespace TruckRoad;
using namespace TruckRoad::world_events;

// Compile-time wire layout parity checks against shared/src/packet.rs
static_assert(sizeof(RoadEventSyncPacket) == 335, "0x14 RoadEventSyncPacket must be 335 bytes");
static_assert(sizeof(RoadEventDespawnPacket) == 21, "0x15 RoadEventDespawnPacket must be 21 bytes");
static_assert(sizeof(StormCellNet) == 56, "StormCellNet must be 56 bytes");
static_assert(sizeof(RegionalWeatherSyncPacket) == 469, "0x16 RegionalWeatherSyncPacket must be 469 bytes");

static int g_checks = 0;
static int g_failed = 0;

static void check(bool cond, const char* msg) {
    ++g_checks;
    if (!cond) {
        ++g_failed;
        printf("  [FAIL] %s\n", msg);
    }
}

static RoadEventSyncPacket make_valid_road_event(uint64_t uid, double x, double z) {
    RoadEventSyncPacket pkt{};
    pkt.magic = MAGIC_HEADER;
    pkt.packet_type = static_cast<uint8_t>(PacketType::RoadEventSync);
    pkt.sequence = 1;
    pkt.event_uid = uid;
    pkt.road_node_uid = 987654321ULL;
    pkt.world_pos[0] = x;
    pkt.world_pos[1] = 45.0;
    pkt.world_pos[2] = z;
    pkt.yaw = 0.5f;
    pkt.blocked_lane_mask = (1u << 0);
    pkt.event_class = ROAD_EVENT_CLASS_ROADWORK;
    pkt.event_state = ROAD_EVENT_STATE_ACTIVE;
    pkt.severity = ROAD_EVENT_SEVERITY_SINGLE_LANE;
    pkt.token_count = 2;
    pkt.spawn_ts_ms = 10000;
    pkt.expire_ts_ms = 610000;
    pkt.warning_distance_m = 800;
    pkt.flags = ROAD_EVENT_FLAG_EMERGENCY_LIGHTS | ROAD_EVENT_FLAG_SPEED_LIMIT_50;
    std::strncpy(pkt.cutscene_token_list[0], "trmp_cones_merge_r", MAX_CUTSCENE_TOKEN_LEN - 1);
    std::strncpy(pkt.cutscene_token_list[1], "trmp_arrow_board", MAX_CUTSCENE_TOKEN_LEN - 1);
    return pkt;
}

static StormCellNet make_golden_storm_cell() {
    StormCellNet c{};
    c.cell_id = 7;
    c.origin_x = 10000.0;
    c.origin_z = -20000.0;
    c.vel_x_mps = 10.0f;
    c.vel_z_mps = -5.0f;
    c.radius_m = 12000.0f;
    c.core_radius_m = 4000.0f;
    c.peak_intensity = 0.90f;
    c.spawn_epoch_ms = 100000ULL;
    c.lifetime_ms = 600000u;
    c.prng_seed = 12345u;
    return c;
}

static void test_packet_sizes_and_enums() {
    check(sizeof(RoadEventSyncPacket) == 335, "RoadEventSyncPacket size == 335");
    check(sizeof(RoadEventDespawnPacket) == 21, "RoadEventDespawnPacket size == 21");
    check(sizeof(StormCellNet) == 56, "StormCellNet size == 56");
    check(sizeof(RegionalWeatherSyncPacket) == 469, "RegionalWeatherSyncPacket size == 469");
    check(static_cast<uint8_t>(PacketType::RoadEventSync) == 0x14, "RoadEventSync == 0x14");
    check(static_cast<uint8_t>(PacketType::RoadEventDespawn) == 0x15, "RoadEventDespawn == 0x15");
    check(static_cast<uint8_t>(PacketType::RegionalWeatherSync) == 0x16, "RegionalWeatherSync == 0x16");
    printf("  [ok] wire protocol sizes and PacketType ids\n");
}

static void test_packet_sanitization_and_event_cap() {
    RoadEventSyncPacket valid = make_valid_road_event(1, 12500.0, -38850.0);
    check(sanitize_road_event_packet(valid), "valid 0x14 passes sanitization");

    // token_count > 8 rejected
    RoadEventSyncPacket bad_cnt = valid;
    bad_cnt.token_count = 9;
    check(!sanitize_road_event_packet(bad_cnt), "token_count > 8 rejected");

    // Path traversal / SII injection tokens rejected
    RoadEventSyncPacket bad_tok = valid;
    std::memset(bad_tok.cutscene_token_list[0], 0, MAX_CUTSCENE_TOKEN_LEN);
    std::strncpy(bad_tok.cutscene_token_list[0], "../evil/sii", MAX_CUTSCENE_TOKEN_LEN - 1);
    check(!sanitize_road_event_packet(bad_tok), "path traversal token rejected");

    RoadEventSyncPacket bad_upper = valid;
    std::memset(bad_upper.cutscene_token_list[0], 0, MAX_CUTSCENE_TOKEN_LEN);
    std::strncpy(bad_upper.cutscene_token_list[0], "BadToken", MAX_CUTSCENE_TOKEN_LEN - 1);
    check(!sanitize_road_event_packet(bad_upper), "uppercase token rejected");

    // Non-finite and out-of-range coordinates rejected
    RoadEventSyncPacket bad_nan = valid;
    bad_nan.world_pos[0] = std::numeric_limits<double>::quiet_NaN();
    check(!sanitize_road_event_packet(bad_nan), "NaN coordinate rejected");

    RoadEventSyncPacket bad_far = valid;
    bad_far.world_pos[2] = -2500000.0;
    check(!sanitize_road_event_packet(bad_far), "|coord| > 2_000_000 rejected");

    // Regional weather sanitization
    RegionalWeatherSyncPacket rw{};
    rw.magic = MAGIC_HEADER;
    rw.packet_type = static_cast<uint8_t>(PacketType::RegionalWeatherSync);
    rw.sequence = 5;
    rw.server_epoch_ms = 200000ULL;
    rw.ambient_temp_c = 15;
    rw.cell_count = 1;
    rw.wet_grip_floor = 68;
    rw.flags = REGIONAL_WEATHER_FLAG_ACTIVE;
    rw.cells[0] = make_golden_storm_cell();
    check(sanitize_regional_weather_packet(rw), "valid 0x16 passes sanitization");

    RegionalWeatherSyncPacket rw_too_many = rw;
    rw_too_many.cell_count = 9;
    check(!sanitize_regional_weather_packet(rw_too_many), "cell_count > 8 rejected");

    RegionalWeatherSyncPacket rw_bad_core = rw;
    rw_bad_core.cells[0].core_radius_m = 15000.0f; // > radius_m (12000)
    check(!sanitize_regional_weather_packet(rw_bad_core), "core_radius > radius rejected");

    RegionalWeatherSyncPacket rw_zero_r = rw;
    rw_zero_r.cells[0].radius_m = 0.0f;
    check(!sanitize_regional_weather_packet(rw_zero_r), "radius_m <= 0 rejected");

    // Local 16-event cap with farthest eviction
    std::unordered_map<uint64_t, ClientRoadEvent> store;
    for (uint64_t i = 1; i <= 20; ++i) {
        auto ev = decode_road_event_packet(make_valid_road_event(i, static_cast<double>(i) * 50.0, 0.0));
        upsert_capped_road_event(store, ev, 0.0, 0.0, kMaxLocalRoadEvents);
    }
    check(store.size() == kMaxLocalRoadEvents, "local road-event store capped at 16");
    // Inserting a very close event (10 m away) must evict the farthest (uid 16 at 800 m)
    auto near_ev = decode_road_event_packet(make_valid_road_event(999, 10.0, 0.0));
    check(upsert_capped_road_event(store, near_ev, 0.0, 0.0, kMaxLocalRoadEvents),
          "closer event evicts farthest when capped");
    check(store.size() == kMaxLocalRoadEvents, "store size remains 16 after eviction");
    check(store.count(999) == 1, "closer event 999 retained");
    check(store.count(16) == 0, "farthest event 16 evicted");
    printf("  [ok] §8 packet sanitization & 16-event cap\n");
}

static void test_storm_cell_evaluation_and_rust_parity() {
    // Raised-cosine boundary checks
    check(std::fabs(evaluate_raised_cosine_kernel(0.0, 4000.0, 12000.0) - 1.0) < 1e-12, "kernel at center == 1.0");
    check(std::fabs(evaluate_raised_cosine_kernel(4000.0, 4000.0, 12000.0) - 1.0) < 1e-12, "kernel at core == 1.0");
    check(std::fabs(evaluate_raised_cosine_kernel(8000.0, 4000.0, 12000.0) - 0.5) < 1e-12, "kernel at midpoint == 0.5");
    check(std::fabs(evaluate_raised_cosine_kernel(12000.0, 4000.0, 12000.0) - 0.0) < 1e-12, "kernel at outer == 0.0");

    // Golden parity vector identical to server/src/regional_weather.rs!
    // center(t=200000) = (11000, -20500); dist to (17000, -20500) = 6000 m -> 0.76819805
    StormCellNet c = make_golden_storm_cell();
    const float intensity = evaluate_regional_rain_intensity(&c, 1, 17000.0, -20500.0, 200000ULL);
    check(std::fabs(intensity - 0.76819805f) < 1e-5f, "golden parity matches Rust server");

    // 60s fade-in at t = 130000 (dt=30s -> env=0.5, center=(10300, -20150)) -> 0.45
    const float fade_in = evaluate_regional_rain_intensity(&c, 1, 10300.0, -20150.0, 130000ULL);
    check(std::fabs(fade_in - 0.45f) < 1e-5f, "60s fade-in envelope half-point == 0.45");

    // 60s fade-out at t = 670000 (rem=30s -> env=0.5, dt=570s, center=(15700, -22850)) -> 0.45
    const float fade_out = evaluate_regional_rain_intensity(&c, 1, 15700.0, -22850.0, 670000ULL);
    check(std::fabs(fade_out - 0.45f) < 1e-5f, "60s fade-out envelope half-point == 0.45");

    // Expired cell contributes 0.0
    check(evaluate_regional_rain_intensity(&c, 1, 16000.0, -23000.0, 700000ULL) == 0.0f,
          "expired storm cell yields 0.0");

    // Superposition clamps to 1.0
    StormCellNet pair[2] = { c, c };
    const float clamped = evaluate_regional_rain_intensity(pair, 2, 11000.0, -20500.0, 200000ULL);
    check(std::fabs(clamped - 1.0f) < 1e-6f, "superposition clamped to 1.0");

    // Wet grip floor
    check(compute_wet_grip_pct(0.0f, 68) == 100, "dry grip == 100%");
    check(compute_wet_grip_pct(1.0f, 68) == 68, "saturated grip == floor 68%");
    printf("  [ok] 2D storm-cell evaluator & Rust/C++ golden parity\n");
}

static void test_strictly_binary_weather_hysteresis() {
    BinaryWeatherHysteresis hyst;

    // 1. Not ready in world -> never emits
    auto d0 = hyst.update(0.80f, 1.0f, /*world_ready=*/false, false);
    check(!d0.should_issue, "does not emit while world not ready");

    // 2. Initial world join while dry -> forced 'f', strictly binary 0.0
    auto d_init = hyst.update(0.10f, 1.0f, true, false);
    check(d_init.should_issue && d_init.forced && d_init.prism_weather == 0,
          "initial join dry emits forced weather 0");
    check(d_init.bad_weather_factor == 0.0f, "initial dry factor strictly 0.0");
    check(format_bad_weather_factor_cmd(d_init.prism_weather) == "uset g_bad_weather_factor \"0.0\"",
          "factor cmd strictly \"0.0\"");
    check(format_set_weather_cmd(d_init.prism_weather, d_init.forced) == "g_set_weather 0 f",
          "initial join uses g_set_weather 0 f");

    // 3. Deadband (0.20 < I < 0.35) does NOT enter rain even after 60 s
    for (int s = 0; s < 60; ++s) {
        auto d = hyst.update(0.30f, 1.0f, true, false);
        check(!d.should_issue, "deadband 0.30 never triggers rain");
    }

    // 4. Enter rain (>= 0.35): must wait full 45s dwell AND transition_active == false!
    for (int s = 0; s < 44; ++s) {
        auto d = hyst.update(0.55f, 1.0f, true, false);
        check(!d.should_issue, "dwell < 45s holds before entering rain");
    }
    // At 45s, if Prism3D transition_active ([weather_ctrl + 0x457C]) == 1 -> MUST HOLD!
    auto d_blocked = hyst.update(0.55f, 1.0f, true, /*weather_transition_active=*/true);
    check(!d_blocked.should_issue, "transition_active == 1 blocks g_set_weather interruption");

    // Once transition_active clears -> emits strictly binary 1.0 + interpolated `i`!
    auto d_enter = hyst.update(0.55f, 1.0f, true, false);
    check(d_enter.should_issue && !d_enter.forced && d_enter.prism_weather == 1,
          "enters rain with interpolated 'i' after 45s dwell & transition clear");
    check(d_enter.bad_weather_factor == 1.0f, "rain factor strictly 1.0 (NEVER fractional)");
    check(format_bad_weather_factor_cmd(d_enter.prism_weather) == "uset g_bad_weather_factor \"1.0\"",
          "rain factor cmd strictly \"1.0\"");
    check(format_set_weather_cmd(d_enter.prism_weather, d_enter.forced) == "g_set_weather 1 i",
          "live rain transition uses g_set_weather 1 i");

    // 5. While raining, 0.25 stays in rain (hysteresis deadband prevents oscillation)
    for (int s = 0; s < 60; ++s) {
        auto d = hyst.update(0.25f, 1.0f, true, false);
        check(!d.should_issue, "hysteresis deadband 0.25 stays in rain");
    }

    // 6. Exhaustive sweep across 0.00..1.00 proving fractional bad_weather_factor is NEVER emitted
    for (int step = 0; step <= 100; ++step) {
        const float inten = static_cast<float>(step) / 100.0f;
        for (int s = 0; s < 50; ++s) {
            auto d = hyst.update(inten, 1.0f, true, false);
            if (d.should_issue) {
                const bool strictly_binary = (d.bad_weather_factor == 0.0f || d.bad_weather_factor == 1.0f);
                check(strictly_binary, "emitted bad_weather_factor is strictly 0.0 or 1.0");
                const std::string fcmd = format_bad_weather_factor_cmd(d.prism_weather);
                check(fcmd == "uset g_bad_weather_factor \"0.0\"" ||
                      fcmd == "uset g_bad_weather_factor \"1.0\"",
                      "formatted cvar command is strictly binary");
            }
        }
    }
    printf("  [ok] strictly-binary weather hysteresis (zero fractional factors)\n");
}

static void test_wiper_sync_and_3d_animation() {
    check(vrm::decode_lamps(FLAG_WIPERS, 0).wipers, "FLAG_WIPERS decodes wipers=true");
    check(vrm::decode_lamps(0, LSTATE_WIPERS).wipers, "LSTATE_WIPERS decodes wipers=true");
    check(!vrm::decode_lamps(0, 0).wipers, "zero flags decodes wipers=false");

    vrm::VehicleVisual vis_off;
    vis_off.pose = {100.0, 0.0, -200.0, 0.0f, 0.0f, 0.0f};
    vis_off.lamps = vrm::decode_lamps(0, 0);
    vrm::RenderModel model_off;
    vrm::build_vehicle_model(vis_off, vrm::DetailLevel::Near, model_off);

    vrm::VehicleVisual vis_on_a = vis_off;
    vis_on_a.lamps = vrm::decode_lamps(FLAG_WIPERS, LSTATE_WIPERS);
    vis_on_a.wiper_phase_rad = 0.0f;
    vrm::RenderModel model_on_a;
    vrm::build_vehicle_model(vis_on_a, vrm::DetailLevel::Near, model_on_a);

    vrm::VehicleVisual vis_on_b = vis_on_a;
    vis_on_b.wiper_phase_rad = 3.14159f; // opposite end of sweep
    vrm::RenderModel model_on_b;
    vrm::build_vehicle_model(vis_on_b, vrm::DetailLevel::Near, model_on_b);

    check(model_on_a.lines.size() == model_off.lines.size() + 2,
          "wipers active adds 2 animated windshield wiper blade lines");
    // Verify blade tip position changes between phase 0 and phase pi
    const vrm::Line& blade_a = model_on_a.lines[0];
    const vrm::Line& blade_b = model_on_b.lines[0];
    const float tip_delta = std::hypot(blade_a.b.x - blade_b.b.x, blade_a.b.y - blade_b.b.y);
    check(tip_delta > 0.3f, "wiper blades sweep visibly across windscreen");
    printf("  [ok] wiper lamp decoding & 3D windshield wiper animation\n");
}

static void test_3d_road_event_barrier_geometry() {
    // Active roadwork event at high coordinate (150 km) to check double origin precision
    auto pkt = make_valid_road_event(42, 150000.25, -150000.75);
    auto ev = decode_road_event_packet(pkt);
    RoadEventRenderModel model;
    build_road_event_geometry(ev, 0.1f, model);

    check(model.origin_x == 150000.25 && model.origin_z == -150000.75,
          "double world origin preserved without float32 quantization");

    int cones = 0, barriers = 0, beacons = 0, chevrons = 0;
    for (const auto& f : model.faces) {
        if (f.kind == RoadEventPropKind::Cone) ++cones;
        else if (f.kind == RoadEventPropKind::Barrier) ++barriers;
        else if (f.kind == RoadEventPropKind::Beacon) ++beacons;
        else if (f.kind == RoadEventPropKind::ChevronSign) ++chevrons;
        for (int k = 0; k < f.count; ++k) {
            check(std::isfinite(f.v[k].x) && std::isfinite(f.v[k].y) && std::isfinite(f.v[k].z),
                  "event vertex coordinates finite");
        }
    }
    check(cones > 0, "Active roadwork builds 3D traffic cones");
    check(barriers > 0, "Active roadwork builds striped barriers");
    check(beacons > 0, "Active roadwork builds flashing emergency beacons");
    check(chevrons > 0, "Active roadwork builds overhead warning chevron sign");

    // Announced state: preview cones + beacons + chevron, NO hard barrier wall yet
    ev.event_state = ROAD_EVENT_STATE_ANNOUNCED;
    build_road_event_geometry(ev, 0.1f, model);
    int announced_barriers = 0;
    for (const auto& f : model.faces) {
        if (f.kind == RoadEventPropKind::Barrier) ++announced_barriers;
    }
    check(announced_barriers == 0, "Announced state omits hard barriers");

    // PoliceStop emits alternating blue/red beacons
    ev.event_state = ROAD_EVENT_STATE_ACTIVE;
    ev.event_class = ROAD_EVENT_CLASS_POLICE_STOP;
    build_road_event_geometry(ev, 0.1f, model);
    bool has_blue = false, has_red = false;
    for (const auto& f : model.faces) {
        if (f.kind == RoadEventPropKind::Beacon) {
            if (f.b > 0.7f && f.r < 0.3f) has_blue = true;
            if (f.r > 0.7f && f.b < 0.3f) has_red = true;
        }
    }
    check(has_blue && has_red, "PoliceStop builds red & blue flashing beacons");

    // Native exterior wiper phase helper (`advance_wiper_phase_0_1` in actor_probe.hpp)
    float cycle_t = 0.0f;
    float p0 = TruckRoad::native::advance_wiper_phase_0_1(cycle_t, false, 0.016f, 1.0f);
    check(p0 == 0.0f && cycle_t == 0.0f, "native wiper phase stays parked at 0.0 when wipers OFF");
    float p_mid = TruckRoad::native::advance_wiper_phase_0_1(cycle_t, true, 0.25f, 1.0f);
    float p_peak = TruckRoad::native::advance_wiper_phase_0_1(cycle_t, true, 0.25f, 1.0f);
    check(std::fabs(p_mid - 0.5f) < 1e-4f, "quarter cycle reaches midpoint 0.5");
    check(std::fabs(p_peak - 1.0f) < 1e-4f, "half cycle reaches full sweep peak 1.0");
    // Turn wipers off mid-sweep: must smoothly return to 0.0 park position
    for (int step = 0; step < 20; ++step) {
        p_peak = TruckRoad::native::advance_wiper_phase_0_1(cycle_t, false, 0.05f, 1.0f);
        check(p_peak >= 0.0f && p_peak <= 1.0f, "native wiper phase strictly clamped to [0, 1]");
    }
    check(p_peak == 0.0f && cycle_t == 0.0f, "native wiper smoothly returns to 0.0 park after turning OFF");
    printf("  [ok] 3D road-event barrier, cone, beacon & chevron geometry + native wiper phase\n");
}

int main() {
    printf("world_events tests (HAT 2 — WORLD)\n");
    test_packet_sizes_and_enums();
    test_packet_sanitization_and_event_cap();
    test_storm_cell_evaluation_and_rust_parity();
    test_strictly_binary_weather_hysteresis();
    test_wiper_sync_and_3d_animation();
    test_3d_road_event_barrier_geometry();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
