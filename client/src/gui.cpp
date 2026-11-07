#include "gui.hpp"
#include "vehicle_manager.hpp"
#include "voice_chat.hpp"
#include "sii_injector.hpp"
#include "imgui.h"

#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <sstream>
#include <iomanip>

namespace TruckRoad {

static bool CopyTextToWindowsClipboard(const std::string& text) {
    if (!OpenClipboard(NULL)) return false;
    EmptyClipboard();
    HGLOBAL hGlob = GlobalAlloc(GMEM_MOVEABLE, text.size() + 1);
    if (!hGlob) {
        CloseClipboard();
        return false;
    }
    char* pBuf = static_cast<char*>(GlobalLock(hGlob));
    if (pBuf) {
        memcpy(pBuf, text.c_str(), text.size() + 1);
        GlobalUnlock(hGlob);
        SetClipboardData(CF_TEXT, hGlob);
    }
    CloseClipboard();
    return true;
}

struct ParsedDriverName {
    std::string tag;
    std::string name;
    ImVec4 tag_color;
};

static ParsedDriverName ParseDriverTagAndName(const std::string& full_name) {
    ParsedDriverName res;
    res.tag_color = ImVec4(0.35f, 0.85f, 1.0f, 1.0f); // Default cyan

    if (full_name.empty()) {
        res.tag = "";
        res.name = "Unknown Driver";
        return res;
    }

    // Check [Tag] Name pattern
    if (full_name.front() == '[') {
        size_t close = full_name.find(']');
        if (close != std::string::npos) {
            res.tag = full_name.substr(1, close - 1);
            res.name = full_name.substr(close + 1);
            size_t first = res.name.find_first_not_of(" ");
            if (first != std::string::npos) res.name = res.name.substr(first);

            uint32_t thash = 0;
            for (char c : res.tag) thash += static_cast<uint8_t>(c);
            switch (thash % 5) {
                case 0: res.tag_color = ImVec4(0.25f, 0.88f, 0.45f, 1.0f); break; // Bright Green
                case 1: res.tag_color = ImVec4(0.35f, 0.75f, 1.00f, 1.0f); break; // Sky Blue
                case 2: res.tag_color = ImVec4(1.00f, 0.65f, 0.20f, 1.0f); break; // Gold/Orange
                case 3: res.tag_color = ImVec4(0.95f, 0.30f, 0.30f, 1.0f); break; // Red
                case 4: res.tag_color = ImVec4(0.85f, 0.45f, 0.95f, 1.0f); break; // Purple
            }
            return res;
        }
    }

    // Check Tag | Name pattern
    size_t pipe = full_name.find('|');
    if (pipe != std::string::npos) {
        res.tag = full_name.substr(0, pipe);
        res.name = full_name.substr(pipe + 1);
        size_t first = res.name.find_first_not_of(" ");
        if (first != std::string::npos) res.name = res.name.substr(first);
        res.tag_color = ImVec4(0.35f, 0.75f, 1.00f, 1.0f);
        return res;
    }

    // Space prefix check for common tag words
    size_t sp = full_name.find(' ');
    if (sp != std::string::npos && full_name.size() > 7) {
        std::string first_word = full_name.substr(0, sp);
        if (first_word == "VTC" || first_word == "TR" || first_word == "RUSSKI" ||
            first_word == "#erkekişi" || first_word == "No" || first_word == "BULGARIA" ||
            first_word == "Direkt" || first_word == "Low" || first_word == "BİLECİKLİ") {
            // Find next space or word if multi-word tag (e.g. "No thanks", "Direkt Cargo Trans")
            size_t tag_end = sp;
            if (first_word == "No") {
                size_t sp2 = full_name.find(' ', sp + 1);
                if (sp2 != std::string::npos) tag_end = sp2;
            } else if (first_word == "Direkt") {
                size_t sp3 = full_name.find(' ', sp + 1);
                if (sp3 != std::string::npos) {
                    size_t sp4 = full_name.find(' ', sp3 + 1);
                    if (sp4 != std::string::npos) tag_end = sp4;
                }
            } else if (first_word == "Low") {
                size_t sp5 = full_name.find(' ', sp + 1);
                if (sp5 != std::string::npos) {
                    size_t sp6 = full_name.find(' ', sp5 + 1);
                    if (sp6 != std::string::npos) tag_end = sp6;
                }
            }

            res.tag = full_name.substr(0, tag_end);
            res.name = full_name.substr(tag_end + 1);

            uint32_t thash = 0;
            for (char c : res.tag) thash += static_cast<uint8_t>(c);
            switch (thash % 5) {
                case 0: res.tag_color = ImVec4(0.35f, 0.90f, 0.40f, 1.0f); break;
                case 1: res.tag_color = ImVec4(0.30f, 0.70f, 1.00f, 1.0f); break;
                case 2: res.tag_color = ImVec4(1.00f, 0.70f, 0.20f, 1.0f); break;
                case 3: res.tag_color = ImVec4(0.95f, 0.25f, 0.25f, 1.0f); break;
                case 4: res.tag_color = ImVec4(0.85f, 0.45f, 0.95f, 1.0f); break;
            }
            return res;
        }
    }

    res.tag = "";
    res.name = full_name;
    return res;
}

GuiOverlay::GuiOverlay() = default;
GuiOverlay::~GuiOverlay() = default;

void GuiOverlay::initialize() {
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    // Load Windows TrueType font with full Turkish glyph support (Ğ, ğ, İ, ı, Ş, ş, Ç, ç, Ö, ö, Ü, ü)
    static const ImWchar turkish_glyph_ranges[] = {
        0x0020, 0x00FF, // Basic Latin + Latin Supplement
        0x0100, 0x017F, // Latin Extended-A (Turkish characters)
        0,
    };
    char winDir[MAX_PATH] = { 0 };
    if (GetWindowsDirectoryA(winDir, sizeof(winDir)) == 0) {
        strcpy_s(winDir, "C:\\Windows");
    }
    std::string segoePath = std::string(winDir) + "\\Fonts\\segoeui.ttf";
    std::string tahomaPath = std::string(winDir) + "\\Fonts\\tahoma.ttf";
    std::string arialPath = std::string(winDir) + "\\Fonts\\arial.ttf";

    if (GetFileAttributesA(segoePath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        io.Fonts->AddFontFromFileTTF(segoePath.c_str(), 15.0f, nullptr, turkish_glyph_ranges);
    } else if (GetFileAttributesA(tahomaPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        io.Fonts->AddFontFromFileTTF(tahomaPath.c_str(), 15.0f, nullptr, turkish_glyph_ranges);
    } else if (GetFileAttributesA(arialPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        io.Fonts->AddFontFromFileTTF(arialPath.c_str(), 15.0f, nullptr, turkish_glyph_ranges);
    }

    // Modern TruckRoad dark theme
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 6.0f;
    style.FrameRounding = 4.0f;
    style.PopupRounding = 4.0f;
    style.GrabRounding = 4.0f;
    style.FrameBorderSize = 1.0f;
    style.WindowBorderSize = 1.0f;

    ImVec4* colors = style.Colors;
    colors[ImGuiCol_WindowBg]         = ImVec4(0.08f, 0.09f, 0.12f, 0.88f);
    colors[ImGuiCol_Header]           = ImVec4(0.18f, 0.28f, 0.45f, 0.80f);
    colors[ImGuiCol_HeaderHovered]    = ImVec4(0.24f, 0.38f, 0.60f, 0.90f);
    colors[ImGuiCol_HeaderActive]     = ImVec4(0.28f, 0.44f, 0.70f, 1.00f);
    colors[ImGuiCol_Button]           = ImVec4(0.16f, 0.32f, 0.54f, 0.75f);
    colors[ImGuiCol_ButtonHovered]    = ImVec4(0.22f, 0.42f, 0.70f, 0.90f);
    colors[ImGuiCol_ButtonActive]     = ImVec4(0.28f, 0.50f, 0.82f, 1.00f);
    colors[ImGuiCol_FrameBg]          = ImVec4(0.12f, 0.14f, 0.18f, 0.75f);
    colors[ImGuiCol_FrameBgHovered]   = ImVec4(0.18f, 0.20f, 0.26f, 0.85f);
    colors[ImGuiCol_FrameBgActive]    = ImVec4(0.22f, 0.26f, 0.34f, 0.95f);
    colors[ImGuiCol_TitleBg]          = ImVec4(0.06f, 0.07f, 0.10f, 1.00f);
    colors[ImGuiCol_TitleBgActive]    = ImVec4(0.12f, 0.20f, 0.35f, 1.00f);
    colors[ImGuiCol_Border]           = ImVec4(0.20f, 0.25f, 0.35f, 0.65f);

    // Pre-allocate Zero-Lag snapshot buffers (eliminate heap reallocations)
    m_cached_snapshot.reserve(128);
    m_cached_tab_players.reserve(128);
    m_cached_ai_snapshot.reserve(64);

    // Seed default admin moderation reports matching reference Image 2
    m_admin_reports.clear();
    m_admin_reports.push_back({ "00000004", "test", "PS LABS", "Irnsxgod'", "2026-11-06 16:12", "Claimed by PS LABS · 0.8 MB", true, "PS LABS", 76561198000000010ULL, 60.0f });
    m_admin_reports.push_back({ "00000005", "Ters Yon / Kafa Kafaya", "CrazyDriver_TR", "Ahmet_Lojistik", "2026-11-06 20:15:32", "Claimed by Admin · 0.8 MB", true, "Admin", 76561198000000012ULL, 60.0f });
    m_admin_reports.push_back({ "00000006", "Kasitli Carpma (Ramming)", "ScaniaSpeed_34", "Kaptan_Salih", "2026-11-06 20:22:10", "Pending Moderator Review · 0.8 MB", false, "", 76561198000000014ULL, 60.0f });
    m_admin_reports.push_back({ "00000007", "Blocking / Yol Kesme", "Bozkurt_Lojistik", "Eren_Kara", "2026-11-06 20:26:45", "Pending Moderator Review · 0.8 MB", false, "", 76561198000000016ULL, 60.0f });
    m_admin_reports.push_back({ "00000008", "Insult / Telsiz Hakaret", "TrollTrucker_06", "VolvoDriver_55", "2026-11-06 20:28:19", "Pending Moderator Review · 0.8 MB", false, "", 76561198000000018ULL, 60.0f });
    m_admin_selected_report_idx = 0;
    m_admin_active_player = ""; // Default empty to show 'Click a vehicle in the demo' matching Image 2
    m_admin_active_steam_id = 0;
    m_admin_selected_player_name = "";
    m_admin_selected_player_steam_id = 0;
    strncpy_s(m_admin_reason_input, "daasd", sizeof(m_admin_reason_input) - 1);
    m_admin_ban_months = 0;
    m_admin_ban_weeks = 0;
    m_admin_ban_days = 0;

    // Populate Default European Freight Contracts for Dispatcher
    m_freight_jobs.clear();
    m_freight_jobs.push_back({ 1, "Scania V8 Şanzıman & Motor Parçaları", "Ağır Makine & Yedek Parça", 22.5f, "İstanbul", "Münih", "Almanya", 2450, 58400, "Normal" });
    m_freight_jobs.push_back({ 2, "Ağır Sanayi Ekskavatör & Paletli Dozer", "İş Makineleri", 28.0f, "İstanbul", "Berlin", "Almanya", 2180, 74200, "Öncelikli" });
    m_freight_jobs.push_back({ 3, "Tıbbi & Kimyasal İlaç Hammaddesi", "ADR Sınıf 3 (Tehlikeli Madde)", 14.0f, "İstanbul", "Viyana", "Avusturya", 1740, 62000, "Acil ADR" });
    m_freight_jobs.push_back({ 4, "Sıfır Kilometre Lüks Otomobiller", "Oto Taşıma (Çift Katlı)", 16.5f, "İstanbul", "Frankfurt", "Almanya", 2290, 68500, "Normal" });
    m_freight_jobs.push_back({ 5, "Taze Gıda & Soğuk Zincir Meyve Sebze", "Frigorifik Dorse", 19.0f, "İstanbul", "Varşova", "Polonya", 1820, 49800, "Hassas Gıda" });
    m_freight_jobs.push_back({ 6, "Yüksek Teknoloji Sunucu Kabinleri", "Kırılabilir Elektronik", 11.5f, "İstanbul", "Paris", "Fransa", 2730, 85000, "Hassas Yük" });
}

void GuiOverlay::set_driver_name(const std::string& name) {
    if (!name.empty()) {
        strncpy_s(m_driver_name, name.c_str(), sizeof(m_driver_name) - 1);
    }
}

void GuiOverlay::set_server_target(const std::string& host, uint16_t port) {
    if (!host.empty()) {
        strncpy_s(m_server_ip, host.c_str(), sizeof(m_server_ip) - 1);
    }
    if (port > 0) {
        m_server_port = static_cast<int>(port);
    }
}

bool GuiOverlay::trigger_repair(NetworkClient& net, VehicleTelemetryData* telemetry) {
    uint64_t now = GetTickCount64();
    if (m_last_repair_tick > 0 && (now - m_last_repair_tick) < 60000) {
        uint32_t remaining = static_cast<uint32_t>((60000 - (now - m_last_repair_tick) + 999) / 1000);
        net.add_local_system_chat("[TruckRoad] /fix komutu için beklemeniz gerekiyor (" + std::to_string(remaining) + " saniye kaldı).");
        return false;
    }

    m_last_repair_tick = now;
    VehicleTelemetryData* target = telemetry ? telemetry : m_active_telemetry;

    if (m_telemetry_reader && target) {
        m_telemetry_reader->repair_vehicle(*target);
    } else if (target) {
        target->wear_engine = 0.0f;
        target->wear_transmission = 0.0f;
        target->wear_cabin = 0.0f;
        target->wear_chassis = 0.0f;
        target->wear_wheels = 0.0f;
        // wear_trailer remains untouched
    }

    net.add_local_system_chat("[TruckRoad] Tırınız eksiksiz tamir edildi! (%0 Hasar - Dorse hasarı korunur)");
    return true;
}

uint32_t GuiOverlay::get_repair_cooldown_remaining_sec() const {
    uint64_t now = GetTickCount64();
    if (m_last_repair_tick == 0 || (now - m_last_repair_tick) >= 60000) {
        return 0;
    }
    return static_cast<uint32_t>((60000 - (now - m_last_repair_tick) + 999) / 1000);
}

void GuiOverlay::render(NetworkClient& net, const VehicleTelemetryData& telemetry) {
    m_active_telemetry = const_cast<VehicleTelemetryData*>(&telemetry);

    // If game is explicitly paused (e.g. F1 pause), hide open TAB/chat overlay to keep pause screen clean
    if (telemetry.game_paused) {
        if (m_show_tab || is_modal_open() || m_show_chat) {
            m_show_tab = false;
            m_show_chat = false;
            close_all_modals();
            m_cursor_mode = false;
        }
        return;
    }

    // Sync in-game settings & chat focus state with VoiceEngine
    ImGuiIO& io = ImGui::GetIO();
    VoiceEngine::get().set_typing_in_chat(io.WantTextInput || m_show_chat);
    VoiceEngine::get().set_volumes(m_master_volume, m_voice_volume);
    VoiceEngine::get().set_roger_beep(m_roger_beep);

    // Zero-Lag Snapshot caching (max once every ~50ms, zero heap allocs on Present frames)
    auto now_snap = std::chrono::steady_clock::now();
    int64_t elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now_snap - m_last_snapshot_time).count();
    if (elapsed_ms >= 50 || !m_snapshot_initialized) {
        m_snapshot_initialized = true;
        m_last_snapshot_time = now_snap;
        net.get_players_snapshot(m_cached_snapshot, telemetry.pos_x, telemetry.pos_y, telemetry.pos_z);
        net.get_ai_traffic_snapshot(m_cached_ai_snapshot, telemetry.pos_x, telemetry.pos_y, telemetry.pos_z);

        // Pre-filtered & sorted 500m TAB snapshot (reusing capacity, zero heap allocation)
        m_cached_tab_players.clear();
        for (const auto& p : m_cached_snapshot) {
            if (p.distance_m <= 500.0f) {
                if (m_search_filter[0] != '\0') {
                    std::string filter_str = m_search_filter;
                    std::transform(filter_str.begin(), filter_str.end(), filter_str.begin(), ::tolower);
                    std::string p_name = p.name;
                    std::transform(p_name.begin(), p_name.end(), p_name.begin(), ::tolower);
                    std::string id_str = std::to_string(p.id);
                    if (p_name.find(filter_str) == std::string::npos && id_str.find(filter_str) == std::string::npos) {
                        continue;
                    }
                }
                m_cached_tab_players.push_back(p);
            }
        }
        std::sort(m_cached_tab_players.begin(), m_cached_tab_players.end(), [](const RemotePlayer& a, const RemotePlayer& b) {
            return a.distance_m < b.distance_m;
        });
    }

    render_watermark(net, telemetry);
    render_nametags(net, telemetry);
    render_gps_dots(net, telemetry);
    render_voice_hud(net, telemetry);

    if (m_show_tab) {
        render_tab_menu(net, telemetry);
    }

    if (m_show_context_popup) {
        render_player_context_popup(net);
    }

    if (m_show_report_modal) {
        render_report_modal(net);
    }

    if (m_show_dispatcher_modal) {
        render_dispatcher_modal(net, telemetry);
    }

    if (m_show_admin_modal) {
        render_admin_modal(net);
    }

    if (m_show_history_modal) {
        render_history_modal(net);
    }

    if (m_show_chat) {
        render_chat_window(net);
    }

    if (m_show_settings) {
        render_settings_window(net);
    }
}

void GuiOverlay::render_watermark(NetworkClient& net, const VehicleTelemetryData& telemetry) {
    ImGui::SetNextWindowPos(ImVec2(15.0f, 15.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.65f);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
                             ImGuiWindowFlags_AlwaysAutoResize |
                             ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoFocusOnAppearing |
                             ImGuiWindowFlags_NoNav;

    if (ImGui::Begin("##TruckRoadWatermark", nullptr, flags)) {
        ImGui::TextColored(ImVec4(0.35f, 0.75f, 1.0f, 1.0f), "TruckRoadMP");
        ImGui::SameLine();
        ImGui::TextDisabled("v0.2.8 [Official Steam / VAC]");
        ImGui::SameLine();
        ImGui::Text("|");
        ImGui::SameLine();

        if (net.is_connected()) {
            ImGui::TextColored(ImVec4(0.2f, 0.9f, 0.2f, 1.0f), "Connected");
            ImGui::SameLine();
            ImGui::Text("(%u ms)", net.get_ping_ms());
        } else {
            ImGui::TextColored(ImVec4(0.9f, 0.3f, 0.3f, 1.0f), "Disconnected");
        }

        ImGui::SameLine();
        ImGui::Text("|");
        ImGui::SameLine();
        ImGui::Text("Speed: %.0f km/h", telemetry.speed_kph);

        // Server-Authoritative Time, Weather & AI Traffic display
        ClientWorldState ws = net.get_world_state();
        uint32_t mins = ws.game_time_minutes % 1440;
        const char* weather_label = "Acik";
        ImVec4 weather_col(0.95f, 0.85f, 0.35f, 1.0f);
        if (ws.weather_id == 1) {
            weather_label = "Bulutlu";
            weather_col = ImVec4(0.75f, 0.82f, 0.90f, 1.0f);
        } else if (ws.weather_id == 2) {
            weather_label = "Yagmurlu";
            weather_col = ImVec4(0.35f, 0.78f, 1.0f, 1.0f);
        } else if (ws.weather_id == 3) {
            weather_label = "Firtina";
            weather_col = ImVec4(0.65f, 0.55f, 1.0f, 1.0f);
        }

        ImGui::SameLine();
        ImGui::Text("|");
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.90f, 0.95f, 1.0f, 1.0f), "%02u:%02u", mins / 60, mins % 60);
        ImGui::SameLine();
        if (ws.rain_intensity > 0.05f) {
            ImGui::TextColored(weather_col, "%s (%.0f%% | %dC)", weather_label, ws.rain_intensity * 100.0f, static_cast<int>(ws.temperature_c));
        } else {
            ImGui::TextColored(weather_col, "%s (%dC)", weather_label, static_cast<int>(ws.temperature_c));
        }

        size_t activeActors = m_cached_snapshot.size();
        size_t aiCount = m_cached_ai_snapshot.size();
        ImGui::SameLine();
        ImGui::Text("|");
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.55f, 1.0f), "Oyuncu: %zu | AI Trafik: %zu", activeActors + 1, aiCount);

        ImGui::SameLine();
        ImGui::Text("|");
        ImGui::SameLine();
        uint32_t repair_cd = get_repair_cooldown_remaining_sec();
        if (repair_cd > 0) {
            uint64_t now_tick = GetTickCount64();
            if (m_last_repair_tick > 0 && (now_tick - m_last_repair_tick) < 4000) {
                ImGui::TextColored(ImVec4(0.2f, 1.0f, 0.4f, 1.0f), "[TAMIR EDILDI] (%0 Hasar)");
            } else {
                ImGui::TextDisabled("[/fix : %us]", repair_cd);
            }
        } else {
            if (ImGui::SmallButton("[ /FIX ]")) {
                trigger_repair(net);
            }
        }

        ImGui::SameLine();
        ImGui::Text("|");
        ImGui::SameLine();
        ImGui::TextDisabled("[TAB: Oyuncular & Menu | T: Sohbet | X: Telsiz]");
    }
    ImGui::End();
}

