#pragma once

#include <string>
#include <vector>
#include <cstdint>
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

    // Resets live-world sync guards when entering a new driving session so the first
    // post-load world packet applies cleanly (using forced weather `f` once, then `i`).
    void on_enter_drive_session();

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
    bool m_local_time_valid = false;
    bool m_initial_env_applied_in_world = false;
    int m_last_live_prism_weather = -1;
    uint32_t m_last_live_time_minutes = 0xFFFFFFFFu;
    std::chrono::steady_clock::time_point m_last_time_cmd_tp{};
    std::chrono::steady_clock::time_point m_last_weather_cmd_tp{};
};

} // namespace TruckRoad

