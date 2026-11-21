#pragma once

/// ─────────────────────────────────────────────────────────────────────────────
///  Client-Side No-Collision Zone (NCZ) Registry, Telemetry NCZ Evaluator,
///  SAT 2D Overlap Aggregator, and Local Ghost/NCZ HUD State Machine.
///
///  Header-only and platform-independent so unit tests (`tools/test_ncz_ghost_ux.cpp`)
///  compile and execute standalone without Win32 or ImGui dependencies.
///
///  Design:
///   1. Parses `ncz_zones.txt` using the exact same format as `server/src/zones.rs`:
///        `service|loading|custom <name> <x> <z> <radius_m>`
///      with an O(1) 500 m spatial hash grid and Service-over-Loading priority.
///   2. Ships a built-in fallback table of major base-map European city
///      service / garage / depot / port NCZ hubs (real ETS2 1.62 coordinates)
///      so local NCZ detection works even when `ncz_zones.txt` is not next to the DLL.
///   3. Evaluates local NCZ from BOTH spatial lookup AND live SCS telemetry state
///      (in-service/garage/ferry/train/refuel, parked with electric off in 1:3
///      city/depot scale, plus authoritative `FLAG_IN_NCZ` from server).
///   4. Tracks `LocalGhostNczStatus`: 10 s Spawn / NCZ-exit Ghost countdown
///      (matching `interp::kSpawnGhostDurationSec`), live SAT 2D overlap hold
///      (works in BOTH ImGui 3D fallback AND Native 3D actor modes), and clean
///      HUD badge / overlap warning formatters.
/// ─────────────────────────────────────────────────────────────────────────────

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "interp_math.hpp"

