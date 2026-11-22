#include "world_events.hpp"

#include "camera_probe.hpp"
#include "console_command.hpp"
#include "map_projection.hpp"
#include "sii_injector.hpp"
#include "telemetry.hpp"
#include "vehicle_render_math.hpp"
#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace TruckRoad {

namespace {

inline ImU32 pack_rgba(float r, float g, float b, float a) {
    auto ch = [](float v) -> int {
        const float c = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
        return static_cast<int>(c * 255.0f + 0.5f);
    };
    return IM_COL32(ch(r), ch(g), ch(b), ch(a));
}

float animation_clock_sec() {
    static const auto s_start = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    return std::chrono::duration<float>(now - s_start).count();
}

} // namespace

void WorldEventsManager::on_road_event_sync(const RoadEventSyncPacket& pkt,
                                            double local_x, double local_z) {
    if (!world_events::sanitize_road_event_packet(pkt)) {
        return;
    }
    world_events::ClientRoadEvent ev = world_events::decode_road_event_packet(pkt);
    ev.last_received = std::chrono::steady_clock::now();

    std::lock_guard<std::mutex> lock(m_mutex);
    world_events::upsert_capped_road_event(m_events, ev, local_x, local_z,
                                           world_events::kMaxLocalRoadEvents);
}

void WorldEventsManager::on_road_event_despawn(const RoadEventDespawnPacket& pkt) {
    if (pkt.magic != MAGIC_HEADER ||
        pkt.packet_type != static_cast<uint8_t>(PacketType::RoadEventDespawn)) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_events.erase(pkt.event_uid);
}

void WorldEventsManager::on_regional_weather_sync(const RegionalWeatherSyncPacket& pkt) {
    if (!world_events::sanitize_regional_weather_packet(pkt)) {
        return;
    }
    const bool active = (pkt.flags & REGIONAL_WEATHER_FLAG_ACTIVE) != 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_has_regional_weather = true;
        m_regional_weather_active = active;
        m_last_server_epoch_ms = pkt.server_epoch_ms;
        m_last_weather_rx_tp = std::chrono::steady_clock::now();
        m_ambient_temp_c = pkt.ambient_temp_c;
        m_wet_grip_floor = (pkt.wet_grip_floor > 0 && pkt.wet_grip_floor <= 100)
            ? pkt.wet_grip_floor
            : 68;
        m_cell_count = pkt.cell_count;
        for (uint8_t i = 0; i < pkt.cell_count && i < MAX_ACTIVE_STORM_CELLS; ++i) {
            m_cells[i] = pkt.cells[i];
        }
        m_hud_state.regional_active = active;
        m_hud_state.ambient_temp_c = m_ambient_temp_c;
        m_hud_state.active_cell_count = m_cell_count;
    }
    SiiInjector::get().set_regional_weather_active(active);
}

void WorldEventsManager::on_enter_drive_session() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_hysteresis.reset_for_drive_session();
    m_has_tick_tp = false;
}

void WorldEventsManager::on_disconnect() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_events.clear();
        m_has_regional_weather = false;
        m_regional_weather_active = false;
        m_cell_count = 0;
        m_hysteresis.reset_for_drive_session();
        m_hud_state = world_events::RegionalWeatherHudState{};
    }
    SiiInjector::get().set_regional_weather_active(false);
}

