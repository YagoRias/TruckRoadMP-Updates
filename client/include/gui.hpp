#pragma once

#include "net_client.hpp"
#include "telemetry.hpp"
#include "voice_chat.hpp"
#include "map_projection.hpp"
#include "lobby_ui.hpp"
#include "imgui.h"

#include <string>
#include <vector>

namespace TruckRoad {

// Dunya haritasi projeksiyonu (harita ekrani M tusu ile acilir).
// Ayri bir baslikta tutulur cunku projeksiyon matematiği oyun ve ImGui
// bagimliliği olmadan test edilebilir olmalidir (tools/test_map_projection.cpp).
using mapproj::MapCalibration;
using mapproj::MapProjection;

struct FreightJob {
    int id = 0;
    std::string title;
    std::string cargo_type;
    float weight_tons = 0.0f;
    std::string source_city;
    std::string destination_city;
    std::string destination_country;
    int distance_km = 0;
    int reward_eur = 0;
    std::string urgency;
};

struct PlayerReportEntry {
    uint32_t report_id = 0;
    std::string time_str;
    std::string target_name;
    uint32_t target_server_id = 0;
    uint32_t target_truckroad_id = 0;
    std::string reason;
    std::string notes;
    std::string status;
};

class GuiOverlay {
public:
    GuiOverlay();
    ~GuiOverlay();

    void initialize();
    void on_dx11_device_init(ID3D11Device* device);
    void on_dx11_device_lost();
    void shutdown();
    void render(NetworkClient& net, const VehicleTelemetryData& telemetry);

    bool is_lobby_open(bool in_game) const { return m_lobby.is_lobby_open(in_game); }
    bool is_lobby_open() const { return m_lobby.is_lobby_open(m_last_in_game); }
    bool handle_lobby_escape(bool in_game) { return m_lobby.handle_escape(in_game); }
    bool reopen_lobby(bool in_game, lobby::LobbyState target = lobby::LobbyState::Welcome) {
        return m_lobby.reopen_lobby(in_game, target);
    }
    bool hit_test_lobby_reopen_pill(float x, float y) const {
        return m_lobby.hit_test_reopen_pill(x, y);
    }
    void set_player_identity(const std::string& name, uint64_t steam_id);

    bool is_tab_open() const { return m_show_tab; }
    void set_tab_open(bool open) {
        m_show_tab = open;
        m_cursor_mode = false;
        // Closing the TAB menu always hands the mouse back to the game.
        m_mouse_input_active = false;
    }

    bool is_chat_open() const { return m_show_chat; }
    void set_chat_open(bool open) {
        m_show_chat = open;
        if (open) {
            m_cursor_mode = true;
            m_chat_focus_requested = true;
            note_chat_activity();
        } else {
            // The chat box stays on screen for the auto-hide timeout after it is closed.
            note_chat_activity();
            if (!m_show_tab && !is_modal_open()) {
                m_cursor_mode = false;
            }
        }
    }

    void set_chat_channel(int ch) { m_current_channel = (ch == 1) ? 1 : 0; }
    int get_chat_channel() const { return m_current_channel; }

    bool is_settings_open() const { return m_show_settings; }
    void toggle_settings() {
        m_show_settings = !m_show_settings;
        if (m_show_settings) {
            m_cursor_mode = true;
        } else if (!m_show_tab && !m_show_chat && !is_modal_open()) {
            m_cursor_mode = false;
        }
    }

    // Cursor mode (Active when modals/chat open, or when toggled in TAB via RMB)
    bool is_cursor_mode() const {
        // The connection panel (kick / ban / offline) has its own buttons. It
        // is a normal ImGui window - it does NOT open a modal - so without this
        // the panel would never get the mouse and its buttons would be dead.
        if (m_connection_panel_open) return true;
        if (is_modal_open() || m_show_chat) return true;
        if (m_show_tab) return m_mouse_input_active;
        return m_cursor_mode;
    }
    void set_cursor_mode(bool enable) { m_cursor_mode = enable; }
    void toggle_cursor_mode() { m_cursor_mode = !m_cursor_mode; }