namespace TruckRoad {
namespace ncz {

enum class ZoneKind : uint8_t {
    Service = 0,
    Loading = 1,
    Custom  = 2,
};

struct NczZone {
    ZoneKind    kind = ZoneKind::Loading;
    std::string name;
    double      x = 0.0;
    double      z = 0.0;
    double      radius_m = 65.0;
};

/// Minimal telemetry snapshot required to evaluate local NCZ status.
/// Kept independent of Windows headers so unit tests can construct it directly.
struct TelemetryNczInput {
    bool   in_game = false;
    bool   game_paused = false;
    double pos_x = 0.0;
    double pos_z = 0.0;
    float  speed_kph = 0.0f;
    float  local_scale = 0.0f;          ///< SCS common_f.scale (3.0 city/depot, 19.0 highway)
    bool   park_brake = false;          ///< SCS truck_b.parkBrake (offset 1566)
    bool   electric_enabled = true;     ///< SCS truck_b.electricEnabled (offset 1575)
    bool   engine_enabled = true;       ///< SCS truck_b.engineEnabled (offset 1576)
    bool   in_service_or_garage = false;///< Derived/explicit service or garage UI state
    bool   special_ferry = false;       ///< SCS special_b.ferry (offset 4306)
    bool   special_train = false;       ///< SCS special_b.train (offset 4307)
    bool   special_refuel = false;      ///< SCS special_b.refuel (offset 4308)
    bool   server_in_ncz = false;       ///< Server-signaled FLAG_IN_NCZ (if known)
};

/// Result of telemetry-side NCZ evaluation (independent of spatial lookup).
struct TelemetryNczEval {
    bool        active = false;
    std::string reason_name;
};

/// Lightweight remote vehicle footprint for SAT 2D XZ overlap checking.
struct VehicleFootprint {
    double pos_x = 0.0;
    double pos_z = 0.0;
    float  heading_deg = 0.0f;
    bool   has_trailer = false;
    bool   is_ai_traffic = false;
};

/// Live HUD & runtime status of local Ghost Mode, NCZ, and SAT 2D overlap.
struct LocalGhostNczStatus {
    bool        in_ghost_mode = false;
    int         ghost_remaining_sec = 0;   ///< Live countdown in seconds (e.g. 8 -> "[GHOST: 8s]")
    bool        in_ncz = false;
    std::string ncz_zone_name;
    bool        ncz_from_telemetry = false;
    bool        sat_overlap_active = false;
    int         overlapping_vehicle_count = 0;
    bool        held_by_overlap = false;   ///< True when Ghost Mode is held active due to SAT overlap
    bool        held_by_timer = false;     ///< True when 10 s spawn/NCZ-exit countdown is active
};

/// Spatial hash key matching `server/src/zones.rs` (500 m cells).
struct GridKey {
    int32_t gx = 0;
    int32_t gz = 0;
    bool operator==(const GridKey& o) const { return gx == o.gx && gz == o.gz; }
};

struct GridKeyHash {
    size_t operator()(const GridKey& k) const {
        const uint64_t a = static_cast<uint32_t>(k.gx);
        const uint64_t b = static_cast<uint32_t>(k.gz);
        uint64_t h = (a << 32) ^ b;
        h ^= (h >> 33);
        h *= 0xff51afd7ed558ccdULL;
        h ^= (h >> 33);
        return static_cast<size_t>(h);
    }
};

/// Built-in fallback table of major base-map European city service / garage /
/// depot / port NCZ zones (verified coordinates from `bin/ncz_zones.txt`,
/// ETS2 1.62). Used automatically when `ncz_zones.txt` is absent next to DLL.
inline std::vector<NczZone> builtin_fallback_zones() {
    return {
        // ── Calais (Port, Service, Garage, Depots) ───────────────────────────
        {ZoneKind::Service, "Calais_Service",        -29999.0,  -4705.4,  65.0},
        {ZoneKind::Custom,  "Calais_Port",           -30560.0,  -5230.0, 120.0},
        {ZoneKind::Loading, "Calais_Garage",         -30123.5,  -4737.2,  60.0},
        {ZoneKind::Loading, "Calais_Dealer",         -29990.1,  -4773.7,  55.0},
        {ZoneKind::Loading, "Calais_NBFC",           -30243.2,  -4910.6,  85.0},
        {ZoneKind::Loading, "Calais_LKWLOG",         -30086.9,  -4880.2,  85.0},
        {ZoneKind::Loading, "Calais_STOKES",         -29899.3,  -4903.5,  85.0},

        // ── Duisburg (Services, Garage, Depots, Port) ────────────────────────
        {ZoneKind::Service, "Duisburg_Service",      -14222.0,  -6929.5,  65.0},
        {ZoneKind::Service, "Duisburg_Service_East", -13511.9,  -6815.0,  65.0},
        {ZoneKind::Loading, "Duisburg_Garage",       -14091.8,  -7053.9,  60.0},
        {ZoneKind::Loading, "Duisburg_Dealer",       -13504.4,  -6795.4,  55.0},
        {ZoneKind::Loading, "Duisburg_KAARFOR",      -14574.2,  -7567.7,  85.0},
        {ZoneKind::Loading, "Duisburg_LKWLOG",       -14313.1,  -6384.5,  85.0},
        {ZoneKind::Loading, "Duisburg_DFH",          -14065.8,  -7560.2,  85.0},
        {ZoneKind::Loading, "Duisburg_CNP",          -14060.9,  -6354.4,  85.0},
        {ZoneKind::Loading, "Duisburg_ITCC",         -14058.3,  -8318.0,  85.0},
        {ZoneKind::Loading, "Duisburg_CONT_PORT",    -13936.5,  -7459.4,  85.0},

        // ── Rotterdam & Europort ─────────────────────────────────────────────
        {ZoneKind::Service, "Rotterdam_Service",     -18317.0,  -9760.2,  65.0},
        {ZoneKind::Loading, "Rotterdam_Europort",    -20362.2,  -8793.6, 110.0},
        {ZoneKind::Loading, "Rotterdam_Garage",      -18392.1,  -9667.5,  60.0},
        {ZoneKind::Loading, "Rotterdam_Dealer",      -18968.2,  -9629.6,  55.0},
        {ZoneKind::Loading, "Rotterdam_POSPED",      -20037.4,  -9175.0,  85.0},
        {ZoneKind::Loading, "Rotterdam_SELLPLAN",    -18469.3,  -9744.8,  85.0},
        {ZoneKind::Loading, "Rotterdam_CNP",         -21910.4,  -9390.2,  85.0},
        {ZoneKind::Loading, "Rotterdam_SANBUILD",    -23666.3,  -7680.2,  85.0},

        // ── Dover (Port, Service, Garage, Depots) ────────────────────────────
        {ZoneKind::Service, "Dover_Service",         -33255.5,  -7730.9,  65.0},
        {ZoneKind::Loading, "Dover_Port",            -33197.3,  -7507.8,  95.0},
        {ZoneKind::Loading, "Dover_Garage",          -33418.4,  -7408.5,  60.0},
        {ZoneKind::Loading, "Dover_LKWLOG",          -33099.1,  -7644.0,  85.0},
        {ZoneKind::Loading, "Dover_EUROACRES",       -33094.0,  -8393.4,  85.0},

        // ── Berlin ───────────────────────────────────────────────────────────
        {ZoneKind::Service, "Berlin_Service",         10373.6,  -9208.9,  65.0},
        {ZoneKind::Loading, "Berlin_Garage",          10397.6,  -9130.6,  60.0},
        {ZoneKind::Loading, "Berlin_Dealer",          10384.8,  -9225.8,  55.0},
        {ZoneKind::Loading, "Berlin_EUROGOODIES",      9921.4, -10606.9,  85.0},
        {ZoneKind::Loading, "Berlin_DFH",             10292.9, -10775.8,  85.0},
        {ZoneKind::Loading, "Berlin_NBFC",            10603.6, -10950.7,  85.0},

        // ── Paris ────────────────────────────────────────────────────────────
        {ZoneKind::Service, "Paris_Service",         -28842.4,   4982.9,  65.0},
        {ZoneKind::Loading, "Paris_Dealer",          -28832.5,   4953.2,  55.0},
        {ZoneKind::Loading, "Paris_TRADEAUX",        -28771.3,   4777.7,  85.0},
        {ZoneKind::Loading, "Paris_IKA_BOHAG",       -28165.1,   5325.7,  85.0},
        {ZoneKind::Loading, "Paris_BHV",             -29239.2,   4185.5,  85.0},

        // ── Hamburg ──────────────────────────────────────────────────────────
        {ZoneKind::Service, "Hamburg_Service",        -1008.1, -15858.8,  65.0},
        {ZoneKind::Loading, "Hamburg_Garage",         -1114.2, -16704.2,  60.0},
        {ZoneKind::Loading, "Hamburg_CONT_PORT",      -2365.2, -16357.9,  85.0},
        {ZoneKind::Loading, "Hamburg_RT_LOG",         -2675.9, -16530.6,  85.0},
        {ZoneKind::Loading, "Hamburg_NS_OIL",         -1321.9, -15924.4,  85.0},

        // ── Prague ───────────────────────────────────────────────────────────
        {ZoneKind::Service, "Prague_Service",         14835.8,   3858.7,  65.0},
        {ZoneKind::Loading, "Prague_Garage",          14499.8,   3596.8,  60.0},
        {ZoneKind::Loading, "Prague_Dealer",          14830.6,   3827.9,  55.0},
        {ZoneKind::Loading, "Prague_SELLPLAN",        14046.6,   3729.8,  85.0},
        {ZoneKind::Loading, "Prague_EUROGOODIES",     14145.3,   3609.8,  85.0},
        {ZoneKind::Loading, "Prague_TRADEAUX",        14633.4,   3813.7,  85.0},

        // ── Milan ────────────────────────────────────────────────────────────
        {ZoneKind::Service, "Milan_Service",          -5747.8,  29156.6,  65.0},
        {ZoneKind::Loading, "Milan_Garage",           -6559.3,  29400.2,  60.0},
        {ZoneKind::Loading, "Milan_Dealer",           -5723.2,  29163.7,  55.0},
        {ZoneKind::Loading, "Milan_CARGOTRAS",        -6433.9,  29182.0,  85.0},
        {ZoneKind::Loading, "Milan_SCANIA_DLR",       -5734.3,  29146.4,  85.0},

        // ── Vienna ───────────────────────────────────────────────────────────
        {ZoneKind::Service, "Vienna_Service",         21158.6,  17056.7,  65.0},
        {ZoneKind::Loading, "Vienna_Garage",          21192.8,  16987.6,  60.0},
        {ZoneKind::Loading, "Vienna_Dealer",          21183.5,  17059.8,  55.0},
        {ZoneKind::Loading, "Vienna_SELLPLAN",        20705.3,  15893.8,  85.0},
        {ZoneKind::Loading, "Vienna_EUROGOODIES",     20936.2,  16122.2,  85.0},
        {ZoneKind::Loading, "Vienna_STOKES",          21055.7,  16630.2,  85.0},

        // ── Additional Major European Hub Services ───────────────────────────
        {ZoneKind::Service, "London_Service",        -39463.3, -11723.8,  65.0},
        {ZoneKind::Service, "Amsterdam_Service",     -18820.0, -11684.1,  65.0},
        {ZoneKind::Service, "Brussels_Service",      -21122.7,  -3192.9,  65.0},
        {ZoneKind::Service, "Cologne_Service",       -11802.0,  -1303.1,  65.0},
        {ZoneKind::Service, "Frankfurt_Service",      -6164.6,   2127.8,  65.0},
        {ZoneKind::Service, "Munich_Service",          2538.8,  13222.3,  65.0},
        {ZoneKind::Service, "Warsaw_Service",         37317.7,  -9254.0,  65.0},
        {ZoneKind::Service, "Zurich_Service",         -9734.2,  18427.7,  65.0},
        {ZoneKind::Service, "Lyon_Service",          -24624.9,  23983.1,  65.0},
    };
}

class NczZoneRegistry {
public:
    explicit NczZoneRegistry(double cell_size = 500.0)
        : m_cell_size(cell_size > 1.0 ? cell_size : 500.0) {}