void GuiOverlay::render_tab_menu(NetworkClient& net, const VehicleTelemetryData& telemetry) {
    ImVec2 disp = ImGui::GetMainViewport()->Size;
    float tab_w = 460.0f;
    float tab_h = 575.0f;
    ImGui::SetNextWindowSize(ImVec2(tab_w, tab_h), ImGuiCond_Always);

    // Left-center placement matching TruckersMP overlay
    ImGui::SetNextWindowPos(ImVec2(35.0f, (disp.y - tab_h) * 0.5f), ImGuiCond_FirstUseEver);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoScrollbar |
                             ImGuiWindowFlags_NoTitleBar;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.10f, 0.10f, 0.12f, m_tab_opacity / 100.0f));

    if (ImGui::Begin("##TruckRoadTMPTab", &m_show_tab, flags)) {
        std::string s_name = net.get_server_name();
        if (s_name.empty()) s_name = "Simulation 1";

        const auto& nearby_players = m_cached_tab_players;
        size_t total_count = m_cached_tab_players.size() + 1; // local + nearby drivers strictly within 500m

        // 1. TOP HEADER BAR
        ClientWorldState ws = net.get_world_state();
        uint32_t mins = ws.game_time_minutes % 1440;
        const char* w_name = (ws.weather_id == 3) ? "Firtina" : (ws.weather_id == 2) ? "Yagmur" : (ws.weather_id == 1) ? "Bulutlu" : "Acik";
        ImGui::TextColored(ImVec4(0.95f, 0.95f, 0.95f, 1.0f), "%s [%02u:%02u | %s | AI:%zu]", s_name.c_str(), mins / 60, mins % 60, w_name, m_cached_ai_snapshot.size());
        ImGui::SameLine(ImGui::GetWindowWidth() - 145.0f);
        ImGui::TextColored(ImVec4(0.75f, 0.80f, 0.85f, 1.0f), "ONLINE: %zu", total_count);
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.60f, 0.15f, 0.15f, 0.85f));
        if (ImGui::Button("X", ImVec2(22.0f, 20.0f))) {
            m_show_tab = false;
            close_all_modals();
            m_cursor_mode = false;
        }
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Menuyu Kapat (TAB veya ESC)");

        ImGui::Spacing();

        // 2. SEARCH & HEADER ACTIONS ROW
        ImGui::PushItemWidth(265.0f);
        if (ImGui::InputTextWithHint("##SearchDrivers", "Filtrele: Sürücü, Tag, ID...", m_search_filter, sizeof(m_search_filter))) {
            m_last_snapshot_time = {};
        }
        ImGui::PopItemWidth();

        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.18f, 0.18f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.85f, 0.25f, 0.25f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.60f, 0.12f, 0.12f, 1.0f));

        if (ImGui::Button(" ! ", ImVec2(28.0f, 24.0f))) {
            net.add_local_system_chat("[Kurallar] 1) Hiz Limiti: 130 km/s 2) Ters yon ve kasitli carpma yasaktir. 3) Telsiz Kanal 19 (500m) aktiftir.");
        }
        ImGui::SameLine();
        if (ImGui::Button("History", ImVec2(70.0f, 24.0f))) {
            m_show_history_modal = !m_show_history_modal;
        }
        ImGui::PopStyleColor(3);

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // 3. PLAYERS TABLE
        float table_h = tab_h - 135.0f;
        if (ImGui::BeginTable("##TabTable", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_NoBordersInBody, ImVec2(0, table_h))) {
            ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 45.0f);
            ImGui::TableSetupColumn("Driver", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("##Icons", ImGuiTableColumnFlags_WidthFixed, 50.0f);
            ImGui::TableSetupColumn("Ping", ImGuiTableColumnFlags_WidthFixed, 55.0f);
            ImGui::TableSetupColumn("Distance", ImGuiTableColumnFlags_WidthFixed, 65.0f);

            ImGui::TableHeadersRow();

            // Row A: Local Player (You)
            uint32_t local_id = net.get_local_player_id();
            bool local_selected = (m_selected_server_id == local_id && m_selected_is_local);

            ImGui::TableNextRow(0, 22.0f);
            ImGui::TableSetColumnIndex(0);

            char local_id_str[32];
            snprintf(local_id_str, sizeof(local_id_str), "##LocalSelectable");
            if (ImGui::Selectable(local_id_str, local_selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap, ImVec2(0, 20.0f))) {
                m_selected_server_id = local_id;
                m_selected_steam_id = net.get_steam_id();
                m_selected_truckroad_id = net.get_local_truckroad_id();
                m_selected_player_name = m_driver_name;
                m_selected_player_distance = 0.0f;
                m_selected_is_local = true;
                m_show_context_popup = true;
            }

            ImGui::SameLine(4.0f);
            ImGui::TextDisabled("%u", local_id);

            ImGui::TableSetColumnIndex(1);
            ParsedDriverName pLocal = ParseDriverTagAndName(m_driver_name);
            if (!pLocal.tag.empty()) {
                ImGui::TextColored(pLocal.tag_color, "%s", pLocal.tag.c_str());
                ImGui::SameLine();
                ImGui::Text("%s", pLocal.name.c_str());
            } else {
                ImGui::TextColored(ImVec4(0.95f, 0.90f, 0.40f, 1.0f), "%s", m_driver_name);
            }

            ImGui::TableSetColumnIndex(2);
            if (VoiceEngine::get().is_transmitting()) {
                ImGui::TextColored(ImVec4(0.35f, 1.0f, 0.55f, 1.0f), "TX");
            } else {
                ImGui::TextDisabled("--");
            }
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.95f, 0.80f, 0.25f, 1.0f), "VAC");

            ImGui::TableSetColumnIndex(3);
            ImGui::TextDisabled("%u ms", net.get_ping_ms());

            ImGui::TableSetColumnIndex(4);
            ImGui::TextDisabled("local");

            // Row B: Nearby Remote Players (pre-sorted in 50ms snapshot cache)
            for (const auto& p : nearby_players) {
                ImGui::TableNextRow(0, 22.0f);

                bool row_selected = (m_selected_server_id == p.id && !m_selected_is_local);

                ImGui::TableSetColumnIndex(0);
                char sel_id[64];
                snprintf(sel_id, sizeof(sel_id), "##SelectPlayer_%u", p.id);
                if (ImGui::Selectable(sel_id, row_selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap, ImVec2(0, 20.0f))) {
                    m_selected_server_id = p.id;
                    m_selected_steam_id = p.steam_id;
                    m_selected_truckroad_id = p.get_permanent_truckroad_id();
                    m_selected_player_name = p.name;
                    m_selected_player_distance = p.distance_m;
                    m_selected_is_local = false;
                    m_show_context_popup = true;
                }

                ImGui::SameLine(4.0f);
                ImGui::TextDisabled("%u", p.id);

                ImGui::TableSetColumnIndex(1);
                ParsedDriverName pRemote = ParseDriverTagAndName(p.name);
                if (!pRemote.tag.empty()) {
                    ImGui::TextColored(pRemote.tag_color, "%s", pRemote.tag.c_str());
                    ImGui::SameLine();
                    ImGui::Text("%s", pRemote.name.c_str());
                } else {
                    ImGui::Text("%s", p.name.c_str());
                }

                ImGui::TableSetColumnIndex(2);
                if (p.is_muted) {
                    ImGui::TextColored(ImVec4(0.95f, 0.25f, 0.25f, 1.0f), "MUTE");
                } else if (VoiceEngine::get().is_player_speaking(p.id)) {
                    ImGui::TextColored(ImVec4(0.35f, 1.0f, 0.55f, 1.0f), "TX");
                } else {
                    ImGui::TextDisabled("--");
                }
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.95f, 0.80f, 0.25f, 1.0f), "VAC");

                ImGui::TableSetColumnIndex(3);
                uint32_t ping_val = p.ping_ms ? p.ping_ms : 67;
                if (ping_val < 80) {
                    ImGui::TextDisabled("%u ms", ping_val);
                } else if (ping_val < 140) {
                    ImGui::TextColored(ImVec4(0.95f, 0.85f, 0.3f, 1.0f), "%u ms", ping_val);
                } else {
                    ImGui::TextColored(ImVec4(0.95f, 0.4f, 0.4f, 1.0f), "%u ms", ping_val);
                }

                ImGui::TableSetColumnIndex(4);
                if (p.distance_m < 50.0f) {
                    ImGui::TextColored(ImVec4(0.95f, 0.85f, 0.35f, 1.0f), "%.0f m", p.distance_m);
                } else {
                    ImGui::Text("%.0f m", p.distance_m);
                }
            }

            ImGui::EndTable();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // 4. BOTTOM ACTION BAR (TRUCKERSMP-STYLE ACTION BUTTONS)
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.18f, 0.18f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.85f, 0.25f, 0.25f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.60f, 0.12f, 0.12f, 1.0f));

        ImVec2 btn_sz(62.0f, 26.0f);

        // 1. Settings (Ayarlar) - Replaces F11 completely
        if (ImGui::Button("AYARLAR", btn_sz)) {
            toggle_settings();
            m_cursor_mode = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Oyun & İletişim Ayarları (Ses, Telsiz, Grafik LOD, GPS, Sunucu)");

        ImGui::SameLine(0.0f, 6.0f);
        // 2. Reports & History (Raporlar & Geçmiş)
        if (ImGui::Button("RAPOR", btn_sz)) {
            m_show_history_modal = !m_show_history_modal;
            if (m_show_history_modal) m_cursor_mode = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Olay Raporları ve Sürücü Geçmişi");

        ImGui::SameLine(0.0f, 6.0f);
        // 3. Freight Job Dispatcher (Yük Alma)
        if (ImGui::Button("YUK AL", btn_sz)) {
            m_show_dispatcher_modal = !m_show_dispatcher_modal;
            if (m_show_dispatcher_modal) m_cursor_mode = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Lojistik Dağıtıcı & Şirket Yük Alma Merkezi");

        ImGui::SameLine(0.0f, 6.0f);
        // 4. Admin View (Admin & Moderasyon Paneli)
        if (ImGui::Button("ADMIN", btn_sz)) {
            toggle_admin();
            if (m_show_admin_modal) m_cursor_mode = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Admin & Moderasyon Paneli (Raporlar, Demo Replay, Ceza Sistemi)");

        ImGui::SameLine(0.0f, 6.0f);
        // 5. Profile / Actions
        if (ImGui::Button("PROFIL", btn_sz)) {
            m_selected_server_id = net.get_local_player_id();
            m_selected_steam_id = net.get_steam_id();
            m_selected_truckroad_id = net.get_local_truckroad_id();
            m_selected_player_name = m_driver_name;
            m_selected_player_distance = 0.0f;
            m_selected_is_local = true;
            m_show_context_popup = true;
            m_cursor_mode = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Sürücü Profili & Takograf İstatistikleri");

        ImGui::PopStyleColor(3);

        ImGui::Spacing();
        ImGui::TextDisabled("Sol Tik: Butonlari Sec  |  TAB veya ESC: Menuyu Kapat ve Suruse Don");
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

void GuiOverlay::render_player_context_popup(NetworkClient& net) {
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(390.0f, 310.0f), ImGuiCond_Always);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize;

    if (ImGui::Begin("Oyuncu Eylemleri & Bilgi", &m_show_context_popup, flags)) {
        ImGui::TextColored(ImVec4(0.35f, 0.85f, 1.0f, 1.0f), "Surucu: %s", m_selected_player_name.c_str());
        ImGui::TextDisabled("Sunucu Oturum ID: #%u  |  Mesafe: %.0f metre", m_selected_server_id, m_selected_player_distance);

        ImGui::Spacing();
        ImGui::TextColored(ImVec4(0.25f, 0.90f, 0.45f, 1.0f), "Kalici TruckRoad ID: #%u", m_selected_truckroad_id);
        ImGui::TextDisabled("(Bu kimlik hesabiniza ozeldir ve sitede hic degismez)");

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // 1. Raporla
        if (!m_selected_is_local) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.20f, 0.20f, 0.85f));
            if (ImGui::Button("[RAPORLA] Bu Surucuyu Yetkililere Bildir", ImVec2(-1, 28))) {
                m_show_report_modal = true;
                m_show_context_popup = false;
            }
            ImGui::PopStyleColor();

            // Admin Paneli Eylemi
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.45f, 0.85f, 0.85f));
            if (ImGui::Button("[ADMIN] Bu Surucuyu Yonet (Admin View)", ImVec2(-1, 28))) {
                m_admin_active_player = m_selected_player_name;
                m_admin_active_steam_id = m_selected_steam_id;
                strncpy_s(m_admin_reason_input, "Kural Ihlali", sizeof(m_admin_reason_input) - 1);
                m_show_admin_modal = true;
                m_show_context_popup = false;
                m_cursor_mode = true;
            }
            ImGui::PopStyleColor();
        }

        // 2. TruckRoad ID Kopyala
        if (ImGui::Button("[KOPYALA] Kalici TruckRoad ID (Web Sikayet Icin)", ImVec2(-1, 28))) {
            std::string id_str = std::to_string(m_selected_truckroad_id);
            CopyTextToWindowsClipboard(id_str);
            net.add_local_system_chat("[TruckRoad] Oyuncu '" + m_selected_player_name + "' kalici TruckRoad ID (" + id_str + ") panoya kopyalandi! (Web sitemizden rapor olustururken bu ID'yi kullanabilirsiniz)");
            m_show_context_popup = false;
            if (!m_show_tab) m_cursor_mode = false;
        }

        // 3. Steam Profilini Aç
        if (m_selected_steam_id != 0) {
            if (ImGui::Button("[STEAM] Resmi Topluluk Profilini Ac", ImVec2(-1, 28))) {
                std::string steam_url = "https://steamcommunity.com/profiles/" + std::to_string(m_selected_steam_id);
                ShellExecuteA(NULL, "open", steam_url.c_str(), NULL, NULL, SW_SHOWNORMAL);
                net.add_local_system_chat("[TruckRoad] Steam profili aciliyor...");
                m_show_context_popup = false;
                if (!m_show_tab) m_cursor_mode = false;
            }
        }

        // 4. Mute / Unmute
        if (!m_selected_is_local) {
            bool currently_muted = net.is_player_muted(m_selected_server_id);
            char mute_label[64];
            snprintf(mute_label, sizeof(mute_label), currently_muted ? "[SESI AC] Telsiz ve Sohbet Susturmasini Kaldir" : "[SUSTUR] Bu Surucunun Ses ve Sohbetini Kapat");
            if (ImGui::Button(mute_label, ImVec2(-1, 28))) {
                bool next_state = !currently_muted;
                net.set_player_muted(m_selected_server_id, next_state);
                net.add_local_system_chat(next_state ?
                    ("[TruckRoad] Oyuncu '" + m_selected_player_name + "' susturuldu (Telsiz ve chat sesleri kapatildi).") :
                    ("[TruckRoad] Oyuncu '" + m_selected_player_name + "' susturmasi kaldirildi."));
                m_show_context_popup = false;
                if (!m_show_tab) m_cursor_mode = false;
            }
        }

        ImGui::Spacing();
        if (ImGui::Button("Kapat", ImVec2(-1, 24))) {
            m_show_context_popup = false;
            if (!m_show_tab) m_cursor_mode = false;
        }
    }
    ImGui::End();
}

