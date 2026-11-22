#pragma once

/// ─────────────────────────────────────────────────────────────────────────────
///  Engine-Native 3D Remote Vehicle Runtime (§1.4 — Hat C)
///
///  Spawns, drives at 60 Hz, lights, ghosts/NCZs, and leak-free despawns real
///  Prism3D `game_physics_vehicle` (truck/bus/car) + `game_trailer_actor`
///  (including `slave_trailer` chains at `+0x1058`) directly inside ETS2/ATS
///  using dual-verified signature-scanned engine primitives (ZERO hardcoded
///  addresses, ZERO Convoy coupling).
///
///  THREAD SAFETY:
///    * `on_staged_definition()`, `queue_despawn()`, `set_enabled()`, and
///      `is_player_active_native()` are thread-safe (callable from network or
///      UI threads).
///    * `initialize()`, `tick()`, and `shutdown()` MUST be called strictly on
///      the game's main/render thread (DX11 Present hook).
///
///  ACTIVATION TOGGLE:
///    * Runtime controllable via env var `TRMP_NATIVE_SPAWN=1|0`, config file
///      `%APPDATA%\truckroad-launcher\native_spawn.cfg`, or in-game chat
///      `/nativespawn on|off|status`.
///    * Defaults OFF (`kDefaultNativeSpawnEnabled = false`) until toggled ON,
///      falling back seamlessly to the built-in ImGui 3D vehicle renderer.
/// ─────────────────────────────────────────────────────────────────────────────

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "actor_probe.hpp"
#include "interp_math.hpp"
#include "native_ai_templates.hpp"

namespace TruckRoad {

struct VehicleTelemetryData;
struct RemoteVehicleState;
struct AiTrafficSyncPacket;

/// Default state when neither `TRMP_NATIVE_SPAWN` nor `native_spawn.cfg` sets
/// an explicit preference. Enabled by default because all 35/35 ETS2 & ATS
/// engine bindings are verified; toggle live via `/nativespawn off|on`.
constexpr bool kDefaultNativeSpawnEnabled = true;

class NativeActorRuntime {
public:
    static NativeActorRuntime& get() {
        static NativeActorRuntime instance;
        return instance;
    }

    /// Resolves all 31 dual-verified ETS2/ATS engine primitives from the loaded
    /// game executable and reads the initial runtime activation toggle.
    /// Call on the game main/render thread.
    bool initialize();

    /// Cleanly despawns all active native 3D actors and releases resources.
    /// Call on the game main/render thread.
    void shutdown();

    /// Evaluates env var / config / runtime override for native 3D spawning.
    bool is_enabled() const { return m_enabled.load(std::memory_order_relaxed); }

    /// Toggles native 3D spawning at runtime (also persists to native_spawn.cfg).
    /// Turning OFF queues safe teardown of all active native actors on next tick.
    void set_enabled(bool enabled, bool persist = true);

    /// Evaluates env var / config / runtime override for native 3D AI traffic.
    /// Controllable via `TRMP_NATIVE_AI=1|0`, `%APPDATA%\truckroad-launcher\native_ai.cfg`,
    /// or `/nativeai on|off|status` (default ON).
    bool is_ai_enabled() const { return m_ai_enabled.load(std::memory_order_relaxed); }

    /// Toggles native 3D AI traffic spawning at runtime (persists to native_ai.cfg).
    /// Turning OFF queues leak-free teardown of all active native AI actors on next tick.
    void set_ai_enabled(bool enabled, bool persist = true);

    /// Diagnostic summary string for `/nativeai status` / logs.
    std::string get_ai_status_summary() const;

    /// Thread-safe: ingests a server `0x0D AiTrafficSync` batch into the per-AI
    /// 60 Hz Hermite/SLERP interpolation tracks.
    void on_ai_traffic_batch(const AiTrafficSyncPacket& pkt);

    /// Number of currently mounted native 3D AI traffic actors.
    size_t active_native_ai_count() const;

    /// Configured nearest-N cap for simultaneous native 3D AI traffic actors (16..20).
    size_t max_native_ai_actors() const { return m_ai_max_actors.load(std::memory_order_relaxed); }

