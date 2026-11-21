#pragma once

#include "protocol.hpp"
#include "interp_math.hpp"
#include "vehicle_customization.hpp"
#include "vehicle_render_math.hpp"
#include <algorithm>
#include <string>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <chrono>

/// ImGui's draw list lives in the global namespace - only a forward
/// declaration is needed here (the full header is included in the .cpp).
struct ImDrawList;

namespace TruckRoad {

struct VehicleTelemetryData;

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

    /// The visible configuration derived from `customization` (cabin, chassis,
    /// wheels, paint, accessories, trailer body). It is computed ONCE when the
    /// configuration arrives - the render path must not parse strings per
    /// frame.
    vrm::Appearance appearance;

    // Spatial Position & Orientation (60 Hz Hermite + SLERP + 250 ms Bounded DR)
    double pos_x = 0.0;
    double pos_y = 0.0;
    double pos_z = 0.0;
    float heading = 0.0f; // Yaw
    float pitch = 0.0f;
    float roll = 0.0f;
    interp::Quat4 orientation{1.0f, 0.0f, 0.0f, 0.0f};
    int dead_reckon_ms = 0;
    bool desync_ghost = false;
    std::chrono::steady_clock::time_point spawn_time{};

    // Kinematics & Controls
    float speed_kph = 0.0f;
    float steer_angle = 0.0f;
    uint32_t flags = 0;

    // ── Extended visual state (exact remote replication) ──────────────────
    // These come from the same PlayerSyncPacket as the position and are
    // rendered by the 3D vehicle renderer (client/include/vehicle_render_math.hpp).
    //
    // MEASURED (copied from the remote driver's own telemetry):
    //   wheel_rotation - accumulated wheel spin angle in RADIANS
    //   light_state    - the LSTATE_* lamp bits
    // DERIVED on the sender side (therefore APPROXIMATE here):
    //   trailer_yaw / trailer_pitch - the trailer articulation in DEGREES
    //   trailer_pos_*               - the trailer pivot in world space
    float wheel_rotation = 0.0f;      // radians (unwrapped, monotonically grown)
    float trailer_yaw = 0.0f;         // degrees
    float trailer_pitch = 0.0f;       // degrees
    double trailer_pos_x = 0.0;
    double trailer_pos_y = 0.0;
    double trailer_pos_z = 0.0;
    uint32_t light_state = 0;
    /// True when the peer actually sent the extended fields (the trailer
    /// position is then usable as a position hint).
    bool has_extended = false;

    // Prism3D Engine Binding
    bool spawned = false;
    void* prism3d_actor_ptr = nullptr;
    uint32_t actor_slot_id = 0;
    std::chrono::steady_clock::time_point last_sync_time;
};

/// The render snapshot of a remote vehicle.
///
/// It contains no string at all, so the render path can collect the vehicles
/// of the scene without a single heap allocation (the full state carries three
/// strings per vehicle - copying it per frame would allocate every frame).
struct RemoteVehicleRenderState {
    uint32_t player_id = 0;
    double pos_x = 0.0, pos_y = 0.0, pos_z = 0.0;
    float heading = 0.0f, pitch = 0.0f, roll = 0.0f;
    float speed_kph = 0.0f, steer_angle = 0.0f;
    float wheel_rotation = 0.0f;
    float trailer_yaw = 0.0f, trailer_pitch = 0.0f;
    double trailer_pos_x = 0.0, trailer_pos_y = 0.0, trailer_pos_z = 0.0;
    uint32_t flags = 0, light_state = 0;
    bool has_extended = false;
    bool is_ai_traffic = false;
    /// The type of an AI traffic vehicle: 0=Car, 1=Truck, 2=Bus, 3=Van.
    uint8_t ai_vehicle_type = 0;
    /// The paint colour of the remote truck (0..1).
    float paint_r = 0.72f, paint_g = 0.16f, paint_b = 0.13f;
    /// The visible configuration (cabin, chassis, accessories, trailer body).
    vrm::Appearance appearance;
};