    /// Parses `ncz_zones.txt` text (`service|loading|custom <name> <x> <z> <radius_m>`).
    static std::vector<NczZone> parse_text(const std::string& content) {
        std::vector<NczZone> out;
        std::istringstream iss(content);
        std::string line;
        while (std::getline(iss, line)) {
            const size_t first = line.find_first_not_of(" \t\r\n");
            if (first == std::string::npos) continue;
            if (line[first] == '#') continue;

            std::istringstream ls(line.substr(first));
            std::string kind_str, name;
            double x = 0.0, z = 0.0, radius = 0.0;
            if (!(ls >> kind_str >> name >> x >> z >> radius)) continue;

            std::string klow = kind_str;
            for (char& c : klow) {
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            }

            ZoneKind kind = ZoneKind::Loading;
            if (klow == "service") {
                kind = ZoneKind::Service;
            } else if (klow == "loading") {
                kind = ZoneKind::Loading;
            } else if (klow == "custom") {
                kind = ZoneKind::Custom;
            } else {
                continue;
            }

            if (!std::isfinite(x) || !std::isfinite(z) || !std::isfinite(radius)) continue;
            if (radius <= 0.0 || radius > 1000.0) continue;
            if (name.empty()) continue;

            out.push_back(NczZone{kind, std::move(name), x, z, radius});
        }
        return out;
    }