    /// True when all 31 required engine primitives uniquely resolved in memory.
    bool are_bindings_valid() const { return m_bindings.valid; }

    /// Thread-safe: true when the game is actively in the driving world with
    /// valid live `g_world`, `scene_t`, `physics_scene_t` (`world+0x2D90`), and
    /// `unit_system_t` pointers (false in main menu / loading / ferry).
    bool is_world_ready() const { return m_world_ready.load(std::memory_order_relaxed); }

    /// Diagnostic summary string for HUD / `/nativespawn status` / logs.
    std::string get_status_summary() const;

    /// Thread-safe: notifies runtime that a 4-tier sanitised `.sii` file was
    /// staged into `/home/...` for `player_id`.
    void on_staged_definition(uint32_t player_id, bool is_trailer, const std::string& vfs_path);

    /// Thread-safe: queues leak-free despawn of `player_id`'s native truck +
    /// trailer chain on the next main-thread tick.
    void queue_despawn(uint32_t player_id);

    /// Thread-safe: true when `player_id` currently has an active, scene-mounted
    /// native 3D engine vehicle (so the ImGui fallback skips double-drawing it).
    bool is_player_active_native(uint32_t player_id) const;

    /// Number of currently mounted native 3D player vehicles.
    size_t active_native_count() const;

    /// Thread-safe: live count of native remote vehicles currently intersecting
    /// the local truck/trailer (SAT 2D XZ overlap).
    int overlapping_vehicle_count() const {
        return m_overlapping_vehicle_count.load(std::memory_order_relaxed);
    }

    /// Thread-safe: true while any native remote vehicle intersects the local vehicle.
    bool is_sat_overlap_active() const { return overlapping_vehicle_count() > 0; }

    /// Main-thread 60 Hz driver: pumps async loading, spawns staged vehicles,
    /// writes 60 Hz Hermite+SLERP+Bounded-DR placements, updates 10 s Ghost
    /// Mode / overlap separation / NCZ collision layers, replicates lights,
    /// wheels, steering & trailers, and despawns players who exit or leave AOI.
    void tick(double delta_time_sec,
              const VehicleTelemetryData& local_telemetry,
              bool net_connected);

private:
    NativeActorRuntime() = default;
    ~NativeActorRuntime() = default;

    enum class LoadPhase {
        None,
        Loading,
        Active,
        Failed,
    };

    struct NativeVehicleEntry {
        uint32_t player_id = 0;

        // Truck (`game_physics_vehicle`)
        std::string truck_vfs_path;
        void* vehicle_u = nullptr;
        void* gpv = nullptr;
        LoadPhase truck_phase = LoadPhase::None;
        bool truck_in_scene = false;
        std::chrono::steady_clock::time_point load_start_tp{};

        // Trailer chain (`game_trailer_actor`, linked via `+0x1058` slave_trailer)
        std::string trailer_vfs_path;
        void* trailer_u = nullptr;
        void* gta_head = nullptr;
        LoadPhase trailer_phase = LoadPhase::None;
        bool trailer_coupled = false;
        std::vector<void*> trailer_scene_nodes;
        std::chrono::steady_clock::time_point trailer_load_start_tp{};

        // Ghost Mode / NCZ state (layer 0 vs solid 6/7/8)
        std::chrono::steady_clock::time_point spawn_tp{};
        bool is_ghost = true;
        bool has_applied_initial_layer = false;
        uint32_t last_lights_mask = 0xFFFFFFFFu;

        // Exterior wiper animation state (`[gpv + 0xFE0]`, reset on teardown/rebuild)
        int32_t wiper_anim_idx = -1;
        bool    wiper_anim_attempted = false;
        float   wiper_cycle_t = 0.0f;
        float   last_wiper_phase = -1.0f;

        // AI traffic metadata (used only by entries inside `m_ai_entries`)
        bool    is_ai = false;
        uint8_t ai_vehicle_type = 0;
        float   ai_wheel_rotation = 0.0f;
    };

    struct AiTrackRecord {
        uint8_t vehicle_type = 0;
        native_ai::AiKinematicTrack track;
        std::chrono::steady_clock::time_point last_seen{};
    };