    /// True while the connection panel is on the screen.
    ///
    /// The panel can appear outside of a running game session (the server
    /// connection drops in the main menu as well), so the mouse has to belong
    /// to the mod even when the game is not in_game.
    bool is_connection_panel_open() const { return m_connection_panel_open; }

    // Right-click mouse release inside the TAB menu (TruckersMP style).
    // While it is active the Windows cursor is free, the game camera stays locked and the
    // right mouse button is forwarded to the UI so players can be clicked.
    bool is_mouse_input_active() const { return m_mouse_input_active; }
    void set_mouse_input_active(bool active) { m_mouse_input_active = active; }
    void toggle_mouse_input_active() { m_mouse_input_active = !m_mouse_input_active; }

    // Chat auto-hide: the chat box disappears after this many milliseconds without any
    // activity, unless the player is typing in the input box.
    static constexpr uint64_t CHAT_AUTO_HIDE_MS = 10000;

    void note_chat_activity() { m_last_chat_activity_tick = GetTickCount64(); }
    bool is_chat_history_visible() const {
        return (GetTickCount64() - m_last_chat_activity_tick) < CHAT_AUTO_HIDE_MS;
    }

    bool is_modal_open() const {
        return m_show_report_modal || m_show_dispatcher_modal || m_show_history_modal || m_show_settings || m_show_context_popup || m_show_admin_modal || m_show_tag_modal;
    }

    // Language & Localization (TR / EN)
    void set_language(const std::string& lang) {
        m_language = (lang == "en" || lang == "EN") ? "en" : "tr";
    }
    const std::string& get_language() const { return m_language; }
    bool is_english() const { return m_language == "en"; }
    inline const char* loc(const char* tr_text, const char* en_text) const {
        return (m_language == "en") ? en_text : tr_text;
    }
    inline std::string loc(const std::string& tr_text, const std::string& en_text) const {
        return (m_language == "en") ? en_text : tr_text;
    }

    // F12 Streamer / Cinematic Mode
    bool is_streamer_mode() const { return m_streamer_mode; }
    void toggle_streamer_mode() {
        m_streamer_mode = !m_streamer_mode;
        m_streamer_toast_until_tick = GetTickCount64() + 2500;
        m_streamer_toast_text = m_streamer_mode 
            ? loc("[YAYINCI MODU: AKTIF (Arayuz Gizlendi - F12)]", "[STREAMER MODE: ACTIVE (UI Hidden - F12)]")
            : loc("[YAYINCI MODU: DEVRE DISI (Arayuz Gorunur - F12)]", "[STREAMER MODE: DISABLED (UI Visible - F12)]");
    }

    // F3 Route Advisor / Mini-Map Tracking
    bool is_f3_nav_visible() const { return m_f3_nav_visible; }
    void cycle_f3_state() {
        // Cycle: 0 (Nav map active) -> 1 (Trip/Job info) -> 2 (Minimap small) -> 3 (Advisor hidden)
        m_f3_advisor_step = (m_f3_advisor_step + 1) % 4;
        m_f3_nav_visible = (m_f3_advisor_step == 0 || m_f3_advisor_step == 2);
    }
    void set_f3_nav_visible(bool v) { m_f3_nav_visible = v; }
    bool is_gps_auto_hide_enabled() const { return m_gps_auto_hide_on_f3; }

    // Full screen world map (M key) tracking - the player blips are drawn on it as well.
    bool is_world_map_open() const { return m_world_map_open; }
    void set_world_map_open(bool v) { m_world_map_open = v; }

    // Disconnect / Kick Alert Toast
    void show_disconnect_alert(const std::string& reason) {
        m_disconnect_alert_text = reason;
        m_disconnect_alert_until_tick = GetTickCount64() + 8000;
    }
    void close_all_modals() {
        m_show_report_modal = false;
        m_show_dispatcher_modal = false;
        m_show_history_modal = false;
        m_show_settings = false;
        m_show_context_popup = false;
        m_show_admin_modal = false;
        m_show_tag_modal = false;
        if (!m_show_tab && !m_show_chat) {
            m_cursor_mode = false;
        }
    }