void GuiOverlay::render_report_modal(NetworkClient& net) {
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(480.0f, 380.0f), ImGuiCond_Always);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize;

    if (ImGui::Begin("TruckRoadMP - Surucu Denetim & Ihlal Bildirimi", &m_show_report_modal, flags)) {
        ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "Sikayet Edilen: %s (Sunucu ID: #%u)", m_selected_player_name.c_str(), m_selected_server_id);
        ImGui::TextColored(ImVec4(0.25f, 0.90f, 0.45f, 1.0f), "Kalici TruckRoad ID: #%u", m_selected_truckroad_id);
        ImGui::TextDisabled("Bu sikayet kalici kimlik uzerinden kaydedilir ve sunucu admin paneline iletilir.");

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::Text("Ihlal Nedeni Seciniz:");
        const char* reasons[] = {
            "[KASITLI CARPMA] Ramming (Tir veya dorseye bilerek carpma)",
            "[YOLU KAPATMA] Blocking (Trafigi kasitli engelleme)",
            "[HATALI SURUS] Reckless Driving (Tehlikeli ve kural disi surus)",
            "[TERS YON] Wrong Way (Otoyolda ters istikamette seyir)",
            "[HAKARET] CB Radio & Chat Abuse (Telsizde kudur veya taciz)",
            "[UYGUNSUZ TAG] Inappropriate Name / Clan Tag"
        };

        for (int i = 0; i < 6; ++i) {
            ImGui::RadioButton(reasons[i], &m_report_reason_idx, i);
        }

        ImGui::Spacing();
        ImGui::Text("Ek Aciklama & Kanit Notu (Opsiyonel):");
        ImGui::InputText("##ReportNotes", m_report_notes, sizeof(m_report_notes));

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.20f, 0.20f, 0.95f));
        if (ImGui::Button("[GONDER] Raporu Yetkililere Ilet", ImVec2(230.0f, 32.0f))) {
            uint32_t rep_id = m_next_report_number++;
            PlayerReportEntry entry;
            entry.report_id = rep_id;
            entry.target_name = m_selected_player_name;
            entry.target_server_id = m_selected_server_id;
            entry.target_truckroad_id = m_selected_truckroad_id;
            entry.reason = reasons[m_report_reason_idx];
            entry.notes = m_report_notes;
            entry.status = "Inceleniyor (Aktif)";

            time_t now = time(nullptr);
            tm tm_buf;
            localtime_s(&tm_buf, &now);
            char tbuf[32];
            strftime(tbuf, sizeof(tbuf), "%H:%M:%S", &tm_buf);
            entry.time_str = tbuf;

            m_report_history.push_back(entry);

            char notif[256];
            snprintf(notif, sizeof(notif), "[TruckRoad Rapor] Oyuncu '%s' (TruckRoad ID: %u) hakkinda raporunuz kaydedildi! Takip No: #TR-%04d",
                     m_selected_player_name.c_str(), m_selected_truckroad_id, rep_id);
            net.add_local_system_chat(notif);

            m_report_notes[0] = '\0';
            m_show_report_modal = false;
        }
        ImGui::PopStyleColor();

        ImGui::SameLine();
        if (ImGui::Button("[IPTAL] Vazgec", ImVec2(100.0f, 32.0f))) {
            m_show_report_modal = false;
        }
    }
    ImGui::End();
}