    void set_zones(std::vector<NczZone> zones, bool is_fallback = false) {
        m_zones = std::move(zones);
        m_using_fallback = is_fallback;
        rebuild_grid();
    }

    void load_builtin_fallback() {
        set_zones(builtin_fallback_zones(), /*is_fallback=*/true);
    }

    bool load_file(const std::string& path) {
        std::ifstream ifs(path);
        if (!ifs.is_open()) return false;
        std::string content((std::istreambuf_iterator<char>(ifs)),
                            std::istreambuf_iterator<char>());
        auto parsed = parse_text(content);
        if (parsed.empty()) return false;
        set_zones(std::move(parsed), /*is_fallback=*/false);
        return true;
    }

    /// Tries every candidate path in order; falls back to the built-in major
    /// European city service/depot/port table when `ncz_zones.txt` is absent.
    bool load_from_paths_or_fallback(const std::vector<std::string>& candidate_paths) {
        for (const auto& p : candidate_paths) {
            if (!p.empty() && load_file(p)) {
                return true;
            }
        }
        load_builtin_fallback();
        return false;
    }

    /// O(1) spatial NCZ lookup. Prioritizes `Service` over `Loading`/`Custom`
    /// when zones overlap (matching `server/src/zones.rs`).
    const NczZone* find_zone(double pos_x, double pos_z) const {
        if (!std::isfinite(pos_x) || !std::isfinite(pos_z)) return nullptr;
        if (std::fabs(pos_x) > 1e8 || std::fabs(pos_z) > 1e8) return nullptr;
        if (m_zones.empty()) return nullptr;

        const GridKey key{
            static_cast<int32_t>(std::floor(pos_x / m_cell_size)),
            static_cast<int32_t>(std::floor(pos_z / m_cell_size))
        };
        const auto it = m_grid.find(key);
        if (it == m_grid.end()) return nullptr;

        const NczZone* fallback_hit = nullptr;
        for (size_t idx : it->second) {
            const NczZone& zn = m_zones[idx];
            const double dx = pos_x - zn.x;
            const double dz = pos_z - zn.z;
            if (dx * dx + dz * dz <= zn.radius_m * zn.radius_m) {
                if (zn.kind == ZoneKind::Service) {
                    return &zn;
                }
                if (!fallback_hit) {
                    fallback_hit = &zn;
                }
            }
        }
        return fallback_hit;
    }