/// The camera the 3D vehicle renderer projects the remote vehicles with.
/// It uses exactly the same pinhole projection as the nametag
/// (client/src/gui.cpp), so the vehicles land where the nametags are.
struct VehicleRenderCamera {    double pos_x = 0.0;
    double pos_y = 0.0;
    double pos_z = 0.0;
    float  heading_deg = 0.0f;   ///< LOCAL heading + the mouse-look offset
    float  fov_scale = 1.0f;     ///< screen_width * 0.85
    float  center_x = 0.0f;      ///< screen_width  * 0.5
    float  center_y = 0.0f;      ///< screen_height * 0.5
    float  lod_distance = 300.0f;///< metres, the vehicles beyond are skipped
    bool   enabled = true;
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

    /// The height of the name tag above the vehicle (the roof of the model
    /// plus a margin). A topline cab with a roof light bar is half a metre
    /// higher than a normal cab - the tag has to follow the model instead of
    /// floating at a fixed height.
    float get_nametag_height(uint32_t player_id);

    /// Interpolates every remote vehicle to `now - interpolation delay`.
    ///
    /// The server broadcasts the states at its own tick rate - rendering the
    /// newest received state directly makes the remote trucks step at exactly
    /// that rate. The manager therefore keeps the last N received states of
    /// every driver (with the local receive timestamp) and renders the state
    /// that was true 100 ms ago, interpolating position and heading between
    /// the two neighbouring states.
    ///
    /// Called from the render thread (engine tick); the values are also
    /// refreshed on read, so get_vehicle() / get_active_vehicles() always
    /// return the interpolated state.
    void update_interpolation(std::chrono::steady_clock::time_point now);

    // Prism3D Engine Loop Tick
    void on_engine_tick(double delta_time);

    // ── 3D remote vehicle rendering ───────────────────────────────────────
    //
    // The remote vehicles are NOT rendered by the game engine (the ETS2 actor
    // factory could never be called with a verified signature), the mod draws
    // them itself: the vehicle is assembled from primitives in vehicle-local
    // space, every vertex is projected with the nametag's pinhole projection
    // and the resulting polygons are filled through the ImGui draw list.
    //
    /// Draws every remote vehicle that is in front of the camera and inside
    /// the LOD distance. The vehicles are sorted far -> near so that the closer
    /// one overlaps the farther one.
    void render_vehicles(ImDrawList* draw, const VehicleRenderCamera& cam);

    /// Convenience entry point for the render hook - it builds the camera from
    /// the local telemetry and the accumulated mouse-look offset:
    ///
    ///     RemoteVehicleManager::get().render_vehicles(
    ///         ImGui::GetBackgroundDrawList(), g_telemetry_data,
    ///         g_gui.get_camera_yaw_offset());
    void render_vehicles(ImDrawList* draw, const VehicleTelemetryData& telemetry,
                         float camera_yaw_offset);

    /// The same, with the style for the accessories of a DLC that is missing
    /// locally (they look like the original part by default).
    void render_vehicles(ImDrawList* draw, const VehicleTelemetryData& telemetry,
                         float camera_yaw_offset, vrm::StandInStyle stand_in_style);

    /// The distance (metres) up to which the vehicles are drawn.
    void set_render_lod_distance(float metres) { m_render_lod_distance = metres; }
    float get_render_lod_distance() const { return m_render_lod_distance; }

private:
    RemoteVehicleManager() = default;
    ~RemoteVehicleManager() = default;

    /// One extended (visual) state of a remote vehicle. The wheel angle is
    /// stored UNWRAPPED so that it can be interpolated without jumping
    /// backwards when the remote driver's wheel passes the 0/2*pi border.
    struct ExtendedSample {
        float  wheel_rotation = 0.0f;   ///< radians, unwrapped
        float  trailer_yaw = 0.0f;      ///< degrees
        float  trailer_pitch = 0.0f;    ///< degrees
        double trailer_pos_x = 0.0;
        double trailer_pos_y = 0.0;
        double trailer_pos_z = 0.0;
        uint32_t light_state = 0;
        std::chrono::steady_clock::time_point stamp{};
    };

    /// The interpolation history of the extended (visual) state. It mirrors
    /// interp::History but carries the fields that are not part of the
    /// position interpolation.
    struct ExtendedHistory {
        std::vector<ExtendedSample> samples;

        void clear() { samples.clear(); }