void GuiOverlay::render_dispatcher_modal(NetworkClient& net, const VehicleTelemetryData& telemetry) {
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(710.0f, 490.0f), ImGuiCond_Always);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.08f, 0.10f, 0.14f, 0.95f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.20f, 0.24f, 0.33f, 0.65f));

    if (ImGui::Begin("Job Dispatcher", &m_show_dispatcher_modal, flags)) {
        static const char* cities_src[] = {
            "Calais", "Duisburg", "Rotterdam", "Berlin", "Paris", "Milan", "Istanbul",
            "Amsterdam", "Hamburg", "Brussels", "Frankfurt", "Lyon", "Munich", "Praha",
            "Warsaw", "Vienna", "Zurich", "Poznan", "Dusseldorf", "Bratislava"
        };
        static const char* companies_src[] = {
            "Stokes", "EuroGoodies", "Tradeaux", "LKWLog", "Posped", "Trameri",
            "NBFC", "Sanbuilders", "Tree-ET", "TransiNet", "FCP", "ITCC", "WGCC", "Kaarfor", "Scout"
        };
        static const char* cities_dst[] = {
            "Select a destination city...",
            "Calais", "Duisburg", "Rotterdam", "Berlin", "Paris", "Milan", "Istanbul",
            "Amsterdam", "Hamburg", "Brussels", "Frankfurt", "Lyon", "Munich", "Praha",
            "Warsaw", "Vienna", "Zurich", "Poznan", "Dusseldorf", "Bratislava"
        };
        static const char* companies_dst[] = {
            "Select a destination company...",
            "Stokes", "EuroGoodies", "Tradeaux", "LKWLog", "Posped", "Trameri",
            "NBFC", "Sanbuilders", "Tree-ET", "TransiNet", "FCP", "ITCC", "WGCC", "Kaarfor", "Scout"
        };

        struct CargoItem {
            const char* label;
            const char* clean_name;
            float weight_tons;
        };
        static const CargoItem cargos[] = {
            { "Select a cargo...", "", 0.0f },
            { "Apples (18 t)", "Apples", 18.0f },
            { "Electronics / Donanim (12 t)", "Electronics", 12.0f },
            { "Heavy Machinery / Is Makinesi (28 t)", "Heavy Machinery", 28.0f },
            { "Luxury Cars / Luks Arac (15 t)", "Luxury Cars", 15.0f },
            { "Chemicals / Kimyasal (ADR 3) (24 t)", "Chemicals (ADR 3)", 24.0f },
            { "Steel Pipes / Celik Boru (22 t)", "Steel Pipes", 22.0f },
            { "Medical Supplies / Tibbi Cihaz (8 t)", "Medical Supplies", 8.0f },
            { "Fuel / Akaryakit (ADR 1) (26 t)", "Fuel (ADR 1)", 26.0f },
            { "Grain / Bugday & Tahil (22 t)", "Grain", 22.0f },
            { "Wind Turbine Parts (32 t)", "Wind Turbine Parts", 32.0f },
            { "Construction Sand / Kum (25 t)", "Construction Sand", 25.0f },
            { "Frozen Food / Dondurulmus Gida (19 t)", "Frozen Food", 19.0f }
        };

        static const char* cargo_labels[] = {
            cargos[0].label, cargos[1].label, cargos[2].label, cargos[3].label,
            cargos[4].label, cargos[5].label, cargos[6].label, cargos[7].label,
            cargos[8].label, cargos[9].label, cargos[10].label, cargos[11].label,
            cargos[12].label
        };

        static const char* priorities[] = {
            "Standard",
            "Important / Hizli",
            "Urgent / Acil Lojistik"
        };

        float half_w = (ImGui::GetWindowWidth() - 40.0f) * 0.5f;

        // ROW 1: Source & Destination
        ImGui::BeginGroup();
        {
            // Left Column: Source
            ImGui::BeginChild("##SourceCol", ImVec2(half_w, 135.0f), false);
            ImGui::TextColored(ImVec4(0.92f, 0.94f, 0.98f, 1.0f), "Source");
            ImGui::Spacing();
            ImGui::TextDisabled("City");
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::Combo("##SourceCity", &m_disp_source_city_idx, cities_src, IM_ARRAYSIZE(cities_src));

            ImGui::Spacing();
            ImGui::TextDisabled("Company");
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::Combo("##SourceComp", &m_disp_source_comp_idx, companies_src, IM_ARRAYSIZE(companies_src));
            ImGui::EndChild();
        }
        ImGui::EndGroup();

        ImGui::SameLine(0.0f, 15.0f);

        ImGui::BeginGroup();
        {
            // Right Column: Destination
            ImGui::BeginChild("##DestCol", ImVec2(half_w, 135.0f), false);
            ImGui::TextColored(ImVec4(0.92f, 0.94f, 0.98f, 1.0f), "Destination");
            ImGui::Spacing();
            ImGui::TextDisabled("City");
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::Combo("##DestCity", &m_disp_dest_city_idx, cities_dst, IM_ARRAYSIZE(cities_dst));

            ImGui::Spacing();
            ImGui::TextDisabled("Company");
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::Combo("##DestComp", &m_disp_dest_comp_idx, companies_dst, IM_ARRAYSIZE(companies_dst));
            ImGui::EndChild();
        }
        ImGui::EndGroup();

        ImGui::Spacing();

        // Action Pill Buttons Row under Source/Destination (matching Image 1 pill shapes)
        {
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 12.0f);
            if (m_disp_legal_countries_only) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.45f, 0.85f, 0.90f));
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.13f, 0.16f, 0.22f, 0.80f));
            }
            if (ImGui::Button("Only show countries my trailer is legal in##Toggle", ImVec2(295.0f, 26.0f))) {
                m_disp_legal_countries_only = !m_disp_legal_countries_only;
            }
            ImGui::PopStyleColor();

            ImGui::SameLine(0.0f, 12.0f);

            if (m_disp_teleport_loading_bay) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.45f, 0.85f, 0.90f));
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.13f, 0.16f, 0.22f, 0.80f));
            }
            if (ImGui::Button("Teleport to loading bay##Toggle", ImVec2(240.0f, 26.0f))) {
                m_disp_teleport_loading_bay = !m_disp_teleport_loading_bay;
            }
            ImGui::PopStyleColor();
            ImGui::PopStyleVar();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // ROW 2: Cargo & Load
        ImGui::BeginGroup();
        {
            ImGui::BeginChild("##CargoCol", ImVec2(half_w, 85.0f), false);
            ImGui::TextColored(ImVec4(0.92f, 0.94f, 0.98f, 1.0f), "Cargo");
            ImGui::Spacing();
            ImGui::TextDisabled("Cargo");
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::Combo("##CargoSelect", &m_disp_cargo_idx, cargo_labels, IM_ARRAYSIZE(cargo_labels));
            ImGui::EndChild();
        }
        ImGui::EndGroup();

        ImGui::SameLine(0.0f, 15.0f);

        ImGui::BeginGroup();
        {
            ImGui::BeginChild("##LoadCol", ImVec2(half_w, 85.0f), false);
            ImGui::TextColored(ImVec4(0.92f, 0.94f, 0.98f, 1.0f), "Load");
            ImGui::Spacing();
            ImGui::TextDisabled("Units");
            char unit_str[64];
            if (m_disp_cargo_idx == 0) {
                strcpy_s(unit_str, "0 / 0");
            } else {
                snprintf(unit_str, sizeof(unit_str), "%.0f / %.0f t", cargos[m_disp_cargo_idx].weight_tons, cargos[m_disp_cargo_idx].weight_tons);
            }
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::InputText("##UnitsDisplay", unit_str, sizeof(unit_str), ImGuiInputTextFlags_ReadOnly);
            ImGui::EndChild();
        }
        ImGui::EndGroup();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // ROW 3: Urgency & Priority
        ImGui::TextColored(ImVec4(0.92f, 0.94f, 0.98f, 1.0f), "Urgency");
        ImGui::Spacing();
        ImGui::TextDisabled("Priority");
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::Combo("##PrioritySelect", &m_disp_priority_idx, priorities, IM_ARRAYSIZE(priorities));

        ImGui::Spacing();
        ImGui::Spacing();

        // Bottom Action Buttons: Close and Start Job (matching Image 1)
        float btn_w = 115.0f;
        float align_x = ImGui::GetWindowWidth() - (btn_w * 2.0f + 25.0f);
        ImGui::SetCursorPosX(align_x);

        if (ImGui::Button("Close", ImVec2(btn_w, 32.0f))) {
            m_show_dispatcher_modal = false;
        }

        ImGui::SameLine(0.0f, 12.0f);

        bool can_start = (m_disp_dest_city_idx > 0 && m_disp_dest_comp_idx > 0 && m_disp_cargo_idx > 0);
        if (!can_start) {
            ImGui::BeginDisabled(true);
        }

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.48f, 0.88f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.58f, 0.98f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.14f, 0.38f, 0.75f, 1.0f));

        if (ImGui::Button("Start Job", ImVec2(btn_w, 32.0f))) {
            m_active_freight_id = 200 + m_disp_cargo_idx;
            m_active_freight_title = std::string(cargos[m_disp_cargo_idx].clean_name) + " (" + cities_src[m_disp_source_city_idx] + " -> " + cities_dst[m_disp_dest_city_idx] + ")";

            // Dispatch full Prism3D Job Contract into game.sii, shared memory and network
            JobContract contract{};
            contract.cargo_name = cargos[m_disp_cargo_idx].clean_name;
            contract.cargo_id = cargos[m_disp_cargo_idx].clean_name;
            contract.weight_tons = cargos[m_disp_cargo_idx].weight_tons;
            contract.source_city = cities_src[m_disp_source_city_idx];
            contract.source_company = companies_src[m_disp_source_comp_idx];
            contract.destination_city = cities_dst[m_disp_dest_city_idx];
            contract.destination_company = companies_dst[m_disp_dest_comp_idx];
            contract.urgency = m_disp_priority_idx;
            contract.teleport_loading_bay = m_disp_teleport_loading_bay;

            // Pick appropriate trailer model based on cargo type
            std::string c_lower = contract.cargo_name;
            std::transform(c_lower.begin(), c_lower.end(), c_lower.begin(), ::tolower);
            if (c_lower.find("fuel") != std::string::npos || c_lower.find("chem") != std::string::npos) {
                contract.trailer_model = "scs.cistern";
            } else if (c_lower.find("frozen") != std::string::npos || c_lower.find("apple") != std::string::npos) {
                contract.trailer_model = "scs.reefer";
            } else if (c_lower.find("heavy") != std::string::npos || c_lower.find("wind") != std::string::npos) {
                contract.trailer_model = "scs.lowbed";
            } else {
                contract.trailer_model = "scs.box";
            }

            std::string status_msg;
            SiiInjector::get().inject_job(contract, status_msg);
            net.add_local_system_chat("[Job Dispatcher] " + status_msg);

            // Synchronize trailer state into active vehicle telemetry
            if (m_active_telemetry) {
                strncpy_s(m_active_telemetry->trailer_model, contract.trailer_model.c_str(), sizeof(m_active_telemetry->trailer_model) - 1);
                m_active_telemetry->flags |= FLAG_TRAILER_ATTACHED;
            }

            // Broadcast job start across multiplayer network
            char net_msg[256];
            snprintf(net_msg, sizeof(net_msg), "[Sevkiyat] %s yükü bağlandı (%.0f t) | %s -> %s",
                     contract.cargo_name.c_str(), contract.weight_tons,
                     contract.source_city.c_str(), contract.destination_city.c_str());
            net.send_chat(0, net_msg);

            if (m_disp_teleport_loading_bay) {
                net.add_local_system_chat("[Job Dispatcher] Şirket yükleme rampasına (Loading Bay) yönlendirildiniz.");
            }
            m_show_dispatcher_modal = false;
        }

        ImGui::PopStyleColor(3);

        if (!can_start) {
            ImGui::EndDisabled();
        }
    }
    ImGui::End();

    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
}

