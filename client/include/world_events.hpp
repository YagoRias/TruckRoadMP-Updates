#pragma once

/// ─────────────────────────────────────────────────────────────────────────────
///  HAT 2 — WORLD: 2D Deterministic Regional Weather & Server-Authoritative
///  Dynamic Road Events (DOS Phase 1).
///
///  Design reference: `docs/ROAD_EVENTS_DESIGN.md` (§3.2, §4, §5.2–5.3, §6, §8)
///
///  All pure math, packet sanitization, storm-cell evaluation, strictly-binary
///  weather hysteresis (`g_bad_weather_factor` ONLY "0.0" or "1.0" — NEVER
///  fractional!), and 3D barrier/cone/beacon/chevron geometry builders live in
///  `TruckRoad::world_events` with ZERO Windows or ImGui dependencies so that
///  `tools/test_world_events.cpp` compiles and tests standalone.
/// ─────────────────────────────────────────────────────────────────────────────

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "protocol.hpp"

struct ImDrawList;

namespace TruckRoad {

struct VehicleTelemetryData;
namespace mapproj {
struct MapProjection;
}

namespace world_events {

constexpr double kPi                      = 3.14159265358979323846;
constexpr uint64_t kStormFadeMs           = 60000ULL;
constexpr float kEnterRainThreshold       = 0.35f;
constexpr float kExitRainThreshold        = 0.20f;
constexpr float kRainDwellRequiredSec     = 45.0f;
constexpr float kWetnessDecayTauSec       = 180.0f;
constexpr size_t kMaxLocalRoadEvents      = 16;
constexpr double kMaxWorldCoordM          = 2000000.0;

// ---------------------------------------------------------------------------
//  §8 Security: Untrusted Packet & Token Sanitization
// ---------------------------------------------------------------------------

/// Strictly validates a NUL-padded cutscene token against `[a-z0-9_]`
/// (blocking path traversal or SII injection).
inline bool is_valid_cutscene_token(const char* raw, size_t max_len = MAX_CUTSCENE_TOKEN_LEN) {
    if (!raw || max_len == 0) return false;
    size_t len = 0;
    for (size_t i = 0; i < max_len; ++i) {
        const unsigned char c = static_cast<unsigned char>(raw[i]);
        if (c == '\0') break;
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) return false;
        ++len;
    }
    return len > 0;
}

inline bool sanitize_road_event_packet(const RoadEventSyncPacket& pkt) {
    if (pkt.magic != MAGIC_HEADER ||
        pkt.packet_type != static_cast<uint8_t>(PacketType::RoadEventSync)) {
        return false;
    }
    if (pkt.event_uid == 0) return false;
    if (pkt.token_count > MAX_CUTSCENE_TOKENS_PER_EVENT) return false;
    if (pkt.event_class > ROAD_EVENT_CLASS_FULL_DETOUR) return false;
    if (pkt.event_state > ROAD_EVENT_STATE_CLEARING) return false;
    if (pkt.severity > ROAD_EVENT_SEVERITY_FULL_CLOSURE) return false;
    if (!std::isfinite(pkt.yaw)) return false;

    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(pkt.world_pos[i]) || std::fabs(pkt.world_pos[i]) > kMaxWorldCoordM) {
            return false;
        }
    }
    for (uint8_t i = 0; i < pkt.token_count; ++i) {
        if (!is_valid_cutscene_token(pkt.cutscene_token_list[i], MAX_CUTSCENE_TOKEN_LEN)) {
            return false;
        }
    }
    return true;
}

inline bool sanitize_storm_cell(const StormCellNet& cell) {
    if (!std::isfinite(cell.origin_x) || !std::isfinite(cell.origin_z)) return false;
    if (std::fabs(cell.origin_x) > kMaxWorldCoordM || std::fabs(cell.origin_z) > kMaxWorldCoordM) {
        return false;
    }
    if (!std::isfinite(cell.vel_x_mps) || !std::isfinite(cell.vel_z_mps)) return false;
    if (std::fabs(cell.vel_x_mps) > 500.0f || std::fabs(cell.vel_z_mps) > 500.0f) return false;
    if (!std::isfinite(cell.radius_m) || !std::isfinite(cell.core_radius_m)) return false;
    if (cell.radius_m <= 0.0f || cell.core_radius_m <= 0.0f || cell.core_radius_m > cell.radius_m) {
        return false;
    }
    if (!std::isfinite(cell.peak_intensity) ||
        cell.peak_intensity < 0.0f || cell.peak_intensity > 1.0f) {
        return false;
    }
    if (cell.lifetime_ms == 0) return false;
    return true;
}