    bool is_tag_modal_open() const { return m_show_tag_modal; }
    void toggle_tag_modal() {
        m_show_tag_modal = !m_show_tag_modal;
        if (m_show_tag_modal) m_cursor_mode = true;
    }
    bool is_cinema_mode() const { return m_cinema_mode; }
    void toggle_cinema_mode() { m_cinema_mode = !m_cinema_mode; }
    void set_custom_tag(const std::string& tag, const ImVec4& color);
    void remove_custom_tag();
    void load_custom_tag_preferences();
    void save_custom_tag_preferences();

    bool is_admin_open() const { return m_show_admin_modal; }
    void toggle_admin() {
        m_show_admin_modal = !m_show_admin_modal;
        if (m_show_admin_modal) m_cursor_mode = true;
    }

    void accumulate_mouse_look(int dx, int dy) {
        // Track camera horizontal look offset when steering with mouse
        m_camera_yaw_offset += dx * 0.06f;
        while (m_camera_yaw_offset > 180.0f) m_camera_yaw_offset -= 360.0f;
        while (m_camera_yaw_offset < -180.0f) m_camera_yaw_offset += 360.0f;
    }
    void reset_mouse_look() { m_camera_yaw_offset = 0.0f; }
    float get_camera_yaw_offset() const { return m_camera_yaw_offset; }

    /// True when the accessories of a DLC that is missing locally should be
    /// drawn in a neutral grey (the default is that they look like the real
    /// part, so the remote truck looks complete for everybody).
    bool get_missing_dlc_neutral() const { return m_show_missing_dlc_neutral; }

    /// Camera slot (1..8) that is selected when a driving session starts.
    /// 0 = do not switch the camera automatically.
    int get_camera_slot() const { return m_camera_slot; }

    void set_driver_name(const std::string& name);
    void set_server_target(const std::string& host, uint16_t port);

    void set_telemetry_reader(TelemetryReader* reader) { m_telemetry_reader = reader; }

    // Vehicle Repair Feature (/fix or /repair command or the [/FIX] button).
    // The cooldown, the driving state checks and the repair itself all live in one place,
    // so the chat command and the UI button behave exactly the same.
    static constexpr uint64_t REPAIR_COOLDOWN_MS = 120000; // 2 minutes
    void TriggerVehicleRepair(NetworkClient& net);
    uint32_t get_repair_cooldown_remaining_sec() const;
    /// Verifies a pending in-game repair and reports the result.
    void update_repair_status(NetworkClient& net, const VehicleTelemetryData& telemetry);

private:
    void render_watermark(NetworkClient& net, const VehicleTelemetryData& telemetry);
    /// Renders pulsing SAT 2D collision-overlap / Ghost hold HUD warning when active.
    void render_ghost_ncz_hud(const VehicleTelemetryData& telemetry);
    /// Renders the kick / ban / offline / reconnect notification panel.
    void render_connection_panel(NetworkClient& net);
    /// Draws the remote players on the full screen world map (M key).
    void render_world_map_blips(NetworkClient& net, const VehicleTelemetryData& telemetry);
    /// Builds the projection of the game's world map (documented in
    /// map_projection.hpp). The visible world radius is derived from the road
    /// network extent, the rest comes from the user calibration.
    bool build_world_map_projection(const VehicleTelemetryData& telemetry,
                                    float screen_w, float screen_h,
                                    MapProjection& out_projection) const;
    /// Aligns the overlay with the game's map: the positions of the drivers are
    /// matched against the road network and the measured offset is stored in
    /// the calibration.
    bool auto_align_map_with_roads(NetworkClient& net, const VehicleTelemetryData& telemetry);
    /// Loads / saves the map calibration (launcher config JSON).
    void load_map_calibration();
    void save_map_calibration(bool force = false) const;
    void render_tab_menu(NetworkClient& net, const VehicleTelemetryData& telemetry);
    void render_chat_window(NetworkClient& net);
    void render_settings_window(NetworkClient& net);
    void render_nametags(NetworkClient& net, const VehicleTelemetryData& telemetry);
    void render_voice_hud(NetworkClient& net, const VehicleTelemetryData& telemetry);

