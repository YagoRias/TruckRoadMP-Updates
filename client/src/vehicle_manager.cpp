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

namespace {

/// The distance (metres) at which the renderer switches to the reduced model.
constexpr float kDetailNearDistance = 45.0f;
constexpr float kDetailMediumDistance = 140.0f;

/// Vehicles closer than this are not drawn (the projection would blow up).
constexpr float kMinimumDrawDistance = 1.2f;

/// The blink phase of the indicators (1.4 Hz, like a real truck).
float blinker_phase() {
    static const auto start = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    const float t = std::chrono::duration<float>(now - start).count();
    return 0.55f + 0.45f * std::sin(t * 8.8f);   // 0.1 .. 1.0
}

/// Animated windshield wiper sweep phase (radians, ~1.1 Hz cycle).
float wiper_phase() {
    static const auto start = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    const float t = std::chrono::duration<float>(now - start).count();
    return t * 6.9f;
}

/// Packs a colour into the ImGui ABGR format.
inline ImU32 pack_color(float r, float g, float b, float a) {
    auto channel = [](float v) -> int {
        const float clamped = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
        return static_cast<int>(clamped * 255.0f + 0.5f);
    };
    return IM_COL32(channel(r), channel(g), channel(b), channel(a));
}

} // namespace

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
                case 1: v.player_name = "AI TÄ±r"; v.truck_model = "ai.truck.euro6"; break;
                case 2: v.player_name = "AI OtobÃ¼s"; v.truck_model = "ai.bus.coach"; break;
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
    if (!draw || !cam.enabled) return;
    const float lod = (std::min)(cam.lod_distance, (std::max)(m_render_lod_distance, 10.0f));

    // A snapshot of the (interpolated) remote vehicles. The buffer is reused
    // between the frames - the render path must not allocate every frame.
    static std::vector<RemoteVehicleRenderState> vehicles;
    collect_render_states(vehicles);
    if (vehicles.empty()) return;

    // Painter's algorithm between the vehicles: the far ones are drawn first.
    std::sort(vehicles.begin(), vehicles.end(),
              [&](const RemoteVehicleRenderState& a, const RemoteVehicleRenderState& b) {
                  const float da = vrm::horizontal_distance(a.pos_x, a.pos_z, cam.pos_x, cam.pos_z);
                  const float db = vrm::horizontal_distance(b.pos_x, b.pos_z, cam.pos_x, cam.pos_z);
                  return da > db;
              });

    const bool native_ready =
        NativeActorRuntime::get().is_enabled() && NativeActorRuntime::get().are_bindings_valid();

    for (const RemoteVehicleRenderState& v : vehicles) {
        // When engine-native 3D spawning is enabled and all 35/35 bindings resolved,
        // skip the ImGui 2D/box fallback for remote players so they render purely as
        // real Prism3D 3D trucks (no mismatched floating boxes when orbiting the camera).
        if (!v.is_ai_traffic && (native_ready || NativeActorRuntime::get().is_player_active_native(v.player_id))) {
            continue;
        }
        // The AI traffic is drawn here as well: the server owns the traffic and
        // the native traffic of the game is switched off (`uset g_traffic "0.0"`),
        // so this is the only place where it can appear.
        const float distance = vrm::horizontal_distance(v.pos_x, v.pos_z, cam.pos_x, cam.pos_z);
        if (distance > lod) continue;

        draw_vehicle(draw, cam, v);
    }
}

void RemoteVehicleManager::render_vehicles(ImDrawList* draw, const VehicleTelemetryData& telemetry,
                                           float camera_yaw_offset) {
    render_vehicles(draw, telemetry, camera_yaw_offset, vrm::StandInStyle::LikeTheOriginal);
}

void RemoteVehicleManager::render_vehicles(ImDrawList* draw, const VehicleTelemetryData& telemetry,
                                           float camera_yaw_offset,
                                           vrm::StandInStyle stand_in_style) {
    if (!draw || !telemetry.in_game || telemetry.game_paused) return;

    const ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x < 100.0f || io.DisplaySize.y < 100.0f) return;

    VehicleRenderCamera cam;
    cam.pos_x = telemetry.pos_x;
    cam.pos_y = telemetry.pos_y;
    cam.pos_z = telemetry.pos_z;
    cam.heading_deg = telemetry.heading + camera_yaw_offset;
    cam.fov_scale = io.DisplaySize.x * 0.85f;
    cam.center_x = io.DisplaySize.x * 0.5f;
    cam.center_y = io.DisplaySize.y * 0.5f;
    cam.lod_distance = m_render_lod_distance;
    cam.enabled = true;

    // The style of the accessories whose DLC is missing locally.
    m_stand_in_style = stand_in_style;

    render_vehicles(draw, cam);
}