void WorldEventsManager::tick(const VehicleTelemetryData& telemetry) {
    const auto now = std::chrono::steady_clock::now();
    std::string factor_cmd;
    std::string weather_cmd;
    bool should_enqueue = false;

    const bool world_ready = ConsoleCommand::get().is_world_ready_for_env();
    uint32_t unused_tod = 0;
    bool weather_transition_active = false;
    if (world_ready) {
        ConsoleCommand::get().read_world_clock_and_weather(unused_tod, weather_transition_active);
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);

        // Prune stale road events not refreshed for > 25 s (5 missed heartbeats)
        for (auto it = m_events.begin(); it != m_events.end();) {
            const auto age_s = std::chrono::duration_cast<std::chrono::seconds>(
                now - it->second.last_received).count();
            if (age_s > 25) {
                it = m_events.erase(it);
            } else {
                ++it;
            }
        }

        float dt_sec = 0.016f;
        if (m_has_tick_tp) {
            dt_sec = std::chrono::duration<float>(now - m_last_tick_tp).count();
            if (!std::isfinite(dt_sec) || dt_sec < 0.0f || dt_sec > 2.0f) {
                dt_sec = 0.016f;
            }
        }
        m_last_tick_tp = now;
        m_has_tick_tp = true;

        if (!m_has_regional_weather || !m_regional_weather_active) {
            m_hud_state.regional_active = false;
            return;
        }

        // Advance synchronized server epoch monotonically between 0.5 Hz packets
        const int64_t elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            now - m_last_weather_rx_tp).count();
        const uint64_t est_server_ms = m_last_server_epoch_ms +
            static_cast<uint64_t>((std::max)(int64_t(0), (std::min)(elapsed_ms, int64_t(30000))));

        const float intensity = world_events::evaluate_regional_rain_intensity(
            m_cells.data(), m_cell_count, telemetry.pos_x, telemetry.pos_z, est_server_ms);

        const bool active_in_world = world_ready && telemetry.in_game && !telemetry.game_paused;
        const auto decision = m_hysteresis.update(intensity, dt_sec, active_in_world,
                                                  weather_transition_active);

        m_hud_state.regional_active = true;
        m_hud_state.local_rain_intensity = intensity;
        m_hud_state.surface_wetness = m_hysteresis.surface_wetness();
        m_hud_state.wet_grip_pct = world_events::compute_wet_grip_pct(
            m_hysteresis.surface_wetness(), m_wet_grip_floor);
        m_hud_state.prism_weather = m_hysteresis.current_prism_weather();
        m_hud_state.ambient_temp_c = m_ambient_temp_c;
        m_hud_state.active_cell_count = m_cell_count;

        if (decision.should_issue) {
            // STRICT BINARY RULE: g_bad_weather_factor MUST ONLY be "0.0" or "1.0"!
            factor_cmd = world_events::format_bad_weather_factor_cmd(decision.prism_weather);
            weather_cmd = world_events::format_set_weather_cmd(decision.prism_weather, decision.forced);
            should_enqueue = true;
        }
    }

    if (should_enqueue) {
        ConsoleCommand::get().enqueue(factor_cmd);
        ConsoleCommand::get().enqueue(weather_cmd);
    }
}

world_events::RegionalWeatherHudState WorldEventsManager::get_weather_hud_state() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_hud_state;
}

std::vector<world_events::ClientRoadEvent> WorldEventsManager::get_active_events_snapshot() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<world_events::ClientRoadEvent> list;
    list.reserve(m_events.size());
    for (const auto& kv : m_events) {
        list.push_back(kv.second);
    }
    return list;
}