    // TruckersMP-style TAB Modals & Popups
    void render_player_context_popup(NetworkClient& net);
    void render_report_modal(NetworkClient& net);
    void render_dispatcher_modal(NetworkClient& net, const VehicleTelemetryData& telemetry);
    void render_history_modal(NetworkClient& net);
    void render_admin_modal(NetworkClient& net);
    void render_tag_modal(NetworkClient& net);

    bool m_show_tab = false;
    bool m_show_chat = false;
    bool m_show_settings = false;
    bool m_cursor_mode = false; // Right-click cursor mode toggle
    bool m_mouse_input_active = false; // Right-click releases the mouse to the TAB menu
    /// The connection panel (kick / ban / offline) is on the screen - it needs
    /// the mouse, because it has buttons of its own.
    bool m_connection_panel_open = false;

    // Modals
    bool m_show_context_popup = false;
    bool m_show_report_modal = false;
    bool m_show_dispatcher_modal = false;
    bool m_show_history_modal = false;
    bool m_show_admin_modal = false;
    bool m_show_tag_modal = false;

    // Selected player for context actions (Report, Copy ID, Steam Profile, Mute)
    uint32_t m_selected_server_id = 0;
    uint64_t m_selected_steam_id = 0;
    uint32_t m_selected_truckroad_id = 0;
    std::string m_selected_player_name;
    float m_selected_player_distance = 0.0f;
    bool m_selected_is_local = false;

    // Reporting form state
    int m_report_reason_idx = 0;
    char m_report_notes[256] = {0};
    uint32_t m_next_report_number = 1042;
    std::vector<PlayerReportEntry> m_report_history;

    // Freight Dispatcher state (Modern 2-Column TruckersMP Layout)
    std::vector<FreightJob> m_freight_jobs;
    int m_active_freight_id = -1;
    std::string m_active_freight_title;
    int m_disp_source_city_idx = 0;
    int m_disp_source_comp_idx = 0;
    int m_disp_dest_city_idx = 1;
    int m_disp_dest_comp_idx = 2;
    bool m_disp_legal_countries_only = true;
    bool m_disp_teleport_loading_bay = true;
    int m_disp_cargo_idx = 0;
    int m_disp_priority_idx = 0; // 0=Standard, 1=Important, 2=Urgent

    // Admin View Moderation Dashboard State (3-Column Layout)
    struct AdminReportEntry {
        std::string report_id_str;
        std::string reason;
        std::string reported_name;
        std::string reporter_name;
        std::string date_str;
        std::string status_str;
        bool claimed = false;
        std::string claimed_by;
        uint64_t steam_id = 76561198000000000ULL;
        float demo_duration_sec = 60.0f;
    };
    std::vector<AdminReportEntry> m_admin_reports;
    int m_admin_selected_report_idx = 0;
    bool m_admin_demo_playing = false;
    float m_admin_demo_time_sec = 42.0f;
    float m_admin_demo_speed = 1.0f;
    char m_admin_reason_input[128] = "Kasitli Carpma (Ramming)";
    int m_admin_ban_months = 0;
    int m_admin_ban_weeks = 0;
    int m_admin_ban_days = 3;
    std::string m_admin_active_player;
    uint64_t m_admin_active_steam_id = 0;
    std::string m_admin_selected_player_name;
    uint64_t m_admin_selected_player_steam_id = 0;
    uint64_t m_admin_copy_feedback_tick = 0;
    uint64_t m_admin_last_demo_tick = 0;

    // TAB search filter
    char m_search_filter[64] = {0};

    // Telemetry & Repair state
    TelemetryReader* m_telemetry_reader = nullptr;
    VehicleTelemetryData* m_active_telemetry = nullptr;
    uint64_t m_last_repair_tick = 0;
    bool m_last_repair_succeeded = false;
    /// Set while an in-game repair is awaiting confirmation from telemetry.
    uint64_t m_repair_pending_tick = 0;
    /// Damage sum that was measured before the repair was issued.
    float m_repair_wear_before = 0.0f;

    char m_chat_input[128] = {0};
    int m_current_channel = 0; // 0=Global, 1=Local (CB Radio)
    bool m_chat_focus_requested = false;
    bool m_chat_input_focused = false;   // chat input box has keyboard focus
    uint64_t m_last_chat_activity_tick = 0; // last chat activity (typing / new message)
    size_t m_last_chat_history_size = 0;    // chat history size of the previous frame