    size_t size() const { return m_zones.size(); }
    bool empty() const { return m_zones.empty(); }
    bool is_using_fallback() const { return m_using_fallback; }

private:
    void rebuild_grid() {
        m_grid.clear();
        for (size_t idx = 0; idx < m_zones.size(); ++idx) {
            const NczZone& zn = m_zones[idx];
            if (!std::isfinite(zn.x) || !std::isfinite(zn.z) ||
                !std::isfinite(zn.radius_m) || zn.radius_m <= 0.0) {
                continue;
            }
            const double r = (std::min)(zn.radius_m, 5000.0);
            const int32_t min_gx = static_cast<int32_t>(std::floor((zn.x - r) / m_cell_size));
            const int32_t max_gx = static_cast<int32_t>(std::floor((zn.x + r) / m_cell_size));
            const int32_t min_gz = static_cast<int32_t>(std::floor((zn.z - r) / m_cell_size));
            const int32_t max_gz = static_cast<int32_t>(std::floor((zn.z + r) / m_cell_size));

            for (int32_t gx = min_gx; gx <= max_gx; ++gx) {
                for (int32_t gz = min_gz; gz <= max_gz; ++gz) {
                    m_grid[GridKey{gx, gz}].push_back(idx);
                }
            }
        }
    }

    double m_cell_size = 500.0;
    bool   m_using_fallback = false;
    std::vector<NczZone> m_zones;
    std::unordered_map<GridKey, std::vector<size_t>, GridKeyHash> m_grid;
};

/// Evaluates telemetry-derived NCZ triggers (service/garage/ferry/train/refuel,
/// or stationary parked with electric+engine off in a 1:3 city/depot zone).
/// Intentionally does NOT trigger for highway stops (`local_scale >= 10`) so
/// players cannot exploit NCZ on open motorways.
inline TelemetryNczEval evaluate_telemetry_ncz(const TelemetryNczInput& t) {
    TelemetryNczEval res;
    if (!t.in_game) return res;

    if (t.in_service_or_garage) {
        res.active = true;
        res.reason_name = "Service / Garage";
        return res;
    }
    if (t.special_ferry) {
        res.active = true;
        res.reason_name = "Ferry / Port";
        return res;
    }
    if (t.special_train) {
        res.active = true;
        res.reason_name = "Train Terminal";
        return res;
    }
    if (t.special_refuel) {
        res.active = true;
        res.reason_name = "Fuel Station";
        return res;
    }

    const bool stationary = std::fabs(t.speed_kph) < 1.0f;
    const bool in_city_or_depot_scale = (t.local_scale > 0.5f && t.local_scale <= 3.5f);

    // Parked with parking brake engaged and engine or electrical power off
    // inside a 1:3 city / depot / service / garage scale zone.
    if (stationary && in_city_or_depot_scale &&
        t.park_brake && (!t.electric_enabled || !t.engine_enabled)) {
        res.active = true;
        res.reason_name = "Parked (Depot / Service)";
        return res;
    }

    // Paused (e.g. F7 service / garage / job market menu) while stationary in
    // a 1:3 city / depot scale area.
    if (stationary && in_city_or_depot_scale && t.game_paused) {
        res.active = true;
        res.reason_name = "Service / Garage Menu";
        return res;
    }

    return res;
}

/// Counts nearby remote vehicles whose oriented 2D XZ bounding box intersects
/// the local vehicle (using the exact SAT 2D check from `interp_math.hpp`).
/// Works identically in both ImGui 3D fallback mode and Native 3D actor mode.
inline int count_overlapping_vehicles_xz(double local_x,
                                         double local_z,
                                         float  local_heading_deg,
                                         bool   local_has_trailer,
                                         const std::vector<VehicleFootprint>& remotes,
                                         double margin_m = 0.75) {
    if (!std::isfinite(local_x) || !std::isfinite(local_z)) return 0;
    const double local_half_l = local_has_trailer ? 8.5 : 3.6;
    int count = 0;
    for (const auto& r : remotes) {
        if (r.is_ai_traffic) continue;
        if (!std::isfinite(r.pos_x) || !std::isfinite(r.pos_z)) continue;
        const double remote_half_l = r.has_trailer ? 8.5 : 3.6;
        if (interp::vehicles_overlap_xz(local_x, local_z, local_heading_deg, 1.35, local_half_l,
                                        r.pos_x, r.pos_z, r.heading_deg, 1.35, remote_half_l,
                                        margin_m)) {
            ++count;
        }
    }
    return count;
}

/// Formats the Ghost Mode HUD badge:
///   - "[GHOST: 8s]"      while spawn/NCZ-exit countdown is active
///   - "[GHOST: OVERLAP]" when timer expired while SAT 2D overlap continues
///   - "[GHOST]"          if Ghost Mode is active without timer/overlap/NCZ
///   - ""                 when inactive (or pure NCZ with no countdown/overlap)
inline std::string format_ghost_badge(const LocalGhostNczStatus& st) {
    if (!st.in_ghost_mode) return "";
    if (st.ghost_remaining_sec > 0) {
        return "[GHOST: " + std::to_string(st.ghost_remaining_sec) + "s]";
    }
    if (st.sat_overlap_active || st.held_by_overlap) {
        return "[GHOST: OVERLAP]";
    }
    if (!st.in_ncz) {
        return "[GHOST]";
    }
    return "";
}

/// Formats the NCZ HUD badge: "[NCZ]" when inside any No-Collision Zone.
inline std::string format_ncz_badge(const LocalGhostNczStatus& st) {
    return st.in_ncz ? "[NCZ]" : "";
}

/// Formats a human-readable NCZ zone sublabel (replaces '_' with spaces).
inline std::string format_ncz_zone_label(const LocalGhostNczStatus& st) {
    if (!st.in_ncz || st.ncz_zone_name.empty()) return "";
    std::string pretty = st.ncz_zone_name;
    for (char& c : pretty) {
        if (c == '_') c = ' ';
    }
    return pretty;
}

/// Formats the highlighted SAT 2D collision-overlap warning banner text.
inline std::string format_overlap_warning(const LocalGhostNczStatus& st, bool english) {
    if (!st.sat_overlap_active) return "";
    std::string msg = english
        ? "COLLISION OVERLAP - SEPARATE VEHICLES"
        : "ARAC KESISIMI - AYRILINIZ (GHOST AKTIF)";
    if (st.overlapping_vehicle_count > 1) {
        msg += " (" + std::to_string(st.overlapping_vehicle_count) + ")";
    }
    return msg;
}

/// Stateful controller tracking local 10 s Spawn / NCZ-exit Ghost countdown,
/// dual telemetry + spatial NCZ status, and SAT 2D overlap hold.
class LocalGhostNczTracker {
public:
    void reset() {
        m_ghost_until = std::chrono::steady_clock::time_point{};
        m_was_in_ncz = false;
        m_was_ghost = false;
        m_last_status = LocalGhostNczStatus{};
    }