void WorldEventsManager::render_3d_events(ImDrawList* draw,
                                          const VehicleTelemetryData& telemetry,
                                          float camera_yaw_offset) const {
    if (!draw || !telemetry.in_game || telemetry.game_paused) return;

    const ImGuiIO& io = ImGui::GetIO();
    const float screen_w = io.DisplaySize.x;
    const float screen_h = io.DisplaySize.y;
    if (screen_w < 100.0f || screen_h < 100.0f) return;

    std::vector<world_events::ClientRoadEvent> snapshot = get_active_events_snapshot();
    if (snapshot.empty()) return;

    // Use Prism3D's real active camera matrix (0 drift across Cam 0..8,
    // interior look, chase/orbit, photo mode), with a safe telemetry fallback.
    const camera::ActiveCameraSnapshot& cam_snap =
        camera::ActiveCameraProvider::get().update(screen_w, screen_h, ImGui::GetFrameCount());

    vrm::MatrixCamera active_cam;
    if (cam_snap.valid) {
        active_cam = cam_snap.camera;
    } else {
        vrm::Camera fallback_cam;
        fallback_cam.pos_x = telemetry.pos_x;
        fallback_cam.pos_y = telemetry.pos_y;
        fallback_cam.pos_z = telemetry.pos_z;
        fallback_cam.heading_deg = vrm::wrap_360(telemetry.heading + camera_yaw_offset);
        fallback_cam.fov_scale = screen_w * 0.85f;
        fallback_cam.center_x = screen_w * 0.5f;
        fallback_cam.center_y = screen_h * 0.5f;
        vrm::prepare_camera(fallback_cam);
        active_cam = vrm::make_fallback_matrix_camera(fallback_cam, screen_w, screen_h);
    }
    if (!active_cam.valid) return;

    // Painter's algorithm: farthest road event drawn first
    std::sort(snapshot.begin(), snapshot.end(),
              [&](const world_events::ClientRoadEvent& a, const world_events::ClientRoadEvent& b) {
                  const double da = (a.world_x - active_cam.pos_x) * (a.world_x - active_cam.pos_x) +
                                    (a.world_z - active_cam.pos_z) * (a.world_z - active_cam.pos_z);
                  const double db = (b.world_x - active_cam.pos_x) * (b.world_x - active_cam.pos_x) +
                                    (b.world_z - active_cam.pos_z) * (b.world_z - active_cam.pos_z);
                  return da > db;
              });

    const float anim_t = animation_clock_sec();
    static world_events::RoadEventRenderModel model;
    static std::vector<std::pair<float, size_t>> face_order;

    for (const auto& ev : snapshot) {
        const double dx = ev.world_x - active_cam.pos_x;
        const double dz = ev.world_z - active_cam.pos_z;
        const double dist = std::sqrt(dx * dx + dz * dz);
        if (dist > 650.0) continue; // 3D barriers visible up to 650 m; HUD warns from 800-1000 m

        world_events::build_road_event_geometry(ev, anim_t, model);
        if (model.faces.empty()) continue;

        face_order.clear();
        face_order.reserve(model.faces.size());
        for (size_t i = 0; i < model.faces.size(); ++i) {
            const auto& f = model.faces[i];
            if (f.count < 3 || f.count > 4) continue;
            float sum_fwd = 0.0f;
            float max_fwd = -1e9f;
            bool finite_ok = true;
            for (int k = 0; k < f.count; ++k) {
                const vrm::CameraSpace cs = vrm::world_to_matrix_camera_space(
                    active_cam,
                    model.origin_x + static_cast<double>(f.v[k].x),
                    model.origin_y + static_cast<double>(f.v[k].y),
                    model.origin_z + static_cast<double>(f.v[k].z),
                    vrm::kDefaultNearClipM);
                if (!std::isfinite(cs.fwd)) {
                    finite_ok = false;
                    break;
                }
                sum_fwd += cs.fwd;
                if (cs.fwd > max_fwd) max_fwd = cs.fwd;
            }
            // Reject faces entirely behind the strict near plane (`z_cam <= 0.5f`)
            if (!finite_ok || max_fwd <= vrm::kDefaultNearClipM) continue;
            face_order.emplace_back(sum_fwd / static_cast<float>(f.count), i);
        }

        std::sort(face_order.begin(), face_order.end(),
                  [](const auto& a, const auto& b) { return a.first > b.first; });

        vrm::Vec3d world_verts[4];
        vrm::ScreenPoint clipped_pts[12];
        ImVec2 im_pts[12];
        for (const auto& item : face_order) {
            const auto& f = model.faces[item.second];
            for (int k = 0; k < f.count; ++k) {
                world_verts[k] = {
                    model.origin_x + static_cast<double>(f.v[k].x),
                    model.origin_y + static_cast<double>(f.v[k].y),
                    model.origin_z + static_cast<double>(f.v[k].z)
                };
            }
            // Strict 3D near-plane (`z_cam >= 0.5f`) + 2D viewport Sutherland-Hodgman clip:
            // guarantees zero screen-spanning black lines or stretched polygons on any camera.
            const int clipped_n = vrm::clip_and_project_polygon(
                active_cam, world_verts, f.count, clipped_pts, 12,
                vrm::kDefaultNearClipM, 4.0f);
            if (clipped_n < 3) continue;
            for (int k = 0; k < clipped_n; ++k) {
                im_pts[k] = ImVec2(clipped_pts[k].x, clipped_pts[k].y);
            }
            draw->AddConvexPolyFilled(im_pts, clipped_n, pack_rgba(f.r, f.g, f.b, f.a));
        }

        // Draw floating distance/hazard marker directly above the chevron board
        const vrm::Projected top_pt = vrm::project_world_point(
            active_cam, model.origin_x, model.origin_y + 4.3, model.origin_z,
            vrm::kDefaultNearClipM, true, 24.0f);
        if (top_pt.valid && top_pt.depth > 2.5f && top_pt.depth < 450.0f) {
            char marker[96];
            snprintf(marker, sizeof(marker), "! %s (%.0f m)",
                     world_events::event_class_label(ev.event_class, false), dist);
            const ImVec2 tsz = ImGui::CalcTextSize(marker);
            const ImVec2 bmin(top_pt.x - tsz.x * 0.5f - 8.0f, top_pt.y - tsz.y - 6.0f);
            const ImVec2 bmax(top_pt.x + tsz.x * 0.5f + 8.0f, top_pt.y + 4.0f);
            draw->AddRectFilled(bmin, bmax, IM_COL32(28, 16, 6, 215), 5.0f);
            draw->AddRect(bmin, bmax, IM_COL32(245, 158, 11, 240), 5.0f, 0, 1.5f);
            draw->AddText(ImVec2(bmin.x + 8.0f, bmin.y + 5.0f), IM_COL32(254, 243, 199, 255), marker);
        }
    }
}