void RemoteVehicleManager::draw_vehicle(ImDrawList* draw, const VehicleRenderCamera& cam,
                                        const RemoteVehicleRenderState& state) const {
    // The projection camera (the same maths the nametag uses).
    vrm::Camera camera;
    camera.pos_x = cam.pos_x;
    camera.pos_y = cam.pos_y;
    camera.pos_z = cam.pos_z;
    camera.heading_deg = cam.heading_deg;
    camera.fov_scale = cam.fov_scale;
    camera.center_x = cam.center_x;
    camera.center_y = cam.center_y;
    vrm::prepare_camera(camera);

    // The vehicle itself.
    //
    // The interpolated state is `kInterpolationDelayMs` in the past (that is
    // what removes the stepping at the server rate). The nametag of the
    // remote driver is drawn at the CURRENT time (the nametag code in gui.cpp
    // extrapolates the newest state forward), so the vehicle is extrapolated
    // by exactly the same delay - a linear extrapolation of a smooth state
    // stays smooth and the vehicle lands exactly where its nametag is.
    const float delay_s = static_cast<float>(interp::kInterpolationDelayMs) / 1000.0f;
    const float speed_mps = state.speed_kph / 3.6f;
    const float heading_rad = state.heading * vrm::kDegToRad;
    const double extrap_x = state.pos_x + std::sin(heading_rad) * speed_mps * delay_s;
    const double extrap_z = state.pos_z - std::cos(heading_rad) * speed_mps * delay_s;

    vrm::VehicleVisual vis;
    vis.pose.x = extrap_x;
    vis.pose.y = state.pos_y;
    vis.pose.z = extrap_z;
    vis.pose.yaw_deg = state.heading;
    vis.pose.pitch_deg = state.pitch;
    vis.pose.roll_deg = state.roll;
    vis.wheel_spin_rad = state.wheel_rotation;
    vis.normalized_steer = state.steer_angle;
    vis.trailer_articulation_deg = state.trailer_yaw;
    // The articulation is a MEASURED value (the game reports the real trailer
    // rotation), but the server could still relay nonsense. It is clamped to
    // the physical range of a coupled trailer - beyond that the trailer would
    // have jackknifed completely.
    if (vis.trailer_articulation_deg > 100.0f) vis.trailer_articulation_deg = 100.0f;
    if (vis.trailer_articulation_deg < -100.0f) vis.trailer_articulation_deg = -100.0f;
    vis.has_trailer = (state.flags & FLAG_TRAILER_ATTACHED) != 0 || state.appearance.has_trailer;
    vis.has_trailer_wire = state.has_extended;
    vis.trailer_wire_x = state.trailer_pos_x;
    vis.trailer_wire_y = state.trailer_pos_y;
    vis.trailer_wire_z = state.trailer_pos_z;
    vis.lamps = vrm::decode_lamps(state.flags, state.light_state);

    // The paint colour and the visible configuration of the remote truck.
    vis.paint_r = state.paint_r;
    vis.paint_g = state.paint_g;
    vis.paint_b = state.paint_b;
    vis.appearance = state.appearance;
    vis.stand_in_style = m_stand_in_style;
    vis.wiper_phase_rad = wiper_phase();

    // Level of detail: the far vehicles are drawn with less geometry.
    const float distance = vrm::horizontal_distance(state.pos_x, state.pos_z, cam.pos_x, cam.pos_z);
    vrm::DetailLevel detail = vrm::DetailLevel::Near;
    if (distance > kDetailMediumDistance) {
        detail = vrm::DetailLevel::Far;
    } else if (distance > kDetailNearDistance) {
        detail = vrm::DetailLevel::Medium;
    }

    // The geometry buffer is reused between the frames (it is only used by the
    // render thread), so the renderer does not allocate every frame.
    static vrm::RenderModel model;
    vrm::build_vehicle_model(vis, detail, model);
    if (model.faces.empty()) return;

    // The faces are drawn from the far one to the near one (painter's algorithm).
    vrm::sort_faces_by_depth(model, camera);

    // The indicators blink (the remote driver only sends "the blinker is on").
    const float blink = blinker_phase();
    for (auto& f : model.faces) {
        if (f.kind == vrm::FaceKind::Lamp &&
            (f.lamp == vrm::LampRole::BlinkerLeft || f.lamp == vrm::LampRole::BlinkerRight)) {
            f.a *= blink;
        }
    }

    // ── The filled polygons ───────────────────────────────────────────────
    const float max_x = cam.center_x * 4.0f;
    const float min_x = -cam.center_x * 2.0f;
    const float max_y = cam.center_y * 4.0f;
    const float min_y = -cam.center_y * 2.0f;
    constexpr float kHardNearPlaneM = 2.0f;

    ImVec2 pts[4];
    for (const auto& f : model.faces) {
        bool visible = true;
        float depth_sum = 0.0f;
        for (int i = 0; i < f.count; ++i) {
            const vrm::Projected p = vrm::project_point(camera, model, f.v[i]);
            if (!p.valid || p.depth < kHardNearPlaneM ||
                !std::isfinite(p.x) || !std::isfinite(p.y) ||
                p.x < min_x || p.x > max_x || p.y < min_y || p.y > max_y) {
                visible = false;
                break;
            }
            pts[i] = ImVec2(p.x, p.y);
            depth_sum += p.depth;
        }
        if (!visible) continue;
        if (depth_sum / static_cast<float>(f.count) < kMinimumDrawDistance) continue;

        draw->AddConvexPolyFilled(pts, f.count, pack_color(f.r, f.g, f.b, f.a));
    }

    // ── The wheel spokes (they make the wheel rotation visible) ───────────
    for (const auto& l : model.lines) {
        const vrm::Projected pa = vrm::project_point(camera, model, l.a);
        const vrm::Projected pb = vrm::project_point(camera, model, l.b);
        if (!pa.valid || !pb.valid ||
            pa.depth < kHardNearPlaneM || pb.depth < kHardNearPlaneM ||
            !std::isfinite(pa.x) || !std::isfinite(pa.y) ||
            !std::isfinite(pb.x) || !std::isfinite(pb.y) ||
            pa.x < min_x || pa.x > max_x || pa.y < min_y || pa.y > max_y ||
            pb.x < min_x || pb.x > max_x || pb.y < min_y || pb.y > max_y) {
            continue;
        }
        draw->AddLine(ImVec2(pa.x, pa.y), ImVec2(pb.x, pb.y),
                      pack_color(l.cr, l.cg, l.cb, l.ca), l.thickness);
    }
}

} // namespace TruckRoad