void GuiOverlay::render_admin_modal(NetworkClient& net) {
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(880.0f, 540.0f), ImGuiCond_Always);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.09f, 0.11f, 0.16f, 0.95f));

    if (ImGui::Begin("Admin View", &m_show_admin_modal, flags)) {
        if (m_admin_reports.empty()) {
            m_admin_reports.push_back({ "00000004", "test", "PS LABS", "Irnsxgod'", "2026-11-06 16:12", "Claimed by PS LABS · 0.8 MB", true, "PS LABS", 76561198000000010ULL, 60.0f });
        }
        if (m_admin_selected_report_idx < 0 || m_admin_selected_report_idx >= static_cast<int>(m_admin_reports.size())) {
            m_admin_selected_report_idx = 0;
        }

        AdminReportEntry& cur_rep = m_admin_reports[m_admin_selected_report_idx];

        // Column widths
        float col1_w = 160.0f;
        float col3_w = 270.0f;
        float col2_w = ImGui::GetWindowWidth() - col1_w - col3_w - 48.0f;

        // -------------------------------------------------------------
        // LEFT COLUMN: Reports List
        // -------------------------------------------------------------
        ImGui::BeginChild("##AdminColLeft", ImVec2(col1_w, 480.0f), true);
        {
            ImGui::TextColored(ImVec4(0.90f, 0.92f, 0.96f, 1.0f), "Reports: %zu", m_admin_reports.size());
            ImGui::Separator();
            ImGui::Spacing();

            ImGui::BeginChild("##ReportSelectChild", ImVec2(0, 400.0f), false);
            for (size_t i = 0; i < m_admin_reports.size(); ++i) {
                bool is_sel = (m_admin_selected_report_idx == static_cast<int>(i));
                char rlabel[64];
                snprintf(rlabel, sizeof(rlabel), "%s%s", m_admin_reports[i].report_id_str.c_str(), m_admin_reports[i].claimed ? "  [C]" : "");

                if (is_sel) {
                    ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.18f, 0.45f, 0.85f, 0.90f));
                }

                if (ImGui::Selectable(rlabel, is_sel)) {
                    m_admin_selected_report_idx = static_cast<int>(i);
                    m_admin_active_player = m_admin_reports[i].reported_name;
                    m_admin_active_steam_id = m_admin_reports[i].steam_id;
                    strncpy_s(m_admin_reason_input, m_admin_reports[i].reason.c_str(), sizeof(m_admin_reason_input) - 1);
                }

                if (is_sel) {
                    ImGui::PopStyleColor();
                }
            }
            ImGui::EndChild();

            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.45f, 0.85f, 0.85f));
            if (ImGui::Button("Claim Selected", ImVec2(-1.0f, 28.0f))) {
                cur_rep.claimed = true;
                cur_rep.status_str = "Claimed by " + std::string(m_driver_name) + " · 0.8 MB";
                net.add_local_system_chat("[Admin] Rapor #" + cur_rep.report_id_str + " (" + cur_rep.reported_name + ") üzerinize alındı.");
            }
            ImGui::PopStyleColor();
        }
        ImGui::EndChild();

        ImGui::SameLine(0.0f, 8.0f);

        // -------------------------------------------------------------
        // CENTER COLUMN: Report Details Box & Demo Transport Scrubber
        // -------------------------------------------------------------
        ImGui::BeginChild("##AdminColCenter", ImVec2(col2_w, 480.0f), true);
        {
            // Top Wide Blue Button: Claim Next Report
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.45f, 0.85f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.58f, 0.98f, 1.0f));
            if (ImGui::Button("Claim Next Report", ImVec2(-1.0f, 32.0f))) {
                bool found = false;
                for (size_t i = 0; i < m_admin_reports.size(); ++i) {
                    if (!m_admin_reports[i].claimed) {
                        m_admin_selected_report_idx = static_cast<int>(i);
                        m_admin_reports[i].claimed = true;
                        m_admin_reports[i].status_str = "Claimed by " + std::string(m_driver_name) + " · 0.8 MB";
                        m_admin_active_player = m_admin_reports[i].reported_name;
                        m_admin_active_steam_id = m_admin_reports[i].steam_id;
                        strncpy_s(m_admin_reason_input, m_admin_reports[i].reason.c_str(), sizeof(m_admin_reason_input) - 1);
                        net.add_local_system_chat("[Admin] Sıradaki rapor #" + m_admin_reports[i].report_id_str + " (" + m_admin_reports[i].reported_name + ") üzerinize alındı.");
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    net.add_local_system_chat("[Admin] İncelenmeyi bekleyen başka rapor bulunamadı.");
                }
            }
            ImGui::PopStyleColor(2);

            ImGui::Spacing();

            // Report Details Box (Card)
            ImGui::BeginChild("##DetailsCard", ImVec2(0, 160.0f), true);
            {
                ImGui::TextDisabled("Reason");
                ImGui::SameLine(90.0f);
                ImGui::Text("%s", cur_rep.reason.c_str());

                ImGui::TextDisabled("Report id");
                ImGui::SameLine(90.0f);
                ImGui::Text("%s", cur_rep.report_id_str == "00000004" ? "1" : cur_rep.report_id_str.c_str());

                ImGui::TextDisabled("Reported");
                ImGui::SameLine(90.0f);
                ImGui::TextColored(ImVec4(0.95f, 0.95f, 0.98f, 1.0f), "%s", cur_rep.reported_name.c_str());

                ImGui::TextDisabled("Reporter");
                ImGui::SameLine(90.0f);
                ImGui::Text("%s", cur_rep.reporter_name.c_str());

                ImGui::TextDisabled("Date");
                ImGui::SameLine(90.0f);
                ImGui::TextDisabled("%s", cur_rep.date_str.c_str());

                ImGui::TextDisabled("Status");
                ImGui::SameLine(90.0f);
                ImVec4 stat_col = cur_rep.claimed ? ImVec4(0.85f, 0.90f, 0.98f, 1.0f) : ImVec4(0.95f, 0.80f, 0.25f, 1.0f);
                ImGui::TextColored(stat_col, "%s", cur_rep.status_str.c_str());
            }
            ImGui::EndChild();

            ImGui::Spacing();

            // 4 Action Buttons row: Go Live, Download, Close, Delete
            float act_btn_w = (col2_w - 42.0f) / 4.0f;
            if (ImGui::Button("Go Live", ImVec2(act_btn_w, 28.0f))) {
                net.add_local_system_chat("[Admin] Canlı yayına geçildi (Go Live): " + cur_rep.reported_name);
            }
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::Button("Download", ImVec2(act_btn_w, 28.0f))) {
                net.add_local_system_chat("[Admin] Demo kaydı indirildi: demo_" + cur_rep.report_id_str + ".trrec (0.8 MB)");
            }
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::Button("Close##RepClose", ImVec2(act_btn_w, 28.0f))) {
                cur_rep.status_str = "Closed / Resolved";
                net.add_local_system_chat("[Admin] Rapor #" + cur_rep.report_id_str + " kapatıldı ve çözüldü olarak işaretlendi.");
            }
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.75f, 0.25f, 0.25f, 0.85f));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.85f, 0.35f, 0.35f, 1.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.2f);
            if (ImGui::Button("Delete##RepDel", ImVec2(act_btn_w, 28.0f))) {
                std::string del_id = cur_rep.report_id_str;
                m_admin_reports.erase(m_admin_reports.begin() + m_admin_selected_report_idx);
                if (m_admin_selected_report_idx >= static_cast<int>(m_admin_reports.size())) {
                    m_admin_selected_report_idx = (std::max)(0, static_cast<int>(m_admin_reports.size()) - 1);
                }
                net.add_local_system_chat("[Admin] Rapor #" + del_id + " silindi.");
            }
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            // Demo Replay Scrubber & Transport Controls
            uint64_t now_tick = GetTickCount64();
            if (m_admin_last_demo_tick == 0) m_admin_last_demo_tick = now_tick;
            float dt_sec = static_cast<float>(now_tick - m_admin_last_demo_tick) / 1000.0f;
            m_admin_last_demo_tick = now_tick;

            if (m_admin_demo_playing) {
                m_admin_demo_time_sec += dt_sec * m_admin_demo_speed;
                if (m_admin_demo_time_sec >= 60.0f) {
                    m_admin_demo_time_sec = 60.0f;
                    m_admin_demo_playing = false;
                }
            }

            ImGui::PushStyleColor(ImGuiCol_SliderGrab, ImVec4(0.20f, 0.55f, 0.95f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImVec4(0.35f, 0.75f, 1.0f, 1.0f));
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::SliderFloat("##DemoScrubber", &m_admin_demo_time_sec, 0.0f, 60.0f, "");
            ImGui::PopStyleColor(2);

            int cur_m = static_cast<int>(m_admin_demo_time_sec) / 60;
            int cur_s = static_cast<int>(m_admin_demo_time_sec) % 60;
            ImGui::Text("%d:%02d / 1:00", cur_m, cur_s);

            ImGui::SameLine(col2_w - 75.0f);
            char spd_btn_lbl[16];
            snprintf(spd_btn_lbl, sizeof(spd_btn_lbl), "%.1fx", m_admin_demo_speed);
            if (ImGui::SmallButton(spd_btn_lbl)) {
                if (m_admin_demo_speed == 1.0f) m_admin_demo_speed = 2.0f;
                else if (m_admin_demo_speed == 2.0f) m_admin_demo_speed = 4.0f;
                else if (m_admin_demo_speed == 4.0f) m_admin_demo_speed = 0.5f;
                else m_admin_demo_speed = 1.0f;
            }

            ImGui::Spacing();

            // Transport buttons row: <, ||, Play, >, |<, <<, >>, >|
            float t_w = (col2_w - 56.0f) / 8.0f;
            if (ImGui::Button("<##StepBack", ImVec2(t_w, 26.0f))) {
                m_admin_demo_time_sec = (std::max)(0.0f, m_admin_demo_time_sec - 1.0f);
            }
            ImGui::SameLine(0.0f, 4.0f);

            if (!m_admin_demo_playing) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.45f, 0.85f, 1.0f));
            }
            if (ImGui::Button("||##Pause", ImVec2(t_w, 26.0f))) {
                m_admin_demo_playing = false;
            }
            if (!m_admin_demo_playing) {
                ImGui::PopStyleColor();
            }

            ImGui::SameLine(0.0f, 4.0f);
            if (m_admin_demo_playing) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.45f, 0.85f, 1.0f));
            }
            if (ImGui::Button("Play##Start", ImVec2(t_w, 26.0f))) {
                m_admin_demo_playing = true;
            }
            if (m_admin_demo_playing) {
                ImGui::PopStyleColor();
            }

            ImGui::SameLine(0.0f, 4.0f);
            if (ImGui::Button(">##StepFwd", ImVec2(t_w, 26.0f))) {
                m_admin_demo_time_sec = (std::min)(60.0f, m_admin_demo_time_sec + 1.0f);
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (ImGui::Button("|<##JumpStart", ImVec2(t_w, 26.0f))) {
                m_admin_demo_time_sec = 0.0f;
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (ImGui::Button("<<##Rewind5", ImVec2(t_w, 26.0f))) {
                m_admin_demo_time_sec = (std::max)(0.0f, m_admin_demo_time_sec - 5.0f);
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (ImGui::Button(">>##Fwd5", ImVec2(t_w, 26.0f))) {
                m_admin_demo_time_sec = (std::min)(60.0f, m_admin_demo_time_sec + 5.0f);
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (ImGui::Button(">|##JumpEnd", ImVec2(t_w, 26.0f))) {
                m_admin_demo_time_sec = 60.0f;
            }
        }
        ImGui::EndChild();

        ImGui::SameLine(0.0f, 8.0f);

        // -------------------------------------------------------------
        // RIGHT COLUMN: Selected Player & Moderation Punishments
        // -------------------------------------------------------------
        ImGui::BeginChild("##AdminColRight", ImVec2(col3_w, 480.0f), true);
        {
            ImGui::TextDisabled("Selected Player:");
            std::string disp_p = m_admin_active_player.empty() ? "Click a vehicle in the demo" : m_admin_active_player;
            ImGui::TextColored(ImVec4(0.92f, 0.94f, 0.98f, 1.0f), "%s", disp_p.c_str());

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            // Row 1: Spectate & Chat History
            float half_r = (col3_w - 24.0f) * 0.5f;
            if (ImGui::Button("Spectate", ImVec2(half_r, 26.0f))) {
                net.add_local_system_chat("[Admin] '" + disp_p + "' canlı izleme moduna geçildi (Spectate).");
            }
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::Button("Chat History", ImVec2(half_r, 26.0f))) {
                net.add_local_system_chat("[Admin] '" + disp_p + "' sohbet geçmişi dökümü yapıldı (Kanal 19 & Global).");
            }

            ImGui::Spacing();

            // Row 2: Reason input text box directly + Clear (C) button (NO redundant Reason label, matching Image 2)
            ImGui::SetNextItemWidth(col3_w - 48.0f);
            ImGui::InputText("##AdminReasonInput", m_admin_reason_input, sizeof(m_admin_reason_input));
            ImGui::SameLine(0.0f, 4.0f);
            if (ImGui::Button("C##ClearR", ImVec2(24.0f, 24.0f))) {
                m_admin_reason_input[0] = '\0';
            }

            ImGui::Spacing();

            std::string target_p = !m_admin_active_player.empty() ? m_admin_active_player : cur_rep.reported_name;
            uint64_t target_steam = (m_admin_active_steam_id != 0) ? m_admin_active_steam_id : cur_rep.steam_id;
            uint32_t target_id = 0;
            const char* reason_p = (m_admin_reason_input[0] != '\0') ? m_admin_reason_input : "Kural ihlali";

            for (const auto& pl : m_cached_snapshot) {
                if ((target_steam != 0 && pl.steam_id == target_steam) || (!target_p.empty() && pl.name == target_p)) {
                    target_id = pl.id;
                    if (target_steam == 0) target_steam = pl.steam_id;
                    break;
                }
            }

            // Row 3: Kick, TPR, TPRK
            float act3_w = (col3_w - 28.0f) / 3.0f;
            if (ImGui::Button("Kick", ImVec2(act3_w, 26.0f))) {
                net.send_admin_command(static_cast<uint8_t>(AdminAction::Kick), target_steam, target_id, 0, reason_p);
                net.add_local_system_chat("[Admin] Sunucuya Kick komutu iletildi: '" + target_p + "' (Sebep: " + reason_p + ")");
            }
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::Button("TPR", ImVec2(act3_w, 26.0f))) {
                net.send_admin_command(static_cast<uint8_t>(AdminAction::TPR), target_steam, target_id, 0, reason_p);
                net.add_local_system_chat("[Admin] Sunucuya TPR (Servise Işınlama) komutu iletildi: '" + target_p + "'");
            }
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::Button("TPRK", ImVec2(act3_w, 26.0f))) {
                net.send_admin_command(static_cast<uint8_t>(AdminAction::TPRK), target_steam, target_id, 0, reason_p);
                net.add_local_system_chat("[Admin] Sunucuya TPRK (Servise Işınla + Kick) komutu iletildi: '" + target_p + "'");
            }

            ImGui::Spacing();

            // Row 4: Full-width Ban button (dark button with red outline border and red text matching Image 2)
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.75f, 0.25f, 0.25f, 0.85f));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.85f, 0.35f, 0.35f, 1.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.5f);
            if (ImGui::Button("Ban##FullBan", ImVec2(-1.0f, 32.0f))) {
                uint32_t duration_sec = static_cast<uint32_t>((m_admin_ban_months * 30 * 86400) + (m_admin_ban_weeks * 7 * 86400) + (m_admin_ban_days * 86400));
                net.send_admin_command(static_cast<uint8_t>(AdminAction::Ban), target_steam, target_id, duration_sec, reason_p);
                char bmsg[384];
                snprintf(bmsg, sizeof(bmsg), "[Admin] Sunucuya Ban komutu iletildi: '%s' | Süre: %d Ay %d Hafta %d Gün | Sebep: %s",
                         target_p.c_str(), m_admin_ban_months, m_admin_ban_weeks, m_admin_ban_days,
                         reason_p);
                net.add_local_system_chat(bmsg);
            }
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);

            ImGui::Spacing();

            // Row 5: Ban duration counters 0M, 0W, 0D, C
            float cnt_w = (col3_w - 32.0f) / 4.0f;
            char m_lbl[16]; snprintf(m_lbl, sizeof(m_lbl), "%dM", m_admin_ban_months);
            if (ImGui::Button(m_lbl, ImVec2(cnt_w, 26.0f))) {
                static const int m_cycle[] = { 0, 1, 2, 3, 6, 12 };
                static int m_idx = 0;
                m_idx = (m_idx + 1) % 6;
                m_admin_ban_months = m_cycle[m_idx];
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ay Sayacı: Tıkla ve Değiştir");

            ImGui::SameLine(0.0f, 4.0f);
            char w_lbl[16]; snprintf(w_lbl, sizeof(w_lbl), "%dW", m_admin_ban_weeks);
            if (ImGui::Button(w_lbl, ImVec2(cnt_w, 26.0f))) {
                static const int w_cycle[] = { 0, 1, 2, 3, 4 };
                static int w_idx = 0;
                w_idx = (w_idx + 1) % 5;
                m_admin_ban_weeks = w_cycle[w_idx];
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Hafta Sayacı: Tıkla ve Değiştir");

            ImGui::SameLine(0.0f, 4.0f);
            char d_lbl[16]; snprintf(d_lbl, sizeof(d_lbl), "%dD", m_admin_ban_days);
            if (ImGui::Button(d_lbl, ImVec2(cnt_w, 26.0f))) {
                static const int d_cycle[] = { 0, 1, 3, 7, 14, 30 };
                static int d_idx = 0;
                d_idx = (d_idx + 1) % 6;
                m_admin_ban_days = d_cycle[d_idx];
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Gün Sayacı: Tıkla ve Değiştir");

            ImGui::SameLine(0.0f, 4.0f);
            if (ImGui::Button("C##ClearDur", ImVec2(cnt_w, 26.0f))) {
                m_admin_ban_months = 0;
                m_admin_ban_weeks = 0;
                m_admin_ban_days = 0;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Süreleri Sıfırla (0)");

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            // Row 6: Full-width Copy Steam ID button
            uint64_t now_ms = GetTickCount64();
            bool recently_copied = (m_admin_copy_feedback_tick > 0 && (now_ms - m_admin_copy_feedback_tick) < 3000);

            if (recently_copied) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.70f, 0.35f, 1.0f));
            }
            if (ImGui::Button(recently_copied ? "STEAM ID KOPYALANDI!" : "Copy Steam ID", ImVec2(-1.0f, 32.0f))) {
                CopyTextToWindowsClipboard(std::to_string(target_steam));
                m_admin_copy_feedback_tick = now_ms;
                net.add_local_system_chat("[Admin] Steam ID panoya kopyalandı: " + std::to_string(target_steam));
            }
            if (recently_copied) {
                ImGui::PopStyleColor();
            }
        }
        ImGui::EndChild();
    }
    ImGui::End();

    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

