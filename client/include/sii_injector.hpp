#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include <mutex>

namespace TruckRoad {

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

private:
    SiiInjector() = default;
    ~SiiInjector() = default;

    bool write_shared_memory(const JobContract& job);
    bool write_sii_save_manifest(const JobContract& job, const std::string& ets2_docs_dir);
    bool inject_into_game_sii(const std::string& file_path, const JobContract& job);

    JobContract m_active_job{};
    bool m_has_active_job = false;
    uint8_t m_last_synced_weather_id = 255;
    uint32_t m_last_synced_hour = 99;

    std::mutex m_clock_mutex;
    uint32_t m_local_hours = 0;
    uint32_t m_local_minutes = 0;
    bool m_local_time_valid = false;
};

} // namespace TruckRoad

