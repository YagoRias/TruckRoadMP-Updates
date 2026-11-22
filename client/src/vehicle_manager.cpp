#include "vehicle_manager.hpp"
#include "actor_injector.hpp"
#include "native_actor_runtime.hpp"
#include "vehicle_render_math.hpp"
#include "telemetry.hpp"

#include "imgui.h"

#include <cmath>
#include <algorithm>
#include <unordered_set>

namespace TruckRoad {

void RemoteVehicleManager::initialize() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_vehicles.clear();
    m_histories.clear();
    m_extended_histories.clear();
    m_vehicles.reserve(256); // Zero-Lag: Pre-allocate actor pool to eliminate heap reallocations on 500m bubble entry
    m_next_slot_id = 100;
    ActorInjector::get().initialize();
}

void RemoteVehicleManager::shutdown() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_vehicles.clear();
    m_histories.clear();
    m_extended_histories.clear();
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
    v.spawn_time = v.last_sync_time;
    v.orientation = interp::euler_deg_to_quat(heading, 0.0f, 0.0f);

    // Seed the interpolation history with the spawn state so that the first
    // interpolated frame already has a valid sample.
    interp::Sample sample;
    sample.pos_x = x;
    sample.pos_y = y;
    sample.pos_z = z;
    sample.heading = heading;
    sample.stamp = v.last_sync_time;
    m_histories[player_id].history.push(sample);
}

void RemoteVehicleManager::update_vehicle_sync(const PlayerSyncPacket& sync) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto now = std::chrono::steady_clock::now();

    // Out of order / duplicated packet: the server sends monotonic sequences,
    // so a sequence that is not newer than the last accepted one is stale and
    // must not overwrite a newer state.
    PlayerHistory& hist = m_histories[sync.player_id];
    if (hist.has_sequence && sync.sequence <= hist.last_sequence) {
        return;
    }
    hist.has_sequence = true;
    hist.last_sequence = sync.sequence;

    interp::Sample sample;
    sample.pos_x = sync.pos_x;
    sample.pos_y = sync.pos_y;
    sample.pos_z = sync.pos_z;
    sample.heading = sync.heading;
    sample.pitch = sync.pitch;
    sample.roll = sync.roll;
    sample.speed_kph = sync.speed_kph;
    sample.steer_angle = sync.steer_angle;
    sample.flags = sync.flags;
    sample.stamp = now;
    hist.history.push(sample);

    // ── Extended (visual) state ───────────────────────────────────────────
    // The wheel angle arrives wrapped into [0, 2*pi); it is unwrapped here so
    // that the interpolation between two states never turns the wheel back.
    {
        ExtendedHistory& ext = m_extended_histories[sync.player_id];
        ExtendedSample es;
        const float wrapped = std::isfinite(sync.wheel_rotation) ? sync.wheel_rotation : 0.0f;
        if (!ext.samples.empty()) {
            es.wheel_rotation = vrm::unwrap_angle(ext.samples.back().wheel_rotation, wrapped);
        } else {
            es.wheel_rotation = wrapped;
        }
        es.trailer_yaw = sync.trailer_yaw;
        es.trailer_pitch = sync.trailer_pitch;
        es.trailer_pos_x = sync.trailer_pos_x;
        es.trailer_pos_y = sync.trailer_pos_y;
        es.trailer_pos_z = sync.trailer_pos_z;
        es.light_state = sync.light_state;
        es.stamp = now;
        ext.push(es);
    }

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
        v.light_state = sync.light_state;
        v.trailer_yaw = sync.trailer_yaw;
        v.trailer_pitch = sync.trailer_pitch;
        v.trailer_pos_x = sync.trailer_pos_x;
        v.trailer_pos_y = sync.trailer_pos_y;
        v.trailer_pos_z = sync.trailer_pos_z;
        v.has_extended = true;
        v.spawned = true;
        v.actor_slot_id = m_next_slot_id++;
        v.last_sync_time = now;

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
    v.light_state = sync.light_state;
    v.trailer_yaw = sync.trailer_yaw;
    v.trailer_pitch = sync.trailer_pitch;
    v.trailer_pos_x = sync.trailer_pos_x;
    v.trailer_pos_y = sync.trailer_pos_y;
    v.trailer_pos_z = sync.trailer_pos_z;
    v.has_extended = true;
    v.last_sync_time = now;
}

