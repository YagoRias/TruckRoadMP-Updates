#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include <atomic>
#include <mutex>
#include <chrono>

namespace TruckRoad {

// Signed shortest circular difference `server - local` in [-720, +719] minutes.
inline int32_t circular_time_delta_minutes(uint32_t local_tod_min, uint32_t server_tod_min) {
    int32_t l = static_cast<int32_t>(local_tod_min % 1440u);
    int32_t s = static_cast<int32_t>(server_tod_min % 1440u);
    int32_t d = s - l;
    if (d > 719)  d -= 1440;
    if (d < -720) d += 1440;
    return d;
}

// Guard against ETS2/ATS `g_set_time` forward-only +24h jump.
// Prism3D computes `(target - current + 1440) % 1440`: calling `g_set_time` when
// the local clock is even 1 minute AHEAD jumps +23h59m, burning job deadlines and
// driver fatigue.
//
// Policy:
//  * Live driving (`initial_applied == true`): strictly forward-only (`delta >= 3`).
//    If local is ahead (`delta < 0`) or local clock is unknown, HOLD so time catches up.
//  * Initial session entry (`initial_applied == false`): still hold on tiny leads
//    (`-29 .. +2` min), allow forward sync (`delta >= 3`), and allow initial day/night
//    alignment when the loaded save is >30 min away (`delta <= -30`) or clock unknown.
inline bool should_issue_forward_time_sync(bool local_valid,
                                           uint32_t local_tod_min,
                                           uint32_t server_tod_min,
                                           bool initial_applied,
                                           int32_t forward_threshold_min = 3) {
    if (!local_valid) {
        return !initial_applied;
    }
    int32_t delta = circular_time_delta_minutes(local_tod_min, server_tod_min);
    if (delta >= forward_threshold_min) {
        return true;
    }
    if (!initial_applied && delta <= -30) {
        return true;
    }
    return false;
}

// ─────────────────────────────────────────────────────────────────────────────
//  Adaptive Clock Drift Tracking & Forward Alignment Controller
//
//  ETS2/ATS advances local time by map-sector scale (1:19 ETS2 / 1:20 ATS on
//  highways vs 1:3 in cities/depots), while the server runs at a uniform 6.0x.
//  Because Prism3D `g_set_time` is strictly forward-only (`+24h` wrap on any
//  negative delta):
//   * FastLocalHold (1:19 highway > 6.0x): strictly HOLD whenever local leads
//     (`delta < 0`) so ZERO +24h wraps occur; require `+3 min` hysteresis before
//     resuming forward sync.
//   * SlowLocalCatchup (1:3 city < 6.0x): tightly align forward at `+2 min`
//     threshold with smooth 8 s rate limiting (3 s for large `/time` jumps >=15m)
//     so city clocks never drift far behind the server.
//   * Fallback drift-rate estimator automatically classifies fast vs slow drift
//     from observed `delta` slope even when telemetry `common_f.scale` is absent.
// ─────────────────────────────────────────────────────────────────────────────
enum class ClockDriftRegime : uint8_t {
    Unknown          = 0,
    FastLocalHold    = 1,
    SlowLocalCatchup = 2,
    Matched          = 3,
};

struct ClockSyncDecision {
    bool             issue_g_set_time = false;
    int32_t          delta_minutes    = 0;
    int32_t          threshold_used   = 3;
    int64_t          min_interval_ms  = 3000;
    ClockDriftRegime regime           = ClockDriftRegime::Unknown;
};

class ClockDriftController {
public:
    void reset() {
        m_regime = ClockDriftRegime::Unknown;
        m_has_cmd = false;
        m_last_cmd_ms = 0;
        m_last_synced_server_tod = 0xFFFFFFFFu;
        m_has_obs = false;
        m_obs_ms = 0;
        m_obs_delta = 0;
        m_last_delta = 0;
    }

    ClockDriftRegime regime() const { return m_regime; }
    int32_t last_delta_minutes() const { return m_last_delta; }

    static ClockDriftRegime classify_from_scales(float local_time_scale, float server_time_scale) {
        if (local_time_scale < 0.5f) {
            return ClockDriftRegime::Unknown;
        }
        const float srv = (server_time_scale >= 0.5f) ? server_time_scale : 6.0f;
        if (local_time_scale > srv + 1.0f) {
            return ClockDriftRegime::FastLocalHold;
        }
        if (local_time_scale < srv - 1.0f) {
            return ClockDriftRegime::SlowLocalCatchup;
        }
        return ClockDriftRegime::Matched;
    }

