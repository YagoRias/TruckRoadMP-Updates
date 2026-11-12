#pragma once

#include "protocol.hpp"
#include "vehicle_customization.hpp"
#include <string>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <chrono>

namespace TruckRoad {

struct RemoteVehicleState {
    uint32_t player_id = 0;
    uint64_t steam_id = 0;
    std::string player_name;
    std::string truck_model = "scania.s_2016";
    std::string trailer_model;
    bool is_ai_traffic = false;
    uint8_t ai_vehicle_type = 0; // 0=Car, 1=Truck, 2=Bus, 3=Van

    /// Complete configuration received from the owning player. The definition
    /// paths are applied as they are - no DLC ownership check, no proxy model.
    VehicleCustomizationInfo customization;
    bool has_customization = false;

    // Spatial Position & Orientation
    double pos_x = 0.0;
    double pos_y = 0.0;
    double pos_z = 0.0;
    float heading = 0.0f; // Yaw
    float pitch = 0.0f;
    float roll = 0.0f;

    // Kinematics & Controls
    float speed_kph = 0.0f;
    float steer_angle = 0.0f;
    uint32_t flags = 0;

    // Prism3D Engine Binding
    bool spawned = false;
    void* prism3d_actor_ptr = nullptr;
    uint32_t actor_slot_id = 0;
    std::chrono::steady_clock::time_point last_sync_time;
};

class RemoteVehicleManager {
public:
    static RemoteVehicleManager& get() {
        static RemoteVehicleManager instance;
        return instance;
    }

    void initialize();
    void shutdown();

    // Lifecycle Hooks
    void spawn_vehicle(uint32_t player_id, uint64_t steam_id, const std::string& name,
                       const std::string& truck_model, double x, double y, double z, float heading);
    void update_vehicle_sync(const PlayerSyncPacket& sync);
    void update_ai_traffic_batch(const AiTrafficSyncPacket& pkt);
    void despawn_vehicle(uint32_t player_id);

    /// Applies a complete vehicle configuration (paint, cabin/chassis, trailer
    /// and every accessory) to a remote vehicle. The original definition paths
    /// are kept untouched, so DLC vehicles (Krone/Schwarzmueller trailers,
    /// tuning packs, ...) are replicated in their original shape.
    void apply_vehicle_configuration(uint32_t player_id, const VehicleCustomizationInfo& info);

    // Queries
    std::vector<RemoteVehicleState> get_active_vehicles();
    size_t get_active_count();
    size_t get_active_ai_count();
    bool get_vehicle(uint32_t player_id, RemoteVehicleState& out_state);

    // Prism3D Engine Loop Tick
    void on_engine_tick(double delta_time);

private:
    RemoteVehicleManager() = default;
    ~RemoteVehicleManager() = default;

    std::mutex m_mutex;
    std::unordered_map<uint32_t, RemoteVehicleState> m_vehicles;
    uint32_t m_next_slot_id = 100;
};

} // namespace TruckRoad