void RemoteVehicleManager::interpolate_vehicle_locked(uint32_t player_id,
                                                     std::chrono::steady_clock::time_point render_time,
                                                     RemoteVehicleState& state) const {
    if (state.is_ai_traffic) return;   // the AI traffic is not interpolated
    auto it = m_histories.find(player_id);
    if (it == m_histories.end()) return;

    interp::KinematicPose kp;
    if (!it->second.history.sample_kinematic(render_time, kp, /*enable_bounded_dr=*/true)) return;

    state.pos_x = kp.sample.pos_x;
    state.pos_y = kp.sample.pos_y;
    state.pos_z = kp.sample.pos_z;
    state.heading = kp.sample.heading;
    state.pitch = kp.sample.pitch;
    state.roll = kp.sample.roll;
    state.speed_kph = kp.sample.speed_kph;
    state.steer_angle = kp.sample.steer_angle;
    state.flags = kp.sample.flags;
    state.orientation = kp.orientation;
    state.dead_reckon_ms = kp.dead_reckon_ms;
    state.desync_ghost = kp.desync_ghost;
}

void RemoteVehicleManager::interpolate_all_locked(std::chrono::steady_clock::time_point now) {
    const auto render_time = now - std::chrono::milliseconds(interp::kInterpolationDelayMs);
    for (auto& pair : m_vehicles) {
        interpolate_vehicle_locked(pair.first, render_time, pair.second);
        interpolate_extended_locked(pair.first, render_time, pair.second);
    }
}

void RemoteVehicleManager::interpolate_extended_locked(uint32_t player_id,
                                                       std::chrono::steady_clock::time_point render_time,
                                                       RemoteVehicleState& state) const {
    if (state.is_ai_traffic) return;
    auto it = m_extended_histories.find(player_id);
    if (it == m_extended_histories.end()) return;

    ExtendedSample es;
    if (!it->second.sample_at(render_time, es)) return;

    state.wheel_rotation = es.wheel_rotation;
    state.trailer_yaw = es.trailer_yaw;
    state.trailer_pitch = es.trailer_pitch;
    state.trailer_pos_x = es.trailer_pos_x;
    state.trailer_pos_y = es.trailer_pos_y;
    state.trailer_pos_z = es.trailer_pos_z;
    state.light_state = es.light_state;
}

void RemoteVehicleManager::update_interpolation(std::chrono::steady_clock::time_point now) {
    std::lock_guard<std::mutex> lock(m_mutex);
    interpolate_all_locked(now);
}

void RemoteVehicleManager::apply_vehicle_configuration(uint32_t player_id, const VehicleCustomizationInfo& info) {
    std::lock_guard<std::mutex> lock(m_mutex);

    // The visible configuration is derived ONCE here (the render path runs at
    // the frame rate and must not parse the definition paths again).
    const vrm::Appearance appearance = vrm::build_appearance(
        info.cabin_type, info.chassis_type, info.wheel_type, info.paint_type,
        info.truck_model, info.trailer_model, info.trailer_body_type, info.parts,
        info.trailer_definition);

    // The accessories the local player does NOT own (the DLC is not
    // installed) are marked - they are drawn as a stand-in, so the viewer can
    // see that the shape is a placeholder and not the real part.
    vrm::Appearance marked = appearance;
    for (const std::string& part : info.parts) {
        const uint32_t bit = vrm::accessory_bit(part);
        if (bit == 0) continue;
        if (!VehicleCustomizationSync::is_part_available(part)) {
            marked.stand_in_mask |= bit;
        }
    }

    auto it = m_vehicles.find(player_id);
    if (it == m_vehicles.end()) {
        // The vehicle has not been spawned yet - keep the configuration so it is
        // applied as soon as the actor appears.
        RemoteVehicleState& v = m_vehicles[player_id];
        v.player_id = player_id;
        v.customization = info;
        v.has_customization = true;
        v.appearance = marked;
        if (!info.truck_model.empty()) v.truck_model = info.truck_model;
        if (!info.trailer_model.empty()) v.trailer_model = info.trailer_model;
        v.spawned = false;
        return;
    }

    RemoteVehicleState& v = it->second;
    v.customization = info;
    v.has_customization = true;
    v.appearance = marked;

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
    std::vector<uint32_t> removed_ai_ids;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto now = std::chrono::steady_clock::now();
        uint8_t n = (std::min)(pkt.count, static_cast<uint8_t>(MAX_AI_TRAFFIC_PER_PACKET));

        std::unordered_set<uint32_t> active_ai_ids;
        active_ai_ids.reserve(n);

        for (uint8_t i = 0; i < n; ++i) {
            const auto& e = pkt.vehicles[i];
            if (e.ai_id == 0) continue;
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
                v.spawn_time = now;
                v.actor_slot_id = m_next_slot_id++;
            }
            v.pos_x = e.pos_x;
            v.pos_y = e.pos_y;
            v.pos_z = e.pos_z;
            v.heading = e.heading;
            v.orientation = interp::euler_deg_to_quat(e.heading, 0.0f, 0.0f);
            v.speed_kph = e.speed_kph;
            uint32_t flg = 0;
            uint32_t lstate = LSTATE_ENGINE_ON;
            if (e.flags & 0x01) { flg |= FLAG_LIGHTS_BEAM_LOW; lstate |= LSTATE_HEADLIGHT_LOW; }
            if (e.flags & 0x02) { flg |= FLAG_LIGHTS_BRAKE;    lstate |= LSTATE_BRAKE_LIGHT; }
            if (e.flags & 0x04) { flg |= FLAG_BLINKER_LEFT;    lstate |= LSTATE_BLINKER_LEFT_TRL; }
            if (e.flags & 0x08) { flg |= FLAG_BLINKER_RIGHT;   lstate |= LSTATE_BLINKER_RIGHT_TRL; }
            v.flags = flg;
            v.light_state = lstate;
            v.last_sync_time = now;
        }

        // Remove AI traffic vehicles that left the player's AOI
        for (auto it = m_vehicles.begin(); it != m_vehicles.end();) {
            if (it->second.is_ai_traffic && active_ai_ids.find(it->first) == active_ai_ids.end()) {
                removed_ai_ids.push_back(it->first);
                it = m_vehicles.erase(it);
            } else {
                ++it;
            }
        }
    }

    // Feed 0x0D AI traffic into the 60 Hz engine-native 3D AI pool and clean up departed AI IDs.
    NativeActorRuntime::get().on_ai_traffic_batch(pkt);
    for (uint32_t removed_id : removed_ai_ids) {
        NativeActorRuntime::get().queue_despawn(removed_id);
    }
}

