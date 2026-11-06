#include "vehicle_manager.hpp"
#include <iostream>
#include <cmath>

namespace TruckRoad {

void RemoteVehicleManager::initialize() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_vehicles.clear();
    m_vehicles.reserve(256); // Zero-Lag: Pre-allocate actor pool to eliminate heap reallocations on 500m bubble entry
    m_next_slot_id = 100;
    std::cout << "[VehicleManager] Initialized Prism3D remote vehicle actor system (Pre-allocated 256 actor slots)." << std::endl;
}

void RemoteVehicleManager::shutdown() {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& pair : m_vehicles) {
        if (pair.second.spawned) {
            std::cout << "[VehicleManager] Despawning actor for Player #" << pair.first << std::endl;
        }
    }
    m_vehicles.clear();
}

void RemoteVehicleManager::spawn_vehicle(uint32_t player_id, uint64_t steam_id, const std::string& name,
                                       const std::string& truck_model, double x, double y, double z, float heading) {
    std::lock_guard<std::mutex> lock(m_mutex);

    auto it = m_vehicles.find(player_id);
    if (it != m_vehicles.end() && it->second.spawned) {
        // Already spawned; preserve existing Prism3D actor slot and avoid redundant slot reallocation
        RemoteVehicleState& v = it->second;
        v.steam_id = steam_id;
        if (!name.empty()) v.player_name = name;
        if (!truck_model.empty()) v.truck_model = truck_model;
        v.last_sync_time = std::chrono::steady_clock::now();
        return;
    }

    RemoteVehicleState& v = m_vehicles[player_id];
    v.player_id = player_id;
    v.steam_id = steam_id;
    v.player_name = name.empty() ? ("Driver #" + std::to_string(player_id)) : name;
    v.truck_model = truck_model.empty() ? "scania.s_2016" : truck_model;
    v.pos_x = x;
    v.pos_y = y;
    v.pos_z = z;
    v.heading = heading;
    v.spawned = true;
    v.actor_slot_id = m_next_slot_id++;
    v.last_sync_time = std::chrono::steady_clock::now();

    std::cout << "[Prism3D Spawn] Instantiated 3D truck actor for Player #" << player_id 
              << " ('" << v.player_name << "') at X: " << x << ", Y: " << y << ", Z: " << z 
              << " | Model: " << v.truck_model << " | Slot: " << v.actor_slot_id << std::endl;
}

void RemoteVehicleManager::update_vehicle_sync(const PlayerSyncPacket& sync) {
    std::lock_guard<std::mutex> lock(m_mutex);

    auto it = m_vehicles.find(sync.player_id);
    if (it == m_vehicles.end()) {
        // Auto-spawn if not explicitly spawned
        std::string modelStr(reinterpret_cast<const char*>(sync.truck_model_id));
        if (modelStr.empty()) modelStr = "scania.s_2016";

        RemoteVehicleState v;
        v.player_id = sync.player_id;
        v.player_name = "Driver #" + std::to_string(sync.player_id);
        v.truck_model = modelStr;
        v.pos_x = sync.pos_x;
        v.pos_y = sync.pos_y;
        v.pos_z = sync.pos_z;
        v.heading = sync.heading;
        v.pitch = sync.pitch;
        v.roll = sync.roll;
        v.speed_kph = sync.speed_kph;
        v.steer_angle = sync.steer_angle;
        v.flags = sync.flags;
        v.spawned = true;
        v.actor_slot_id = m_next_slot_id++;
        v.last_sync_time = std::chrono::steady_clock::now();

        m_vehicles[sync.player_id] = v;

        std::cout << "[Prism3D AutoSpawn] Materialized remote truck for Player #" << sync.player_id 
                  << " at (" << sync.pos_x << ", " << sync.pos_y << ", " << sync.pos_z << ") Speed: " 
                  << sync.speed_kph << " km/h" << std::endl;
        return;
    }

    RemoteVehicleState& v = it->second;
    v.pos_x = sync.pos_x;
    v.pos_y = sync.pos_y;
    v.pos_z = sync.pos_z;
    v.heading = sync.heading;
    v.pitch = sync.pitch;
    v.roll = sync.roll;
    v.speed_kph = sync.speed_kph;
    v.steer_angle = sync.steer_angle;
    v.flags = sync.flags;
    v.last_sync_time = std::chrono::steady_clock::now();
}

void RemoteVehicleManager::despawn_vehicle(uint32_t player_id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_vehicles.find(player_id);
    if (it != m_vehicles.end()) {
        std::cout << "[Prism3D Despawn] Removed truck actor for Player #" << player_id 
                  << " ('" << it->second.player_name << "') Slot: " << it->second.actor_slot_id << std::endl;
        m_vehicles.erase(it);
    }
}

std::vector<RemoteVehicleState> RemoteVehicleManager::get_active_vehicles() {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<RemoteVehicleState> list;
    list.reserve(m_vehicles.size());
    for (const auto& pair : m_vehicles) {
        if (pair.second.spawned) {
            list.push_back(pair.second);
        }
    }
    return list;
}

size_t RemoteVehicleManager::get_active_count() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_vehicles.size();
}

bool RemoteVehicleManager::get_vehicle(uint32_t player_id, RemoteVehicleState& out_state) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_vehicles.find(player_id);
    if (it != m_vehicles.end()) {
        out_state = it->second;
        return true;
    }
    return false;
}

void RemoteVehicleManager::on_engine_tick(double /*delta_time*/) {
    auto now = std::chrono::steady_clock::now();
    static auto last_cleanup = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_cleanup).count() < 1000) {
        return;
    }
    last_cleanup = now;

    std::lock_guard<std::mutex> lock(m_mutex);

    // Prune stale actors inactive for > 2 seconds (120 dropped 60Hz ticks)
    for (auto it = m_vehicles.begin(); it != m_vehicles.end();) {
        auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - it->second.last_sync_time).count();
        if (elapsed_ms > 2000) {
            std::cout << "[Prism3D Timeout] Pruning stale vehicle actor for Player #" << it->first << std::endl;
            it = m_vehicles.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace TruckRoad