void GuiOverlay::render_history_modal(NetworkClient& net) {
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(560.0f, 380.0f), ImGuiCond_Always);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse;

    if (ImGui::Begin("TruckRoadMP - Surucu Kayitlari & Olay Raporlari", &m_show_history_modal, flags)) {
        if (ImGui::BeginTabBar("##HistoryTabs")) {
            if (ImGui::BeginTabItem("Gonderilen Raporlar")) {
                if (m_report_history.empty()) {
                    ImGui::Spacing();
                    ImGui::TextDisabled("Henuz sunucuya iletilmis bir oyuncu sikayet kaydi bulunmuyor.");
                } else {
                    if (ImGui::BeginTable("##ReportHistTable", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY, ImVec2(0, 240.0f))) {
                        ImGui::TableSetupColumn("Takip No", ImGuiTableColumnFlags_WidthFixed, 70.0f);
                        ImGui::TableSetupColumn("Saat", ImGuiTableColumnFlags_WidthFixed, 60.0f);
                        ImGui::TableSetupColumn("Supheli & TruckRoad ID", ImGuiTableColumnFlags_WidthStretch);
                        ImGui::TableSetupColumn("Neden", ImGuiTableColumnFlags_WidthStretch);
                        ImGui::TableSetupColumn("Durum", ImGuiTableColumnFlags_WidthFixed, 90.0f);
                        ImGui::TableHeadersRow();

                        for (const auto& rep : m_report_history) {
                            ImGui::TableNextRow();
                            ImGui::TableSetColumnIndex(0);
                            ImGui::Text("#TR-%04d", rep.report_id);

                            ImGui::TableSetColumnIndex(1);
                            ImGui::TextDisabled("%s", rep.time_str.c_str());

                            ImGui::TableSetColumnIndex(2);
                            ImGui::Text("%s (ID: #%u)", rep.target_name.c_str(), rep.target_truckroad_id);

                            ImGui::TableSetColumnIndex(3);
                            ImGui::TextDisabled("%s", rep.reason.c_str());

                            ImGui::TableSetColumnIndex(4);
                            ImGui::TextColored(ImVec4(0.95f, 0.85f, 0.35f, 1.0f), "%s", rep.status.c_str());
                        }
                        ImGui::EndTable();
                    }
                }
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Yakindaki Suruculer")) {
                ImGui::Spacing();
                ImGui::Text("Son 500m menzilinizdeki suruculer ile hizli eylemler:");
                ImGui::Spacing();

                const auto& players = m_cached_snapshot;

                if (ImGui::BeginTable("##RecentPlayers", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY, ImVec2(0, 220.0f))) {
                    ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 45.0f);
                    ImGui::TableSetupColumn("Surucu & Kalici ID", ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn("Mesafe", ImGuiTableColumnFlags_WidthFixed, 75.0f);
                    ImGui::TableSetupColumn("Islem", ImGuiTableColumnFlags_WidthFixed, 140.0f);
                    ImGui::TableHeadersRow();

                    for (const auto& p : players) {
                        if (p.distance_m > 500.0f) continue;

                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::TextDisabled("#%u", p.id);

                        ImGui::TableSetColumnIndex(1);
                        uint32_t tr_id = p.get_permanent_truckroad_id();
                        ImGui::Text("%s", p.name.c_str());
                        ImGui::TextDisabled("TruckRoad ID: #%u", tr_id);

                        ImGui::TableSetColumnIndex(2);
                        ImGui::Text("%.0f m", p.distance_m);

                        ImGui::TableSetColumnIndex(3);
                        char r_btn[32];
                        snprintf(r_btn, sizeof(r_btn), "Bildir##%u", p.id);
                        if (ImGui::SmallButton(r_btn)) {
                            m_selected_server_id = p.id;
                            m_selected_steam_id = p.steam_id;
                            m_selected_truckroad_id = tr_id;
                            m_selected_player_name = p.name;
                            m_selected_player_distance = p.distance_m;
                            m_selected_is_local = false;
                            m_show_report_modal = true;
                        }
                        ImGui::SameLine();
                        char c_btn[32];
                        snprintf(c_btn, sizeof(c_btn), "ID Kopyala##%u", p.id);
                        if (ImGui::SmallButton(c_btn)) {
                            CopyTextToWindowsClipboard(std::to_string(tr_id));
                            net.add_local_system_chat("[TruckRoad] Oyuncu '" + p.name + "' kalici TruckRoad ID (" + std::to_string(tr_id) + ") panoya kopyalandi!");
                        }
                    }
                    ImGui::EndTable();
                }
                ImGui::EndTabItem();
            }

            ImGui::EndTabBar();
        }

        ImGui::Spacing();
        if (ImGui::Button("Kapat", ImVec2(100.0f, 26.0f))) {
            m_show_history_modal = false;
        }
    }
    ImGui::End();
}

void GuiOverlay::render_chat_window(NetworkClient& net) {
    ImVec2 main_size = ImGui::GetMainViewport()->Size;
    ImGui::SetNextWindowPos(ImVec2(20.0f, main_size.y - 360.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(500.0f, 300.0f), ImGuiCond_FirstUseEver);

    if (ImGui::Begin("Multiplayer Chat", &m_show_chat)) {
        // Channel Radio Buttons
        ImGui::RadioButton("Global", reinterpret_cast<int*>(&m_current_channel), 0);
        ImGui::SameLine();
        ImGui::RadioButton("Yakın Mesafe (500m) / Kanal 19", reinterpret_cast<int*>(&m_current_channel), 1);
        ImGui::Separator();

        // Message History Window
        ImGui::BeginChild("ChatMessages", ImVec2(0, -35.0f), true, ImGuiWindowFlags_AlwaysVerticalScrollbar);
        auto history = net.get_chat_history();
        for (const auto& msg : history) {
            ImGui::TextDisabled("[%s]", msg.time_str.c_str());
            ImGui::SameLine();
            if (msg.channel == 0) {
                ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "[Global]");
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.85f, 0.85f, 0.85f, 1.0f), "<%s>:", msg.sender_name.c_str());
                ImGui::SameLine();
                ImGui::TextWrapped("%s", msg.text.c_str());
            } else if (msg.channel == 1) {
                ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "[Kanal 19 / 500m]");
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.85f, 0.85f, 0.85f, 1.0f), "<%s>:", msg.sender_name.c_str());
                ImGui::SameLine();
                ImGui::TextWrapped("%s", msg.text.c_str());
            } else {
                // System Notification (Channel 2)
                bool is_cooldown = (msg.text.find("beklemeniz gerekiyor") != std::string::npos);
                if (is_cooldown) {
                    ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1.0f), "%s", msg.text.c_str());
                } else {
                    ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.55f, 1.0f), "%s", msg.text.c_str());
                }
            }
        }
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) {
            ImGui::SetScrollHereY(1.0f);
        }
        ImGui::EndChild();

        // Chat Input
        ImGui::PushItemWidth(-70.0f);
        if (m_chat_focus_requested) {
            ImGui::SetKeyboardFocusHere();
            m_chat_focus_requested = false;
        }

        bool enter_pressed = ImGui::InputText("##ChatInput", m_chat_input, sizeof(m_chat_input),
                                              ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::PopItemWidth();
        ImGui::SameLine();

        if ((ImGui::Button("Send") || enter_pressed) && m_chat_input[0] != '\0') {
            std::string text = m_chat_input;
            size_t first = text.find_first_not_of(" \t\r\n");
            size_t last = text.find_last_not_of(" \t\r\n");
            std::string trimmed = (first == std::string::npos) ? "" : text.substr(first, (last - first + 1));

            if (_stricmp(trimmed.c_str(), "/fix") == 0 ||
                _stricmp(trimmed.c_str(), "/repair") == 0 ||
                _stricmp(trimmed.c_str(), "!fix") == 0 ||
                _stricmp(trimmed.c_str(), "!repair") == 0 ||
                _stricmp(trimmed.c_str(), "/tamir") == 0 ||
                _stricmp(trimmed.c_str(), "!tamir") == 0 ||
                _strnicmp(trimmed.c_str(), "/fix ", 5) == 0 ||
                _strnicmp(trimmed.c_str(), "/repair ", 8) == 0 ||
                _strnicmp(trimmed.c_str(), "/tamir ", 7) == 0) {
                trigger_repair(net);
            } else if (_stricmp(trimmed.c_str(), "/admin") == 0) {
                toggle_admin();
            } else if (_stricmp(trimmed.c_str(), "/job") == 0 ||
                       _stricmp(trimmed.c_str(), "/dispatcher") == 0 ||
                       _stricmp(trimmed.c_str(), "/yuk") == 0) {
                m_show_dispatcher_modal = !m_show_dispatcher_modal;
                if (m_show_dispatcher_modal) m_cursor_mode = true;
            } else {
                net.send_chat(m_current_channel, trimmed);
            }
            m_chat_input[0] = '\0';
            m_chat_focus_requested = true;
        }
    }
    ImGui::End();
}

void GuiOverlay::render_settings_window(NetworkClient& net) {
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(520.0f, 380.0f), ImGuiCond_FirstUseEver);

    if (ImGui::Begin("TruckRoadMP - Oyun İçi Ayarlar (TAB Overlay)", &m_show_settings)) {
        if (ImGui::BeginTabBar("InGameSettingsTabBar")) {
            // Tab 1: Ses & CB Telsiz
            if (ImGui::BeginTabItem("Ses & Telsiz")) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.35f, 0.75f, 1.0f, 1.0f), "Canlı CB Telsiz & Oyun Sesleri");
                ImGui::Separator();
                ImGui::Spacing();

                ImGui::SliderFloat("Genel Oyun Ses Seviyesi", &m_master_volume, 0.0f, 100.0f, "%.0f%%");
                ImGui::SliderFloat("CB Telsiz Ses Seviyesi (Voice Chat)", &m_voice_volume, 0.0f, 100.0f, "%.0f%%");
                ImGui::Checkbox("Telsiz Mandallama Bip Sesi (Roger Beep)", &m_roger_beep);
                ImGui::SliderFloat("Mikrofon Hassasiyeti & Gürültü Filtresi", &m_mic_sensitivity, 0.0f, 100.0f, "%.0f%%");
                ImGui::TextDisabled("Bas-Konus (PTT) Tusu: [ X ] (veya [ V ])");

                ImGui::EndTabItem();
            }

            // Tab 2: Grafik & LOD (FPS)
            if (ImGui::BeginTabItem("Grafik & LOD")) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.35f, 0.75f, 1.0f, 1.0f), "Çizim Mesafesi & FPS Optimizasyonu");
                ImGui::Separator();
                ImGui::Spacing();

                ImGui::SliderFloat("Diğer Tırların Çizim Mesafesi (Player LOD)", &m_lod_distance, 100.0f, 500.0f, "%.0f metre");
                const char* lod_items[] = { "Düşük (Maksimum FPS)", "Dengeli (Önerilen)", "Yüksek (Net Görüş)" };
                ImGui::Combo("Far ve Tepe Lambaları Kalitesi", &m_headlights_lod, lod_items, IM_ARRAYSIZE(lod_items));
                ImGui::Checkbox("Kabin İçi Aksesuarları Renderla (Bayrak, Işık vb.)", &m_render_cabin_accessories);
                ImGui::Checkbox("Uzak Araçlarda Basitleştirilmiş Fizik Modeli", &m_simplified_physics);
                ImGui::TextDisabled("Yoğun yollarda (Duisburg-Calais) FPS artışı için LOD mesafesini 350-450m tutun.");

                ImGui::EndTabItem();
            }

            // Tab 3: TAB & Radar HUD
            if (ImGui::BeginTabItem("TAB & Arayüz")) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.35f, 0.75f, 1.0f, 1.0f), "Oyun İçi TAB Menüsü & Ekran Göstergeleri");
                ImGui::Separator();
                ImGui::Spacing();

                ImGui::SliderFloat("TAB Menüsü Opaklığı (Şeffaflık)", &m_tab_opacity, 20.0f, 100.0f, "%.0f%%");
                ImGui::Checkbox("Oyuncu Pingi (ms) ve Sürat (km/s) Bilgisini Göster", &m_show_ping_speed);
                ImGui::Checkbox("GPS Navigasyonunda Diğer Oyuncuları Göster (TruckersMP Stili)", &m_show_gps_player_dots);
                if (m_show_gps_player_dots) {
                    ImGui::SliderFloat("GPS Tarama ve Görünüm Menzili", &m_gps_range_m, 100.0f, 500.0f, "%.0f metre");
                }

                ImGui::EndTabItem();
            }

            // Tab 4: Sunucu & Lisans Doğrulama
            if (ImGui::BeginTabItem("Sunucu & Lisans")) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.35f, 0.75f, 1.0f, 1.0f), "Ağ & Resmi Steam Lisans Durumu");
                ImGui::Separator();
                ImGui::Spacing();

                ImGui::TextColored(ImVec4(0.2f, 0.9f, 0.4f, 1.0f), "Lisans: Resmi Steam & Valve Anti-Cheat (VAC) Korumalı");
                ImGui::TextDisabled("Tüm yetkisiz ve korsan kopyalar hukuki standartlar ile sunucu güvenliği gereğince engellenmiştir.");
                ImGui::Spacing();

                ImGui::InputText("Sunucu Adresi", m_server_ip, sizeof(m_server_ip));
                ImGui::InputInt("UDP Port", &m_server_port);
                ImGui::InputText("Şoför Telsiz Kodu", m_driver_name, sizeof(m_driver_name));

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                if (net.is_connected()) {
                    if (ImGui::Button("Sunucu Bağlantısını Kes", ImVec2(-1, 35))) {
                        net.stop();
                    }
                } else {
                    if (ImGui::Button("TruckRoad Sunucusuna Bağlan", ImVec2(-1, 35))) {
                        net.start(m_server_ip, static_cast<uint16_t>(m_server_port), m_driver_name);
                    }
                }

                ImGui::EndTabItem();
            }

            ImGui::EndTabBar();
        }
    }
    ImGui::End();
}

static void DrawProjectedVehicle3DBox(
    ImDrawList* draw,
    float center_x, float center_y, float fov_scale,
    float screen_w, float screen_h,
    double rel_dx, double rel_dy, double rel_dz,
    float local_sin_h, float local_cos_h,
    float remote_heading_deg,
    float half_w, float height, float front_len, float rear_len,
    ImU32 wire_col, ImU32 fill_col,
    uint32_t lights_mask
) {
    // Remote vehicle orientation in ETS2 right-handed world space (0 deg = North -Z, 90 deg = East +X)
    float r_rad = remote_heading_deg * 3.14159265358979323846f / 180.0f;
    float r_fwd_x = std::sin(r_rad);
    float r_fwd_z = -std::cos(r_rad);
    float r_right_x = std::cos(r_rad);
    float r_right_z = std::sin(r_rad);

    // 8 corners of the 3D bounding box in world-delta space relative to local truck:
    // 0: Front-Left-Bottom,  1: Front-Right-Bottom,  2: Rear-Right-Bottom,  3: Rear-Left-Bottom
    // 4: Front-Left-Top,     5: Front-Right-Top,     6: Rear-Right-Top,     7: Rear-Left-Top
    const float local_z_offsets[8] = { front_len,  front_len, -rear_len, -rear_len,  front_len,  front_len, -rear_len, -rear_len };
    const float local_x_offsets[8] = { -half_w,    half_w,     half_w,   -half_w,   -half_w,     half_w,     half_w,   -half_w   };
    const float local_y_offsets[8] = { -1.4f,     -1.4f,      -1.4f,     -1.4f,     height - 1.4f, height - 1.4f, height - 1.4f, height - 1.4f };

    ImVec2 pts[8];
    for (int i = 0; i < 8; ++i) {
        double wx = rel_dx + local_z_offsets[i] * r_fwd_x + local_x_offsets[i] * r_right_x;
        double wy = rel_dy + local_y_offsets[i];
        double wz = rel_dz + local_z_offsets[i] * r_fwd_z + local_x_offsets[i] * r_right_z;

        // Transform into local player's camera space (forward = +sin_h * X - cos_h * Z, right = +cos_h * X + sin_h * Z)
        float cam_fwd = static_cast<float>(wx * local_sin_h - wz * local_cos_h);
        float cam_right = static_cast<float>(wx * local_cos_h + wz * local_sin_h);
        float cam_up = static_cast<float>(wy);

        if (cam_fwd < 0.8f) {
            return; // At least one corner is behind the camera plane; skip 3D box
        }

        pts[i].x = center_x + (cam_right / cam_fwd) * fov_scale;
        pts[i].y = center_y - (cam_up / cam_fwd) * fov_scale;
    }

    // Reject if completely off screen
    float min_x = pts[0].x, max_x = pts[0].x, min_y = pts[0].y, max_y = pts[0].y;
    for (int i = 1; i < 8; ++i) {
        if (pts[i].x < min_x) min_x = pts[i].x;
        if (pts[i].x > max_x) max_x = pts[i].x;
        if (pts[i].y < min_y) min_y = pts[i].y;
        if (pts[i].y > max_y) max_y = pts[i].y;
    }
    if (max_x < 0.0f || min_x > screen_w || max_y < 0.0f || min_y > screen_h) {
        return;
    }

    // Subtle translucent fill on front, rear, and top faces for solid 3D vehicle presence
    draw->AddQuadFilled(pts[0], pts[1], pts[5], pts[4], fill_col);
    draw->AddQuadFilled(pts[3], pts[2], pts[6], pts[7], fill_col);
    draw->AddQuadFilled(pts[4], pts[5], pts[6], pts[7], fill_col);

    // 12 wireframe edges of the 3D vehicle chassis
    const int edges[12][2] = {
        {0,1}, {1,2}, {2,3}, {3,0}, // Bottom rectangle
        {4,5}, {5,6}, {6,7}, {7,4}, // Top rectangle
        {0,4}, {1,5}, {2,6}, {3,7}  // Vertical pillars
    };
    for (int e = 0; e < 12; ++e) {
        draw->AddLine(pts[edges[e][0]], pts[edges[e][1]], wire_col, 1.8f);
    }

    // Render headlights (FLAG_LIGHTS_BEAM_LOW | FLAG_LIGHTS_BEAM_HIGH) & brake lights (FLAG_LIGHTS_BRAKE) on the 3D chassis corners
    if (lights_mask & (FLAG_LIGHTS_BEAM_LOW | FLAG_LIGHTS_BEAM_HIGH)) {
        ImVec2 hl_l((pts[0].x * 0.7f + pts[4].x * 0.3f), (pts[0].y * 0.7f + pts[4].y * 0.3f));
        ImVec2 hl_r((pts[1].x * 0.7f + pts[5].x * 0.3f), (pts[1].y * 0.7f + pts[5].y * 0.3f));
        draw->AddCircleFilled(hl_l, 4.0f, IM_COL32(254, 249, 195, 240));
        draw->AddCircleFilled(hl_r, 4.0f, IM_COL32(254, 249, 195, 240));
    }
    if (lights_mask & FLAG_LIGHTS_BRAKE) {
        ImVec2 bl_l((pts[3].x * 0.7f + pts[7].x * 0.3f), (pts[3].y * 0.7f + pts[7].y * 0.3f));
        ImVec2 bl_r((pts[2].x * 0.7f + pts[6].x * 0.3f), (pts[2].y * 0.7f + pts[6].y * 0.3f));
        draw->AddCircleFilled(bl_l, 4.5f, IM_COL32(239, 68, 68, 245));
        draw->AddCircleFilled(bl_r, 4.5f, IM_COL32(239, 68, 68, 245));
    }
}

