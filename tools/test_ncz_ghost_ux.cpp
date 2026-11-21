// Standalone unit tests for HAT 4:
//   - ncz_zones.txt parsing + Service-over-Loading priority + real 1,161-zone file load
//   - Built-in fallback major European city/depot/port NCZ hits & misses
//   - Telemetry-based NCZ triggers (service/garage/ferry/train/refuel, parked in 1:3 depot,
//     and anti-exploit rejection on 1:19 open highway)
//   - Local 10 s Spawn / NCZ-exit Ghost countdown ("[GHOST: 8s]"), "[NCZ]" badge + sublabel,
//     and SAT 2D overlap hold ("[GHOST: OVERLAP]" + localized overlap warning banner)
//
// Build & run:
//   g++ -std=c++17 -O2 -I client/include -o test_ncz_ghost_ux.exe tools/test_ncz_ghost_ux.cpp
//   ./test_ncz_ghost_ux.exe

#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include "ncz_zones.hpp"

using namespace TruckRoad;
using namespace TruckRoad::ncz;
using namespace std::chrono;

static int g_checks = 0;
static int g_failed = 0;

static void check(bool cond, const char* msg) {
    ++g_checks;
    if (!cond) {
        ++g_failed;
        printf("  [FAIL] %s\n", msg);
    }
}

static void test_parse_ncz_zones_text_and_priority() {
    const std::string sample =
        "# comment line\n"
        "\n"
        "loading  Dealer_Overlap   -50112.0  -48608.0   55.0\n"
        "service  Service_Overlap  -50087.0  -48602.0   65.0\n"
        "custom   Event_Yard        1000.0    2000.0   120.0\n"
        "unknown  Bad_Kind           100.0     200.0    50.0\n"
        "service  Bad_Radius         100.0     200.0     0.0\n"
        "loading  Huge_Radius        100.0     200.0  5000.0\n"
        "loading  Incomplete         100.0     200.0\n";

    auto zones = NczZoneRegistry::parse_text(sample);
    check(zones.size() == 3, "parses exactly 3 valid zones and ignores malformed/comment lines");

    NczZoneRegistry reg;
    reg.set_zones(zones, /*is_fallback=*/false);
    check(reg.size() == 3 && !reg.is_using_fallback(), "registry stores parsed zones");

    // Overlapping Service + Loading must prioritize Service (matching server/src/zones.rs)
    const NczZone* hit = reg.find_zone(-50087.0, -48602.0);
    check(hit != nullptr && hit->kind == ZoneKind::Service && hit->name == "Service_Overlap",
          "overlapping Service + Loading prioritizes Service");

    // Custom zone hit inside radius and miss outside radius
    const NczZone* custom_in = reg.find_zone(1090.0, 2000.0);
    check(custom_in != nullptr && custom_in->kind == ZoneKind::Custom && custom_in->name == "Event_Yard",
          "custom zone hit inside 120 m radius");
    check(reg.find_zone(1125.0, 2000.0) == nullptr, "custom zone miss outside 120 m radius");

    // Non-finite & extreme coordinates safely return nullptr
    check(reg.find_zone(std::numeric_limits<double>::quiet_NaN(), 0.0) == nullptr,
          "NaN x returns nullptr safely");
    check(reg.find_zone(0.0, std::numeric_limits<double>::infinity()) == nullptr,
          "Inf z returns nullptr safely");
    check(reg.find_zone(1e12, 1e12) == nullptr, "extreme out-of-world coords return nullptr");

    // Verify real repo `bin/ncz_zones.txt` loads cleanly if run from repo root
    NczZoneRegistry real_reg;
    if (real_reg.load_file("bin/ncz_zones.txt")) {
        check(real_reg.size() == 1161, "real bin/ncz_zones.txt parses all 1,161 zones");
        const NczZone* calais_svc = real_reg.find_zone(-29999.0, -4705.4);
        check(calais_svc != nullptr && calais_svc->kind == ZoneKind::Service,
              "real ncz_zones.txt hits Calais Service");
    }

    printf("  [ok] ncz_zones.txt parsing & spatial lookup\n");
}