    /// Triggers the 10-second spawn Ghost Mode (matching `interp::kSpawnGhostDurationSec`).
    void on_enter_session(std::chrono::steady_clock::time_point now) {
        const auto target = now + std::chrono::seconds(interp::kSpawnGhostDurationSec);
        if (target > m_ghost_until) {
            m_ghost_until = target;
        }
        m_was_ghost = true;
    }

    /// Updates and returns the current `LocalGhostNczStatus` for this frame.
    LocalGhostNczStatus update(std::chrono::steady_clock::time_point now,
                               const TelemetryNczInput& telemetry,
                               const NczZoneRegistry& registry,
                               int overlapping_vehicle_count) {
        LocalGhostNczStatus st{};
        st.overlapping_vehicle_count = (std::max)(0, overlapping_vehicle_count);
        st.sat_overlap_active = (st.overlapping_vehicle_count > 0);

        if (!telemetry.in_game) {
            m_was_in_ncz = false;
            m_was_ghost = false;
            m_last_status = st;
            return st;
        }

        // 1. Evaluate spatial NCZ and telemetry NCZ (both sources contribute).
        const NczZone* spatial_hit = registry.find_zone(telemetry.pos_x, telemetry.pos_z);
        const TelemetryNczEval tel_hit = evaluate_telemetry_ncz(telemetry);

        if (spatial_hit != nullptr) {
            st.in_ncz = true;
            st.ncz_zone_name = spatial_hit->name;
            st.ncz_from_telemetry = tel_hit.active;
        } else if (tel_hit.active) {
            st.in_ncz = true;
            st.ncz_zone_name = tel_hit.reason_name;
            st.ncz_from_telemetry = true;
        } else if (telemetry.server_in_ncz) {
            st.in_ncz = true;
            st.ncz_zone_name = "NCZ";
            st.ncz_from_telemetry = false;
        }

        // 2. Exiting an NCZ grants a fresh 10 s Ghost Mode grace countdown
        //    (matching `interp::kSpawnGhostDurationSec`) so players leaving
        //    Calais/Duisburg service yards never fuse into traffic.
        if (m_was_in_ncz && !st.in_ncz) {
            const auto grace_until = now + std::chrono::seconds(interp::kSpawnGhostDurationSec);
            if (grace_until > m_ghost_until) {
                m_ghost_until = grace_until;
            }
        }
        m_was_in_ncz = st.in_ncz;

        // 3. Live countdown remaining seconds (ceiling so 9.1s -> 10s, 0.2s -> 1s).
        if (m_ghost_until.time_since_epoch().count() != 0 && now < m_ghost_until) {
            const auto rem_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    m_ghost_until - now).count();
            if (rem_ms > 0) {
                st.ghost_remaining_sec = static_cast<int>((rem_ms + 999) / 1000);
                st.held_by_timer = true;
            }
        }