    ClockSyncDecision evaluate(bool local_valid,
                               uint32_t local_tod_min,
                               uint32_t server_tod_min,
                               float server_time_scale,
                               float local_time_scale,
                               bool initial_applied,
                               int64_t now_ms) {
        ClockSyncDecision out{};
        const uint32_t srv_mod = server_tod_min % 1440u;
        const uint32_t loc_mod = local_tod_min % 1440u;

        if (local_valid) {
            out.delta_minutes = circular_time_delta_minutes(loc_mod, srv_mod);
            m_last_delta = out.delta_minutes;
        }

        // 1. Classify drift regime from explicit map scale, or estimate from observed delta slope.
        const ClockDriftRegime scale_regime = classify_from_scales(local_time_scale, server_time_scale);
        if (scale_regime != ClockDriftRegime::Unknown) {
            m_regime = scale_regime;
        } else if (local_valid && initial_applied) {
            if (!m_has_obs) {
                m_has_obs = true;
                m_obs_ms = now_ms;
                m_obs_delta = out.delta_minutes;
            } else {
                const int64_t dt_ms = now_ms - m_obs_ms;
                if (dt_ms >= 10000) {
                    const int32_t ddelta = out.delta_minutes - m_obs_delta;
                    // Ignore discontinuities (e.g. admin /time jump or post-sync step)
                    if (ddelta > -30 && ddelta < 30) {
                        const double rate_per_min =
                            (static_cast<double>(ddelta) * 60000.0) / static_cast<double>(dt_ms);
                        if (rate_per_min <= -1.0) {
                            m_regime = ClockDriftRegime::FastLocalHold;
                        } else if (rate_per_min >= 1.0) {
                            m_regime = ClockDriftRegime::SlowLocalCatchup;
                        } else {
                            m_regime = ClockDriftRegime::Matched;
                        }
                    }
                    m_obs_ms = now_ms;
                    m_obs_delta = out.delta_minutes;
                }
            }
        }
        out.regime = m_regime;

        // 2. Choose forward alignment threshold: tight +2 min in 1:3 slow-drift city,
        //    +3 min hysteresis in 1:19 fast-drift highway / matched / unknown.
        out.threshold_used = (m_regime == ClockDriftRegime::SlowLocalCatchup) ? 2 : 3;

        // 3. Strictly preserve the +24h backward-jump guard (`should_issue_forward_time_sync`).
        if (!should_issue_forward_time_sync(local_valid, loc_mod, srv_mod,
                                            initial_applied, out.threshold_used)) {
            return out;
        }

        // 4. Adaptive smooth rate-limiting: fast reaction on join or large `/time` jump,
        //    smooth cadence on small incremental catch-ups.
        const bool large_jump = (!initial_applied) || (!local_valid) || (out.delta_minutes >= 15);
        if (large_jump) {
            out.min_interval_ms = 3000;
        } else if (m_regime == ClockDriftRegime::SlowLocalCatchup) {
            out.min_interval_ms = 8000;
        } else {
            out.min_interval_ms = 5000;
        }

        const int64_t elapsed_ms = m_has_cmd ? (now_ms - m_last_cmd_ms) : 100000;
        const bool same_target =
            initial_applied && (srv_mod == m_last_synced_server_tod) && (elapsed_ms < 15000);

        if (!same_target && elapsed_ms >= out.min_interval_ms) {
            out.issue_g_set_time = true;
            m_has_cmd = true;
            m_last_cmd_ms = now_ms;
            m_last_synced_server_tod = srv_mod;
            // Re-anchor drift slope observer after our own forward sync step.
            m_has_obs = false;
        }
        return out;
    }

private:
    ClockDriftRegime m_regime = ClockDriftRegime::Unknown;
    bool             m_has_cmd = false;
    int64_t          m_last_cmd_ms = 0;
    uint32_t         m_last_synced_server_tod = 0xFFFFFFFFu;
    bool             m_has_obs = false;
    int64_t          m_obs_ms = 0;
    int32_t          m_obs_delta = 0;
    int32_t          m_last_delta = 0;
};

// ETS2/ATS `g_bad_weather_factor` must be strictly binary (0.0 dry / 1.0 rain) to
// eliminate Prism3D's local rain duration RNG while keeping `g_set_weather` locked.
inline int server_to_prism_weather(uint8_t weather_id, float rain_intensity) {
    return (weather_id >= 2 || rain_intensity >= 0.35f) ? 1 : 0;
}

inline float binary_bad_weather_factor(uint8_t weather_id, float rain_intensity) {
    return server_to_prism_weather(weather_id, rain_intensity) == 1 ? 1.0f : 0.0f;
}

struct JobContract {
    std::string source_city;
    std::string source_company;
    std::string destination_city;
    std::string destination_company;
    std::string cargo_name;
    std::string cargo_id;
    double weight_tons = 15.0;
    int urgency = 1; // 0=Standard, 1=Urgent, 2=Critical
    std::string trailer_model = "trailer.curtain_45";
    bool teleport_loading_bay = false;
};

#pragma pack(push, 1)
struct SharedMemoryJobData {
    uint32_t magic; // 0x54524A42 ("TRJB" - TruckRoad Job)
    uint32_t version;
    char source_city[48];
    char source_company[48];
    char dest_city[48];
    char dest_company[48];
    char cargo_name[48];
    char cargo_id[32];
    double weight_tons;
    uint32_t urgency;
    char trailer_model[48];
    uint32_t active;
};

struct SharedMemoryWorldData {
    uint32_t magic;             // 0x54525753 ("TRWS" - TruckRoad World State)
    uint32_t version;           // 1
    uint32_t game_time_minutes; // 0..1439
    float    time_scale;
    uint8_t  weather_id;        // 0=Clear, 1=Cloudy, 2=Rain, 3=Storm
    float    rain_intensity;    // 0.0 .. 1.0
    float    fog_intensity;     // 0.0 .. 1.0
    int8_t   temperature_c;
    uint8_t  ai_traffic_enabled;
    char     cvar_commands[256];// Ready-to-exec Prism3D console commands (g_set_time, g_set_weather, g_bad_weather_factor, g_traffic)
};
#pragma pack(pop)

class SiiInjector {
public:
    static SiiInjector& get() {
        static SiiInjector instance;
        return instance;
    }