static void test_builtin_fallback_hubs() {
    NczZoneRegistry reg;
    const bool loaded_file = reg.load_from_paths_or_fallback({
        "nonexistent_dir_xyz/ncz_zones.txt",
        "also_missing/ncz_zones.txt"
    });
    check(!loaded_file && reg.is_using_fallback(), "missing files trigger built-in EU fallback table");
    check(reg.size() >= 55, "built-in fallback contains comprehensive EU city/depot/port hubs");

    // Major base-map European city service/depot/port NCZ hits
    const NczZone* calais_port = reg.find_zone(-30560.0, -5230.0);
    check(calais_port != nullptr && calais_port->name == "Calais_Port", "fallback hits Calais Port");

    const NczZone* calais_svc = reg.find_zone(-29999.0, -4705.4);
    check(calais_svc != nullptr && calais_svc->name == "Calais_Service" && calais_svc->kind == ZoneKind::Service,
          "fallback hits Calais Service");

    const NczZone* duisburg_svc = reg.find_zone(-14222.0, -6929.5);
    check(duisburg_svc != nullptr && duisburg_svc->name == "Duisburg_Service",
          "fallback hits Duisburg Service");

    const NczZone* duisburg_depot = reg.find_zone(-14574.2, -7567.7);
    check(duisburg_depot != nullptr && duisburg_depot->name == "Duisburg_KAARFOR",
          "fallback hits Duisburg depot");

    const NczZone* rotterdam_port = reg.find_zone(-20362.2, -8793.6);
    check(rotterdam_port != nullptr && rotterdam_port->name == "Rotterdam_Europort",
          "fallback hits Rotterdam Europort");

    const NczZone* dover_port = reg.find_zone(-33197.3, -7507.8);
    check(dover_port != nullptr && dover_port->name == "Dover_Port", "fallback hits Dover Port");

    const NczZone* berlin_svc = reg.find_zone(10373.6, -9208.9);
    check(berlin_svc != nullptr && berlin_svc->name == "Berlin_Service", "fallback hits Berlin Service");

    const NczZone* paris_svc = reg.find_zone(-28842.4, 4982.9);
    check(paris_svc != nullptr && paris_svc->name == "Paris_Service", "fallback hits Paris Service");

    const NczZone* hamburg_svc = reg.find_zone(-1008.1, -15858.8);
    check(hamburg_svc != nullptr && hamburg_svc->name == "Hamburg_Service", "fallback hits Hamburg Service");

    const NczZone* prague_svc = reg.find_zone(14835.8, 3858.7);
    check(prague_svc != nullptr && prague_svc->name == "Prague_Service", "fallback hits Prague Service");

    const NczZone* milan_svc = reg.find_zone(-5747.8, 29156.6);
    check(milan_svc != nullptr && milan_svc->name == "Milan_Service", "fallback hits Milan Service");

    const NczZone* vienna_svc = reg.find_zone(21158.6, 17056.7);
    check(vienna_svc != nullptr && vienna_svc->name == "Vienna_Service", "fallback hits Vienna Service");

    // Open Calais-Duisburg C-D road highway point -> MUST NOT be NCZ!
    check(reg.find_zone(-22000.0, -5500.0) == nullptr,
          "open C-D highway corridor is NOT inside any fallback NCZ");
    check(reg.find_zone(0.0, 0.0) == nullptr, "origin (0,0) is NOT inside any fallback NCZ");

    printf("  [ok] built-in EU fallback hubs (hits & misses)\n");
}

