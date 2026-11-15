#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <mutex>
#include "protocol.hpp"
#include "vehicle_customization.hpp"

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

    /// Stores the complete vehicle configuration (accessories, paint, trailer)
    /// of a remote player. The definition paths are kept verbatim so the
    /// spawned actor uses the original models (DLC or not).
    void apply_vehicle_configuration(uint32_t player_id, const VehicleCustomizationInfo& info);
    bool get_vehicle_configuration(uint32_t player_id, VehicleCustomizationInfo& out_info);

    // ── Prism3D Engine Binding ────────────────────────────────────────────
    //
    // The pattern scan locates the candidate addresses of the actor factory
    // and of the world matrix writer, but their CALLING CONVENTION and their
    // ARGUMENT LAYOUT could never be verified against a running game. The mod
    // therefore never calls them - a wrong call would corrupt the game's
    // memory and crash it.
    //
    // The remote vehicles are rendered by the mod itself, with its own 3D
    // renderer (RemoteVehicleManager::render_vehicles /
    // client/include/vehicle_render_math.hpp).
    //
    // `is_engine_injection_active()` is kept for the callers but it reports
    // the truth: no verified engine binding is active.
    bool is_engine_injection_active() const { return m_engine_injection_active; }

    /// True when a VERIFIED transform write path is bound. Always false today
    /// - see the note above.
    bool is_engine_transform_available() const { return m_transform_write_verified; }

    /// Explicit and guarded registration of an engine actor. The actor map is
    /// only ever filled through this function, so it can not contain a stale
    /// or foreign pointer. The map stays empty until a verified binding
    /// exists.
    bool register_engine_actor(uint32_t player_id, void* actor_ptr);

    void* get_engine_actor_ptr(uint32_t player_id);

    /// Writes the transform into the engine actor of a remote player.
    /// Returns false - and writes NOTHING into the game memory - when there is
    /// no verified engine binding (the current state).
    bool update_actor_transform(uint32_t player_id, double x, double y, double z,
                                float yaw, float pitch, float roll);

    /// A human readable description of the engine binding state.
    std::string get_engine_binding_status() const;

    // Fallback model resolver (Faz 4): prevents missing-mesh crashes on custom car mods (e.g. BMW M5, custom addons)
    std::string resolve_safe_model(const std::string& requested_model, bool has_dlc_installed = true);

    // Graceful SigScan Initialization
    bool scan_and_bind_prism3d();

private:
    ActorInjector() = default;
    ~ActorInjector() = default;

    mutable std::mutex m_mutex;
    std::unordered_map<uint32_t, VehicleTuningData> m_tunings;
    std::unordered_map<uint32_t, VehicleCustomizationInfo> m_customizations;
    std::unordered_map<uint32_t, void*> m_engine_actors;
    bool m_initialized = false;
    bool m_engine_injection_active = false;
    /// True only when the transform write path was verified against the game.
    /// It is false today - see the note above the class members.
    bool m_transform_write_verified = false;
    uintptr_t m_spawn_actor_fn = 0;
    uintptr_t m_set_matrix_fn = 0;
};

} // namespace TruckRoad