    // Inject job contract into active savegame / SII files and shared memory buffer
    bool inject_job(const JobContract& job, std::string& out_msg);

    // Retrieve active contract (if any)
    bool get_active_job(JobContract& out_job);

    // Cancel / clear active contract
    void clear_job();

    // Synchronize server-authoritative Game Time, Weather/Rain, and AI Traffic state to shared memory & profile config
    void sync_world_environment(uint32_t game_time_minutes, float time_scale, uint8_t weather_id,
                                float rain_intensity, float fog_intensity, int8_t temperature_c, bool ai_traffic_enabled);

    /// Refreshes the vehicle with zero damage: every wear / damage value of the truck and of the
    /// attached trailer is set to 0 inside the quick save, so the next quickload (F5 in game)
    /// brings back a vehicle without any damage. Returns true when a save was repaired.
    bool quickload_repair();

    // Reports the LOCAL in-game clock (0..23h, 0..59m) so the environment sync can tell
    // whether the clocks actually differ before advancing the game clock.
    void report_local_clock(uint32_t hours, uint32_t minutes);

    // Reports the local map time scale from SCS telemetry (`common_f.scale`:
    // ~3.0 in city/depot vs ~19.0 ETS2 / ~20.0 ATS highway) so the drift
    // controller adapts cleanly between slow-city catch-up and fast-highway hold.
    void report_local_time_scale(float local_scale);

    // Resets live-world sync guards when entering a new driving session so the first
    // post-load world packet applies cleanly (using forced weather `f` once, then `i`).
    void on_enter_drive_session();

    // Enables/disables 2D deterministic regional weather ownership (`0x16 RegionalWeatherSync`).
    // When active, WorldEventsManager drives strictly-binary g_bad_weather_factor + g_set_weather
    // while SiiInjector continues managing clock sync and config_local.cfg locks.
    void set_regional_weather_active(bool active) {
        m_regional_weather_active.store(active, std::memory_order_relaxed);
    }
    bool is_regional_weather_active() const {
        return m_regional_weather_active.load(std::memory_order_relaxed);
    }

private:
    SiiInjector() = default;
    ~SiiInjector() = default;

    bool write_shared_memory(const JobContract& job);
    bool write_sii_save_manifest(const JobContract& job, const std::string& ets2_docs_dir);
    bool inject_into_game_sii(const std::string& file_path, const JobContract& job);

    JobContract m_active_job{};
    bool m_has_active_job = false;

    // Persisted config tracking (separate from live-world console tracking so writing
    // `config_local.cfg` cannot suppress live `g_set_weather`/`g_set_time` commands).
    uint8_t m_last_persisted_weather_id = 255;
    uint32_t m_last_persisted_hour = 99;

    std::mutex m_clock_mutex;
    uint32_t m_local_hours = 0;
    uint32_t m_local_minutes = 0;
    float    m_local_time_scale = 0.0f;
    bool m_local_time_valid = false;
    bool m_initial_env_applied_in_world = false;
    int m_last_live_prism_weather = -1;
    uint32_t m_last_live_time_minutes = 0xFFFFFFFFu;
    ClockDriftController m_drift_controller{};
    std::chrono::steady_clock::time_point m_last_time_cmd_tp{};
    std::chrono::steady_clock::time_point m_last_weather_cmd_tp{};
    std::atomic<bool> m_regional_weather_active{false};
};

} // namespace TruckRoad

