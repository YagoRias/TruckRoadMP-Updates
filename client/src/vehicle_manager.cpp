#include "vehicle_manager.hpp"
#include "actor_injector.hpp"
#include <cmath>
#include <unordered_set>

namespace TruckRoad {

void RemoteVehicleManager::initialize() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_vehicles.clear();
    m_vehicles.reserve(256); // Zero-Lag: Pre-allocate actor pool to eliminate heap reallocations on 500m bubble entry
    m_next_slot_id = 100;
    ActorInjector::get().initialize();
}

void RemoteVehicleManager::shutdown() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_vehicles.clear();
    ActorInjector::get().shutdown();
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
    // The model id is used exactly as it was received. A DLC owned truck (or a
    // custom mod truck) must not be replaced by a proxy model - the definition
    // already exists in the local game archives.
    std::string safe_model = truck_model.empty() ? std::string("scania.s_2016") : truck_model;
    v.truck_model = safe_model;
    v.is_ai_traffic = false;
    v.pos_x = x;
    v.pos_y = y;
    v.pos_z = z;
    v.heading = heading;
    v.spawned = true;
    v.actor_slot_id = m_next_slot_id++;
    v.last_sync_time = std::chrono::steady_clock::now();
}

void RemoteVehicleManager::update_vehicle_sync(const PlayerSyncPacket& sync) {
    std::lock_guard<std::mutex> lock(m_mutex);

    auto it = m_vehicles.find(sync.player_id);
    if (it == m_vehicles.end()) {
        // Auto-spawn if not explicitly spawned
        char model_buf[17] = {0};
        memcpy(model_buf, sync.truck_model_id, 16);
        std::string modelStr(model_buf);
        if (modelStr.empty()) modelStr = "scania.s_2016";

        RemoteVehicleState v;
        v.player_id = sync.player_id;
        v.player_name = "Driver #" + std::to_string(sync.player_id);
        v.truck_model = modelStr;
        v.is_ai_traffic = false;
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

void RemoteVehicleManager::apply_vehicle_configuration(uint32_t player_id, const VehicleCustomizationInfo& info) {
    std::lock_guard<std::mutex> lock(m_mutex);

    auto it = m_vehicles.find(player_id);
    if (it == m_vehicles.end()) {
        // The vehicle has not been spawned yet - keep the configuration so it is
        // applied as soon as the actor appears.
        RemoteVehicleState& v = m_vehicles[player_id];
        v.player_id = player_id;
        v.customization = info;
        v.has_customization = true;
        if (!info.truck_model.empty()) v.truck_model = info.truck_model;
        if (!info.trailer_model.empty()) v.trailer_model = info.trailer_model;
        v.spawned = false;
        return;
    }

    RemoteVehicleState& v = it->second;
    v.customization = info;
    v.has_customization = true;

    // The truck and the trailer keep their original identity. There is no DLC
    // ownership check and no fallback model: the definition path is applied as
    // it was sent by the owning player.
    if (!info.truck_model.empty()) {
        v.truck_model = info.truck_model;
    }
    if (!info.trailer_model.empty()) {
        v.trailer_model = info.trailer_model;
    }

    // The configuration is also handed over to the actor injector so the
    // selected accessories can be attached to the spawned actor.
    ActorInjector::get().apply_vehicle_configuration(player_id, info);
}

void RemoteVehicleManager::update_ai_traffic_batch(const AiTrafficSyncPacket& pkt) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto now = std::chrono::steady_clock::now();
    uint8_t n = (std::min)(pkt.count, static_cast<uint8_t>(MAX_AI_TRAFFIC_PER_PACKET));

    std::unordered_set<uint32_t> active_ai_ids;
    active_ai_ids.reserve(n);

    for (uint8_t i = 0; i < n; ++i) {
        const auto& e = pkt.vehicles[i];
        active_ai_ids.insert(e.ai_id);

        auto& v = m_vehicles[e.ai_id];
        if (!v.spawned) {
            v.player_id = e.ai_id;
            v.is_ai_traffic = true;
            v.ai_vehicle_type = e.vehicle_type;
            switch (e.vehicle_type) {
                case 1: v.player_name = "AI Tır"; v.truck_model = "ai.truck.euro6"; break;
                case 2: v.player_name = "AI Otobüs"; v.truck_model = "ai.bus.coach"; break;
                case 3: v.player_name = "AI Panelvan"; v.truck_model = "ai.van.transit"; break;
                default: v.player_name = "AI Otomobil"; v.truck_model = "ai.car.sedan"; break;
            }
            v.spawned = true;
            v.actor_slot_id = m_next_slot_id++;
        }
        v.pos_x = e.pos_x;
        v.pos_y = e.pos_y;
        v.pos_z = e.pos_z;
        v.heading = e.heading;
        v.speed_kph = e.speed_kph;
        uint32_t flg = 0;
        if (e.flags & 0x01) flg |= FLAG_LIGHTS_BEAM_LOW;
        if (e.flags & 0x02) flg |= FLAG_LIGHTS_BRAKE;
        if (e.flags & 0x04) flg |= FLAG_BLINKER_LEFT;
        if (e.flags & 0x08) flg |= FLAG_BLINKER_RIGHT;
        v.flags = flg;
        v.last_sync_time = now;
    }

    // Remove AI traffic vehicles that left the player's AOI
    for (auto it = m_vehicles.begin(); it != m_vehicles.end();) {
        if (it->second.is_ai_traffic && active_ai_ids.find(it->first) == active_ai_ids.end()) {
            it = m_vehicles.erase(it);
        } else {
            ++it;
        }
    }
}

void RemoteVehicleManager::despawn_vehicle(uint32_t player_id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_vehicles.find(player_id);
    if (it != m_vehicles.end()) {
        m_vehicles.erase(it);
    }
    ActorInjector::get().remove_tuning(player_id);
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

size_t RemoteVehicleManager::get_active_ai_count() {
    std::lock_guard<std::mutex> lock(m_mutex);
    size_t count = 0;
    for (const auto& pair : m_vehicles) {
        if (pair.second.spawned && pair.second.is_ai_traffic) {
            ++count;
        }
    }
    return count;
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
            it = m_vehicles.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace TruckRoad