static void test_telemetry_ncz_triggers() {
    // 1. Explicit in_service_or_garage -> NCZ active
    TelemetryNczInput t1{};
    t1.in_game = true;
    t1.in_service_or_garage = true;
    auto e1 = evaluate_telemetry_ncz(t1);
    check(e1.active && !e1.reason_name.empty(), "in_service_or_garage triggers telemetry NCZ");

    // 2. Ferry / Train / Refuel special events -> NCZ active
    TelemetryNczInput t_ferry{};
    t_ferry.in_game = true;
    t_ferry.special_ferry = true;
    check(evaluate_telemetry_ncz(t_ferry).active, "special_ferry triggers telemetry NCZ");

    TelemetryNczInput t_refuel{};
    t_refuel.in_game = true;
    t_refuel.special_refuel = true;
    check(evaluate_telemetry_ncz(t_refuel).active, "special_refuel triggers telemetry NCZ");

    // 3. Parked with electric+engine OFF + park brake ON at zero speed inside 1:3 city/depot scale -> NCZ active
    TelemetryNczInput t_park_depot{};
    t_park_depot.in_game = true;
    t_park_depot.speed_kph = 0.0f;
    t_park_depot.local_scale = 3.0f;
    t_park_depot.park_brake = true;
    t_park_depot.electric_enabled = false;
    t_park_depot.engine_enabled = false;
    auto e_park = evaluate_telemetry_ncz(t_park_depot);
    check(e_park.active, "parked electric-off at 0 km/h in 1:3 city/depot scale triggers telemetry NCZ");

    // 4. Driving in 1:3 city with engine ON -> NOT telemetry NCZ
    TelemetryNczInput t_drive_city{};
    t_drive_city.in_game = true;
    t_drive_city.speed_kph = 45.0f;
    t_drive_city.local_scale = 3.0f;
    t_drive_city.park_brake = false;
    t_drive_city.electric_enabled = true;
    t_drive_city.engine_enabled = true;
    check(!evaluate_telemetry_ncz(t_drive_city).active, "driving in city is NOT telemetry NCZ");

    // 5. Anti-exploit: stopping on 1:19 open highway with engine/electric off -> MUST NOT trigger NCZ!
    TelemetryNczInput t_hwy_stop{};
    t_hwy_stop.in_game = true;
    t_hwy_stop.speed_kph = 0.0f;
    t_hwy_stop.local_scale = 19.0f;
    t_hwy_stop.park_brake = true;
    t_hwy_stop.electric_enabled = false;
    t_hwy_stop.engine_enabled = false;
    check(!evaluate_telemetry_ncz(t_hwy_stop).active,
          "anti-exploit: parked electric-off on 1:19 highway does NOT trigger telemetry NCZ");

    // 6. Main menu (!in_game) -> never triggers
    TelemetryNczInput t_menu{};
    t_menu.in_game = false;
    t_menu.in_service_or_garage = true;
    check(!evaluate_telemetry_ncz(t_menu).active, "main menu (!in_game) does not trigger NCZ");

    printf("  [ok] telemetry-based NCZ evaluation\n");
}