    // Main-thread engine helpers (strictly pre-validated via VirtualQuery)
    void* read_live_world() const;
    void* read_live_phys_scene(void* world) const;
    void* read_live_scene(void* world) const;
    void* read_default_unit_system() const;

    bool begin_truck_spawn(NativeVehicleEntry& entry, void* unit_sys);
    bool pump_truck_loading(NativeVehicleEntry& entry, void* scene,
                            const RemoteVehicleState& state,
                            std::chrono::steady_clock::time_point now);
    bool begin_trailer_spawn(NativeVehicleEntry& entry, void* unit_sys);
    bool pump_trailer_loading(NativeVehicleEntry& entry, void* scene,
                              const RemoteVehicleState& state,
                              std::chrono::steady_clock::time_point now);

    void apply_collision_layer(NativeVehicleEntry& entry, bool ghost_mode);
    void apply_visual_replication(NativeVehicleEntry& entry,
                                  const RemoteVehicleState& state,
                                  float dt_sec,
                                  bool blink_on);
    void detach_from_scene(void* scene, void* unit) const;
    void destroy_unit(void* unit) const;
    void teardown_trailer(NativeVehicleEntry& entry, void* scene);
    void teardown_entry(NativeVehicleEntry& entry, void* scene);
    void teardown_all_entries();
    void teardown_all_ai_entries(void* scene);
    void drop_stale_entries_after_world_change();

    bool ensure_ai_templates_staged(std::chrono::steady_clock::time_point now);
    void tick_ai_traffic(float dt_f,
                         std::chrono::steady_clock::time_point now,
                         const VehicleTelemetryData& local_telemetry,
                         void* scene,
                         void* unit_sys,
                         bool blink_on,
                         bool local_protected,
                         int& tick_overlap_count);

    void refresh_active_id_cache();
    bool read_initial_enabled_setting() const;

    native::NativeActorBindings m_bindings{};
    bool m_initialized = false;
    std::atomic<bool> m_enabled{kDefaultNativeSpawnEnabled};
    std::atomic<bool> m_teardown_all_requested{false};
    std::atomic<bool> m_ai_enabled{native_ai::kDefaultNativeAiEnabled};
    std::atomic<bool> m_teardown_ai_requested{false};
    std::atomic<size_t> m_ai_max_actors{native_ai::kDefaultMaxNativeAiActors};
    std::atomic<bool> m_world_ready{false};
    std::atomic<int>  m_overlapping_vehicle_count{0};

    // Bound engine scene identity (main-thread only). Any pointer change means
    // the engine rebuilt/unloaded the world (quick travel, F7, ferry, menu).
    void* m_bound_world = nullptr;
    void* m_bound_scene = nullptr;
    void* m_bound_phys_scene = nullptr;

    // Main-thread owned maps of live native actors (players + AI pool)
    std::unordered_map<uint32_t, NativeVehicleEntry> m_entries;
    std::unordered_map<uint32_t, NativeVehicleEntry> m_ai_entries;
    native_ai::NativeAiPoolManager m_ai_pool{native_ai::kDefaultMaxNativeAiActors};
    native_ai::NativeAiToggleConfig m_ai_toggle_cfg{};
    bool m_ai_templates_staged = false;
    bool m_ai_is_ats = false;
    std::string m_ai_ats_fallback_vfs;
    std::chrono::steady_clock::time_point m_last_ai_stage_attempt{};

    // Cross-thread staging / despawn queues + active-id read caches
    mutable std::mutex m_queue_mutex;
    std::unordered_map<uint32_t, std::string> m_pending_truck_defs;
    std::unordered_map<uint32_t, std::string> m_pending_trailer_defs;
    std::vector<uint32_t> m_pending_despawns;
    std::unordered_set<uint32_t> m_active_native_ids;
    std::unordered_set<uint32_t> m_active_native_ai_ids;

    // Cross-thread 0x0D AI traffic interpolation tracks
    mutable std::mutex m_ai_mutex;
    std::unordered_map<uint32_t, AiTrackRecord> m_ai_tracks;
};

} // namespace TruckRoad