void RemoteVehicleManager::despawn_vehicle(uint32_t player_id) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_vehicles.find(player_id);
        if (it != m_vehicles.end()) {
            m_vehicles.erase(it);
        }
        m_histories.erase(player_id);
        m_extended_histories.erase(player_id);
    }
    NativeActorRuntime::get().queue_despawn(player_id);
    ActorInjector::get().remove_tuning(player_id);
}

std::vector<RemoteVehicleState> RemoteVehicleManager::get_active_vehicles() {
    std::lock_guard<std::mutex> lock(m_mutex);
    // The consumers (HUD / 3D actors) always get the interpolated state.
    interpolate_all_locked(std::chrono::steady_clock::now());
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
        RemoteVehicleState state = it->second;
        const auto render_time = std::chrono::steady_clock::now() -
                                 std::chrono::milliseconds(interp::kInterpolationDelayMs);
        interpolate_vehicle_locked(player_id, render_time, state);
        out_state = state;
        return true;
    }
    return false;
}

float RemoteVehicleManager::get_nametag_height(uint32_t player_id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_vehicles.find(player_id);
    if (it == m_vehicles.end()) return 2.6f;   // the old fixed height

    const vrm::Appearance& app = it->second.appearance;
    float roof = 0.0f;
    if (app.vehicle_kind == vrm::VehicleKind::Bus) {
        roof = 3.58f;                                     // the coach roof
    } else {
        roof = vrm::cab_roof_height(app.cabin_type);       // the cab of the truck
        if (app.roof_deflector) roof += 0.32f;
        if (app.roof_light_bar) roof += 0.20f;
    }
    return roof + 0.60f;
}

void RemoteVehicleManager::on_engine_tick(double /*delta_time*/) {
    auto now = std::chrono::steady_clock::now();

    // The remote vehicles are interpolated every frame - this is what removes
    // the "stepping" at the server broadcast rate.
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        interpolate_all_locked(now);
    }

    static auto last_cleanup = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_cleanup).count() < 1000) {
        return;
    }
    last_cleanup = now;

    // Prune stale actors inactive for > 2 seconds (120 dropped 60Hz ticks)
    std::vector<uint32_t> pruned_ids;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto it = m_vehicles.begin(); it != m_vehicles.end();) {
            auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - it->second.last_sync_time).count();
            if (elapsed_ms > 2000) {
                pruned_ids.push_back(it->first);
                m_histories.erase(it->first);
                m_extended_histories.erase(it->first);
                it = m_vehicles.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (uint32_t pid : pruned_ids) {
        NativeActorRuntime::get().queue_despawn(pid);
    }
}

// ─────────────────────────────────────────────────────────────────────────────
//  3D remote vehicle rendering
//
//  The remote trucks are drawn by the mod itself (the ETS2 actor factory can
//  not be called with a verified signature - see actor_injector.cpp). The
//  vehicle is built from primitives in vehicle-local space, every vertex is
//  projected with the nametag's pinhole projection and the polygons are
//  filled through the ImGui draw list (2D, no D3D11 depth handling needed).
// ─────────────────────────────────────────────────────────────────────────────