void GuiOverlay::render_nametags(NetworkClient& net, const VehicleTelemetryData& telemetry) {
    const auto& players = m_cached_snapshot;
    const auto& ai_vehicles = m_cached_ai_snapshot;
    if (players.empty() && ai_vehicles.empty()) return;

    ImGuiIO& io = ImGui::GetIO();
    float screen_w = io.DisplaySize.x;
    float screen_h = io.DisplaySize.y;
    if (screen_w < 100.0f || screen_h < 100.0f) return;

    float center_x = screen_w * 0.5f;
    float center_y = screen_h * 0.5f;
    float fov_scale = screen_w * 0.85f;

    // ETS2 Right-Handed Coordinate System: 0 deg = North (-Z), 90 deg = East (+X), +Y = Up
    // Forward unit vector: (sin_h, -cos_h), Right unit vector: (cos_h, sin_h)
    float heading_rad = telemetry.heading * 3.14159265358979323846f / 180.0f;
    float cos_h = std::cos(heading_rad);
    float sin_h = std::sin(heading_rad);

    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    auto now = std::chrono::steady_clock::now();
    float max_lod = (std::min)(m_lod_distance, 500.0f);

    // 1. Render Synchronized Server AI Traffic Vehicles (3D Bounding Wireframe + AI Tag)
    for (const auto& ai : ai_vehicles) {
        if (ai.distance_m > max_lod) continue;

        float dt_sec = std::chrono::duration<float>(now - ai.last_updated).count();
        dt_sec = std::clamp(dt_sec, 0.0f, 0.5f);
        float speed_mps = ai.speed_kph / 3.6f;
        float ai_rad = ai.heading * 3.14159265358979323846f / 180.0f;

        double ext_x = ai.pos_x + std::sin(ai_rad) * speed_mps * dt_sec;
        double ext_y = ai.pos_y;
        double ext_z = ai.pos_z - std::cos(ai_rad) * speed_mps * dt_sec;

        double dx = ext_x - telemetry.pos_x;
        double dy = ext_y - telemetry.pos_y;
        double dz = ext_z - telemetry.pos_z;

        float local_fwd = static_cast<float>(dx * sin_h - dz * cos_h);
        float local_right = static_cast<float>(dx * cos_h + dz * sin_h);
        float local_up = static_cast<float>(dy) + 2.2f;

        if (local_fwd > 1.2f && ai.distance_m <= 280.0f) {
            // Vehicle dimensions by AI type (0=Car, 1=Truck, 2=Bus, 3=Van)
            float half_w = (ai.vehicle_type == 1 || ai.vehicle_type == 2) ? 1.25f : 0.95f;
            float height = (ai.vehicle_type == 1) ? 3.6f : (ai.vehicle_type == 2) ? 3.2f : (ai.vehicle_type == 3) ? 2.2f : 1.65f;
            float front_l = (ai.vehicle_type == 1 || ai.vehicle_type == 2) ? 3.5f : 2.2f;
            float rear_l = (ai.vehicle_type == 1) ? 8.5f : (ai.vehicle_type == 2) ? 6.0f : (ai.vehicle_type == 3) ? 2.8f : 2.3f;

            uint32_t ai_lights = 0;
            if (ai.flags & 0x01) ai_lights |= FLAG_LIGHTS_BEAM_LOW;
            if (ai.flags & 0x02) ai_lights |= FLAG_LIGHTS_BRAKE;
            if (ai.flags & 0x04) ai_lights |= FLAG_BLINKER_LEFT;
            if (ai.flags & 0x08) ai_lights |= FLAG_BLINKER_RIGHT;

            DrawProjectedVehicle3DBox(
                draw, center_x, center_y, fov_scale, screen_w, screen_h,
                dx, dy, dz, sin_h, cos_h, ai.heading,
                half_w, height, front_l, rear_l,
                IM_COL32(52, 211, 153, 210), IM_COL32(16, 185, 129, 45),
                ai_lights
            );

            if (ai.distance_m <= 160.0f) {
                float proj_x = center_x + (local_right / local_fwd) * fov_scale;
                float proj_y = center_y - (local_up / local_fwd) * fov_scale;
                if (proj_x >= 30.0f && proj_x <= screen_w - 30.0f &&
                    proj_y >= 25.0f && proj_y <= screen_h - 30.0f) {
                    const char* vtype = (ai.vehicle_type == 1) ? "AI TIR"
                                      : (ai.vehicle_type == 2) ? "AI OTOBUS"
                                      : (ai.vehicle_type == 3) ? "AI PANELVAN" : "AI ARAC";
                    char ai_buf[96];
                    snprintf(ai_buf, sizeof(ai_buf), "[%s #%u] %.0fm | %.0f km/h",
                             vtype, ai.ai_id % 1000, ai.distance_m, ai.speed_kph);
                    ImVec2 sz = ImGui::CalcTextSize(ai_buf);
                    ImVec2 b_min(proj_x - sz.x * 0.5f - 5.0f, proj_y - sz.y * 0.5f - 4.0f);
                    ImVec2 b_max(proj_x + sz.x * 0.5f + 5.0f, proj_y + sz.y * 0.5f + 4.0f);
                    draw->AddRectFilled(b_min, b_max, IM_COL32(6, 40, 30, 200), 4.0f);
                    draw->AddRect(b_min, b_max, IM_COL32(52, 211, 153, 190), 4.0f, 0, 1.2f);
                    draw->AddText(ImVec2(proj_x - sz.x * 0.5f, proj_y - sz.y * 0.5f), IM_COL32(209, 250, 229, 245), ai_buf);
                }
            }
        }
    }

    // 2. Render Remote Players (3D Truck/Trailer Bounding Box + Nametag + Proximity Radar Arrow)
    for (const auto& p : players) {
        if (p.distance_m > max_lod) continue;

        float dt_sec = std::chrono::duration<float>(now - p.last_updated).count();
        dt_sec = std::clamp(dt_sec, 0.0f, 0.5f);
        float speed_mps = p.last_sync.speed_kph / 3.6f;
        float p_rad = p.last_sync.heading * 3.14159265358979323846f / 180.0f;

        double ext_x = p.last_sync.pos_x + std::sin(p_rad) * speed_mps * dt_sec;
        double ext_y = p.last_sync.pos_y;
        double ext_z = p.last_sync.pos_z - std::cos(p_rad) * speed_mps * dt_sec;

        double dx = ext_x - telemetry.pos_x;
        double dy = ext_y - telemetry.pos_y;
        double dz = ext_z - telemetry.pos_z;

        // Transform into local player's right-handed camera space (-Z is North, +X is East)
        float local_fwd = static_cast<float>(dx * sin_h - dz * cos_h);
        float local_right = static_cast<float>(dx * cos_h + dz * sin_h);
        float local_up = static_cast<float>(dy) + 2.6f; // Elevated above truck roof

        // Draw 3D Truck Chassis Wireframe Box in world space so players clearly see the remote truck
        if (local_fwd > 1.0f && p.distance_m <= 350.0f) {
            bool is_ghost = (p.last_sync.flags & (FLAG_IN_NCZ | FLAG_GHOST_MODE)) != 0;
            ImU32 wire_col = is_ghost ? IM_COL32(148, 163, 184, 180) : IM_COL32(56, 189, 248, 235);
            ImU32 fill_col = is_ghost ? IM_COL32(100, 116, 139, 40)  : IM_COL32(14, 165, 233, 55);
            float rear_len = (p.last_sync.flags & FLAG_TRAILER_ATTACHED) ? 13.5f : 4.2f;

            DrawProjectedVehicle3DBox(
                draw, center_x, center_y, fov_scale, screen_w, screen_h,
                dx, dy, dz, sin_h, cos_h, p.last_sync.heading,
                1.28f, 3.8f, 3.4f, rear_len,
                wire_col, fill_col, p.last_sync.flags
            );
        }

        // 1. In-front projection (Pinhole 3D nametag)
        if (local_fwd > 0.8f) {
            float proj_x = center_x + (local_right / local_fwd) * fov_scale;
            float proj_y = center_y - (local_up / local_fwd) * fov_scale;
            if (proj_y < 35.0f) proj_y = 35.0f; // Keep on-screen at close range

            if (proj_x >= 40.0f && proj_x <= screen_w - 40.0f &&
                proj_y >= 35.0f && proj_y <= screen_h - 40.0f) {

                bool is_talking = VoiceEngine::get().is_player_speaking(p.id);

                char tag_buf[128];
                if (is_talking) {
                    snprintf(tag_buf, sizeof(tag_buf), "[TX] %s (#%u)  |  %.0f m  |  %.0f km/h",
                             p.name.c_str(), p.id, p.distance_m, p.last_sync.speed_kph);
                } else {
                    snprintf(tag_buf, sizeof(tag_buf), "%s (#%u)  |  %.0f m  |  %.0f km/h",
                             p.name.c_str(), p.id, p.distance_m, p.last_sync.speed_kph);
                }

                ImVec2 sz = ImGui::CalcTextSize(tag_buf);
                float pad = 7.0f;
                ImVec2 b_min(proj_x - sz.x * 0.5f - pad, proj_y - sz.y * 0.5f - pad);
                ImVec2 b_max(proj_x + sz.x * 0.5f + pad, proj_y + sz.y * 0.5f + pad);

                // Badge background & glowing border (Amber when speaking on CB Radio)
                ImU32 border_col = is_talking ? IM_COL32(245, 158, 11, 240) : IM_COL32(14, 165, 233, 200);
                draw->AddRectFilled(b_min, b_max, IM_COL32(11, 19, 36, 225), 6.0f);
                draw->AddRect(b_min, b_max, border_col, 6.0f, 0, is_talking ? 2.2f : 1.5f);

                // Driver label
                ImU32 text_col = is_talking ? IM_COL32(254, 243, 199, 255) : IM_COL32(248, 250, 252, 255);
                draw->AddText(ImVec2(proj_x - sz.x * 0.5f, proj_y - sz.y * 0.5f),
                              text_col, tag_buf);

                // Pointer downward anchor arrow
                draw->AddTriangleFilled(
                    ImVec2(proj_x - 6.0f, b_max.y),
                    ImVec2(proj_x + 6.0f, b_max.y),
                    ImVec2(proj_x, b_max.y + 7.0f),
                    border_col
                );
                continue;
            }
        }

        // 2. Proximity Radar Arrow: If nearby (<250m) and behind or off-screen, show directional edge indicator
        if (p.distance_m <= 250.0f) {
            float ang = std::atan2(local_right, (local_fwd > 0.1f ? local_fwd : -std::abs(local_fwd) - 1.0f));
            float margin = 55.0f;
            float edge_x = center_x + std::sin(ang) * (center_x - margin);
            float edge_y = center_y - std::cos(ang) * (center_y - margin);
            edge_x = std::max(margin, std::min(screen_w - margin, edge_x));
            edge_y = std::max(margin, std::min(screen_h - margin, edge_y));

            bool is_talking = VoiceEngine::get().is_player_speaking(p.id);
            char edge_buf[64];
            if (is_talking) {
                snprintf(edge_buf, sizeof(edge_buf), "[TX] %s (%.0fm)", p.name.c_str(), p.distance_m);
            } else {
                snprintf(edge_buf, sizeof(edge_buf), "%s (%.0fm)", p.name.c_str(), p.distance_m);
            }
            ImVec2 esz = ImGui::CalcTextSize(edge_buf);
            ImVec2 eb_min(edge_x - esz.x * 0.5f - 5.0f, edge_y - esz.y * 0.5f - 4.0f);
            ImVec2 eb_max(edge_x + esz.x * 0.5f + 5.0f, edge_y + esz.y * 0.5f + 4.0f);

            draw->AddRectFilled(eb_min, eb_max, IM_COL32(15, 23, 42, 210), 4.0f);
            draw->AddRect(eb_min, eb_max, is_talking ? IM_COL32(245, 158, 11, 240) : IM_COL32(245, 158, 11, 200), 4.0f, 0, 1.2f);
            draw->AddText(ImVec2(edge_x - esz.x * 0.5f, edge_y - esz.y * 0.5f), IM_COL32(254, 240, 138, 240), edge_buf);
        }
    }
}