        void push(const ExtendedSample& s) {
            if (!samples.empty() && s.stamp <= samples.back().stamp) return;
            samples.push_back(s);
            while (samples.size() > interp::kHistorySize) {
                samples.erase(samples.begin());
            }
        }

        /// Returns the state that was true at `render_time` (no forward
        /// extrapolation - a silent driver must not fly off).
        bool sample_at(std::chrono::steady_clock::time_point render_time,
                       ExtendedSample& out) const {
            if (samples.empty()) return false;
            if (render_time <= samples.front().stamp) {
                out = samples.front();
                return true;
            }
            if (render_time >= samples.back().stamp) {
                out = samples.back();
                return true;
            }
            for (size_t i = 0; i + 1 < samples.size(); ++i) {
                const ExtendedSample& a = samples[i];
                const ExtendedSample& b = samples[i + 1];
                if (render_time >= a.stamp && render_time <= b.stamp) {
                    const double span = std::chrono::duration<double>(b.stamp - a.stamp).count();
                    float t = 0.0f;
                    if (span > 0.0) {
                        t = static_cast<float>(std::chrono::duration<double>(render_time - a.stamp).count() / span);
                    }
                    t = std::clamp(t, 0.0f, 1.0f);
                    out.wheel_rotation = interp::lerp(a.wheel_rotation, b.wheel_rotation, t);
                    out.trailer_yaw = interp::lerp(a.trailer_yaw, b.trailer_yaw, t);
                    out.trailer_pitch = interp::lerp(a.trailer_pitch, b.trailer_pitch, t);
                    out.trailer_pos_x = interp::lerp(a.trailer_pos_x, b.trailer_pos_x, t);
                    out.trailer_pos_y = interp::lerp(a.trailer_pos_y, b.trailer_pos_y, t);
                    out.trailer_pos_z = interp::lerp(a.trailer_pos_z, b.trailer_pos_z, t);
                    out.light_state = (t < 0.5f) ? a.light_state : b.light_state;
                    out.stamp = a.stamp;
                    return true;
                }
            }
            out = samples.back();
            return true;
        }
    };

    /// Per player reception state: the interpolation history and the last
    /// accepted sequence number (the server sends monotonic sequences, an
    /// older one is a duplicated / out of order packet).
    struct PlayerHistory {
        interp::History history;
        uint32_t last_sequence = 0;
        bool has_sequence = false;
    };

    /// Interpolates a single vehicle (lock held).
    void interpolate_vehicle_locked(uint32_t player_id,
                                    std::chrono::steady_clock::time_point render_time,
                                    RemoteVehicleState& state) const;
    /// Interpolates every vehicle (lock held).
    void interpolate_all_locked(std::chrono::steady_clock::time_point now);
    /// Interpolates the extended (visual) state of one vehicle (lock held).
    void interpolate_extended_locked(uint32_t player_id,
                                     std::chrono::steady_clock::time_point render_time,
                                     RemoteVehicleState& state) const;
    /// Draws a single remote vehicle into the ImGui draw list.
    void draw_vehicle(ImDrawList* draw, const VehicleRenderCamera& cam,
                      const RemoteVehicleRenderState& state) const;

    /// Fills the render snapshots of every spawned vehicle (the interpolated
    /// state). The caller provides the buffer, so the render path can reuse
    /// it between the frames.
    void collect_render_states(std::vector<RemoteVehicleRenderState>& out);

    std::mutex m_mutex;
    std::unordered_map<uint32_t, RemoteVehicleState> m_vehicles;
    /// Interpolation history of the remote players (same lock as m_vehicles).
    std::unordered_map<uint32_t, PlayerHistory> m_histories;
    /// Interpolation history of the extended (visual) state of the remote
    /// players (same lock as m_vehicles).
    std::unordered_map<uint32_t, ExtendedHistory> m_extended_histories;
    uint32_t m_next_slot_id = 100;
    /// The distance (metres) up to which the vehicles are drawn.
    float m_render_lod_distance = 300.0f;
    /// How the accessories of a DLC that is missing locally are drawn.
    vrm::StandInStyle m_stand_in_style = vrm::StandInStyle::LikeTheOriginal;
};

} // namespace TruckRoad

