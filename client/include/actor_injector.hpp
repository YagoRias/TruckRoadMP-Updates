#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <mutex>
#include "protocol.hpp"

namespace TruckRoad {

struct VehicleTuningData {
    uint32_t player_id = 0;
    uint8_t  chassis_type = 0; // 0=4x2, 1=6x2, 2=6x4, 3=8x4
    uint8_t  cabin_type = 1;   // 1=Highline
    uint8_t  color_r = 220;
    uint8_t  color_g = 38;
    uint8_t  color_b = 38;
    uint8_t  accessory_count = 0;
    uint32_t accessory_ids[MAX_TUNING_ACCESSORIES] = {0};
    char     truck_brand[16] = "scania";
    bool     is_sanitized = false;
};

class ActorInjector {
public:
    static ActorInjector& get() {
        static ActorInjector instance;
        return instance;
    }

    bool initialize();
    void shutdown();

    // Tuning Management & Anti-Crash Sanitization
    bool apply_tuning(const PlayerTuningPacket& pkt);
    bool get_tuning(uint32_t player_id, VehicleTuningData& out_tuning);
    void remove_tuning(uint32_t player_id);

    // Prism3D Engine Injection & Fallback
    bool is_engine_injection_active() const { return m_engine_injection_active; }
    void* get_engine_actor_ptr(uint32_t player_id);
    void update_actor_transform(uint32_t player_id, double x, double y, double z, float yaw, float pitch, float roll);

    // Fallback model resolver (Faz 4): prevents missing-mesh crashes on custom car mods (e.g. BMW M5, custom addons)
    std::string resolve_safe_model(const std::string& requested_model, bool has_dlc_installed = true);

    // Graceful SigScan Initialization
    bool scan_and_bind_prism3d();

private:
    ActorInjector() = default;
    ~ActorInjector() = default;

    std::mutex m_mutex;
    std::unordered_map<uint32_t, VehicleTuningData> m_tunings;
    std::unordered_map<uint32_t, void*> m_engine_actors;
    bool m_initialized = false;
    bool m_engine_injection_active = false;
    uintptr_t m_spawn_actor_fn = 0;
    uintptr_t m_set_matrix_fn = 0;
};

} // namespace TruckRoad