        // 4. Hold Ghost Mode active while SAT 2D overlap continues (never turn
        //    solid while intersecting another vehicle!).
        const bool was_protected = m_was_ghost || st.in_ncz || st.held_by_timer;
        st.held_by_overlap = was_protected && st.sat_overlap_active;
        st.in_ghost_mode = st.held_by_timer || st.in_ncz || st.held_by_overlap;

        m_was_ghost = st.in_ghost_mode;
        m_last_status = st;
        return st;
    }

    const LocalGhostNczStatus& last_status() const { return m_last_status; }

private:
    std::chrono::steady_clock::time_point m_ghost_until{};
    bool m_was_in_ncz = false;
    bool m_was_ghost = false;
    LocalGhostNczStatus m_last_status{};
};

/// Thread-safe singleton bridge so `hook.cpp`, `NativeActorRuntime`, and `GuiOverlay`
/// share the live `LocalGhostNczStatus` and loaded `NczZoneRegistry` cleanly.
class LocalGhostNczHub {
public:
    static LocalGhostNczHub& get() {
        static LocalGhostNczHub instance;
        return instance;
    }

    void ensure_initialized(const std::vector<std::string>& candidate_paths) {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_registry_loaded) return;
        m_registry.load_from_paths_or_fallback(candidate_paths);
        m_registry_loaded = true;
    }

    void on_enter_session(std::chrono::steady_clock::time_point now) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_tracker.on_enter_session(now);
    }

    void reset() {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_tracker.reset();
    }

    LocalGhostNczStatus update(std::chrono::steady_clock::time_point now,
                               const TelemetryNczInput& telemetry,
                               int overlapping_vehicle_count) {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_registry_loaded) {
            m_registry.load_builtin_fallback();
            m_registry_loaded = true;
        }
        return m_tracker.update(now, telemetry, m_registry, overlapping_vehicle_count);
    }

    LocalGhostNczStatus snapshot() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_tracker.last_status();
    }

    bool is_point_in_ncz(double x, double z) const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_registry.find_zone(x, z) != nullptr;
    }

    size_t zone_count() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_registry.size();
    }

    bool is_using_fallback() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_registry.is_using_fallback();
    }

private:
    LocalGhostNczHub() = default;
    mutable std::mutex m_mutex;
    bool m_registry_loaded = false;
    NczZoneRegistry m_registry;
    LocalGhostNczTracker m_tracker;
};

} // namespace ncz
} // namespace TruckRoad