inline bool sanitize_regional_weather_packet(const RegionalWeatherSyncPacket& pkt) {
    if (pkt.magic != MAGIC_HEADER ||
        pkt.packet_type != static_cast<uint8_t>(PacketType::RegionalWeatherSync)) {
        return false;
    }
    if (pkt.cell_count > MAX_ACTIVE_STORM_CELLS) return false;
    if (pkt.wet_grip_floor > 100) return false;
    for (uint8_t i = 0; i < pkt.cell_count; ++i) {
        if (!sanitize_storm_cell(pkt.cells[i])) return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
//  §6.1–§6.3: Deterministic 2D Storm Cell Evaluator & Strictly-Binary Hysteresis
// ---------------------------------------------------------------------------

inline double evaluate_cell_envelope(uint64_t spawn_epoch_ms, uint32_t lifetime_ms, uint64_t t_ms) {
    if (lifetime_ms == 0 || t_ms < spawn_epoch_ms) return 0.0;
    const uint64_t age_ms = t_ms - spawn_epoch_ms;
    const uint64_t life_u64 = static_cast<uint64_t>(lifetime_ms);
    if (age_ms >= life_u64) return 0.0;

    const double fade = (std::max)(1.0, (std::min)(static_cast<double>(kStormFadeMs),
                                                   static_cast<double>(life_u64) * 0.5));
    const double ramp_in = (std::min)(1.0, (std::max)(0.0, static_cast<double>(age_ms) / fade));
    const uint64_t rem_ms = life_u64 - age_ms;
    const double ramp_out = (std::min)(1.0, (std::max)(0.0, static_cast<double>(rem_ms) / fade));
    return (std::min)(ramp_in, ramp_out);
}

inline double evaluate_raised_cosine_kernel(double dist_m, double core_radius_m, double outer_radius_m) {
    if (!std::isfinite(dist_m) || !std::isfinite(core_radius_m) || !std::isfinite(outer_radius_m)) {
        return 0.0;
    }
    if (outer_radius_m <= 0.0 || core_radius_m <= 0.0) return 0.0;
    if (dist_m <= core_radius_m) return 1.0;
    if (dist_m >= outer_radius_m || outer_radius_m <= core_radius_m) return 0.0;
    const double u = (dist_m - core_radius_m) / (outer_radius_m - core_radius_m);
    return 0.5 * (1.0 + std::cos(kPi * u));
}

inline double evaluate_storm_cell_intensity(const StormCellNet& cell,
                                            double px, double pz,
                                            uint64_t t_ms) {
    if (!sanitize_storm_cell(cell) || !std::isfinite(px) || !std::isfinite(pz)) return 0.0;
    const double env = evaluate_cell_envelope(cell.spawn_epoch_ms, cell.lifetime_ms, t_ms);
    if (env <= 0.0) return 0.0;

    const double dt_s = static_cast<double>(t_ms - cell.spawn_epoch_ms) / 1000.0;
    const double cx = cell.origin_x + static_cast<double>(cell.vel_x_mps) * dt_s;
    const double cz = cell.origin_z + static_cast<double>(cell.vel_z_mps) * dt_s;
    const double dx = px - cx;
    const double dz = pz - cz;
    const double dist = std::sqrt(dx * dx + dz * dz);

    const double k = evaluate_raised_cosine_kernel(dist,
                                                   static_cast<double>(cell.core_radius_m),
                                                   static_cast<double>(cell.radius_m));
    const double peak = (std::min)(1.0, (std::max)(0.0, static_cast<double>(cell.peak_intensity)));
    return peak * env * k;
}

inline float evaluate_regional_rain_intensity(const StormCellNet* cells,
                                              uint8_t cell_count,
                                              double px, double pz,
                                              uint64_t t_ms) {
    if (!cells || cell_count == 0) return 0.0f;
    const uint8_t n = (std::min)(cell_count, static_cast<uint8_t>(MAX_ACTIVE_STORM_CELLS));
    double total = 0.0;
    for (uint8_t i = 0; i < n; ++i) {
        total += evaluate_storm_cell_intensity(cells[i], px, pz, t_ms);
    }
    if (total < 0.0) total = 0.0;
    if (total > 1.0) total = 1.0;
    return static_cast<float>(total);
}

inline int compute_wet_grip_pct(float surface_wetness, uint8_t wet_grip_floor_pct) {
    const float w = (std::min)(1.0f, (std::max)(0.0f, surface_wetness));
    const float floor_frac = static_cast<float>((std::min)(wet_grip_floor_pct, uint8_t(100))) / 100.0f;
    float grip = 1.0f - 0.32f * w;
    if (grip < floor_frac) grip = floor_frac;
    if (grip > 1.0f) grip = 1.0f;
    return static_cast<int>(std::lround(grip * 100.0f));
}

/// Strictly binary weather command output.
/// INVARIANT: `bad_weather_factor` is ALWAYS strictly `0.0f` or `1.0f` — NEVER fractional!
struct WeatherTransitionDecision {
    bool  should_issue = false;
    int   prism_weather = 0;          ///< strictly 0 (dry) or 1 (rain)
    float bad_weather_factor = 0.0f;  ///< strictly 0.0f or 1.0f
    bool  forced = false;             ///< true = `f` (initial world join), false = `i` (interpolated)
};

inline std::string format_bad_weather_factor_cmd(int prism_weather) {
    return (prism_weather != 0)
        ? std::string("uset g_bad_weather_factor \"1.0\"")
        : std::string("uset g_bad_weather_factor \"0.0\"");
}

inline std::string format_set_weather_cmd(int prism_weather, bool forced) {
    const int idx = (prism_weather != 0) ? 1 : 0;
    return std::string("g_set_weather ") + (idx ? "1" : "0") + (forced ? " f" : " i");
}

/// Hysteresis state machine mapping continuous deterministic `I(p, t) in [0, 1]`
/// to Prism3D's strictly-binary weather engine (`0` dry / `1` rain) with 45 s dwell
/// and `[weather_ctrl + 0x457C] == 0` transition-active guard.
class BinaryWeatherHysteresis {
public:
    void reset_for_drive_session() {
        m_initialized_in_world = false;
        m_dwell_sec = 0.0f;
    }

    int current_prism_weather() const { return m_current_prism_weather; }
    bool is_initialized() const { return m_initialized_in_world; }
    float dwell_sec() const { return m_dwell_sec; }
    float surface_wetness() const { return m_surface_wetness; }

    /// Advances surface wetness and evaluates whether to emit a binary weather command.
    WeatherTransitionDecision update(float intensity,
                                     float dt_sec,
                                     bool world_ready,
                                     bool weather_transition_active) {
        const float safe_i = std::isfinite(intensity)
            ? (std::min)(1.0f, (std::max)(0.0f, intensity))
            : 0.0f;
        const float safe_dt = (std::isfinite(dt_sec) && dt_sec > 0.0f)
            ? (std::min)(dt_sec, 10.0f)
            : 0.0f;

        // Surface wetness rises immediately with rain and decays with tau = 180 s
        if (safe_i >= m_surface_wetness) {
            m_surface_wetness = safe_i;
        } else if (safe_dt > 0.0f) {
            const float decay = std::exp(-safe_dt / kWetnessDecayTauSec);
            m_surface_wetness = safe_i + (m_surface_wetness - safe_i) * decay;
        }

        WeatherTransitionDecision out{};
        if (!world_ready) return out;

        if (!m_initialized_in_world) {
            m_initialized_in_world = true;
            m_current_prism_weather = (safe_i >= kEnterRainThreshold) ? 1 : 0;
            m_dwell_sec = 0.0f;
            out.should_issue = true;
            out.prism_weather = m_current_prism_weather;
            out.bad_weather_factor = (m_current_prism_weather != 0) ? 1.0f : 0.0f;
            out.forced = true;
            return out;
        }

        if (m_current_prism_weather == 0) {
            if (safe_i >= kEnterRainThreshold) {
                m_dwell_sec += safe_dt;
            } else {
                m_dwell_sec = 0.0f;
            }
            if (m_dwell_sec >= kRainDwellRequiredSec && !weather_transition_active) {
                m_current_prism_weather = 1;
                m_dwell_sec = 0.0f;
                out.should_issue = true;
                out.prism_weather = 1;
                out.bad_weather_factor = 1.0f;
                out.forced = false;
            }
        } else {
            if (safe_i <= kExitRainThreshold) {
                m_dwell_sec += safe_dt;
            } else {
                m_dwell_sec = 0.0f;
            }
            if (m_dwell_sec >= kRainDwellRequiredSec && !weather_transition_active) {
                m_current_prism_weather = 0;
                m_dwell_sec = 0.0f;
                out.should_issue = true;
                out.prism_weather = 0;
                out.bad_weather_factor = 0.0f;
                out.forced = false;
            }
        }

        return out;
    }

private:
    bool  m_initialized_in_world = false;
    int   m_current_prism_weather = 0;
    float m_dwell_sec = 0.0f;
    float m_surface_wetness = 0.0f;
};

// ---------------------------------------------------------------------------
//  Dynamic Road Events Client Store (capped at 16 simultaneous instances)
// ---------------------------------------------------------------------------

struct ClientRoadEvent {
    uint64_t event_uid = 0;
    uint64_t road_node_uid = 0;
    double   world_x = 0.0;
    double   world_y = 0.0;
    double   world_z = 0.0;
    float    yaw_rad = 0.0f;
    uint16_t blocked_lane_mask = 0;
    uint8_t  event_class = 0;
    uint8_t  event_state = 0;
    uint8_t  severity = 0;
    uint64_t spawn_ts_ms = 0;
    uint64_t expire_ts_ms = 0;
    uint16_t warning_distance_m = 800;
    uint16_t flags = 0;
    std::vector<std::string> cutscene_tokens;
    std::chrono::steady_clock::time_point last_received{};
};

inline ClientRoadEvent decode_road_event_packet(const RoadEventSyncPacket& pkt) {
    ClientRoadEvent ev;
    ev.event_uid = pkt.event_uid;
    ev.road_node_uid = pkt.road_node_uid;
    ev.world_x = pkt.world_pos[0];
    ev.world_y = pkt.world_pos[1];
    ev.world_z = pkt.world_pos[2];
    ev.yaw_rad = pkt.yaw;
    ev.blocked_lane_mask = pkt.blocked_lane_mask;
    ev.event_class = pkt.event_class;
    ev.event_state = pkt.event_state;
    ev.severity = pkt.severity;
    ev.spawn_ts_ms = pkt.spawn_ts_ms;
    ev.expire_ts_ms = pkt.expire_ts_ms;
    ev.warning_distance_m = pkt.warning_distance_m;
    ev.flags = pkt.flags;
    ev.cutscene_tokens.reserve(pkt.token_count);
    for (uint8_t i = 0; i < pkt.token_count && i < MAX_CUTSCENE_TOKENS_PER_EVENT; ++i) {
        size_t len = 0;
        while (len < MAX_CUTSCENE_TOKEN_LEN && pkt.cutscene_token_list[i][len] != '\0') {
            ++len;
        }
        ev.cutscene_tokens.emplace_back(pkt.cutscene_token_list[i], len);
    }
    return ev;
}

/// Inserts or updates a sanitized road event while enforcing the §8 cap of 16
/// simultaneous local events (evicting the farthest event when full).
inline bool upsert_capped_road_event(std::unordered_map<uint64_t, ClientRoadEvent>& store,
                                     const ClientRoadEvent& incoming,
                                     double local_x, double local_z,
                                     size_t cap = kMaxLocalRoadEvents) {
    auto existing = store.find(incoming.event_uid);
    if (existing != store.end()) {
        existing->second = incoming;
        return true;
    }
    if (store.size() >= cap && cap > 0) {
        const double in_dx = incoming.world_x - local_x;
        const double in_dz = incoming.world_z - local_z;
        const double in_dist_sq = in_dx * in_dx + in_dz * in_dz;

        uint64_t farthest_uid = 0;
        double farthest_sq = -1.0;
        for (const auto& kv : store) {
            const double dx = kv.second.world_x - local_x;
            const double dz = kv.second.world_z - local_z;
            const double d2 = dx * dx + dz * dz;
            if (d2 > farthest_sq) {
                farthest_sq = d2;
                farthest_uid = kv.first;
            }
        }
        if (farthest_uid != 0 && in_dist_sq < farthest_sq) {
            store.erase(farthest_uid);
        } else {
            return false;
        }
    }
    store[incoming.event_uid] = incoming;
    return true;
}

inline const char* event_class_label(uint8_t event_class, bool english) {
    switch (event_class) {
        case ROAD_EVENT_CLASS_ROADWORK:    return english ? "ROADWORK" : "YOL CALISMASI";
        case ROAD_EVENT_CLASS_BREAKDOWN:   return english ? "BREAKDOWN" : "ARIZALI ARAC";
        case ROAD_EVENT_CLASS_POLICE_STOP: return english ? "POLICE STOP" : "POLIS KONTROLU";
        case ROAD_EVENT_CLASS_ACCIDENT:    return english ? "ACCIDENT AHEAD" : "ILERIDE KAZA";
        case ROAD_EVENT_CLASS_FULL_DETOUR: return english ? "ROAD CLOSED / DETOUR" : "YOL KAPALI / SERVIS YOLU";
        default:                           return english ? "ROAD HAZARD" : "YOL UYARISI";
    }
}

inline std::string describe_blocked_lanes(uint16_t mask, bool english) {
    const bool right_lane = (mask & (1u << 0)) != 0;
    const bool left_lane  = (mask & (1u << 1)) != 0;
    const bool shoulder   = (mask & (1u << 6)) != 0;
    if (right_lane && left_lane) {
        return english ? "All Lanes Blocked" : "Tum Seritler Kapali";
    }
    if (right_lane) {
        return english ? "Right Lane Closed" : "Sag Serit Kapali";
    }
    if (left_lane) {
        return english ? "Left Lane Closed" : "Sol Serit Kapali";
    }
    if (shoulder) {
        return english ? "Shoulder Blocked" : "Emniyet Seridi Kapali";
    }
    return english ? "Caution Ahead" : "Dikkatli Geciniz";
}

// ---------------------------------------------------------------------------
//  3D World-Space Road Event Geometry (Double-Origin, Platform-Independent)
// ---------------------------------------------------------------------------

enum class RoadEventPropKind : uint8_t {
    Cone = 0,
    Barrier,
    Beacon,
    ChevronSign
};

struct LocalVec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct RoadEventFace {
    LocalVec3 v[4];
    int       count = 0;
    float     r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
    RoadEventPropKind kind = RoadEventPropKind::Cone;
};

struct RoadEventRenderModel {
    double origin_x = 0.0;
    double origin_y = 0.0;
    double origin_z = 0.0;
    std::vector<RoadEventFace> faces;

    void clear() { faces.clear(); }
};

namespace detail {

inline LocalVec3 event_local_to_offset(float sin_y, float cos_y, float lx, float ly, float lz) {
    // Event local axes match TruckRoadMP world heading convention:
    // +x = right (cos_y, 0, sin_y), +y = up (0, 1, 0), +z = forward (sin_y, 0, -cos_y)
    return LocalVec3{
        cos_y * lx + sin_y * lz,
        ly,
        sin_y * lx - cos_y * lz
    };
}

inline void push_quad(RoadEventRenderModel& out,
                      const LocalVec3& a, const LocalVec3& b,
                      const LocalVec3& c, const LocalVec3& d,
                      float r, float g, float bl, float al,
                      RoadEventPropKind kind) {
    RoadEventFace f;
    f.v[0] = a; f.v[1] = b; f.v[2] = c; f.v[3] = d;
    f.count = 4;
    f.r = r; f.g = g; f.b = bl; f.a = al;
    f.kind = kind;
    out.faces.push_back(f);
}

inline void push_box(RoadEventRenderModel& out, float sin_y, float cos_y,
                     float x0, float x1, float y0, float y1, float z0, float z1,
                     float r, float g, float b, float a,
                     RoadEventPropKind kind) {
    auto pt = [&](float lx, float ly, float lz) {
        return event_local_to_offset(sin_y, cos_y, lx, ly, lz);
    };
    const LocalVec3 p000 = pt(x0, y0, z0);
    const LocalVec3 p100 = pt(x1, y0, z0);
    const LocalVec3 p110 = pt(x1, y1, z0);
    const LocalVec3 p010 = pt(x0, y1, z0);
    const LocalVec3 p001 = pt(x0, y0, z1);
    const LocalVec3 p101 = pt(x1, y0, z1);
    const LocalVec3 p111 = pt(x1, y1, z1);
    const LocalVec3 p011 = pt(x0, y1, z1);

    push_quad(out, p000, p100, p110, p010, r * 0.90f, g * 0.90f, b * 0.90f, a, kind); // -Z (approaching face)
    push_quad(out, p001, p101, p111, p011, r * 0.80f, g * 0.80f, b * 0.80f, a, kind); // +Z
    push_quad(out, p100, p101, p111, p110, r * 0.75f, g * 0.75f, b * 0.75f, a, kind); // +X
    push_quad(out, p000, p010, p011, p001, r * 0.75f, g * 0.75f, b * 0.75f, a, kind); // -X
    push_quad(out, p010, p110, p111, p011, r, g, b, a, kind);                         // +Y top
}

inline void push_cone(RoadEventRenderModel& out, float sin_y, float cos_y,
                      float cx, float cz, float alpha) {
    // Dark weighted square base
    push_box(out, sin_y, cos_y, cx - 0.24f, cx + 0.24f, 0.0f, 0.08f, cz - 0.24f, cz + 0.24f,
             0.12f, 0.12f, 0.14f, alpha, RoadEventPropKind::Cone);
    // Lower orange body
    push_box(out, sin_y, cos_y, cx - 0.17f, cx + 0.17f, 0.08f, 0.42f, cz - 0.17f, cz + 0.17f,
             0.98f, 0.40f, 0.05f, alpha, RoadEventPropKind::Cone);
    // Reflective white band
    push_box(out, sin_y, cos_y, cx - 0.13f, cx + 0.13f, 0.42f, 0.62f, cz - 0.13f, cz + 0.13f,
             0.96f, 0.97f, 0.99f, alpha, RoadEventPropKind::Cone);
    // Upper orange tip
    push_box(out, sin_y, cos_y, cx - 0.08f, cx + 0.08f, 0.62f, 0.88f, cz - 0.08f, cz + 0.08f,
             0.98f, 0.40f, 0.05f, alpha, RoadEventPropKind::Cone);
}

} // namespace detail

/// Generates 3D world-space cones, red/white striped barriers, flashing beacons,
/// and overhead warning chevron sign for a server-authoritative road event.
inline void build_road_event_geometry(const ClientRoadEvent& ev,
                                      float anim_time_sec,
                                      RoadEventRenderModel& out) {
    out.clear();
    out.origin_x = ev.world_x;
    out.origin_y = ev.world_y;
    out.origin_z = ev.world_z;

    const float sin_y = std::sin(ev.yaw_rad);
    const float cos_y = std::cos(ev.yaw_rad);

    // Alpha reflects lifecycle state: Announced (translucent preview), Active (solid), Clearing (fading)
    const float base_alpha = (ev.event_state == ROAD_EVENT_STATE_ANNOUNCED) ? 0.55f
                           : (ev.event_state == ROAD_EVENT_STATE_CLEARING)  ? 0.48f
                                                                            : 0.95f;

    const bool full_closure = (ev.severity >= ROAD_EVENT_SEVERITY_FULL_CLOSURE) ||
                              (ev.event_class == ROAD_EVENT_CLASS_FULL_DETOUR);
    const bool shoulder_only = (ev.severity == ROAD_EVENT_SEVERITY_SHOULDER_ONLY) &&
                               ((ev.blocked_lane_mask & 0x003Fu) == 0);
    const bool police_lights = (ev.event_class == ROAD_EVENT_CLASS_POLICE_STOP);

    // Horizontal span of the blocked zone in event-local X
    const float span_x0 = full_closure ? -4.2f : (shoulder_only ? 1.2f : -1.8f);
    const float span_x1 = full_closure ?  4.2f : (shoulder_only ? 4.4f :  2.2f);
    const float span_mid = 0.5f * (span_x0 + span_x1);

    // 1. Upstream merging traffic cone taper (-24 m .. +8 m along road tangent)
    const int cone_count = full_closure ? 7 : 6;
    for (int i = 0; i < cone_count; ++i) {
        const float frac = static_cast<float>(i) / static_cast<float>(cone_count - 1);
        const float cz = -24.0f + frac * 30.0f;
        const float cx = (i < 4)
            ? (span_x1 - (span_x1 - span_x0) * (static_cast<float>(i) / 3.0f))
            : span_x0;
        detail::push_cone(out, sin_y, cos_y, cx, cz, base_alpha);
    }

    // 2. Red/White striped road barrier boards (only once Active or Clearing; Announced shows cones/beacons)
    if (ev.event_state != ROAD_EVENT_STATE_ANNOUNCED) {
        const int stripe_count = full_closure ? 8 : 5;
        const float width = span_x1 - span_x0;
        const float stripe_w = width / static_cast<float>(stripe_count);

        // Support posts
        detail::push_box(out, sin_y, cos_y, span_x0 + 0.10f, span_x0 + 0.28f, 0.0f, 1.35f, -0.10f, 0.10f,
                         0.22f, 0.24f, 0.28f, base_alpha, RoadEventPropKind::Barrier);
        detail::push_box(out, sin_y, cos_y, span_x1 - 0.28f, span_x1 - 0.10f, 0.0f, 1.35f, -0.10f, 0.10f,
                         0.22f, 0.24f, 0.28f, base_alpha, RoadEventPropKind::Barrier);

        // Alternating red / white striped barrier rail
        for (int s = 0; s < stripe_count; ++s) {
            const float x0 = span_x0 + static_cast<float>(s) * stripe_w;
            const float x1 = x0 + stripe_w;
            const bool red = (s % 2) == 0;
            const float r = red ? 0.92f : 0.96f;
            const float g = red ? 0.14f : 0.96f;
            const float b = red ? 0.12f : 0.98f;
            detail::push_box(out, sin_y, cos_y, x0, x1, 0.72f, 1.24f, -0.09f, 0.09f,
                             r, g, b, base_alpha, RoadEventPropKind::Barrier);
        }

        // Secondary rear barrier for Accidents & FullDetours
        if (full_closure || ev.event_class == ROAD_EVENT_CLASS_ACCIDENT) {
            for (int s = 0; s < stripe_count; ++s) {
                const float x0 = span_x0 + static_cast<float>(s) * stripe_w;
                const float x1 = x0 + stripe_w;
                const bool red = (s % 2) == 1;
                detail::push_box(out, sin_y, cos_y, x0, x1, 0.72f, 1.24f, 8.0f, 8.18f,
                                 red ? 0.92f : 0.96f, red ? 0.14f : 0.96f, red ? 0.12f : 0.98f,
                                 base_alpha, RoadEventPropKind::Barrier);
            }
        }
    }

    // 3. Flashing Emergency Beacons (amber work-zone or red/blue police strobes)
    const float flash_hz = (ev.event_state == ROAD_EVENT_STATE_CLEARING) ? 1.5f : 3.2f;
    const float phase = std::fmod(std::fabs(anim_time_sec) * flash_hz, 1.0f);
    const bool pulse_a = (phase < 0.5f);
    const float beacon_a_alpha = pulse_a ? 1.0f : 0.25f;
    const float beacon_b_alpha = pulse_a ? 0.25f : 1.0f;

    const bool lights_enabled = (ev.flags & ROAD_EVENT_FLAG_EMERGENCY_LIGHTS) != 0 || police_lights;
    if (lights_enabled) {
        const float r1 = police_lights ? 0.12f : 1.00f;
        const float g1 = police_lights ? 0.45f : 0.62f;
        const float b1 = police_lights ? 1.00f : 0.05f;
        const float r2 = police_lights ? 1.00f : 1.00f;
        const float g2 = police_lights ? 0.12f : 0.62f;
        const float b2 = police_lights ? 0.12f : 0.05f;

        detail::push_box(out, sin_y, cos_y, span_x0 + 0.05f, span_x0 + 0.35f, 1.35f, 1.68f, -0.15f, 0.15f,
                         r1, g1, b1, beacon_a_alpha, RoadEventPropKind::Beacon);
        detail::push_box(out, sin_y, cos_y, span_x1 - 0.35f, span_x1 - 0.05f, 1.35f, 1.68f, -0.15f, 0.15f,
                         r2, g2, b2, beacon_b_alpha, RoadEventPropKind::Beacon);
    }

    // 4. Overhead Warning Chevron Sign / Arrow Board (elevated for 200m+ visibility)
    {
        const float sign_z = 2.0f;
        const float board_y0 = 2.15f;
        const float board_y1 = 3.55f;
        // Mast post
        detail::push_box(out, sin_y, cos_y, span_mid - 0.10f, span_mid + 0.10f, 0.0f, board_y0,
                         sign_z - 0.10f, sign_z + 0.10f,
                         0.20f, 0.22f, 0.26f, base_alpha, RoadEventPropKind::ChevronSign);
        // Dark backing panel
        detail::push_box(out, sin_y, cos_y, span_mid - 1.35f, span_mid + 1.35f, board_y0, board_y1,
                         sign_z - 0.08f, sign_z + 0.08f,
                         0.09f, 0.10f, 0.12f, base_alpha, RoadEventPropKind::ChevronSign);

        // Glowing amber chevron bars pointing left into the open lane (front -Z face)
        const float chev_glow = pulse_a ? 1.0f : 0.65f;
        for (int c = 0; c < 3; ++c) {
            const float cx = span_mid - 0.75f + static_cast<float>(c) * 0.75f;
            const LocalVec3 tip   = detail::event_local_to_offset(sin_y, cos_y, cx - 0.22f, 2.85f, sign_z - 0.10f);
            const LocalVec3 top_o = detail::event_local_to_offset(sin_y, cos_y, cx + 0.18f, 3.30f, sign_z - 0.10f);
            const LocalVec3 top_i = detail::event_local_to_offset(sin_y, cos_y, cx + 0.02f, 3.30f, sign_z - 0.10f);
            const LocalVec3 mid_i = detail::event_local_to_offset(sin_y, cos_y, cx - 0.06f, 2.85f, sign_z - 0.10f);
            const LocalVec3 bot_o = detail::event_local_to_offset(sin_y, cos_y, cx + 0.18f, 2.40f, sign_z - 0.10f);
            const LocalVec3 bot_i = detail::event_local_to_offset(sin_y, cos_y, cx + 0.02f, 2.40f, sign_z - 0.10f);

            detail::push_quad(out, tip, mid_i, top_i, top_o, 1.0f, 0.72f, 0.08f, chev_glow,
                              RoadEventPropKind::ChevronSign);
            detail::push_quad(out, tip, bot_o, bot_i, mid_i, 1.0f, 0.72f, 0.08f, chev_glow,
                              RoadEventPropKind::ChevronSign);
        }
    }
}

/// Snapshot of client-evaluated regional weather for HUD / watermark display.
struct RegionalWeatherHudState {
    bool    regional_active = false;
    float   local_rain_intensity = 0.0f;
    float   surface_wetness = 0.0f;
    int     wet_grip_pct = 100;
    int     prism_weather = 0;        // 0 = dry, 1 = rain
    int8_t  ambient_temp_c = 19;
    uint8_t active_cell_count = 0;
};

} // namespace world_events

/// Thread-safe singleton managing incoming `0x14`/`0x15`/`0x16` packets,
/// deterministic 2D regional weather evaluation (driving strictly-binary
/// `g_bad_weather_factor` + `g_set_weather`), DX11 3D barrier rendering,
/// HUD warning banner, and world-map blips.
class WorldEventsManager {
public:
    static WorldEventsManager& get() {
        static WorldEventsManager instance;
        return instance;
    }

    void on_road_event_sync(const RoadEventSyncPacket& pkt, double local_x, double local_z);
    void on_road_event_despawn(const RoadEventDespawnPacket& pkt);
    void on_regional_weather_sync(const RegionalWeatherSyncPacket& pkt);
    void on_enter_drive_session();
    void on_disconnect();

    /// Called once per frame on the render/main thread (HookedPresent) to advance
    /// deterministic storm-cell evaluation and enqueue strictly-binary weather transitions.
    void tick(const VehicleTelemetryData& telemetry);

    world_events::RegionalWeatherHudState get_weather_hud_state() const;
    std::vector<world_events::ClientRoadEvent> get_active_events_snapshot() const;

    /// Renders 3D world-space cones, striped barriers, flashing beacons, and overhead
    /// chevron warning signs into the background ImDrawList.
    void render_3d_events(ImDrawList* draw,
                          const VehicleTelemetryData& telemetry,
                          float camera_yaw_offset) const;

    /// Renders the top-center HUD/GPS warning banner whenever a road event is within
    /// `warning_distance_m` (showing event class, distance in m, lane & 50 km/h advisory).
    void render_hud_warnings(const VehicleTelemetryData& telemetry,
                             bool is_english,
                             bool cinema_mode) const;

    /// Renders road-event warning triangles on the full-screen world map (M key).
    void render_world_map_events(ImDrawList* draw,
                                 const mapproj::MapProjection& proj,
                                 double center_x, double center_y,
                                 float screen_w, float screen_h,
                                 double view_radius_m,
                                 double local_x, double local_z) const;

private:
    WorldEventsManager() = default;
    ~WorldEventsManager() = default;

    mutable std::mutex m_mutex;
    std::unordered_map<uint64_t, world_events::ClientRoadEvent> m_events;

    bool     m_has_regional_weather = false;
    bool     m_regional_weather_active = false;
    uint64_t m_last_server_epoch_ms = 0;
    std::chrono::steady_clock::time_point m_last_weather_rx_tp{};
    int8_t   m_ambient_temp_c = 19;
    uint8_t  m_wet_grip_floor = 68;
    uint8_t  m_cell_count = 0;
    std::array<StormCellNet, MAX_ACTIVE_STORM_CELLS> m_cells{};

    world_events::BinaryWeatherHysteresis m_hysteresis;
    world_events::RegionalWeatherHudState m_hud_state{};
    std::chrono::steady_clock::time_point m_last_tick_tp{};
    bool m_has_tick_tp = false;
};

} // namespace TruckRoad