void RemoteVehicleManager::collect_render_states(std::vector<RemoteVehicleRenderState>& out) {
    out.clear();
    std::lock_guard<std::mutex> lock(m_mutex);

    // The consumers (HUD / 3D actors) always get the interpolated state.
    interpolate_all_locked(std::chrono::steady_clock::now());

    out.reserve(m_vehicles.size());
    for (const auto& pair : m_vehicles) {
        const RemoteVehicleState& v = pair.second;
        if (!v.spawned) continue;

        RemoteVehicleRenderState s;
        s.player_id = v.player_id;
        s.pos_x = v.pos_x;
        s.pos_y = v.pos_y;
        s.pos_z = v.pos_z;
        s.heading = v.heading;
        s.pitch = v.pitch;
        s.roll = v.roll;
        s.speed_kph = v.speed_kph;
        s.steer_angle = v.steer_angle;
        s.wheel_rotation = v.wheel_rotation;
        s.trailer_yaw = v.trailer_yaw;
        s.trailer_pitch = v.trailer_pitch;
        s.trailer_pos_x = v.trailer_pos_x;
        s.trailer_pos_y = v.trailer_pos_y;
        s.trailer_pos_z = v.trailer_pos_z;
        s.flags = v.flags;
        s.light_state = v.light_state;
        s.has_extended = v.has_extended;
        s.is_ai_traffic = v.is_ai_traffic;
        s.ai_vehicle_type = v.ai_vehicle_type;
        s.appearance = v.appearance;

        // The paint colour: the configuration the owner sent is the most
        // accurate source, the tuning is the fallback.
        if (v.is_ai_traffic) {
            // The AI traffic has no configuration and no tuning - it gets a
            // fixed colour per type, so the cars, the trucks and the buses can
            // be told apart in the world.
            switch (v.ai_vehicle_type) {
                case 0: s.paint_r = 0.55f; s.paint_g = 0.57f; s.paint_b = 0.60f; break; // car
                case 1: s.paint_r = 0.82f; s.paint_g = 0.82f; s.paint_b = 0.80f; break; // truck
                case 2: s.paint_r = 0.20f; s.paint_g = 0.42f; s.paint_b = 0.78f; break; // bus
                default: s.paint_r = 0.86f; s.paint_g = 0.55f; s.paint_b = 0.18f; break; // van
            }
            // The body kind decides the silhouette of the vehicle.
            switch (v.ai_vehicle_type) {
                case 0: s.appearance.vehicle_kind = vrm::VehicleKind::Car; break;
                case 2: s.appearance.vehicle_kind = vrm::VehicleKind::Bus; break;
                case 3: s.appearance.vehicle_kind = vrm::VehicleKind::Van; break;
                default: s.appearance.vehicle_kind = vrm::VehicleKind::Truck; break;
            }
        } else if (v.has_customization) {
            s.paint_r = static_cast<float>(v.customization.color_r) / 255.0f;
            s.paint_g = static_cast<float>(v.customization.color_g) / 255.0f;
            s.paint_b = static_cast<float>(v.customization.color_b) / 255.0f;
        } else {
            VehicleTuningData tuning;
            if (ActorInjector::get().get_tuning(v.player_id, tuning) && tuning.is_sanitized) {
                s.paint_r = static_cast<float>(tuning.color_r) / 255.0f;
                s.paint_g = static_cast<float>(tuning.color_g) / 255.0f;
                s.paint_b = static_cast<float>(tuning.color_b) / 255.0f;
            }
        }

        out.push_back(s);
    }
}

void RemoteVehicleManager::render_vehicles(ImDrawList* draw, const VehicleRenderCamera& cam) {
    // ImGui 2D/3D box & polygon vehicle rendering is permanently disabled for
    // BOTH remote players and AI vehicles: all 3D vehicles are rendered natively
    // by the Prism3D engine (`NativeActorRuntime`), never as ImGui boxes or ribbons.
    (void)draw;
    (void)cam;
}

void RemoteVehicleManager::render_vehicles(ImDrawList* draw, const VehicleTelemetryData& telemetry,
                                           float camera_yaw_offset) {
    (void)draw;
    (void)telemetry;
    (void)camera_yaw_offset;
}

void RemoteVehicleManager::render_vehicles(ImDrawList* draw, const VehicleTelemetryData& telemetry,
                                           float camera_yaw_offset,
                                           vrm::StandInStyle stand_in_style) {
    (void)draw;
    (void)telemetry;
    (void)camera_yaw_offset;
    m_stand_in_style = stand_in_style;
}

void RemoteVehicleManager::draw_vehicle(ImDrawList* draw, const VehicleRenderCamera& cam,
                                        const RemoteVehicleRenderState& state) const {
    // Permanently disabled — see `render_vehicles()`.
    (void)draw;
    (void)cam;
    (void)state;
}

} // namespace TruckRoad