void WorldEventsManager::render_hud_warnings(const VehicleTelemetryData& telemetry,
                                             bool is_english,
                                             bool cinema_mode) const {
    if (cinema_mode || !telemetry.in_game || telemetry.game_paused) return;

    std::vector<world_events::ClientRoadEvent> snapshot = get_active_events_snapshot();
    if (snapshot.empty()) return;

    // Pick closest road event currently within its warning_distance_m
    const world_events::ClientRoadEvent* nearest = nullptr;
    double nearest_dist = 1e9;
    for (const auto& ev : snapshot) {
        const double dx = ev.world_x - telemetry.pos_x;
        const double dz = ev.world_z - telemetry.pos_z;
        const double d = std::sqrt(dx * dx + dz * dz);
        const double warn_m = (ev.warning_distance_m > 0)
            ? static_cast<double>(ev.warning_distance_m)
            : 800.0;
        if (d <= warn_m && d < nearest_dist) {
            nearest_dist = d;
            nearest = &ev;
        }
    }
    if (!nearest) return;

    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    if (!draw) return;
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    if (screen.x < 300.0f || screen.y < 200.0f) return;

    const char* cls_label = world_events::event_class_label(nearest->event_class, is_english);
    const std::string lane_desc = world_events::describe_blocked_lanes(nearest->blocked_lane_mask, is_english);
    const bool speed_50 = (nearest->flags & ROAD_EVENT_FLAG_SPEED_LIMIT_50) != 0;

    char banner[220];
    if (speed_50) {
        snprintf(banner, sizeof(banner),
                 "! %s — %.0f m  |  %s  |  %s",
                 cls_label, nearest_dist, lane_desc.c_str(),
                 is_english ? "ADVISORY 50 km/h" : "ONERILEN HIZ: 50 km/s");
    } else {
        snprintf(banner, sizeof(banner),
                 "! %s — %.0f m  |  %s",
                 cls_label, nearest_dist, lane_desc.c_str());
    }

    const float t = animation_clock_sec();
    const bool blink = (std::fmod(t, 1.0f) < 0.55f);
    const ImVec2 tsz = ImGui::CalcTextSize(banner);
    const float pad_x = 18.0f;
    const float pad_y = 8.0f;
    const ImVec2 bmin((screen.x - tsz.x) * 0.5f - pad_x, 58.0f);
    const ImVec2 bmax(bmin.x + tsz.x + pad_x * 2.0f, bmin.y + tsz.y + pad_y * 2.0f);

    const ImU32 bg_col = (nearest->event_class == ROAD_EVENT_CLASS_ACCIDENT ||
                          nearest->event_class == ROAD_EVENT_CLASS_FULL_DETOUR)
        ? IM_COL32(48, 12, 12, 232)
        : IM_COL32(36, 22, 6, 230);
    const ImU32 border_col = blink
        ? IM_COL32(251, 191, 36, 250)
        : IM_COL32(234, 88, 12, 220);

    draw->AddRectFilled(bmin, bmax, bg_col, 7.0f);
    draw->AddRect(bmin, bmax, border_col, 7.0f, 0, 2.0f);
    draw->AddText(ImVec2(bmin.x + pad_x, bmin.y + pad_y), IM_COL32(254, 249, 195, 255), banner);
}

void WorldEventsManager::render_world_map_events(ImDrawList* draw,
                                                 const mapproj::MapProjection& proj,
                                                 double center_x, double center_y,
                                                 float screen_w, float screen_h,
                                                 double view_radius_m,
                                                 double local_x, double local_z) const {
    if (!draw || !proj.valid) return;
    std::vector<world_events::ClientRoadEvent> snapshot = get_active_events_snapshot();
    if (snapshot.empty()) return;

    for (const auto& ev : snapshot) {
        const double dx = ev.world_x - local_x;
        const double dz = ev.world_z - local_z;
        const double dist = std::sqrt(dx * dx + dz * dz);
        if (view_radius_m > 1.0 && dist > view_radius_m * 1.15) continue;

        double px = 0.0, py = 0.0;
        mapproj::project_to_pixel(proj, ev.world_x, ev.world_z, center_x, center_y, px, py);
        if (px < -20.0 || px > screen_w + 20.0 || py < -20.0 || py > screen_h + 20.0) continue;

        const ImVec2 pt(static_cast<float>(px), static_cast<float>(py));
        // Amber warning triangle blip on the full-screen ETS2 world map
        const ImVec2 t0(pt.x, pt.y - 9.0f);
        const ImVec2 t1(pt.x - 8.0f, pt.y + 6.0f);
        const ImVec2 t2(pt.x + 8.0f, pt.y + 6.0f);
        draw->AddTriangleFilled(t0, t1, t2, IM_COL32(245, 158, 11, 245));
        draw->AddTriangle(t0, t1, t2, IM_COL32(15, 23, 42, 255), 1.6f);
        draw->AddText(ImVec2(pt.x - 2.0f, pt.y - 6.0f), IM_COL32(15, 23, 42, 255), "!");
    }
}

} // namespace TruckRoad