static void test_ghost_countdown_ncz_badges_and_sat_overlap_hold() {
    NczZoneRegistry reg;
    reg.load_builtin_fallback();

    LocalGhostNczTracker tracker;
    const auto t0 = steady_clock::now();

    // Open highway position (outside any NCZ)
    TelemetryNczInput hwy{};
    hwy.in_game = true;
    hwy.pos_x = -22000.0;
    hwy.pos_z = -5500.0;
    hwy.speed_kph = 80.0f;
    hwy.local_scale = 19.0f;

    // 1. Enter driving session -> 10 s Spawn Ghost Mode countdown
    tracker.on_enter_session(t0);
    auto st_2s = tracker.update(t0 + milliseconds(2100), hwy, reg, /*overlapping=*/0);
    check(st_2s.in_ghost_mode, "t=2.1s after spawn is in Ghost Mode");
    check(st_2s.ghost_remaining_sec == 8, "t=2.1s remaining countdown is 8s (ceil(7.9s))");
    check(!st_2s.in_ncz, "highway spawn is not in NCZ");
    check(format_ghost_badge(st_2s) == "[GHOST: 8s]", "HUD badge formats exactly as '[GHOST: 8s]'");
    check(format_ncz_badge(st_2s).empty(), "no [NCZ] badge on highway");
    check(format_overlap_warning(st_2s, true).empty(), "no overlap warning when separated");

    // 2. Timer expires at t=11s WHILE SAT 2D overlap continues -> MUST hold Ghost Mode!
    auto st_11s_ov = tracker.update(t0 + seconds(11), hwy, reg, /*overlapping=*/1);
    check(st_11s_ov.in_ghost_mode, "t=11s overlapping holds Ghost Mode active");
    check(st_11s_ov.ghost_remaining_sec == 0, "t=11s timer has reached 0");
    check(st_11s_ov.sat_overlap_active && st_11s_ov.held_by_overlap,
          "sat_overlap_active and held_by_overlap both true");
    check(format_ghost_badge(st_11s_ov) == "[GHOST: OVERLAP]",
          "HUD badge switches to '[GHOST: OVERLAP]' when timer expired while intersecting");
    check(format_overlap_warning(st_11s_ov, true) == "COLLISION OVERLAP - SEPARATE VEHICLES",
          "EN overlap warning banner formatted cleanly");
    check(format_overlap_warning(st_11s_ov, false) == "ARAC KESISIMI - AYRILINIZ (GHOST AKTIF)",
          "TR overlap warning banner formatted cleanly");

    // Multiple overlapping vehicles include count suffix
    auto st_12s_ov2 = tracker.update(t0 + seconds(12), hwy, reg, /*overlapping=*/2);
    check(st_12s_ov2.overlapping_vehicle_count == 2, "tracks multiple overlapping vehicles");
    check(format_overlap_warning(st_12s_ov2, true) == "COLLISION OVERLAP - SEPARATE VEHICLES (2)",
          "EN overlap warning includes multi-vehicle count");

    // 3. Vehicles separate at t=13s -> cleanly exits Ghost Mode into solid!
    auto st_13s_sep = tracker.update(t0 + seconds(13), hwy, reg, /*overlapping=*/0);
    check(!st_13s_sep.in_ghost_mode && !st_13s_sep.sat_overlap_active && !st_13s_sep.held_by_overlap,
          "exits Ghost Mode cleanly once vehicles separate after timer expiry");
    check(format_ghost_badge(st_13s_sep).empty(), "ghost badge hides when solid");

    // 4. Drive into Calais Service NCZ at t=20s -> immediate [NCZ] badge + zone sublabel!
    TelemetryNczInput calais = hwy;
    calais.pos_x = -29999.0;
    calais.pos_z = -4705.4;
    calais.speed_kph = 15.0f;
    calais.local_scale = 3.0f;
    auto st_ncz = tracker.update(t0 + seconds(20), calais, reg, /*overlapping=*/0);
    check(st_ncz.in_ncz && st_ncz.in_ghost_mode, "entering Calais Service activates NCZ + Ghost protection");
    check(format_ncz_badge(st_ncz) == "[NCZ]", "NCZ badge formats as '[NCZ]'");
    check(format_ncz_zone_label(st_ncz) == "Calais Service", "NCZ zone sublabel formats cleanly");

    // 5. Exit Calais Service NCZ at t=30s -> grants fresh 10 s NCZ-exit Ghost countdown!
    auto st_exit = tracker.update(t0 + seconds(30), hwy, reg, /*overlapping=*/0);
    check(!st_exit.in_ncz && st_exit.in_ghost_mode && st_exit.ghost_remaining_sec == 10,
          "exiting NCZ grants fresh 10 s Ghost Mode grace countdown");
    check(format_ghost_badge(st_exit) == "[GHOST: 10s]", "NCZ-exit badge shows '[GHOST: 10s]'");

    // 6. SAT 2D footprint counter (works identically in ImGui & Native modes)
    std::vector<VehicleFootprint> remotes = {
        { -22001.0, -5501.0, 0.0f, false, false }, // overlapping real player truck
        { -22000.5, -5500.5, 0.0f, false, true  }, // AI traffic -> ignored
        { -22010.0, -5500.0, 0.0f, true,  false }, // separated by 10 m laterally -> no overlap
        { -22000.0, -5515.0, 0.0f, true,  false }, // trailer truck 15 m ahead -> clear of bobtail (13.6m), overlaps local trailer (18.5m)
    };
    const int ov_no_trl = count_overlapping_vehicles_xz(-22000.0, -5500.0, 0.0f, false, remotes, 0.75);
    const int ov_with_trl = count_overlapping_vehicles_xz(-22000.0, -5500.0, 0.0f, true, remotes, 0.75);
    check(ov_no_trl == 1, "SAT 2D overlap counter finds 1 overlapping player truck (ignores AI)");
    check(ov_with_trl == 2, "SAT 2D overlap counter accounts for trailer length (finds 2 overlaps)");

    printf("  [ok] Ghost countdown, [NCZ] badge, NCZ-exit 10s grace, and SAT 2D overlap hold\n");
}

int main() {
    printf("ncz_ghost_ux tests (HAT 4)\n");
    test_parse_ncz_zones_text_and_priority();
    test_builtin_fallback_hubs();
    test_telemetry_ncz_triggers();
    test_ghost_countdown_ncz_badges_and_sat_overlap_hold();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