    char m_server_ip[64] = "olivia.hidencloud.com";
    int m_server_port = 24699;
    char m_driver_name[64] = "Trucker_01";
    char m_raw_player_name[64] = "Trucker_01";
    char m_custom_tag[32] = "";
    char m_tag_input_buffer[32] = "";
    ImVec4 m_custom_tag_color = ImVec4(0.35f, 0.85f, 1.0f, 1.0f);
    bool m_has_custom_tag_color = false;
    bool m_cinema_mode = false;

    // In-Game DirectX 11 Settings (Sound, CB Radio, Graphics LOD, TAB Opacity)
    float m_lod_distance = 450.0f;
    int m_headlights_lod = 1;
    bool m_render_cabin_accessories = false;
    bool m_simplified_physics = true;

    float m_master_volume = 80.0f;
    float m_voice_volume = 100.0f;
    float m_mic_gain = 100.0f;
    bool m_mic_muted = false;
    bool m_voice_muted = false;
    bool m_mic_test = false;
    int m_cb_channel = 19;
    bool m_roger_beep = true;
    float m_mic_sensitivity = 70.0f;

    float m_camera_yaw_offset = 0.0f;

    // ETS2 binds the camera views to the number keys (cam1 .. cam8) and the
    // camera cycle to camcycle. The slot that shows the driver's cabin can be
    // changed here; 3 = interior (cabin) camera.
    int m_camera_slot = 3;

    float m_tab_opacity = 85.0f;
    bool m_show_ping_speed = true;
    /// When true, the accessories of a DLC that is missing locally are drawn in
    /// a neutral grey instead of looking like the original part. Off by
    /// default: the remote truck has to look complete for everybody.
    bool m_show_missing_dlc_neutral = false;
    bool m_f3_nav_visible = true;
    bool m_gps_auto_hide_on_f3 = true;
    bool m_world_map_open = false;
    bool m_show_world_map_dots = true;
    int  m_f3_advisor_step = 0;
    float m_gps_zoom_scale = 1.0f;

    // Dunya haritasi projeksiyonu ve kalibrasyonu.
    // Oyun, haritanin yakinlastirma / kaydirma durumunu vermedigi icin olcek
    // ve kayma kullanici tarafindan ayarlanir ve JSON'a kaydedilir.
    MapCalibration m_map_cal;
    /// Hizalama yardimi: yol agi harita ekranina cizilir, boylece overlay'in
    /// yollarla cakisip cakismadigi gorulebilir.
    bool m_show_map_roads = false;
    /// Son hizalama denemesinin sonucu (ayarlar ekraninda gosterilir).
    std::string m_map_align_status;
    /// Kalibrasyonun son kaydedildigi zaman (yazma islemini sinirlamak icin).
    mutable uint64_t m_map_cal_last_save_tick = 0;

    // Zero-Lag High-FPS Cached Snapshots & Pre-allocated Buffers
    std::vector<RemotePlayer> m_cached_snapshot;
    std::vector<RemotePlayer> m_cached_tab_players;
    std::vector<RemoteAiVehicle> m_cached_ai_snapshot;
    std::chrono::steady_clock::time_point m_last_snapshot_time;
    bool m_snapshot_initialized = false;

    // Audio Input Device Selector State
    std::vector<VoiceEngine::AudioDeviceDesc> m_audio_input_devices;
    int m_selected_audio_device_idx = 0;
    bool m_audio_devices_scanned = false;
    void refresh_audio_devices();

    // F12 Streamer / Cinematic Mode State
    bool m_streamer_mode = false;
    uint64_t m_streamer_toast_until_tick = 0;
    std::string m_streamer_toast_text;

    // Disconnect / Kick Alert Toast State
    std::string m_disconnect_alert_text;
    uint64_t m_disconnect_alert_until_tick = 0;

    // Localization
    std::string m_language = "tr";

    // Fullscreen Welcome & Server Selection Lobby (DX11 ImGui)
    lobby::LobbyUiRuntime m_lobby;
    lobby::LobbyFonts m_lobby_fonts{};
    bool m_last_in_game = false;
};

} // namespace TruckRoad