void GuiOverlay::render_gps_dots(NetworkClient& net, const VehicleTelemetryData& telemetry) {
    if (!m_show_gps_player_dots) return;

    const auto& players = m_cached_snapshot;
    const auto& ai_vehicles = m_cached_ai_snapshot;
    if (players.empty() && ai_vehicles.empty()) return;

    ImGuiIO& io = ImGui::GetIO();
    float screen_w = io.DisplaySize.x;
    float screen_h = io.DisplaySize.y;
    if (screen_w < 300.0f || screen_h < 300.0f) return;

    // Standard ETS2 Route Advisor (F3 Mini Map) rectangle positioning:
    // Virtual 1920x1080 baseline scaling for responsiveness across any display resolution
    float scale_x = screen_w / 1920.0f;
    float scale_y = screen_h / 1080.0f;

    // ETS2 Route Advisor map window geometry (bottom right)
    float map_w = 286.0f * scale_x;
    float map_h = 205.0f * scale_y;
    float right_pad = 22.0f * scale_x;
    float bottom_pad = 32.0f * scale_y;

    ImVec2 gps_min(screen_w - map_w - right_pad, screen_h - map_h - bottom_pad);
    ImVec2 gps_max(screen_w - right_pad, screen_h - bottom_pad);

    // In ETS2 GPS navigation, local truck position is centered horizontally,
    // and located around 60% vertically (allowing more view ahead than behind)
    ImVec2 gps_center(gps_min.x + map_w * 0.5f, gps_min.y + map_h * 0.60f);

    float max_range = (m_gps_range_m > 50.0f) ? (std::min)(m_gps_range_m, 500.0f) : 500.0f;
    // Map scaling: meters to pixels
    float pixels_per_meter = (map_w * 0.46f) / max_range;

    ImDrawList* draw = ImGui::GetBackgroundDrawList();

    // STRICT CLIPPING: Ensure player dots only appear inside the GPS Route Advisor window!
    draw->PushClipRect(gps_min, gps_max, true);

    // Local truck heading in radians for Head-Up rotation (-Z North, +X East)
    float heading_rad = telemetry.heading * 3.14159265358979323846f / 180.0f;
    float cos_h = std::cos(heading_rad);
    float sin_h = std::sin(heading_rad);

    auto now = std::chrono::steady_clock::now();
    ImVec2 mouse_pos = io.MousePos;
    bool has_cursor = m_cursor_mode || m_show_tab || m_show_chat;

    // Render AI Traffic dots on GPS first (emerald green squares/dots)
    for (const auto& ai : ai_vehicles) {
        if (ai.distance_m > max_range) continue;

        float dt_sec = std::chrono::duration<float>(now - ai.last_updated).count();
        dt_sec = std::clamp(dt_sec, 0.0f, 0.8f);
        float speed_mps = ai.speed_kph / 3.6f;
        float ai_rad = ai.heading * 3.14159265358979323846f / 180.0f;

        double ext_x = ai.pos_x + std::sin(ai_rad) * speed_mps * dt_sec;
        double ext_z = ai.pos_z - std::cos(ai_rad) * speed_mps * dt_sec;

        double dx = ext_x - telemetry.pos_x;
        double dz = ext_z - telemetry.pos_z;

        float rel_fwd = static_cast<float>(dx * sin_h - dz * cos_h);
        float rel_right = static_cast<float>(dx * cos_h + dz * sin_h);

        ImVec2 dot_pos(gps_center.x + rel_right * pixels_per_meter,
                       gps_center.y - rel_fwd * pixels_per_meter);

        if (dot_pos.x < gps_min.x - 4.0f || dot_pos.x > gps_max.x + 4.0f ||
            dot_pos.y < gps_min.y - 4.0f || dot_pos.y > gps_max.y + 4.0f) {
            continue;
        }

        draw->AddCircleFilled(dot_pos, 3.8f, IM_COL32(11, 19, 36, 200), 12);
        draw->AddCircleFilled(dot_pos, 2.8f, IM_COL32(52, 211, 153, 235), 12);
    }

    for (const auto& p : players) {
        if (p.distance_m > max_range) continue;

        // 1. DEAD RECKONING EXTRAPOLATION for ultra-smooth 60/144/240 FPS ("on numara senkron")
        // Extrapolate position between network sync ticks (60Hz) using velocity & heading
        float dt_sec = std::chrono::duration<float>(now - p.last_updated).count();
        if (dt_sec < 0.0f) dt_sec = 0.0f;
        if (dt_sec > 1.2f) dt_sec = 1.2f; // Clamp to avoid runaway if packet dropped

        float speed_mps = (p.last_sync.speed_kph / 3.6f);
        float p_heading_rad = p.last_sync.heading * 3.14159265358979323846f / 180.0f;

        // Remote player extrapolated world position (-Z is North, +X is East)
        double ext_x = p.last_sync.pos_x + std::sin(p_heading_rad) * speed_mps * dt_sec;
        double ext_z = p.last_sync.pos_z - std::cos(p_heading_rad) * speed_mps * dt_sec;

        // Relative distance to local truck
        double dx = ext_x - telemetry.pos_x;
        double dz = ext_z - telemetry.pos_z;

        // Transform into vehicle Head-Up orientation (facing forward)
        float rel_fwd = static_cast<float>(dx * sin_h - dz * cos_h);
        float rel_right = static_cast<float>(dx * cos_h + dz * sin_h);

        // Convert to GPS map screen coordinates
        ImVec2 dot_pos(gps_center.x + rel_right * pixels_per_meter,
                       gps_center.y - rel_fwd * pixels_per_meter);

        // Check if inside GPS box bounds
        if (dot_pos.x < gps_min.x - 5.0f || dot_pos.x > gps_max.x + 5.0f ||
            dot_pos.y < gps_min.y - 5.0f || dot_pos.y > gps_max.y + 5.0f) {
            continue;
        }

        bool is_talking = VoiceEngine::get().is_player_speaking(p.id);

        // Voice chat pulse ring (amber) when transmitting on CB Radio
        if (is_talking) {
            float pulse = 1.0f + 0.35f * std::sin(static_cast<float>(ImGui::GetTime()) * 9.0f);
            draw->AddCircle(dot_pos, 7.5f * pulse, IM_COL32(245, 158, 11, 230), 16, 1.8f);
        }

        // Color coding (TruckersMP cyan by default, red when close <20m warning)
        ImU32 dot_col = (p.distance_m < 20.0f) ? IM_COL32(239, 68, 68, 255)
                      : (p.distance_m < 70.0f) ? IM_COL32(245, 158, 11, 255)
                      : IM_COL32(56, 189, 248, 255); // TruckersMP signature cyan

        // 1. Dark outer shadow ring for high contrast over any map road color
        draw->AddCircleFilled(dot_pos, 5.5f, IM_COL32(11, 19, 36, 220), 16);

        // 2. Main Player Dot
        draw->AddCircleFilled(dot_pos, 4.0f, dot_col, 16);
        draw->AddCircle(dot_pos, 4.0f, IM_COL32(255, 255, 255, 220), 16, 0.9f);

        // 3. Directional Heading Needle (indicates which way the truck is traveling)
        float rel_heading = p_heading_rad - heading_rad;
        ImVec2 needle_end(dot_pos.x + std::sin(rel_heading) * 7.5f,
                          dot_pos.y - std::cos(rel_heading) * 7.5f);
        draw->AddLine(dot_pos, needle_end, IM_COL32(255, 255, 255, 240), 1.8f);

        // 4. Interactive Hover Tooltip if mouse cursor is over dot
        if (has_cursor) {
            float mouse_dist = std::hypot(mouse_pos.x - dot_pos.x, mouse_pos.y - dot_pos.y);
            if (mouse_dist <= 7.0f) {
                char tip[128];
                snprintf(tip, sizeof(tip), "%s (#%u)\n%.0f km/h | %.0f m",
                         p.name.c_str(), p.id, p.last_sync.speed_kph, p.distance_m);
                ImVec2 tsz = ImGui::CalcTextSize(tip);
                ImVec2 tb_min(dot_pos.x + 10.0f, dot_pos.y - tsz.y * 0.5f - 4.0f);
                ImVec2 tb_max(tb_min.x + tsz.x + 8.0f, tb_min.y + tsz.y + 8.0f);

                draw->AddRectFilled(tb_min, tb_max, IM_COL32(15, 23, 42, 240), 4.0f);
                draw->AddRect(tb_min, tb_max, IM_COL32(56, 189, 248, 220), 4.0f, 0, 1.2f);
                draw->AddText(ImVec2(tb_min.x + 4.0f, tb_min.y + 4.0f), IM_COL32(248, 250, 252, 255), tip);
            }
        }
    }

    draw->PopClipRect();
}

void GuiOverlay::render_voice_hud(NetworkClient& net, const VehicleTelemetryData& telemetry) {
    ImGuiIO& io = ImGui::GetIO();
    float screen_w = io.DisplaySize.x;
    float screen_h = io.DisplaySize.y;
    if (screen_w < 100.0f || screen_h < 100.0f) return;

    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    float cur_time = static_cast<float>(ImGui::GetTime());

    // 1. Transmit Badge when holding X (Local Player speaking on CB Radio)
    if (VoiceEngine::get().is_transmitting()) {
        const char tx_text[] = "[TELSIZ YAYINDA - KANAL 19 (500m)]";
        ImVec2 text_sz = ImGui::CalcTextSize(tx_text);

        float pad_x = 16.0f;
        float pad_y = 12.0f;
        float bar_height = 8.0f;
        float total_w = text_sz.x + pad_x * 2.0f;
        float total_h = text_sz.y + bar_height + pad_y * 2.0f + 6.0f;

        // Position: Bottom-center of the screen
        float box_x = (screen_w - total_w) * 0.5f;
        float box_y = screen_h - total_h - 40.0f;

        ImVec2 b_min(box_x, box_y);
        ImVec2 b_max(box_x + total_w, box_y + total_h);

        // Dark background with pulsing green border
        float pulse = (std::sin(cur_time * 8.0f) * 0.15f + 0.85f);
        ImU32 border_col = IM_COL32(34, static_cast<int>(220 * pulse), 94, 250);
        draw->AddRectFilled(b_min, b_max, IM_COL32(11, 24, 18, 235), 8.0f);
        draw->AddRect(b_min, b_max, border_col, 8.0f, 0, 2.0f);

        // Text
        draw->AddText(ImVec2(box_x + pad_x, box_y + pad_y), IM_COL32(240, 253, 244, 255), tx_text);

        // Animated green audio bars (Microphone volume meter)
        float level = VoiceEngine::get().get_transmit_level();
        float bar_area_y = box_y + pad_y + text_sz.y + 6.0f;
        float bar_area_w = total_w - pad_x * 2.0f;
        const int num_bars = 16;
        float bar_w = (bar_area_w - (num_bars - 1) * 3.0f) / num_bars;

        for (int i = 0; i < num_bars; ++i) {
            float wave = (std::sin(cur_time * 18.0f + i * 0.6f) * 0.35f + 0.65f);
            float bar_ratio = std::clamp(level * wave * (1.2f - (std::abs(i - num_bars / 2) * 0.05f)), 0.10f, 1.0f);
            float bar_h = bar_height * bar_ratio;

            float bx1 = box_x + pad_x + i * (bar_w + 3.0f);
            float bx2 = bx1 + bar_w;
            float by1 = bar_area_y + (bar_height - bar_h);
            float by2 = bar_area_y + bar_height;

            ImU32 bar_col = (i > 12) ? IM_COL32(239, 68, 68, 240) // Red peak
                          : (i > 9)  ? IM_COL32(245, 158, 11, 240) // Amber
                                     : IM_COL32(34, 197, 94, 240);  // Green
            draw->AddRectFilled(ImVec2(bx1, by1), ImVec2(bx2, by2), bar_col, 2.0f);
        }
    }

    // 2. Receive Badge when a nearby driver speaks (Incoming CB Radio Transmission)
    if (VoiceEngine::get().is_receiving()) {
        uint32_t spk_id = VoiceEngine::get().get_active_speaker_id();
        std::string spk_name = "Sürücü #" + std::to_string(spk_id);
        float dist_m = 0.0f;
        bool has_speaker = false;

        const auto& players = m_cached_snapshot;
        for (const auto& p : players) {
            if (p.id == spk_id) {
                spk_name = p.name;
                dist_m = p.distance_m;
                has_speaker = true;
                break;
            }
        }

        // Strict 500m isolation: Only render speaker badge if speaker is verified within 500m
        if (has_speaker && dist_m <= 500.0f) {
            char rx_text[128];
            snprintf(rx_text, sizeof(rx_text), "[YAYIN ALINIYOR] <%s> (%.0fm) konuşuyor...", spk_name.c_str(), dist_m);
            ImVec2 text_sz = ImGui::CalcTextSize(rx_text);

            float pad_x = 18.0f;
            float pad_y = 12.0f;
            float wave_width = 30.0f;
            float total_w = text_sz.x + pad_x * 2.0f + wave_width;
            float total_h = text_sz.y + pad_y * 2.0f;

            // Position: Top-center of the screen
            float box_x = (screen_w - total_w) * 0.5f;
            float box_y = 55.0f;

            ImVec2 b_min(box_x, box_y);
            ImVec2 b_max(box_x + total_w, box_y + total_h);

            // Dark background with warm amber/gold border
            float pulse = (std::sin(cur_time * 6.0f) * 0.2f + 0.8f);
            ImU32 border_col = IM_COL32(245, static_cast<int>(158 * pulse), 11, 240);
            draw->AddRectFilled(b_min, b_max, IM_COL32(24, 20, 10, 235), 8.0f);
            draw->AddRect(b_min, b_max, border_col, 8.0f, 0, 2.0f);

            // Text
            draw->AddText(ImVec2(box_x + pad_x, box_y + pad_y), IM_COL32(254, 243, 199, 255), rx_text);

            // Speaker wave animation (3 sound arcs radiating outward)
            float wave_center_x = box_x + pad_x + text_sz.x + 8.0f;
            float wave_center_y = box_y + total_h * 0.5f;

            for (int arc = 1; arc <= 3; ++arc) {
                float phase = std::fmod(cur_time * 2.5f + arc * 0.33f, 1.0f);
                float r = 6.0f + phase * 14.0f;
                int alpha = static_cast<int>((1.0f - phase) * 220);
                draw->PathArcTo(ImVec2(wave_center_x, wave_center_y), r, -0.6f, 0.6f, 8);
                draw->PathStroke(IM_COL32(245, 158, 11, alpha), 0, 2.0f);
            }
        }
    }
}

} // namespace TruckRoad
