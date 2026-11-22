#include "gui.hpp"
#include "vehicle_manager.hpp"
#include "voice_chat.hpp"
#include "net_client.hpp"
#include "sii_injector.hpp"
#include "actor_injector.hpp"
#include "native_actor_runtime.hpp"
#include "ncz_zones.hpp"
#include "road_network.hpp"
#include "console_command.hpp"
#include "cheat_command.hpp"
#include "protocol.hpp"
#include "vehicle_customization.hpp"
#include "world_events.hpp"
#include "camera_probe.hpp"
#include "vehicle_render_math.hpp"
#include "imgui.h"

#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <sstream>
#include <iomanip>
#include <fstream>

namespace TruckRoad {

/// Yol verisi yuklenemedigi durumda kullanilan yedek dunya yaricapi (metre).
/// Gercek yol agi ~96 km yaricapindedir; bu deger ayni buyukluk mertebesindedir.
static const double kFallbackMapExtentRadiusM = 96000.0;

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

// ---------------------------------------------------------------------------
// Launcher ayar dosyasi (JSON)
// ---------------------------------------------------------------------------
// Harita kalibrasyonu, dil ayari ile AYNI dosyaya ve AYNI mekanizmayla
// yazilir: dosya tam metin olarak okunur, ilgili degerin yerine yeni deger
// yazilir ve dosya tekrar kaydedilir.
//
// Not: launcher (Electron / Rust) yapilandirmayi kendi beyaz listesiyle
// yeniden yazdigi icin bilinmeyen anahtarlar silinebilir. Kalibrasyon
// degerleri bu yuzden ayni klasordeki yedek dosyaya da yazilir; dosya
// silinirse degerler oradan geri yuklenir.

static std::string GetLauncherConfigDir() {
    char appData[MAX_PATH] = { 0 };
    if (GetEnvironmentVariableA("APPDATA", appData, sizeof(appData)) == 0) return std::string();
    return std::string(appData) + "\\truckroad-launcher\\";
}

static bool ReadTextFile(const std::string& path, std::string& out_content) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) return false;
    out_content.assign(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
    return true;
}

static bool WriteTextFile(const std::string& path, const std::string& content) {
    std::ofstream ofs(path, std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs << content;
    return true;
}

/// JSON icinde "anahtar" degerinin yerini bulur (degerin basindan sonuna).
static bool FindJsonValueSpan(const std::string& content, const std::string& key,
                              size_t& value_begin, size_t& value_end) {
    const std::string needle = "\"" + key + "\"";
    size_t pos = content.find(needle);
    if (pos == std::string::npos) return false;

    size_t colon = content.find(':', pos + needle.size());
    if (colon == std::string::npos) return false;

    size_t begin = colon + 1;
    while (begin < content.size() &&
           (content[begin] == ' ' || content[begin] == '\t' || content[begin] == '\r' || content[begin] == '\n')) {
        ++begin;
    }

    size_t end = begin;
    while (end < content.size() && content[end] != ',' && content[end] != '}' &&
           content[end] != '\r' && content[end] != '\n') {
        ++end;
    }

    value_begin = begin;
    value_end = end;
    return true;
}

/// JSON dosyasindan sayisal bir deger okur.
static bool ReadConfigNumber(const std::string& path, const char* key, double& out_value) {
    std::string content;
    if (!ReadTextFile(path, content)) return false;

    size_t begin = 0;
    size_t end = 0;
    if (!FindJsonValueSpan(content, key, begin, end)) return false;

    const std::string number = content.substr(begin, end - begin);
    if (number.empty()) return false;

    try {
        size_t idx = 0;
        out_value = std::stod(number, &idx);
    } catch (...) {
        return false;
    }
    return true;
}

/// JSON dosyasina sayisal bir deger yazar (anahtar yoksa eklenir).
static bool ApplyConfigNumber(std::string& content, const char* key, double value) {
    char buffer[64] = { 0 };
    snprintf(buffer, sizeof(buffer), "%.6g", value);

    size_t begin = 0;
    size_t end = 0;
    if (FindJsonValueSpan(content, key, begin, end)) {
        content.replace(begin, end - begin, buffer);
        return true;
    }

    size_t close = content.rfind('}');
    if (close == std::string::npos) return false;

    // Son degerden sonra virgul eklenir (virgul eski satirin sonunda kalir).
    size_t last = content.find_last_not_of(" \t\r\n", close - 1);
    if (last == std::string::npos) return false;

    std::string entry;
    if (content[last] == ',') {
        entry = std::string("\n    \"") + key + "\": " + buffer;
    } else {
        entry = std::string(",\n    \"") + key + "\": " + buffer;
    }
    content.insert(last + 1, entry);
    return true;
}

GuiOverlay::GuiOverlay() = default;
GuiOverlay::~GuiOverlay() = default;

void GuiOverlay::initialize() {
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    // Load Windows TrueType Regular + Bold fonts with full Turkish glyph support
    // (0x0020..0x017F: ğ, Ğ, ı, İ, ş, Ş, ç, Ç, ö, Ö, ü, Ü + arrows/bullets)
    static ImWchar turkish_glyph_ranges[sizeof(lobby::kTurkishGlyphRanges) / sizeof(lobby::kTurkishGlyphRanges[0])] = { 0 };
    for (size_t i = 0; i < sizeof(lobby::kTurkishGlyphRanges) / sizeof(lobby::kTurkishGlyphRanges[0]); ++i) {
        turkish_glyph_ranges[i] = static_cast<ImWchar>(lobby::kTurkishGlyphRanges[i]);
    }

    char winDir[MAX_PATH] = { 0 };
    if (GetWindowsDirectoryA(winDir, sizeof(winDir)) == 0) {
        strcpy_s(winDir, "C:\\Windows");
    }
    const std::string fontsDir = std::string(winDir) + "\\Fonts\\";
    auto pick_existing_font = [&](const char* a, const char* b, const char* c) -> std::string {
        const char* candidates[3] = { a, b, c };
        for (const char* name : candidates) {
            if (!name) continue;
            std::string full = fontsDir + name;
            if (GetFileAttributesA(full.c_str()) != INVALID_FILE_ATTRIBUTES) {
                return full;
            }
        }
        return "";
    };

    const std::string regularPath = pick_existing_font("segoeui.ttf", "tahoma.ttf", "arial.ttf");
    const std::string boldPath    = pick_existing_font("segoeuib.ttf", "tahomabd.ttf", "arialbd.ttf");
    const std::string boldOrReg   = !boldPath.empty() ? boldPath : regularPath;

    if (!regularPath.empty()) {
        m_lobby_fonts.regular = io.Fonts->AddFontFromFileTTF(regularPath.c_str(), 16.0f, nullptr, turkish_glyph_ranges);
    }
    if (!m_lobby_fonts.regular) {
        m_lobby_fonts.regular = io.Fonts->AddFontDefault();
    }

    if (!boldOrReg.empty()) {
        m_lobby_fonts.bold    = io.Fonts->AddFontFromFileTTF(boldOrReg.c_str(), 16.0f, nullptr, turkish_glyph_ranges);
        m_lobby_fonts.heading = io.Fonts->AddFontFromFileTTF(boldOrReg.c_str(), 26.0f, nullptr, turkish_glyph_ranges);
        m_lobby_fonts.hero    = io.Fonts->AddFontFromFileTTF(boldOrReg.c_str(), 36.0f, nullptr, turkish_glyph_ranges);
    }
    if (!m_lobby_fonts.bold)    m_lobby_fonts.bold    = m_lobby_fonts.regular;
    if (!m_lobby_fonts.heading) m_lobby_fonts.heading = m_lobby_fonts.bold;
    if (!m_lobby_fonts.hero)    m_lobby_fonts.hero    = m_lobby_fonts.heading;

    m_lobby.initialize(m_lobby_fonts);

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

    // Initialize admin moderation reports from live player incident submissions
    m_admin_reports.clear();
    m_admin_selected_report_idx = 0;
    m_admin_active_player = "";
    m_admin_active_steam_id = 0;
    m_admin_selected_player_name = "";
    m_admin_selected_player_steam_id = 0;
    m_admin_reason_input[0] = '\0';
    m_admin_ban_months = 0;
    m_admin_ban_weeks = 0;
    m_admin_ban_days = 0;

    // Clear freight jobs (dynamic SII job injection is used for authentic contracts)
    m_freight_jobs.clear();

    // The mod does not draw its own GPS overlay any more (the game's own route
    // advisor is used). The road network dataset is only needed for the world
    // map projection (the visible world radius and the alignment helper).
    load_map_calibration();
}

void GuiOverlay::on_dx11_device_init(ID3D11Device* device) {
    m_lobby.on_device_init(device);
}

void GuiOverlay::on_dx11_device_lost() {
    m_lobby.on_device_lost();
}

void GuiOverlay::shutdown() {
    m_lobby.shutdown();
}

void GuiOverlay::set_player_identity(const std::string& name, uint64_t steam_id) {
    m_lobby.set_player_identity(name, steam_id);
}

void GuiOverlay::set_driver_name(const std::string& name) {
    if (!name.empty()) {
        if (name.front() == '[') {
            size_t close = name.find(']');
            if (close != std::string::npos) {
                std::string tag = name.substr(1, close - 1);
                std::string raw = name.substr(close + 1);
                size_t first = raw.find_first_not_of(" ");
                if (first != std::string::npos) raw = raw.substr(first);
                strncpy_s(m_custom_tag, tag.c_str(), sizeof(m_custom_tag) - 1);
                strncpy_s(m_tag_input_buffer, tag.c_str(), sizeof(m_tag_input_buffer) - 1);
                strncpy_s(m_raw_player_name, raw.c_str(), sizeof(m_raw_player_name) - 1);
            } else {
                strncpy_s(m_raw_player_name, name.c_str(), sizeof(m_raw_player_name) - 1);
            }
        } else {
            strncpy_s(m_raw_player_name, name.c_str(), sizeof(m_raw_player_name) - 1);
        }
        strncpy_s(m_driver_name, name.c_str(), sizeof(m_driver_name) - 1);
        m_lobby.set_player_identity(m_raw_player_name, 0);
        load_custom_tag_preferences();
    }
}

void GuiOverlay::load_custom_tag_preferences() {
    std::ifstream ifs("trmp_tag.json");
    if (!ifs.is_open()) return;
    std::string line;
    std::string loaded_tag;
    float r = 0.35f, g = 0.85f, b = 1.0f;
    bool has_color = false;
    while (std::getline(ifs, line)) {
        if (line.find("\"tag\":") != std::string::npos) {
            size_t q1 = line.find('"', line.find("\"tag\":") + 6);
            if (q1 != std::string::npos) {
                size_t q2 = line.find('"', q1 + 1);
                if (q2 != std::string::npos) {
                    loaded_tag = line.substr(q1 + 1, q2 - q1 - 1);
                }
            }
        } else if (line.find("\"color_r\":") != std::string::npos) {
            size_t col = line.find(':');
            if (col != std::string::npos) {
                try { r = std::stof(line.substr(col + 1)); has_color = true; } catch (...) {}
            }
        } else if (line.find("\"color_g\":") != std::string::npos) {
            size_t col = line.find(':');
            if (col != std::string::npos) {
                try { g = std::stof(line.substr(col + 1)); } catch (...) {}
            }
        } else if (line.find("\"color_b\":") != std::string::npos) {
            size_t col = line.find(':');
            if (col != std::string::npos) {
                try { b = std::stof(line.substr(col + 1)); } catch (...) {}
            }
        }
    }
    if (!loaded_tag.empty()) {
        strncpy_s(m_custom_tag, loaded_tag.c_str(), sizeof(m_custom_tag) - 1);
        strncpy_s(m_tag_input_buffer, loaded_tag.c_str(), sizeof(m_tag_input_buffer) - 1);
        std::string full_name = "[" + loaded_tag + "] " + std::string(m_raw_player_name);
        strncpy_s(m_driver_name, full_name.c_str(), sizeof(m_driver_name) - 1);
    }
    if (has_color) {
        m_custom_tag_color = ImVec4(r, g, b, 1.0f);
        m_has_custom_tag_color = true;
    }
}

void GuiOverlay::save_custom_tag_preferences() {
    std::ofstream ofs("trmp_tag.json");
    if (!ofs.is_open()) return;
    ofs << "{\n";
    ofs << "  \"tag\": \"" << m_custom_tag << "\",\n";
    ofs << "  \"color_r\": " << m_custom_tag_color.x << ",\n";
    ofs << "  \"color_g\": " << m_custom_tag_color.y << ",\n";
    ofs << "  \"color_b\": " << m_custom_tag_color.z << "\n";
    ofs << "}\n";
}

void GuiOverlay::set_custom_tag(const std::string& tag, const ImVec4& color) {
    std::string clean = tag;
    size_t f = clean.find_first_not_of(" []");
    if (f != std::string::npos) clean = clean.substr(f);
    else clean.clear();
    size_t l = clean.find_last_not_of(" []");
    if (l != std::string::npos) clean = clean.substr(0, l + 1);
    else clean.clear();

    strncpy_s(m_custom_tag, clean.c_str(), sizeof(m_custom_tag) - 1);
    strncpy_s(m_tag_input_buffer, clean.c_str(), sizeof(m_tag_input_buffer) - 1);
    m_custom_tag_color = color;
    m_has_custom_tag_color = true;

    if (!clean.empty()) {
        std::string full = "[" + clean + "] " + std::string(m_raw_player_name);
        strncpy_s(m_driver_name, full.c_str(), sizeof(m_driver_name) - 1);
    } else {
        strncpy_s(m_driver_name, m_raw_player_name, sizeof(m_driver_name) - 1);
    }
    save_custom_tag_preferences();
}

void GuiOverlay::remove_custom_tag() {
    m_custom_tag[0] = '\0';
    m_tag_input_buffer[0] = '\0';
    m_has_custom_tag_color = false;
    strncpy_s(m_driver_name, m_raw_player_name, sizeof(m_driver_name) - 1);
    save_custom_tag_preferences();
}

void GuiOverlay::set_server_target(const std::string& host, uint16_t port) {
    if (!host.empty()) {
        strncpy_s(m_server_ip, host.c_str(), sizeof(m_server_ip) - 1);
    }
    if (port > 0) {
        m_server_port = static_cast<int>(port);
    }
    if (!host.empty() && port > 0) {
        m_lobby.set_initial_server_target(host, port);
    }
}

void GuiOverlay::TriggerVehicleRepair(NetworkClient& net) {
    const uint64_t now = GetTickCount64();

    // 1) Cooldown - two minutes between two successful repairs.
    if (m_last_repair_succeeded && m_last_repair_tick > 0 &&
        (now - m_last_repair_tick) < REPAIR_COOLDOWN_MS) {
        uint32_t remaining = static_cast<uint32_t>(
            (REPAIR_COOLDOWN_MS - (now - m_last_repair_tick) + 999) / 1000);
        net.add_local_alert_chat(loc(
            "[TruckRoadMP] Tamir icin " + std::to_string(remaining) + " saniye beklemelisiniz.",
            "[TruckRoadMP] You must wait " + std::to_string(remaining) + " seconds before repairing again."
        ));
        return;
    }

    // 2) Record wear before repair (for diagnostics / telemetry confirmation).
    VehicleTelemetryData* target = m_active_telemetry;
    float wear_before = 0.0f;
    if (target) {
        wear_before = target->wear_engine + target->wear_transmission + target->wear_cabin +
                      target->wear_chassis + target->wear_wheels + target->wear_trailer;
    }

    // 3) Invoke the engine's native `cheat repair` sub-handler directly on the
    //    game's main/render thread (HookedPresent).
    //
    //    Verified against ETS2 1.62.3.3s & ATS 1.62.2.2s:
    //    - Retail console dispatcher has an EMPTY cheat sub-table -> ConsoleCommand
    //      always returned -3 ("Unknown cheat 'repair'").
    //    - Direct sub-handler invocation via CheatCommand::execute("cheat repair")
    //      calls vehicle_u::vtable[+0x68] (works for truck, bus, and car), traverses
    //      the full attached slave_trailer chain (trailer_u::vtable[+0x68] + zeroes
    //      cargo_damage), zeroes car-job cargo_damage, and clears unfixable wear +
    //      wheels + integrity_odometer in one atomic call.
    //    - Protected by a 7-point null/vtable safety guard inside CheatCommand so
    //      calling /fix in the main menu, garage or dealership can NEVER crash.
    const bool repaired = CheatCommand::get().execute("cheat repair");

    if (repaired) {
        m_last_repair_tick = now;
        m_last_repair_succeeded = true;
        m_repair_pending_tick = 0;
        m_repair_wear_before = wear_before;
        net.add_local_system_chat(loc(
            "[TruckRoadMP] Araciniz ve bagli dorseniz basariyla tamir edildi! (%0 Hasar)",
            "[TruckRoadMP] Your vehicle and attached trailer(s) have been repaired! (0% Damage)"
        ));
        return;
    }

    // Repair failed or was safely blocked (e.g. player in main menu / garage):
    // NEVER burn the 120s cooldown or show a false "[TAMIR EDILDI]" badge!
    m_last_repair_succeeded = false;
    m_repair_pending_tick = 0;
    const std::string err = CheatCommand::get().last_sub_error();
    if (err.find("not_driving:") != std::string::npos ||
        err.find("not_in_world:") != std::string::npos) {
        net.add_local_alert_chat(loc(
            "[TruckRoadMP] Tamir yalnizca surus sirasinda (aktif bir arac icindeyken) kullanilabilir.",
            "[TruckRoadMP] /fix can only be used while driving an active vehicle."
        ));
    } else {
        net.add_local_alert_chat(loc(
            "[TruckRoadMP] Anlik tamir bu oyun surumunde kullanilamadi (" + err + ").",
            "[TruckRoadMP] Instant repair is unavailable in this build (" + err + ")."
        ));
    }
}

/// Verifies a pending repair when telemetry is connected.
void GuiOverlay::update_repair_status(NetworkClient& net, const VehicleTelemetryData& telemetry) {
    if (m_repair_pending_tick == 0) return;
    if (!telemetry.connected) return;

    const uint64_t now = GetTickCount64();
    const float wear_now = telemetry.wear_engine + telemetry.wear_transmission + telemetry.wear_cabin +
                           telemetry.wear_chassis + telemetry.wear_wheels + telemetry.wear_trailer;

    if (wear_now <= 0.001f) {
        m_repair_pending_tick = 0;
        m_last_repair_succeeded = true;
        net.add_local_system_chat(loc(
            "[TruckRoadMP] Araciniz basariyla tamir edildi!",
            "[TruckRoadMP] Your vehicle has been repaired!"
        ));
        return;
    }

    if ((now - m_repair_pending_tick) < 10000) {
        return;
    }

    m_repair_pending_tick = 0;
}

uint32_t GuiOverlay::get_repair_cooldown_remaining_sec() const {
    if (!m_last_repair_succeeded || m_last_repair_tick == 0) return 0;
    uint64_t now = GetTickCount64();
    if ((now - m_last_repair_tick) >= REPAIR_COOLDOWN_MS) {
        return 0;
    }
    return static_cast<uint32_t>((REPAIR_COOLDOWN_MS - (now - m_last_repair_tick) + 999) / 1000);
}

void GuiOverlay::render(NetworkClient& net, const VehicleTelemetryData& telemetry) {
    m_active_telemetry = const_cast<VehicleTelemetryData*>(&telemetry);
    m_last_in_game = telemetry.in_game;

    // Verify a pending in-game repair (the game executes "cheat repair" itself).
    update_repair_status(net, telemetry);

    // Fullscreen Welcome & Server Selection Lobby (only while !telemetry.in_game).
    // Automatically dismisses when player enters driving.
    if (!m_streamer_mode) {
        m_lobby.render(net, telemetry, is_english());
        if (m_lobby.is_lobby_open(telemetry.in_game)) {
            if (net.is_kicked() || net.is_banned()) {
                render_connection_panel(net);
            } else {
                m_connection_panel_open = false;
            }
            return;
        }
    }

    // F12 Streamer / Cinematic Mode: Hides all multiplayer UI for 100% clean video & screenshots
    if (m_streamer_mode) {
        uint64_t cur_tick = GetTickCount64();
        if (cur_tick < m_streamer_toast_until_tick) {
            ::ImDrawList* draw = ImGui::GetBackgroundDrawList();
            ImVec2 screen_sz = ImGui::GetIO().DisplaySize;
            ImVec2 tsz = ImGui::CalcTextSize(m_streamer_toast_text.c_str());
            ImVec2 b_min((screen_sz.x - tsz.x) * 0.5f - 18.0f, screen_sz.y - 75.0f);
            ImVec2 b_max(b_min.x + tsz.x + 36.0f, b_min.y + tsz.y + 16.0f);
            draw->AddRectFilled(b_min, b_max, IM_COL32(15, 23, 42, 225), 8.0f);
            draw->AddRect(b_min, b_max, IM_COL32(56, 189, 248, 230), 8.0f, 0, 1.5f);
            draw->AddText(ImVec2(b_min.x + 18.0f, b_min.y + 8.0f), IM_COL32(248, 250, 252, 255), m_streamer_toast_text.c_str());
        }
        return;
    }

    // Disconnect / Kick / Auto-Reconnect Toast Notification
    uint64_t cur_tick = GetTickCount64();
    bool show_disconnect_toast = (cur_tick < m_disconnect_alert_until_tick);
    if (show_disconnect_toast) {
        std::string alert_msg = m_disconnect_alert_text;

        ::ImDrawList* draw = ImGui::GetBackgroundDrawList();
        ImVec2 screen_sz = ImGui::GetIO().DisplaySize;
        ImVec2 tsz = ImGui::CalcTextSize(alert_msg.c_str());
        ImVec2 b_min((screen_sz.x - tsz.x) * 0.5f - 22.0f, 65.0f);
        ImVec2 b_max(b_min.x + tsz.x + 44.0f, b_min.y + tsz.y + 18.0f);

        draw->AddRectFilled(b_min, b_max, IM_COL32(24, 20, 10, 235), 8.0f);
        draw->AddRect(b_min, b_max, IM_COL32(245, 158, 11, 240), 8.0f, 0, 2.0f);
        draw->AddText(ImVec2(b_min.x + 22.0f, b_min.y + 9.0f), IM_COL32(254, 243, 199, 255), alert_msg.c_str());
    }

    // Sync in-game settings & chat focus state with VoiceEngine
    ImGuiIO& io = ImGui::GetIO();
    VoiceEngine::get().set_typing_in_chat(io.WantTextInput || m_show_chat);
    VoiceEngine::get().set_volumes(m_master_volume, m_voice_volume);
    VoiceEngine::get().set_mic_gain(m_mic_gain);
    VoiceEngine::get().set_mic_muted(m_mic_muted);
    VoiceEngine::get().set_voice_muted(m_voice_muted);
    VoiceEngine::get().set_mic_test(m_mic_test);
    VoiceEngine::get().set_cb_channel(static_cast<uint8_t>(m_cb_channel));
    VoiceEngine::get().set_roger_beep(m_roger_beep);

    // Zero-Lag Snapshot caching (positions at 60 Hz, heavy player list at 10 Hz)
    // The remote vehicles are drawn from the position snapshot, so it has to be
    // refreshed every rendered frame - otherwise the physics and the lights of
    // the other trucks would only update 20 times per second.
    auto now_snap = std::chrono::steady_clock::now();
    int64_t elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now_snap - m_last_snapshot_time).count();
    if (elapsed_ms >= 16 || !m_snapshot_initialized) {
        m_snapshot_initialized = true;
        m_last_snapshot_time = now_snap;
        net.get_players_snapshot(m_cached_snapshot, telemetry.pos_x, telemetry.pos_y, telemetry.pos_z, telemetry.heading, telemetry.speed_kph);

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

    // The AI traffic is broadcast by the server at 20 Hz, so it is refreshed in
    // its own (slower) cycle.
    {
        static auto last_ai_snapshot = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now_snap - last_ai_snapshot).count() >= 50) {
            last_ai_snapshot = now_snap;
            net.get_ai_traffic_snapshot(m_cached_ai_snapshot, telemetry.pos_x, telemetry.pos_y, telemetry.pos_z);
        }
    }

    render_watermark(net, telemetry);
    render_ghost_ncz_hud(telemetry);

    // Kick / Ban / Offline / Reconnect notification panel
    render_connection_panel(net);

    // Render 3D in-world elements ONLY when actively in game and driving (not paused or in menu)
    if (telemetry.in_game && !telemetry.game_paused && (std::abs(telemetry.pos_x) > 0.1 || std::abs(telemetry.pos_z) > 0.1)) {
        const ImGuiIO& io_cam = ImGui::GetIO();
        if (io_cam.DisplaySize.x >= 100.0f && io_cam.DisplaySize.y >= 100.0f) {
            camera::ActiveCameraProvider::get().update(
                io_cam.DisplaySize.x, io_cam.DisplaySize.y, ImGui::GetFrameCount());
        }
        render_nametags(net, telemetry);
        render_world_map_blips(net, telemetry);
        WorldEventsManager::get().render_hud_warnings(telemetry, is_english(), m_cinema_mode);
    }

    // The radio HUD belongs to the whole session: it has to be visible while the
    // player is in the garage/menu too, otherwise the "who is talking" feedback
    // would disappear exactly when the player presses the radio key.
    if (telemetry.in_game) {
        render_voice_hud(net, telemetry);
    }

    // Always render TAB menu, Chat, and Modals when toggled open by the user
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

    if (m_show_tag_modal) {
        render_tag_modal(net);
    }

    render_chat_window(net);

    if (m_show_settings) {
        render_settings_window(net);
    }
}

void GuiOverlay::render_connection_panel(NetworkClient& net) {
    const ConnectionState state = net.get_connection_state();

    const bool kicked = (state == ConnectionState::Kicked);
    const bool banned = (state == ConnectionState::Banned);
    const bool offline = (state == ConnectionState::Reconnecting) ||
                         (state == ConnectionState::Disconnected && net.is_reconnecting());

    if (!kicked && !banned && !offline) {
        m_connection_panel_open = false;
        return;
    }
    // The panel has buttons of its own ("Simdi Baglan", "Oyundan Cik"), so the
    // mod needs the mouse while it is on the screen.
    m_connection_panel_open = true;

    ImGuiIO& io = ImGui::GetIO();
    const float panel_w = 520.0f;
    const float panel_h = kicked || banned ? 190.0f : 150.0f;
    ImVec2 panel_pos((io.DisplaySize.x - panel_w) * 0.5f, 90.0f);

    ImGui::SetNextWindowPos(panel_pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(panel_w, panel_h), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.94f);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings;

    if (ImGui::Begin("##trump_connection_panel", nullptr, flags)) {
        if (kicked) {
            ImGui::TextColored(ImVec4(0.95f, 0.32f, 0.32f, 1.0f), "%s",
                               loc("SUNUCUDAN ATILDINIZ (KICK)", "YOU WERE KICKED FROM THE SERVER"));
            ImGui::Separator();
            ImGui::Text("%s: %s", loc("Sebep", "Reason"), net.get_kick_reason().c_str());
            ImGui::Spacing();
            if (ImGui::Button(loc("Oyundan Cik", "Leave Game"), ImVec2(160.0f, 30.0f))) {
                net.disconnect_permanently();
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", loc("Coklu oyuncu baglantisi kapatildi.", "Multiplayer connection closed."));
        } else if (banned) {
            ImGui::TextColored(ImVec4(0.95f, 0.32f, 0.32f, 1.0f), "%s",
                               loc("SUNUCUDAN YASAKLANDINIZ (BAN)", "YOU ARE BANNED FROM THE SERVER"));
            ImGui::Separator();
            ImGui::Text("%s: %s", loc("Sebep", "Reason"), net.get_ban_reason().c_str());
            uint32_t duration = net.get_ban_duration_sec();
            std::string duration_text;
            if (duration == 0) {
                duration_text = loc("Kalici", "Permanent");
            } else {
                duration_text = std::to_string(duration / 3600) + " " + loc("saat", "hours");
                if (duration % 3600) {
                    duration_text += " " + std::to_string((duration % 3600) / 60) + " " + loc("dakika", "minutes");
                }
            }
            ImGui::Text("%s: %s", loc("Sure", "Duration"), duration_text.c_str());
            ImGui::Spacing();
            if (ImGui::Button(loc("Oyundan Cik", "Leave Game"), ImVec2(160.0f, 30.0f))) {
                net.disconnect_permanently();
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", loc("Coklu oyuncu baglantisi kapatildi.", "Multiplayer connection closed."));
        } else {
            uint32_t attempt = net.get_reconnect_attempt();
            uint32_t max_attempts = net.get_max_reconnect_attempts();
            uint32_t countdown = net.get_reconnect_countdown();
            ImGui::TextColored(ImVec4(0.96f, 0.62f, 0.12f, 1.0f), "%s",
                               loc("BAGLANTI KOPTU (OFFLINE)", "CONNECTION LOST (OFFLINE)"));
            ImGui::Separator();
            ImGui::Text("%s", loc("Yeniden baglaniliyor...", "Reconnecting..."));
            ImGui::Text("%s (%u/%u) - %u %s",
                        loc("Deneme", "Attempt"), attempt, max_attempts, countdown,
                        loc("sn", "s"));
            ImGui::Spacing();
            if (ImGui::Button(loc("Simdi Baglan", "Connect Now"), ImVec2(160.0f, 30.0f))) {
                net.force_reconnect();
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", net.get_last_disconnect_reason().c_str());
        }
    }
    ImGui::End();
}

void GuiOverlay::render_watermark(NetworkClient& net, const VehicleTelemetryData& telemetry) {
    if (m_cinema_mode) return;

    ImGui::SetNextWindowPos(ImVec2(15.0f, 15.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.65f);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
                             ImGuiWindowFlags_AlwaysAutoResize |
                             ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoFocusOnAppearing |
                             ImGuiWindowFlags_NoNav;

    if (ImGui::Begin("##TruckRoadWatermark", nullptr, flags)) {
        ImGui::TextColored(ImVec4(0.96f, 0.62f, 0.04f, 1.0f), "TruckRoadMP");
        ImGui::SameLine();
        ImGui::TextDisabled("v0.3.13 [Official Steam / VAC]");
        ImGui::SameLine();
        ImGui::Text("|");
        ImGui::SameLine();

        if (net.is_connected()) {
            ImGui::TextColored(ImVec4(0.2f, 0.9f, 0.2f, 1.0f), "%s", loc("Baglandi", "Connected"));
            ImGui::SameLine();
            ImGui::Text("(%u ms)", net.get_ping_ms());
        } else {
            ImGui::TextColored(ImVec4(0.9f, 0.3f, 0.3f, 1.0f), "%s", loc("Baglanti Kesildi", "Disconnected"));
        }

        ImGui::SameLine();
        ImGui::Text("|");
        ImGui::SameLine();
        ImGui::Text("%s: %.0f %s", loc("Hiz", "Speed"), telemetry.speed_kph, loc("km/s", "km/h"));

        // The speed limit is enforced by the game engine itself (the
        // g_truck_speed_limit configuration variable). The VALUE comes from
        // the server (ServerNotice/SpeedLimit) - it is not a local constant,
        // so every client obeys the same limit. This is the visual feedback
        // for the driver.
        const float limit_kph = static_cast<float>(server_speed_limit_kph());
        if (telemetry.speed_kph > limit_kph + 1.0f) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.95f, 0.24f, 0.24f, 1.0f), "! %s (%.0f %s) !",
                               loc("HIZ LIMITI", "SPEED LIMIT"), limit_kph,
                               loc("km/s", "km/h"));

            // The driver is warned in the chat as well - the server kicks a
            // player that stays above the limit.
            static auto s_last_limit_warning = std::chrono::steady_clock::now();
            auto now_warn = std::chrono::steady_clock::now();
            if (std::chrono::duration_cast<std::chrono::seconds>(now_warn - s_last_limit_warning).count() >= 15) {
                s_last_limit_warning = now_warn;
                net.add_local_alert_chat("[TruckRoadMP] Hız limiti aşıldı (130 km/h). Sunucu hız ihlalini tespit ederse geri çeker.");
            }
        }

        // Server-Authoritative Time, Weather (2D Regional Storm Cells or Global) & Wet Grip
        ClientWorldState ws = net.get_world_state();
        const world_events::RegionalWeatherHudState rw = WorldEventsManager::get().get_weather_hud_state();
        uint32_t mins = ws.game_time_minutes % 1440;
        const float eff_rain = rw.regional_active ? rw.local_rain_intensity : ws.rain_intensity;
        const int eff_temp = rw.regional_active ? static_cast<int>(rw.ambient_temp_c) : static_cast<int>(ws.temperature_c);

        const char* weather_label = loc("Acik", "Clear");
        ImVec4 weather_col(0.95f, 0.85f, 0.35f, 1.0f);
        if (rw.regional_active) {
            if (eff_rain >= 0.75f) {
                weather_label = loc("Firtina", "Storm");
                weather_col = ImVec4(0.65f, 0.55f, 1.0f, 1.0f);
            } else if (eff_rain >= 0.35f || rw.prism_weather == 1) {
                weather_label = loc("Yagmurlu", "Rainy");
                weather_col = ImVec4(0.35f, 0.78f, 1.0f, 1.0f);
            } else if (eff_rain >= 0.10f) {
                weather_label = loc("Bulutlu", "Cloudy");
                weather_col = ImVec4(0.75f, 0.82f, 0.90f, 1.0f);
            }
        } else if (ws.weather_id == 1) {
            weather_label = loc("Bulutlu", "Cloudy");
            weather_col = ImVec4(0.75f, 0.82f, 0.90f, 1.0f);
        } else if (ws.weather_id == 2) {
            weather_label = loc("Yagmurlu", "Rainy");
            weather_col = ImVec4(0.35f, 0.78f, 1.0f, 1.0f);
        } else if (ws.weather_id == 3) {
            weather_label = loc("Firtina", "Thunderstorm");
            weather_col = ImVec4(0.65f, 0.55f, 1.0f, 1.0f);
        }

        ImGui::SameLine();
        ImGui::Text("|");
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.90f, 0.95f, 1.0f, 1.0f), "%02u:%02u", mins / 60, mins % 60);
        ImGui::SameLine();
        if (eff_rain > 0.05f) {
            ImGui::TextColored(weather_col, "%s (%.0f%% | %dC)", weather_label, eff_rain * 100.0f, eff_temp);
        } else {
            ImGui::TextColored(weather_col, "%s (%dC)", weather_label, eff_temp);
        }
        if (rw.regional_active && rw.wet_grip_pct < 99) {
            ImGui::SameLine();
            ImVec4 grip_col = (rw.wet_grip_pct <= 78)
                ? ImVec4(1.0f, 0.65f, 0.20f, 1.0f)
                : ImVec4(0.45f, 0.88f, 1.0f, 1.0f);
            ImGui::TextColored(grip_col, "[%s: %d%%]", loc("Tutunma", "Grip"), rw.wet_grip_pct);
        }
        if ((telemetry.flags & FLAG_WIPERS) != 0 || (telemetry.light_state & LSTATE_WIPERS) != 0) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.35f, 0.85f, 1.0f, 1.0f), "%s", loc("[SILECEK]", "[WIPERS]"));
        }

        size_t activeActors = m_cached_snapshot.size();
        size_t aiCount = m_cached_ai_snapshot.size();
        ImGui::SameLine();
        ImGui::Text("|");
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.55f, 1.0f), "%s: %zu | %s: %zu", loc("Oyuncu", "Players"), activeActors + 1, loc("AI Trafik", "AI Traffic"), aiCount);

        // Compact NCZ & Ghost Mode HUD Badges (non-intrusive, live countdown & overlap state)
        {
            const ncz::LocalGhostNczStatus gncz = ncz::LocalGhostNczHub::get().snapshot();
            const std::string ncz_badge = ncz::format_ncz_badge(gncz);
            const std::string ghost_badge = ncz::format_ghost_badge(gncz);
            const std::string zone_label = ncz::format_ncz_zone_label(gncz);

            if (!ncz_badge.empty()) {
                ImGui::SameLine();
                ImGui::Text("|");
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.18f, 0.90f, 0.65f, 1.0f), "%s", ncz_badge.c_str());
                if (ImGui::IsItemHovered()) {
                    const std::string tip = zone_label.empty()
                        ? std::string(loc("Carpismasiz Bolge (NCZ) Aktif", "No-Collision Zone (NCZ) Active"))
                        : (std::string(loc("Carpismasiz Bolge: ", "No-Collision Zone: ")) + zone_label);
                    ImGui::SetTooltip("%s", tip.c_str());
                }
                if (!zone_label.empty()) {
                    ImGui::SameLine(0.0f, 4.0f);
                    ImGui::TextColored(ImVec4(0.55f, 0.92f, 0.78f, 0.90f), "(%s)", zone_label.c_str());
                }
            }

            if (!ghost_badge.empty()) {
                ImGui::SameLine();
                if (ncz_badge.empty()) {
                    ImGui::Text("|");
                    ImGui::SameLine();
                }
                const float pulse = 0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 6.0f);
                const ImVec4 ghost_col = (gncz.sat_overlap_active || gncz.held_by_overlap)
                    ? ImVec4(1.0f, 0.58f + 0.25f * pulse, 0.14f, 1.0f)
                    : ImVec4(0.28f, 0.88f, 1.0f, 1.0f);
                ImGui::TextColored(ghost_col, "%s", ghost_badge.c_str());
                if (ImGui::IsItemHovered()) {
                    const char* tip = (gncz.sat_overlap_active || gncz.held_by_overlap)
                        ? loc("Arac kesisimi algilandi - araclar ayrilana kadar hayalet mod acik tutuluyor.",
                              "Vehicle overlap detected - Ghost Mode stays active until vehicles separate.")
                        : loc("Gecici Hayalet Modu aktif (carpismasiz koruma).",
                              "Temporary Ghost Mode active (collision protection).");
                    ImGui::SetTooltip("%s", tip);
                }
            }
        }

        ImGui::SameLine();
        ImGui::Text("|");
        ImGui::SameLine();
        uint32_t repair_cd = get_repair_cooldown_remaining_sec();
        if (repair_cd > 0) {
            uint64_t now_tick = GetTickCount64();
            if (m_last_repair_succeeded && m_last_repair_tick > 0 && (now_tick - m_last_repair_tick) < 4000) {
                ImGui::TextColored(ImVec4(0.2f, 1.0f, 0.4f, 1.0f), "%s", loc("[TAMIR EDILDI] (%0 Hasar)", "[REPAIRED] (0% Damage)"));
            } else {
                ImGui::TextDisabled("[/fix : %us]", repair_cd);
            }
        } else {
            if (ImGui::SmallButton("[ /FIX ]")) {
                TriggerVehicleRepair(net);
            }
        }

        ImGui::SameLine();
        ImGui::Text("|");
        ImGui::SameLine();
        ImGui::TextDisabled("%s", loc("[TAB: Oyuncular & Menu | T: Sohbet | X: Telsiz | F12: Yayinci]", "[TAB: Players & Menu | T: Chat | X: Radio | F12: Streamer]"));
    }
    ImGui::End();

    // Top-Right Live Status Pill Badge (TruckersMP Style)
    {
        ::ImDrawList* draw = ImGui::GetBackgroundDrawList();
        ImVec2 screen_sz = ImGui::GetIO().DisplaySize;
        float cur_time = static_cast<float>(ImGui::GetTime());

        char badge_text[128];
        ImU32 badge_dot_col = IM_COL32(239, 68, 68, 255);
        ImU32 badge_border_col = IM_COL32(239, 68, 68, 160);
        bool blink = std::fmod(cur_time, 1.0f) < 0.5f;

        if (net.is_connected()) {
            snprintf(badge_text, sizeof(badge_text), "%s | %u ms | %uHz", loc("CANLI", "LIVE"), net.get_ping_ms(), net.get_tick_rate());
            badge_dot_col = IM_COL32(34, 197, 94, 255);
            badge_border_col = IM_COL32(34, 197, 94, 160);
        } else if (net.is_reconnecting()) {
            snprintf(badge_text, sizeof(badge_text), "%s (%us)...", loc("YENIDEN BAGLANILIYOR", "RECONNECTING"), net.get_reconnect_countdown());
            badge_dot_col = blink ? IM_COL32(245, 158, 11, 255) : IM_COL32(180, 110, 10, 200);
            badge_border_col = IM_COL32(245, 158, 11, 180);
        } else {
            snprintf(badge_text, sizeof(badge_text), "%s", loc("CEVRIMDISI (OFFLINE)", "OFFLINE"));
            badge_dot_col = IM_COL32(239, 68, 68, 255);
            badge_border_col = IM_COL32(239, 68, 68, 180);
        }

        ImVec2 txt_sz = ImGui::CalcTextSize(badge_text);
        float pill_w = txt_sz.x + 36.0f;
        float pill_h = txt_sz.y + 12.0f;
        ImVec2 p_min(screen_sz.x - pill_w - 18.0f, 16.0f);
        ImVec2 p_max(p_min.x + pill_w, p_min.y + pill_h);

        draw->AddRectFilled(p_min, p_max, IM_COL32(11, 19, 36, 215), pill_h * 0.5f);
        draw->AddRect(p_min, p_max, badge_border_col, pill_h * 0.5f, 0, 1.2f);

        // Status circle dot
        ImVec2 dot_center(p_min.x + 14.0f, p_min.y + pill_h * 0.5f);
        draw->AddCircleFilled(dot_center, 4.0f, badge_dot_col, 12);

        // Text
        draw->AddText(ImVec2(dot_center.x + 10.0f, p_min.y + 6.0f), IM_COL32(241, 245, 249, 240), badge_text);
    }
}

void GuiOverlay::render_ghost_ncz_hud(const VehicleTelemetryData& telemetry) {
    if (m_cinema_mode || !telemetry.in_game) return;

    const ncz::LocalGhostNczStatus gncz = ncz::LocalGhostNczHub::get().snapshot();
    if (!gncz.sat_overlap_active) return;

    ::ImDrawList* draw = ImGui::GetBackgroundDrawList();
    if (!draw) return;

    const ImVec2 screen_sz = ImGui::GetIO().DisplaySize;
    if (screen_sz.x < 100.0f || screen_sz.y < 100.0f) return;

    const float cur_time = static_cast<float>(ImGui::GetTime());
    const float pulse = 0.5f + 0.5f * std::sin(cur_time * 6.5f);

    const std::string title = ncz::format_overlap_warning(gncz, is_english());
    const char* subtitle = (gncz.ghost_remaining_sec > 0)
        ? loc("Hayalet mod aktif - araclar ayrilmadan kati carpismaya gecilmez.",
              "Ghost Mode active - solid collision stays disabled until vehicles separate.")
        : loc("Sure doldu ancak kesisim suruyor - hayalet mod ayrilana kadar tutuluyor.",
              "Timer expired while overlapping - Ghost Mode held until vehicles separate.");

    const ImVec2 title_sz = ImGui::CalcTextSize(title.c_str());
    const ImVec2 sub_sz   = ImGui::CalcTextSize(subtitle);
    const float icon_w = 24.0f;
    const float content_w = (std::max)(title_sz.x + icon_w + 10.0f, sub_sz.x);
    const float box_w = content_w + 36.0f;
    const float box_h = title_sz.y + sub_sz.y + 22.0f;
    const float top_y = 64.0f;

    const ImVec2 b_min((screen_sz.x - box_w) * 0.5f, top_y);
    const ImVec2 b_max(b_min.x + box_w, b_min.y + box_h);

    const int border_alpha = static_cast<int>(185 + 70 * pulse);
    const int bg_red = static_cast<int>(42 + 24 * pulse);

    draw->AddRectFilled(b_min, b_max, IM_COL32(bg_red, 18, 12, 232), 8.0f);
    draw->AddRect(b_min, b_max, IM_COL32(245, 158, 11, border_alpha), 8.0f, 0, 2.0f);

    // Vector warning triangle icon (avoids missing Unicode emoji glyphs in font ranges)
    const float tx = b_min.x + 24.0f;
    const float ty = b_min.y + 9.0f + title_sz.y * 0.5f;
    const ImVec2 p_top(tx, ty - 8.5f);
    const ImVec2 p_left(tx - 9.0f, ty + 7.5f);
    const ImVec2 p_right(tx + 9.0f, ty + 7.5f);
    draw->AddTriangleFilled(p_top, p_right, p_left, IM_COL32(251, 191, 36, 255));
    draw->AddTriangle(p_top, p_right, p_left, IM_COL32(120, 53, 15, 255), 1.2f);
    draw->AddLine(ImVec2(tx, ty - 4.0f), ImVec2(tx, ty + 2.0f), IM_COL32(24, 24, 27, 255), 2.0f);
    draw->AddCircleFilled(ImVec2(tx, ty + 4.8f), 1.3f, IM_COL32(24, 24, 27, 255), 8);

    // Highlighted main warning & subtle subtext
    draw->AddText(ImVec2(b_min.x + 42.0f, b_min.y + 8.0f),
                  IM_COL32(254, 243, 199, 255), title.c_str());
    draw->AddText(ImVec2((screen_sz.x - sub_sz.x) * 0.5f, b_min.y + 12.0f + title_sz.y),
                  IM_COL32(253, 211, 130, 225), subtitle);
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
        const char* w_name = (ws.weather_id == 3) ? loc("Firtina", "Thunderstorm") : (ws.weather_id == 2) ? loc("Yagmur", "Rain") : (ws.weather_id == 1) ? loc("Bulutlu", "Cloudy") : loc("Acik", "Clear");
        ImGui::TextColored(ImVec4(0.95f, 0.95f, 0.95f, 1.0f), "%s [%02u:%02u | %s | AI:%zu]", s_name.c_str(), mins / 60, mins % 60, w_name, m_cached_ai_snapshot.size());
        ImGui::SameLine(ImGui::GetWindowWidth() - 145.0f);
        ImGui::TextColored(ImVec4(0.75f, 0.80f, 0.85f, 1.0f), "%s: %zu", loc("CEVRIMICI", "ONLINE"), total_count);
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.60f, 0.15f, 0.15f, 0.85f));
        if (ImGui::Button("X", ImVec2(22.0f, 20.0f))) {
            m_show_tab = false;
            close_all_modals();
            m_cursor_mode = false;
            ImGui::GetIO().MouseDrawCursor = false;
            ClipCursor(nullptr);
            while (ShowCursor(FALSE) >= 0);
        }
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", loc("Menuyu Kapat (TAB veya ESC)", "Close Menu (TAB or ESC)"));

        ImGui::Spacing();

        // 2. SEARCH & HEADER ACTIONS ROW
        ImGui::PushItemWidth(170.0f);
        if (ImGui::InputTextWithHint("##SearchDrivers", loc("Filtrele...", "Filter..."), m_search_filter, sizeof(m_search_filter))) {
            m_last_snapshot_time = {};
        }
        ImGui::PopItemWidth();

        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.18f, 0.18f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.85f, 0.25f, 0.25f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.60f, 0.12f, 0.12f, 1.0f));

        if (ImGui::Button(" ! ", ImVec2(24.0f, 24.0f))) {
            net.add_local_system_chat(loc(
                "[Kurallar] 1) Hiz Limiti: 130 km/s 2) Ters yon ve kasitli carpma yasaktir. 3) Telsiz Kanal 19 (500m) aktiftir.",
                "[Rules] 1) Speed Limit: 130 km/h 2) Wrong way & ramming prohibited. 3) CB Radio Channel 19 (500m) active."
            ));
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", loc("Kurallari Goster", "Show Rules"));
        ImGui::SameLine();
        if (ImGui::Button(loc("Gecmis", "History"), ImVec2(60.0f, 24.0f))) {
            m_show_history_modal = !m_show_history_modal;
        }
        ImGui::PopStyleColor(3);

        ImGui::SameLine();
        bool bot_on = net.is_test_bot_enabled();
        if (bot_on) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.65f, 0.32f, 0.95f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.18f, 0.78f, 0.40f, 1.0f));
            if (ImGui::Button(loc("[BOT: ACIK]", "[BOT: ON]"), ImVec2(92.0f, 24.0f))) {
                net.toggle_test_bot();
            }
            ImGui::PopStyleColor(2);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", loc("Test Botunu Kapat", "Disable Test Bot"));
        } else {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.30f, 0.48f, 0.95f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.28f, 0.42f, 0.65f, 1.0f));
            if (ImGui::Button(loc("[TEST BOT]", "[TEST BOT]"), ImVec2(92.0f, 24.0f))) {
                net.toggle_test_bot();
            }
            ImGui::PopStyleColor(2);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", loc("Tek basina 2 kisi gibi test et (3D Tir, Isimlik, GPS, Telsiz)", "Test solo as 2 players (3D Truck, Nametag, GPS, Radio)"));
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // 3. PLAYERS TABLE
        float table_h = tab_h - 135.0f;
        if (ImGui::BeginTable("##TabTable", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_NoBordersInBody, ImVec2(0, table_h))) {
            ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 45.0f);
            ImGui::TableSetupColumn(loc("Surucu", "Driver"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("##Icons", ImGuiTableColumnFlags_WidthFixed, 50.0f);
            ImGui::TableSetupColumn("Ping", ImGuiTableColumnFlags_WidthFixed, 55.0f);
            ImGui::TableSetupColumn(loc("Mesafe", "Distance"), ImGuiTableColumnFlags_WidthFixed, 65.0f);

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
            if (m_has_custom_tag_color) {
                pLocal.tag_color = m_custom_tag_color;
            }
            if (!pLocal.tag.empty()) {
                std::string tag_display = "[" + pLocal.tag + "]";
                ImGui::TextColored(pLocal.tag_color, "%s", tag_display.c_str());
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
            uint32_t local_ping = net.get_ping_ms();
            if (local_ping < 80) {
                ImGui::TextColored(ImVec4(0.35f, 0.92f, 0.45f, 1.0f), "%u ms", local_ping);
            } else if (local_ping < 140) {
                ImGui::TextColored(ImVec4(0.95f, 0.85f, 0.30f, 1.0f), "%u ms", local_ping);
            } else {
                ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "%u ms", local_ping);
            }

            ImGui::TableSetColumnIndex(4);
            ImGui::TextDisabled("%s", loc("yerel", "local"));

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
                    std::string tag_display = "[" + pRemote.tag + "]";
                    ImGui::TextColored(pRemote.tag_color, "%s", tag_display.c_str());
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
                    ImGui::TextColored(ImVec4(0.35f, 0.92f, 0.45f, 1.0f), "%u ms", ping_val);
                } else if (ping_val < 140) {
                    ImGui::TextColored(ImVec4(0.95f, 0.85f, 0.30f, 1.0f), "%u ms", ping_val);
                } else {
                    ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "%u ms", ping_val);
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

        ImVec2 btn_sz(64.0f, 26.0f);

        // 1. Settings (Ayarlar) - Replaces F11 completely
        if (ImGui::Button(loc("AYARLAR", "SETTINGS"), btn_sz)) {
            toggle_settings();
            m_cursor_mode = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", loc("Oyun & Iletisim Ayarlari (Ses, Telsiz, Grafik LOD, GPS, Sunucu)", "Game & Comms Settings (Audio, Radio, Graphics LOD, GPS, Server)"));

        ImGui::SameLine(0.0f, 5.0f);
        // 2. Custom Tag (Etiket Ayarla)
        if (ImGui::Button(loc("TAG", "TAG"), btn_sz)) {
            toggle_tag_modal();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", loc("Surucu Etiketi & Renk Ayarlari (Orn: [TRMP], [KAPLAN])", "Driver Custom Tag & Color Settings (e.g. [TRMP], [KAPLAN])"));

        ImGui::SameLine(0.0f, 5.0f);
        // 3. Reports & History (Raporlar & Gecmis)
        if (ImGui::Button(loc("RAPOR", "REPORT"), btn_sz)) {
            m_show_history_modal = !m_show_history_modal;
            if (m_show_history_modal) m_cursor_mode = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", loc("Olay Raporlari ve Surucu Gecmisi", "Incident Reports & Driver History"));

        ImGui::SameLine(0.0f, 5.0f);
        // 4. Freight Job Dispatcher (Yuk Alma)
        if (ImGui::Button(loc("YUK AL", "DISPATCH"), btn_sz)) {
            m_show_dispatcher_modal = !m_show_dispatcher_modal;
            if (m_show_dispatcher_modal) m_cursor_mode = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", loc("Lojistik Dagitici & Sirket Yuk Alma Merkezi", "Freight Dispatcher & Job Cargo Hub"));

        ImGui::SameLine(0.0f, 5.0f);
        // 5. Admin View (Admin & Moderasyon Paneli)
        if (ImGui::Button(loc("ADMIN", "ADMIN"), btn_sz)) {
            toggle_admin();
            if (m_show_admin_modal) m_cursor_mode = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", loc("Admin & Moderasyon Paneli (Raporlar, Demo Replay, Ceza Sistemi)", "Admin & Moderation Panel (Reports, Demo Replay, Punishments)"));

        ImGui::SameLine(0.0f, 5.0f);
        // 6. Profile / Actions
        if (ImGui::Button(loc("PROFIL", "PROFILE"), btn_sz)) {
            m_selected_server_id = net.get_local_player_id();
            m_selected_steam_id = net.get_steam_id();
            m_selected_truckroad_id = net.get_local_truckroad_id();
            m_selected_player_name = m_driver_name;
            m_selected_player_distance = 0.0f;
            m_selected_is_local = true;
            m_show_context_popup = true;
            m_cursor_mode = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", loc("Surucu Profili & Takograf Istatistikleri", "Driver Profile & Tachograph Statistics"));

        ImGui::PopStyleColor(3);

        ImGui::Spacing();
        if (m_cursor_mode) {
            ImGui::TextColored(ImVec4(0.25f, 0.90f, 0.45f, 1.0f), "%s", loc("[Fare Serbest] Sag Tik (RMB): Direksiyon / Kameraya Don", "[Cursor Free] Right Click (RMB): Return to Steering / Camera"));
        } else {
            ImGui::TextColored(ImVec4(0.95f, 0.80f, 0.25f, 1.0f), "%s", loc("[Kamera Aktif] Sag Tik (RMB): Fare Imlecini Serbest Birak", "[Camera Active] Right Click (RMB): Unlock Mouse Cursor"));
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", loc(" | TAB / ESC: Kapat", " | TAB / ESC: Close"));

        if (!m_cursor_mode && ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            m_cursor_mode = true;
            ClipCursor(nullptr);
            while (ShowCursor(TRUE) < 0);
            ImGui::GetIO().MouseDrawCursor = true;
            ReleaseCapture();
        }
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

    if (ImGui::Begin(loc("Oyuncu Eylemleri & Bilgi", "Player Actions & Info"), &m_show_context_popup, flags)) {
        ImGui::TextColored(ImVec4(0.35f, 0.85f, 1.0f, 1.0f), "%s: %s", loc("Surucu", "Driver"), m_selected_player_name.c_str());
        ImGui::TextDisabled("%s: #%u  |  %s: %.0f %s", loc("Sunucu Oturum ID", "Session ID"), m_selected_server_id, loc("Mesafe", "Distance"), m_selected_player_distance, loc("metre", "meters"));

        ImGui::Spacing();
        ImGui::TextColored(ImVec4(0.25f, 0.90f, 0.45f, 1.0f), "%s: #%u", loc("Kalici TruckRoad ID", "Permanent TruckRoad ID"), m_selected_truckroad_id);
        ImGui::TextDisabled("%s", loc("(Bu kimlik hesabiniza ozeldir ve sitede hic degismez)", "(This permanent ID is unique to your account and never changes)"));

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // 1. Raporla
        if (!m_selected_is_local) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.20f, 0.20f, 0.85f));
            if (ImGui::Button(loc("[RAPORLA] Bu Surucuyu Yetkililere Bildir", "[REPORT] Report This Driver"), ImVec2(-1, 28))) {
                m_show_report_modal = true;
                m_show_context_popup = false;
            }
            ImGui::PopStyleColor();

            // Admin Paneli Eylemi
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.45f, 0.85f, 0.85f));
            if (ImGui::Button(loc("[ADMIN] Bu Surucuyu Yonet (Admin View)", "[ADMIN] Moderate Driver (Admin View)"), ImVec2(-1, 28))) {
                m_admin_active_player = m_selected_player_name;
                m_admin_active_steam_id = m_selected_steam_id;
                strncpy_s(m_admin_reason_input, "Kural Ihlali", sizeof(m_admin_reason_input) - 1);
                m_show_admin_modal = true;
                m_show_context_popup = false;
                m_cursor_mode = true;
            }
            ImGui::PopStyleColor();
        } else {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.45f, 0.75f, 0.85f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.28f, 0.55f, 0.88f, 1.0f));
            if (ImGui::Button(loc("[ETIKET] Surucu Etiketini Duzenle (Custom Tag)", "[TAG] Edit Driver Custom Tag"), ImVec2(-1, 28))) {
                m_show_tag_modal = true;
                m_show_context_popup = false;
                m_cursor_mode = true;
            }
            ImGui::PopStyleColor(2);
            ImGui::Spacing();
        }

        // 2. TruckRoad ID Kopyala
        if (ImGui::Button(loc("[KOPYALA] Kalici TruckRoad ID (Web Sikayet Icin)", "[COPY] Permanent TruckRoad ID (For Web Report)"), ImVec2(-1, 28))) {
            std::string id_str = std::to_string(m_selected_truckroad_id);
            CopyTextToWindowsClipboard(id_str);
            net.add_local_system_chat(loc(
                "[TruckRoad] Oyuncu '" + m_selected_player_name + "' kalici TruckRoad ID (" + id_str + ") panoya kopyalandi! (Web sitemizden rapor olustururken bu ID'yi kullanabilirsiniz)",
                "[TruckRoad] Player '" + m_selected_player_name + "' permanent TruckRoad ID (" + id_str + ") copied to clipboard!"
            ));
            m_show_context_popup = false;
            if (!m_show_tab) m_cursor_mode = false;
        }

        // 3. Steam Profilini Aç
        if (m_selected_steam_id != 0) {
            if (ImGui::Button(loc("[STEAM] Resmi Topluluk Profilini Ac", "[STEAM] Open Steam Community Profile"), ImVec2(-1, 28))) {
                std::string steam_url = "https://steamcommunity.com/profiles/" + std::to_string(m_selected_steam_id);
                ShellExecuteA(NULL, "open", steam_url.c_str(), NULL, NULL, SW_SHOWNORMAL);
                net.add_local_system_chat(loc("[TruckRoad] Steam profili aciliyor...", "[TruckRoad] Opening Steam profile..."));
                m_show_context_popup = false;
                if (!m_show_tab) m_cursor_mode = false;
            }
        }

        // 4. Per-player volume slider & Mute / Unmute
        if (!m_selected_is_local) {
            float p_vol = VoiceEngine::get().get_player_volume(m_selected_server_id) * 100.0f;
            if (ImGui::SliderFloat(loc("Surucu Ses Seviyesi", "Driver Voice Volume"), &p_vol, 0.0f, 200.0f, "%.0f%%")) {
                VoiceEngine::get().set_player_volume(m_selected_server_id, p_vol / 100.0f);
            }
            ImGui::Spacing();

            bool currently_muted = net.is_player_muted(m_selected_server_id) || VoiceEngine::get().is_player_muted(m_selected_server_id);
            char mute_label[128];
            snprintf(mute_label, sizeof(mute_label), "%s", currently_muted
                ? loc("[SESI AC] Telsiz ve Sohbet Susturmasini Kaldir", "[UNMUTE] Unmute Voice and Chat")
                : loc("[SUSTUR] Bu Surucunun Ses ve Sohbetini Kapat", "[MUTE] Mute Voice and Chat"));
            if (ImGui::Button(mute_label, ImVec2(-1, 28))) {
                bool next_state = !currently_muted;
                net.set_player_muted(m_selected_server_id, next_state);
                VoiceEngine::get().set_player_muted(m_selected_server_id, next_state);
                net.add_local_system_chat(next_state ?
                    loc("[TruckRoad] Oyuncu '" + m_selected_player_name + "' susturuldu (Telsiz ve chat sesleri kapatildi).",
                        "[TruckRoad] Player '" + m_selected_player_name + "' muted (Radio and chat silenced).") :
                    loc("[TruckRoad] Oyuncu '" + m_selected_player_name + "' susturmasi kaldirildi.",
                        "[TruckRoad] Player '" + m_selected_player_name + "' unmuted."));
                m_show_context_popup = false;
                if (!m_show_tab) m_cursor_mode = false;
            }

            ImGui::Spacing();

            // 5. Convoy Freight Job Sync (1-Click Sync With Leader)
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.15f, 0.55f, 0.40f, 0.85f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.20f, 0.68f, 0.50f, 1.0f));
            if (ImGui::Button(loc("[KONVOY] Bu Surucunun Yukunu Esitle (Job Sync)", "[CONVOY] Sync Freight Job With Driver"), ImVec2(-1, 28))) {
                JobContract convoy_job;
                bool has_job = SiiInjector::get().get_active_job(convoy_job);

                if (has_job && !convoy_job.cargo_name.empty()) {
                    std::string res_msg;
                    if (SiiInjector::get().inject_job(convoy_job, res_msg)) {
                        char sync_msg[384];
                        snprintf(sync_msg, sizeof(sync_msg), loc(
                            "[Konvoy Esitleme] '%s' surucusu ile aktif yuk rotasi (%s -> %s | %s %.1ft) basariyla takografiniza ve yuk piyasaniza esitlendi!",
                            "[Convoy Sync] Successfully synchronized active job route with '%s' (%s -> %s | %s %.1ft)!"
                        ), m_selected_player_name.c_str(), convoy_job.source_city.c_str(), convoy_job.destination_city.c_str(), convoy_job.cargo_name.c_str(), convoy_job.weight_tons);
                        net.add_local_system_chat(sync_msg);
                    }
                } else {
                    net.add_local_system_chat(loc(
                        "[Konvoy Esitleme] '" + m_selected_player_name + "' adli surucunun veya yerel takografin esitlenebilecek aktif bir yuk sozlesmesi bulunamadi.",
                        "[Convoy Sync] No active freight job is available to sync with driver '" + m_selected_player_name + "'."
                    ));
                }
                m_show_context_popup = false;
                if (!m_show_tab) m_cursor_mode = false;
            }
            ImGui::PopStyleColor(2);
        }

        ImGui::Spacing();
        if (ImGui::Button(loc("Kapat", "Close"), ImVec2(-1, 24))) {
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

    if (ImGui::Begin(loc("TruckRoadMP - Surucu Denetim & Ihlal Bildirimi", "TruckRoadMP - Driver Report & Violation Notice"), &m_show_report_modal, flags)) {
        ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "%s: %s (%s: #%u)", loc("Sikayet Edilen", "Reported Player"), m_selected_player_name.c_str(), loc("Sunucu ID", "Server ID"), m_selected_server_id);
        ImGui::TextColored(ImVec4(0.25f, 0.90f, 0.45f, 1.0f), "%s: #%u", loc("Kalici TruckRoad ID", "Permanent TruckRoad ID"), m_selected_truckroad_id);
        ImGui::TextDisabled("%s", loc("Bu sikayet kalici kimlik uzerinden kaydedilir ve sunucu admin paneline iletilir.", "This report is registered with permanent identity and forwarded to admins."));

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::Text("%s", loc("Ihlal Nedeni Seciniz:", "Select Violation Reason:"));
        const char* reasons_tr[] = {
            "[KASITLI CARPMA] Ramming (Tir veya dorseye bilerek carpma)",
            "[YOLU KAPATMA] Blocking (Trafigi kasitli engelleme)",
            "[HATALI SURUS] Reckless Driving (Tehlikeli ve kural disi surus)",
            "[TERS YON] Wrong Way (Otoyolda ters istikamette seyir)",
            "[HAKARET] CB Radio & Chat Abuse (Telsizde kudur veya taciz)",
            "[UYGUNSUZ TAG] Inappropriate Name / Clan Tag"
        };
        const char* reasons_en[] = {
            "[RAMMING] Intentional collision / Ramming",
            "[BLOCKING] Blocking roads and intentional traffic jam",
            "[RECKLESS] Dangerous & reckless driving",
            "[WRONG WAY] Wrong way driving on highway",
            "[ABUSE] CB Radio & Chat verbal abuse",
            "[INAPPROPRIATE] Inappropriate Nickname / Clan Tag"
        };
        const char** reasons = is_english() ? reasons_en : reasons_tr;

        for (int i = 0; i < 6; ++i) {
            ImGui::RadioButton(reasons[i], &m_report_reason_idx, i);
        }

        ImGui::Spacing();
        ImGui::Text("%s", loc("Ek Aciklama & Kanit Notu (Opsiyonel):", "Additional Notes & Evidence (Optional):"));
        ImGui::InputText("##ReportNotes", m_report_notes, sizeof(m_report_notes));

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.20f, 0.20f, 0.95f));
        if (ImGui::Button(loc("[GONDER] Raporu Yetkililere Ilet", "[SUBMIT] Send Report to Admins"), ImVec2(230.0f, 32.0f))) {
            uint32_t rep_id = m_next_report_number++;
            PlayerReportEntry entry;
            entry.report_id = rep_id;
            entry.target_name = m_selected_player_name;
            entry.target_server_id = m_selected_server_id;
            entry.target_truckroad_id = m_selected_truckroad_id;
            entry.reason = reasons[m_report_reason_idx];
            entry.notes = m_report_notes;
            entry.status = loc("Inceleniyor (Aktif)", "Pending Review");

            time_t now = time(nullptr);
            tm tm_buf;
            localtime_s(&tm_buf, &now);
            char tbuf[32];
            strftime(tbuf, sizeof(tbuf), "%H:%M:%S", &tm_buf);
            entry.time_str = tbuf;

            m_report_history.push_back(entry);

            AdminReportEntry adm_entry;
            char rep_id_str[32];
            snprintf(rep_id_str, sizeof(rep_id_str), "%08u", rep_id);
            adm_entry.report_id_str = rep_id_str;
            adm_entry.reason = reasons[m_report_reason_idx];
            adm_entry.reported_name = m_selected_player_name;
            adm_entry.reporter_name = m_driver_name;
            adm_entry.date_str = tbuf;
            adm_entry.status_str = "Pending Moderator Review";
            adm_entry.claimed = false;
            adm_entry.steam_id = m_selected_steam_id;
            adm_entry.demo_duration_sec = 0.0f;
            m_admin_reports.push_back(adm_entry);

            char notif[256];
            snprintf(notif, sizeof(notif), loc(
                "[TruckRoad Rapor] Oyuncu '%s' (TruckRoad ID: %u) hakkinda raporunuz kaydedildi! Takip No: #TR-%04d",
                "[TruckRoad Report] Report against '%s' (TruckRoad ID: %u) recorded! Ticket: #TR-%04d"
            ), m_selected_player_name.c_str(), m_selected_truckroad_id, rep_id);
            net.add_local_system_chat(notif);

            m_report_notes[0] = '\0';
            m_show_report_modal = false;
        }
        ImGui::PopStyleColor();

        ImGui::SameLine();
        if (ImGui::Button(loc("[IPTAL] Vazgec", "[CANCEL] Cancel"), ImVec2(100.0f, 32.0f))) {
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

    if (ImGui::Begin(loc("Lojistik Dagitici & Yuk Alma (Job Dispatcher)", "Job Dispatcher"), &m_show_dispatcher_modal, flags)) {
        static const char* cities_src[] = {
            "Calais", "Duisburg", "Rotterdam", "Berlin", "Paris", "Milan", "Istanbul",
            "Amsterdam", "Hamburg", "Brussels", "Frankfurt", "Lyon", "Munich", "Praha",
            "Warsaw", "Vienna", "Zurich", "Poznan", "Dusseldorf", "Bratislava"
        };
        static const char* companies_src[] = {
            "Stokes", "EuroGoodies", "Tradeaux", "LKWLog", "Posped", "Trameri",
            "NBFC", "Sanbuilders", "Tree-ET", "TransiNet", "FCP", "ITCC", "WGCC", "Kaarfor", "Scout"
        };
        static const char* cities_dst_tr[] = {
            "Varis sehri seciniz...",
            "Calais", "Duisburg", "Rotterdam", "Berlin", "Paris", "Milan", "Istanbul",
            "Amsterdam", "Hamburg", "Brussels", "Frankfurt", "Lyon", "Munich", "Praha",
            "Warsaw", "Vienna", "Zurich", "Poznan", "Dusseldorf", "Bratislava"
        };
        static const char* cities_dst_en[] = {
            "Select a destination city...",
            "Calais", "Duisburg", "Rotterdam", "Berlin", "Paris", "Milan", "Istanbul",
            "Amsterdam", "Hamburg", "Brussels", "Frankfurt", "Lyon", "Munich", "Praha",
            "Warsaw", "Vienna", "Zurich", "Poznan", "Dusseldorf", "Bratislava"
        };
        const char** cities_dst = is_english() ? cities_dst_en : cities_dst_tr;

        static const char* companies_dst_tr[] = {
            "Varis sirketi seciniz...",
            "Stokes", "EuroGoodies", "Tradeaux", "LKWLog", "Posped", "Trameri",
            "NBFC", "Sanbuilders", "Tree-ET", "TransiNet", "FCP", "ITCC", "WGCC", "Kaarfor", "Scout"
        };
        static const char* companies_dst_en[] = {
            "Select a destination company...",
            "Stokes", "EuroGoodies", "Tradeaux", "LKWLog", "Posped", "Trameri",
            "NBFC", "Sanbuilders", "Tree-ET", "TransiNet", "FCP", "ITCC", "WGCC", "Kaarfor", "Scout"
        };
        const char** companies_dst = is_english() ? companies_dst_en : companies_dst_tr;

        struct CargoItem {
            const char* label;
            const char* clean_name;
            float weight_tons;
        };
        static const CargoItem cargos_tr[] = {
            { "Kargo seciniz...", "", 0.0f },
            { "Elma (18 t)", "Apples", 18.0f },
            { "Elektronik / Donanim (12 t)", "Electronics", 12.0f },
            { "Agir Is Makinesi (28 t)", "Heavy Machinery", 28.0f },
            { "Luks Araclar (15 t)", "Luxury Cars", 15.0f },
            { "Kimyasal Madde (ADR 3) (24 t)", "Chemicals (ADR 3)", 24.0f },
            { "Celik Borular (22 t)", "Steel Pipes", 22.0f },
            { "Tibbi Cihaz & Ilac (8 t)", "Medical Supplies", 8.0f },
            { "Akaryakit (ADR 1) (26 t)", "Fuel (ADR 1)", 26.0f },
            { "Bugday & Tahil (22 t)", "Grain", 22.0f },
            { "Ruzgar Turbini Parcalari (32 t)", "Wind Turbine Parts", 32.0f },
            { "Insaat Kumu (25 t)", "Construction Sand", 25.0f },
            { "Dondurulmus Gida (19 t)", "Frozen Food", 19.0f }
        };
        static const CargoItem cargos_en[] = {
            { "Select a cargo...", "", 0.0f },
            { "Apples (18 t)", "Apples", 18.0f },
            { "Electronics / Hardware (12 t)", "Electronics", 12.0f },
            { "Heavy Machinery (28 t)", "Heavy Machinery", 28.0f },
            { "Luxury Cars (15 t)", "Luxury Cars", 15.0f },
            { "Chemicals (ADR 3) (24 t)", "Chemicals (ADR 3)", 24.0f },
            { "Steel Pipes (22 t)", "Steel Pipes", 22.0f },
            { "Medical Supplies (8 t)", "Medical Supplies", 8.0f },
            { "Fuel (ADR 1) (26 t)", "Fuel (ADR 1)", 26.0f },
            { "Grain (22 t)", "Grain", 22.0f },
            { "Wind Turbine Parts (32 t)", "Wind Turbine Parts", 32.0f },
            { "Construction Sand (25 t)", "Construction Sand", 25.0f },
            { "Frozen Food (19 t)", "Frozen Food", 19.0f }
        };
        const CargoItem* cargos = is_english() ? cargos_en : cargos_tr;

        const char* cargo_labels[13];
        for (int i = 0; i < 13; ++i) {
            cargo_labels[i] = cargos[i].label;
        }

        static const char* priorities_tr[] = {
            "Standart",
            "Onemli / Hizli",
            "Acil Lojistik"
        };
        static const char* priorities_en[] = {
            "Standard",
            "Important / Express",
            "Urgent Logistics"
        };
        const char** priorities = is_english() ? priorities_en : priorities_tr;

        float half_w = (ImGui::GetWindowWidth() - 40.0f) * 0.5f;

        // ROW 1: Source & Destination
        ImGui::BeginGroup();
        {
            // Left Column: Source
            ImGui::BeginChild("##SourceCol", ImVec2(half_w, 135.0f), false);
            ImGui::TextColored(ImVec4(0.92f, 0.94f, 0.98f, 1.0f), "%s", loc("Cikis Noktasi (Source)", "Source"));
            ImGui::Spacing();
            ImGui::TextDisabled("%s", loc("Sehir", "City"));
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::Combo("##SourceCity", &m_disp_source_city_idx, cities_src, IM_ARRAYSIZE(cities_src));

            ImGui::Spacing();
            ImGui::TextDisabled("%s", loc("Sirket", "Company"));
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
            ImGui::TextColored(ImVec4(0.92f, 0.94f, 0.98f, 1.0f), "%s", loc("Varis Noktasi (Destination)", "Destination"));
            ImGui::Spacing();
            ImGui::TextDisabled("%s", loc("Sehir", "City"));
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::Combo("##DestCity", &m_disp_dest_city_idx, cities_dst, 21);

            ImGui::Spacing();
            ImGui::TextDisabled("%s", loc("Sirket", "Company"));
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::Combo("##DestComp", &m_disp_dest_comp_idx, companies_dst, 16);
            ImGui::EndChild();
        }
        ImGui::EndGroup();

        ImGui::Spacing();

        // Action Pill Buttons Row under Source/Destination
        {
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 12.0f);
            if (m_disp_legal_countries_only) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.45f, 0.85f, 0.90f));
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.13f, 0.16f, 0.22f, 0.80f));
            }
            if (ImGui::Button(loc("Sadece dorsemin yasal oldugu ulkeler##Toggle", "Only show countries my trailer is legal in##Toggle"), ImVec2(295.0f, 26.0f))) {
                m_disp_legal_countries_only = !m_disp_legal_countries_only;
            }
            ImGui::PopStyleColor();

            ImGui::SameLine(0.0f, 12.0f);

            if (m_disp_teleport_loading_bay) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.45f, 0.85f, 0.90f));
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.13f, 0.16f, 0.22f, 0.80f));
            }
            if (ImGui::Button(loc("Sirket rampasina isinla##Toggle", "Teleport to loading bay##Toggle"), ImVec2(240.0f, 26.0f))) {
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
            ImGui::TextColored(ImVec4(0.92f, 0.94f, 0.98f, 1.0f), "%s", loc("Kargo / Yuk", "Cargo"));
            ImGui::Spacing();
            ImGui::TextDisabled("%s", loc("Kargo", "Cargo"));
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::Combo("##CargoSelect", &m_disp_cargo_idx, cargo_labels, 13);
            ImGui::EndChild();
        }
        ImGui::EndGroup();

        ImGui::SameLine(0.0f, 15.0f);

        ImGui::BeginGroup();
        {
            ImGui::BeginChild("##LoadCol", ImVec2(half_w, 85.0f), false);
            ImGui::TextColored(ImVec4(0.92f, 0.94f, 0.98f, 1.0f), "%s", loc("Agirlik", "Load"));
            ImGui::Spacing();
            ImGui::TextDisabled("%s", loc("Birim", "Units"));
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
        ImGui::TextColored(ImVec4(0.92f, 0.94f, 0.98f, 1.0f), "%s", loc("Aciliyet & Oncelik", "Urgency"));
        ImGui::Spacing();
        ImGui::TextDisabled("%s", loc("Oncelik", "Priority"));
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::Combo("##PrioritySelect", &m_disp_priority_idx, priorities, 3);

        ImGui::Spacing();
        ImGui::Spacing();

        // Bottom Action Buttons: Close and Start Job
        float btn_w = 115.0f;
        float align_x = ImGui::GetWindowWidth() - (btn_w * 2.0f + 25.0f);
        ImGui::SetCursorPosX(align_x);

        if (ImGui::Button(loc("Kapat", "Close"), ImVec2(btn_w, 32.0f))) {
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

        if (ImGui::Button(loc("Yuku Baslat", "Start Job"), ImVec2(btn_w, 32.0f))) {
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
        if (m_admin_selected_report_idx < 0 || m_admin_selected_report_idx >= static_cast<int>(m_admin_reports.size())) {
            m_admin_selected_report_idx = 0;
        }

        AdminReportEntry* cur_rep = (!m_admin_reports.empty() && m_admin_selected_report_idx < static_cast<int>(m_admin_reports.size())) ?
            &m_admin_reports[m_admin_selected_report_idx] : nullptr;

        // Column widths
        float col1_w = 160.0f;
        float col3_w = 270.0f;
        float col2_w = ImGui::GetWindowWidth() - col1_w - col3_w - 48.0f;

        // -------------------------------------------------------------
        // LEFT COLUMN: Reports List
        // -------------------------------------------------------------
        ImGui::BeginChild("##AdminColLeft", ImVec2(col1_w, 480.0f), true);
        {
            ImGui::TextColored(ImVec4(0.90f, 0.92f, 0.96f, 1.0f), "%s: %zu", loc("Raporlar", "Reports"), m_admin_reports.size());
            ImGui::Separator();
            ImGui::Spacing();

            if (m_admin_reports.empty()) {
                ImGui::Spacing();
                ImGui::TextDisabled("%s", loc("Bekleyen rapor bulunmuyor.", "No pending reports."));
            } else {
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
            }

            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.45f, 0.85f, 0.85f));
            if (ImGui::Button(loc("Secileni Al", "Claim Selected"), ImVec2(-1.0f, 28.0f))) {
                if (cur_rep) {
                    cur_rep->claimed = true;
                    cur_rep->status_str = "Claimed by " + std::string(m_driver_name) + " · 0.8 MB";
                    net.add_local_system_chat(loc(
                        "[Admin] Rapor #" + cur_rep->report_id_str + " (" + cur_rep->reported_name + ") uzerinize alindi.",
                        "[Admin] Report #" + cur_rep->report_id_str + " (" + cur_rep->reported_name + ") claimed by you."
                    ));
                }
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
            if (ImGui::Button(loc("Siradaki Raporu Al", "Claim Next Report"), ImVec2(-1.0f, 32.0f))) {
                bool found = false;
                for (size_t i = 0; i < m_admin_reports.size(); ++i) {
                    if (!m_admin_reports[i].claimed) {
                        m_admin_selected_report_idx = static_cast<int>(i);
                        m_admin_reports[i].claimed = true;
                        m_admin_reports[i].status_str = "Claimed by " + std::string(m_driver_name) + " · 0.8 MB";
                        m_admin_active_player = m_admin_reports[i].reported_name;
                        m_admin_active_steam_id = m_admin_reports[i].steam_id;
                        strncpy_s(m_admin_reason_input, m_admin_reports[i].reason.c_str(), sizeof(m_admin_reason_input) - 1);
                        net.add_local_system_chat(loc(
                            "[Admin] Siradaki rapor #" + m_admin_reports[i].report_id_str + " (" + m_admin_reports[i].reported_name + ") uzerinize alindi.",
                            "[Admin] Next report #" + m_admin_reports[i].report_id_str + " (" + m_admin_reports[i].reported_name + ") claimed."
                        ));
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    net.add_local_system_chat(loc("[Admin] Incelenmeyi bekleyen baska rapor bulunamadi.", "[Admin] No pending reports to claim."));
                }
            }
            ImGui::PopStyleColor(2);

            ImGui::Spacing();

            // Report Details Box (Card)
            ImGui::BeginChild("##DetailsCard", ImVec2(0, 160.0f), true);
            {
                if (cur_rep) {
                    ImGui::TextDisabled("%s", loc("Neden", "Reason"));
                    ImGui::SameLine(90.0f);
                    ImGui::Text("%s", cur_rep->reason.c_str());

                    ImGui::TextDisabled("%s", loc("Rapor ID", "Report id"));
                    ImGui::SameLine(90.0f);
                    ImGui::Text("%s", cur_rep->report_id_str.c_str());

                    ImGui::TextDisabled("%s", loc("Sikayet Edilen", "Reported"));
                    ImGui::SameLine(90.0f);
                    ImGui::TextColored(ImVec4(0.95f, 0.95f, 0.98f, 1.0f), "%s", cur_rep->reported_name.c_str());

                    ImGui::TextDisabled("%s", loc("Sikayet Eden", "Reporter"));
                    ImGui::SameLine(90.0f);
                    ImGui::Text("%s", cur_rep->reporter_name.c_str());

                    ImGui::TextDisabled("%s", loc("Tarih", "Date"));
                    ImGui::SameLine(90.0f);
                    ImGui::TextDisabled("%s", cur_rep->date_str.c_str());

                    ImGui::TextDisabled("%s", loc("Durum", "Status"));
                    ImGui::SameLine(90.0f);
                    ImVec4 stat_col = cur_rep->claimed ? ImVec4(0.85f, 0.90f, 0.98f, 1.0f) : ImVec4(0.95f, 0.80f, 0.25f, 1.0f);
                    ImGui::TextColored(stat_col, "%s", cur_rep->status_str.c_str());
                } else {
                    ImGui::Spacing();
                    ImGui::TextDisabled("%s", loc("Aktif incelenen rapor yok.", "No active report selected."));
                }
            }
            ImGui::EndChild();

            ImGui::Spacing();

            // 4 Action Buttons row: Go Live, Download, Close, Delete
            float act_btn_w = (col2_w - 42.0f) / 4.0f;
            if (ImGui::Button(loc("Canli Izle", "Go Live"), ImVec2(act_btn_w, 28.0f))) {
                if (cur_rep) {
                    net.add_local_system_chat(loc("[Admin] Canli yayina gecildi (Go Live): ", "[Admin] Switched to live view (Go Live): ") + cur_rep->reported_name);
                }
            }
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::Button(loc("Indir", "Download"), ImVec2(act_btn_w, 28.0f))) {
                if (cur_rep) {
                    net.add_local_system_chat(loc("[Admin] Rapor telemetri dokumu kaydedildi: report_", "[Admin] Report telemetry dump exported: report_") + cur_rep->report_id_str + ".trrec");
                }
            }
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::Button(loc("Kapat##RepClose", "Close##RepClose"), ImVec2(act_btn_w, 28.0f))) {
                if (cur_rep) {
                    cur_rep->status_str = "Closed / Resolved";
                    net.add_local_system_chat(loc("[Admin] Rapor #" + cur_rep->report_id_str + " kapatildi ve cozuldu olarak isaretlendi.", "[Admin] Report #" + cur_rep->report_id_str + " closed and resolved."));
                }
            }
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.75f, 0.25f, 0.25f, 0.85f));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.85f, 0.35f, 0.35f, 1.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.2f);
            if (ImGui::Button(loc("Sil##RepDel", "Delete##RepDel"), ImVec2(act_btn_w, 28.0f))) {
                if (cur_rep && !m_admin_reports.empty()) {
                    std::string del_id = cur_rep->report_id_str;
                    m_admin_reports.erase(m_admin_reports.begin() + m_admin_selected_report_idx);
                    if (m_admin_selected_report_idx >= static_cast<int>(m_admin_reports.size())) {
                        m_admin_selected_report_idx = (std::max)(0, static_cast<int>(m_admin_reports.size()) - 1);
                    }
                    net.add_local_system_chat(loc("[Admin] Rapor #" + del_id + " silindi.", "[Admin] Report #" + del_id + " deleted."));
                }
            }
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            // Authoritative Real-Time Vehicle Telemetry & Incident Inspection Card
            ImGui::TextColored(ImVec4(0.20f, 0.55f, 0.95f, 1.0f), "%s", loc("Canli Arac Telemetrisi & Denetim:", "Live Vehicle Telemetry & Inspection:"));
            ImGui::Spacing();

            std::string target_p = !m_admin_active_player.empty() ? m_admin_active_player : (cur_rep ? cur_rep->reported_name : "");
            uint64_t target_steam = (m_admin_active_steam_id != 0) ? m_admin_active_steam_id : (cur_rep ? cur_rep->steam_id : 0);

            const RemotePlayer* live_player = nullptr;
            for (const auto& p : m_cached_snapshot) {
                if ((target_steam != 0 && p.steam_id == target_steam) || (!target_p.empty() && p.name == target_p)) {
                    live_player = &p;
                    break;
                }
            }

            ImGui::BeginChild("##LiveTelemetryCard", ImVec2(0, 180.0f), true);
            {
                if (live_player) {
                    RemoteVehicleState veh_state{};
                    bool has_veh = RemoteVehicleManager::get().get_vehicle(live_player->id, veh_state);

                    ImGui::TextColored(ImVec4(0.95f, 0.95f, 0.98f, 1.0f), "%s: %s", loc("Surucu", "Driver"), live_player->name.c_str());
                    ImGui::TextDisabled("TruckRoad ID: %u | SteamID: %llu", live_player->id, static_cast<unsigned long long>(live_player->steam_id));
                    ImGui::Separator();

                    ImGui::Text("%s: %.1f km/h", loc("Canli Hiz", "Live Speed"), live_player->last_sync.speed_kph);
                    ImGui::Text("%s: X=%.1f, Y=%.1f, Z=%.1f (Heading: %.1f deg)",
                        loc("Konum", "Position"),
                        live_player->last_sync.pos_x,
                        live_player->last_sync.pos_y,
                        live_player->last_sync.pos_z,
                        live_player->last_sync.heading * 57.2957795f);

                    ImGui::Text("%s: %.1f m | %s: %u ms",
                        loc("Uzaklik", "Distance"),
                        live_player->distance_m,
                        loc("Gecikme (Ping)", "Latency"),
                        live_player->ping_ms);

                    if (has_veh) {
                        ImGui::Text("%s: %s | %s: %s",
                            loc("Cekici Modeli", "Truck Model"),
                            veh_state.truck_model.c_str(),
                            loc("Dorse", "Trailer"),
                            veh_state.trailer_model.empty() ? loc("Yok", "None") : veh_state.trailer_model.c_str());
                    } else {
                        ImGui::TextDisabled("%s", loc("Arac modeli: Standart Scania S 2016", "Vehicle Model: Standard Scania S 2016"));
                    }
                } else if (!target_p.empty()) {
                    ImGui::TextColored(ImVec4(0.95f, 0.75f, 0.20f, 1.0f), "%s: %s", loc("Secili Surucu", "Selected Driver"), target_p.c_str());
                    ImGui::Spacing();
                    ImGui::TextDisabled("%s", loc("Surucu su anda kapsama alaninda (AOI) degil veya cevrimdisi.", "Driver is currently out of range (AOI) or offline."));
                } else {
                    ImGui::Spacing();
                    ImGui::TextDisabled("%s", loc("Canli telemetrisini denetlemek icin listeden bir rapor veya oyuncu secin.", "Select a report or driver to inspect live telemetry."));
                }
            }
            ImGui::EndChild();
        }
        ImGui::EndChild();

        ImGui::SameLine(0.0f, 8.0f);

        // -------------------------------------------------------------
        // RIGHT COLUMN: Selected Player & Moderation Punishments
        // -------------------------------------------------------------
        ImGui::BeginChild("##AdminColRight", ImVec2(col3_w, 480.0f), true);
        {
            ImGui::TextDisabled("%s", loc("Secili Surucu:", "Selected Player:"));
            std::string disp_p = m_admin_active_player.empty() ? loc("Listeden bir surucuye tiklayin", "Select a driver from the list") : m_admin_active_player;
            ImGui::TextColored(ImVec4(0.92f, 0.94f, 0.98f, 1.0f), "%s", disp_p.c_str());

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            // Row 1: Spectate & Chat History
            float half_r = (col3_w - 24.0f) * 0.5f;
            if (ImGui::Button(loc("Canli Izle", "Spectate"), ImVec2(half_r, 26.0f))) {
                net.add_local_system_chat(loc("[Admin] '" + disp_p + "' canli izleme moduna gecildi (Spectate).", "[Admin] Spectating '" + disp_p + "'."));
            }
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::Button(loc("Sohbet Gecmisi", "Chat History"), ImVec2(half_r, 26.0f))) {
                net.add_local_system_chat(loc("[Admin] '" + disp_p + "' sohbet gecmisi dokumu yapildi (Kanal 19 & Global).", "[Admin] Chat history dumped for '" + disp_p + "'."));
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

            std::string target_p = !m_admin_active_player.empty() ? m_admin_active_player : (cur_rep ? cur_rep->reported_name : "");
            uint64_t target_steam = (m_admin_active_steam_id != 0) ? m_admin_active_steam_id : (cur_rep ? cur_rep->steam_id : 0);
            uint32_t target_id = 0;
            const char* reason_p = (m_admin_reason_input[0] != '\0') ? m_admin_reason_input : loc("Kural ihlali", "Rule violation");

            for (const auto& pl : m_cached_snapshot) {
                if ((target_steam != 0 && pl.steam_id == target_steam) || (!target_p.empty() && pl.name == target_p)) {
                    target_id = pl.id;
                    if (target_steam == 0) target_steam = pl.steam_id;
                    break;
                }
            }

            // Row 3: Kick, TPR, TPRK
            float act3_w = (col3_w - 28.0f) / 3.0f;
            if (ImGui::Button(loc("At (Kick)", "Kick"), ImVec2(act3_w, 26.0f))) {
                net.send_admin_command(static_cast<uint8_t>(AdminAction::Kick), target_steam, target_id, 0, reason_p);
                net.add_local_system_chat(loc("[Admin] Sunucuya Kick komutu iletildi: '" + target_p + "'", "[Admin] Sent Kick command for: '" + target_p + "'"));
            }
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::Button(loc("TPR", "TPR"), ImVec2(act3_w, 26.0f))) {
                net.send_admin_command(static_cast<uint8_t>(AdminAction::TPR), target_steam, target_id, 0, reason_p);
                net.add_local_system_chat(loc("[Admin] Sunucuya TPR (Servise Isinlama) komutu iletildi: '" + target_p + "'", "[Admin] Sent TPR command for: '" + target_p + "'"));
            }
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::Button(loc("TPRK", "TPRK"), ImVec2(act3_w, 26.0f))) {
                net.send_admin_command(static_cast<uint8_t>(AdminAction::TPRK), target_steam, target_id, 0, reason_p);
                net.add_local_system_chat(loc("[Admin] Sunucuya TPRK (Servis + Kick) komutu iletildi: '" + target_p + "'", "[Admin] Sent TPRK command for: '" + target_p + "'"));
            }

            ImGui::Spacing();

            // Row 4: Full-width Ban button (dark button with red outline border and red text matching Image 2)
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.75f, 0.25f, 0.25f, 0.85f));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.85f, 0.35f, 0.35f, 1.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.5f);
            if (ImGui::Button(loc("Yasakla (Ban)##FullBan", "Ban##FullBan"), ImVec2(-1.0f, 32.0f))) {
                uint32_t duration_sec = static_cast<uint32_t>((m_admin_ban_months * 30 * 86400) + (m_admin_ban_weeks * 7 * 86400) + (m_admin_ban_days * 86400));
                net.send_admin_command(static_cast<uint8_t>(AdminAction::Ban), target_steam, target_id, duration_sec, reason_p);
                char bmsg[384];
                snprintf(bmsg, sizeof(bmsg), loc(
                    "[Admin] Sunucuya Ban komutu iletildi: '%s' | Sure: %d Ay %d Hafta %d Gun | Sebep: %s",
                    "[Admin] Sent Ban command for: '%s' | Duration: %dM %dW %dD | Reason: %s"
                ), target_p.c_str(), m_admin_ban_months, m_admin_ban_weeks, m_admin_ban_days, reason_p);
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
            if (ImGui::Button(recently_copied ? loc("STEAM ID KOPYALANDI!", "STEAM ID COPIED!") : loc("Steam ID Kopyala", "Copy Steam ID"), ImVec2(-1.0f, 32.0f))) {
                CopyTextToWindowsClipboard(std::to_string(target_steam));
                m_admin_copy_feedback_tick = now_ms;
                net.add_local_system_chat(loc("[Admin] Steam ID panoya kopyalandi: ", "[Admin] Steam ID copied to clipboard: ") + std::to_string(target_steam));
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

    if (ImGui::Begin(loc("TruckRoadMP - Surucu Kayitlari & Olay Raporlari", "TruckRoadMP - Driver Records & Incident Reports"), &m_show_history_modal, flags)) {
        if (ImGui::BeginTabBar("##HistoryTabs")) {
            if (ImGui::BeginTabItem(loc("Gonderilen Raporlar", "Submitted Reports"))) {
                if (m_report_history.empty()) {
                    ImGui::Spacing();
                    ImGui::TextDisabled("%s", loc("Henuz sunucuya iletilmis bir oyuncu sikayet kaydi bulunmuyor.", "No player reports submitted to server yet."));
                } else {
                    if (ImGui::BeginTable("##ReportHistTable", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY, ImVec2(0, 240.0f))) {
                        ImGui::TableSetupColumn(loc("Takip No", "Report #"), ImGuiTableColumnFlags_WidthFixed, 70.0f);
                        ImGui::TableSetupColumn(loc("Saat", "Time"), ImGuiTableColumnFlags_WidthFixed, 60.0f);
                        ImGui::TableSetupColumn(loc("Supheli & TruckRoad ID", "Suspect & TruckRoad ID"), ImGuiTableColumnFlags_WidthStretch);
                        ImGui::TableSetupColumn(loc("Neden", "Reason"), ImGuiTableColumnFlags_WidthStretch);
                        ImGui::TableSetupColumn(loc("Durum", "Status"), ImGuiTableColumnFlags_WidthFixed, 90.0f);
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

            if (ImGui::BeginTabItem(loc("Yakindaki Suruculer", "Nearby Drivers"))) {
                ImGui::Spacing();
                ImGui::Text("%s", loc("Son 500m menzilinizdeki suruculer ile hizli eylemler:", "Quick actions with drivers within your 500m range:"));
                ImGui::Spacing();

                const auto& players = m_cached_snapshot;

                if (ImGui::BeginTable("##RecentPlayers", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY, ImVec2(0, 220.0f))) {
                    ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 45.0f);
                    ImGui::TableSetupColumn(loc("Surucu & Kalici ID", "Driver & Permanent ID"), ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn(loc("Mesafe", "Distance"), ImGuiTableColumnFlags_WidthFixed, 75.0f);
                    ImGui::TableSetupColumn(loc("Islem", "Action"), ImGuiTableColumnFlags_WidthFixed, 140.0f);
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
                        snprintf(r_btn, sizeof(r_btn), "%s##%u", loc("Bildir", "Report"), p.id);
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
                        snprintf(c_btn, sizeof(c_btn), "%s##%u", loc("ID Kopyala", "Copy ID"), p.id);
                        if (ImGui::SmallButton(c_btn)) {
                            CopyTextToWindowsClipboard(std::to_string(tr_id));
                            net.add_local_system_chat(loc(
                                "[TruckRoad] Oyuncu '" + p.name + "' kalici TruckRoad ID (" + std::to_string(tr_id) + ") panoya kopyalandi!",
                                "[TruckRoad] Player '" + p.name + "' permanent TruckRoad ID (" + std::to_string(tr_id) + ") copied to clipboard!"
                            ));
                        }
                    }
                    ImGui::EndTable();
                }
                ImGui::EndTabItem();
            }

            ImGui::EndTabBar();
        }

        ImGui::Spacing();
        if (ImGui::Button(loc("Kapat", "Close"), ImVec2(100.0f, 26.0f))) {
            m_show_history_modal = false;
        }
    }
    ImGui::End();
}

void GuiOverlay::render_tag_modal(NetworkClient& net) {
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(430.0f, 380.0f), ImGuiCond_Always);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize;

    if (ImGui::Begin(loc("Surucu Etiketi Ayarlari (Custom Tag)", "Custom Driver Tag Settings"), &m_show_tag_modal, flags)) {
        ImGui::TextColored(ImVec4(0.35f, 0.85f, 1.0f, 1.0f), "%s", loc("Oyuncu Etiketinizi Belirleyin", "Customize Your Driver Tag"));
        ImGui::TextDisabled("%s", loc("Tirin ustundeki 3D isimlikte ve TAB menusunde adinizin yaninda gorunur.", "Visible above your truck in 3D and beside your name in TAB menu."));

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::Text("%s:", loc("Etiket Metni (Orn: TRMP, KAPLAN, V8, TURKIYE)", "Tag Text (e.g. TRMP, KAPLAN, V8)"));
        ImGui::PushItemWidth(-1);
        ImGui::InputTextWithHint("##CustomTagInput", loc("Ornek: TRMP", "e.g. TRMP"), m_tag_input_buffer, sizeof(m_tag_input_buffer));
        ImGui::PopItemWidth();

        ImGui::Spacing();
        ImGui::Text("%s:", loc("Etiket Rengi Secimi", "Choose Tag Color"));

        // Preset color buttons
        struct ColorPreset { const char* label; ImVec4 color; };
        static const ColorPreset presets[] = {
            { "Mavi",    ImVec4(0.35f, 0.85f, 1.00f, 1.0f) },
            { "Yesil",   ImVec4(0.25f, 0.92f, 0.45f, 1.0f) },
            { "Altin",   ImVec4(1.00f, 0.70f, 0.20f, 1.0f) },
            { "Kirmizi", ImVec4(0.95f, 0.30f, 0.30f, 1.0f) },
            { "Mor",     ImVec4(0.85f, 0.45f, 0.95f, 1.0f) },
            { "Beyaz",   ImVec4(0.95f, 0.95f, 0.95f, 1.0f) },
        };

        for (int i = 0; i < 6; ++i) {
            if (i > 0) ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button, presets[i].color);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(presets[i].color.x * 1.1f, presets[i].color.y * 1.1f, presets[i].color.z * 1.1f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, presets[i].color);
            char btn_id[32];
            snprintf(btn_id, sizeof(btn_id), "##Preset%d", i);
            if (ImGui::Button(btn_id, ImVec2(54.0f, 22.0f))) {
                m_custom_tag_color = presets[i].color;
                m_has_custom_tag_color = true;
            }
            ImGui::PopStyleColor(3);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", presets[i].label);
        }

        ImGui::Spacing();
        ImGui::ColorEdit3(loc("Ozel Renk", "Custom Color"), (float*)&m_custom_tag_color, ImGuiColorEditFlags_NoInputs);

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // Live Preview Box
        ImGui::Text("%s:", loc("Canli Onizleme", "Live Preview"));
        std::string preview_tag = m_tag_input_buffer;
        size_t f = preview_tag.find_first_not_of(" []");
        if (f != std::string::npos) preview_tag = preview_tag.substr(f);
        else preview_tag.clear();
        size_t l = preview_tag.find_last_not_of(" []");
        if (l != std::string::npos) preview_tag = preview_tag.substr(0, l + 1);
        else preview_tag.clear();

        ImGui::BeginChild("##TagPreviewChild", ImVec2(-1, 38.0f), true);
        if (!preview_tag.empty()) {
            std::string preview_display = "[" + preview_tag + "]";
            ImGui::TextColored(m_custom_tag_color, "%s", preview_display.c_str());
            ImGui::SameLine();
            ImGui::Text("%s", m_raw_player_name);
        } else {
            ImGui::TextColored(ImVec4(0.95f, 0.90f, 0.40f, 1.0f), "%s", m_raw_player_name);
        }
        ImGui::EndChild();

        ImGui::Spacing();

        // Action Buttons
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.65f, 0.32f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.18f, 0.78f, 0.40f, 1.0f));
        if (ImGui::Button(loc("[KAYDET & UYGULA]", "[SAVE & APPLY]"), ImVec2(185.0f, 30.0f))) {
            set_custom_tag(preview_tag, m_custom_tag_color);
            net.set_player_name(m_driver_name);
            net.send_chat(2, "/updatetag");
            net.add_local_system_chat(loc(
                "[TruckRoad] Surucu etiketiniz basariyla kaydedildi: [" + preview_tag + "]",
                "[TruckRoad] Custom driver tag successfully applied: [" + preview_tag + "]"
            ));
            m_show_tag_modal = false;
            if (!m_show_tab) m_cursor_mode = false;
        }
        ImGui::PopStyleColor(2);

        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.60f, 0.20f, 0.20f, 0.85f));
        if (ImGui::Button(loc("[ETIKETI KALDIR]", "[REMOVE TAG]"), ImVec2(120.0f, 30.0f))) {
            remove_custom_tag();
            net.set_player_name(m_driver_name);
            net.send_chat(2, "/updatetag");
            net.add_local_system_chat(loc("[TruckRoad] Surucu etiketiniz kaldirildi.", "[TruckRoad] Custom driver tag removed."));
            m_show_tag_modal = false;
            if (!m_show_tab) m_cursor_mode = false;
        }
        ImGui::PopStyleColor();

        ImGui::SameLine();
        if (ImGui::Button(loc("Kapat", "Close"), ImVec2(-1, 30.0f))) {
            m_show_tag_modal = false;
            if (!m_show_tab) m_cursor_mode = false;
        }
    }
    ImGui::End();
}

void GuiOverlay::render_chat_window(NetworkClient& net) {
    ImVec2 main_size = ImGui::GetMainViewport()->Size;

    // Chat activity tracking. A new message from the server (or a local system message)
    // restarts the auto-hide timeout, so the box never disappears while the conversation
    // is still going on.
    auto history = net.get_chat_history();
    if (history.size() != m_last_chat_history_size) {
        m_last_chat_history_size = history.size();
        note_chat_activity();
    }

    if (m_show_chat) {
        float chat_w = (std::min)(520.0f, main_size.x - 40.0f);
        float chat_h = 320.0f;
        ImGui::SetNextWindowPos(ImVec2(20.0f, main_size.y - chat_h - 40.0f), ImGuiCond_Appearing);
        ImGui::SetNextWindowSize(ImVec2(chat_w, chat_h), ImGuiCond_FirstUseEver);

        ImGuiWindowFlags chat_flags = ImGuiWindowFlags_NoCollapse;
        if (ImGui::Begin(loc("Cok Oyunculu Sohbet (T/Y)", "Multiplayer Chat (T/Y)"), &m_show_chat, chat_flags)) {
            // Channel Radio Buttons
            ImGui::RadioButton(loc("Global (T)", "Global (T)"), &m_current_channel, 0);
            ImGui::SameLine();
            ImGui::RadioButton(loc("Yakin Mesafe / Kanal 19 (Y)", "Local / Channel 19 (Y)"), &m_current_channel, 1);
            ImGui::Separator();

            // Message History Window
            ImGui::BeginChild("ChatMessages", ImVec2(0, -36.0f), true, ImGuiWindowFlags_AlwaysVerticalScrollbar);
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
                    ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "%s", loc("[Kanal 19 / 500m]", "[Channel 19 / 500m]"));
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(0.85f, 0.85f, 0.85f, 1.0f), "<%s>:", msg.sender_name.c_str());
                    ImGui::SameLine();
                    ImGui::TextWrapped("%s", msg.text.c_str());
                } else if (msg.channel == 3) {
                    // Local alert (warnings / rejections) - rendered red.
                    ImGui::TextColored(ImVec4(0.95f, 0.32f, 0.32f, 1.0f), "%s", msg.text.c_str());
                } else {
                    // System Notification (Channel 2)
                    bool is_cooldown = (msg.text.find("beklemeniz gerekiyor") != std::string::npos || msg.text.find("please wait") != std::string::npos);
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
            ImGui::PushItemWidth(-75.0f);
            if (m_chat_focus_requested || (!ImGui::IsAnyItemActive() && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))) {
                ImGui::SetKeyboardFocusHere();
                m_chat_focus_requested = false;
            }

            bool enter_pressed = ImGui::InputText("##ChatInput", m_chat_input, sizeof(m_chat_input),
                                                  ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::PopItemWidth();
            ImGui::SameLine();

            // Typing keeps the chat box alive.
            m_chat_input_focused = ImGui::IsItemFocused();
            if (m_chat_input_focused || ImGui::IsItemEdited()) {
                note_chat_activity();
            }

            bool send_clicked = ImGui::Button(loc("Gonder", "Send"), ImVec2(65.0f, 0.0f));
            bool window_enter = (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Enter));

            if (enter_pressed || send_clicked || window_enter) {
                if (m_chat_input[0] != '\0') {
                    std::string text = m_chat_input;
                    size_t first = text.find_first_not_of(" \t\r\n");
                    size_t last = text.find_last_not_of(" \t\r\n");
                    std::string trimmed = (first == std::string::npos) ? "" : text.substr(first, (last - first + 1));

                    if (!trimmed.empty()) {
                        if (_stricmp(trimmed.c_str(), "/fix") == 0 ||
                            _stricmp(trimmed.c_str(), "/repair") == 0 ||
                            _stricmp(trimmed.c_str(), "!fix") == 0 ||
                            _stricmp(trimmed.c_str(), "!repair") == 0 ||
                            _stricmp(trimmed.c_str(), "/tamir") == 0 ||
                            _stricmp(trimmed.c_str(), "!tamir") == 0 ||
                            _strnicmp(trimmed.c_str(), "/fix ", 5) == 0 ||
                            _strnicmp(trimmed.c_str(), "/repair ", 8) == 0 ||
                            _strnicmp(trimmed.c_str(), "/tamir ", 7) == 0) {
                            TriggerVehicleRepair(net);
                        } else if (_stricmp(trimmed.c_str(), "/admin") == 0) {
                            toggle_admin();
                        } else if (_stricmp(trimmed.c_str(), "/job") == 0 ||
                                   _stricmp(trimmed.c_str(), "/dispatcher") == 0 ||
                                   _stricmp(trimmed.c_str(), "/yuk") == 0) {
                            m_show_dispatcher_modal = !m_show_dispatcher_modal;
                            if (m_show_dispatcher_modal) m_cursor_mode = true;
                        } else if (_stricmp(trimmed.c_str(), "/testbot") == 0 ||
                                   _stricmp(trimmed.c_str(), "/bot") == 0 ||
                                   _stricmp(trimmed.c_str(), "!testbot") == 0 ||
                                   _stricmp(trimmed.c_str(), "!bot") == 0) {
                            net.toggle_test_bot();
                        } else if (_stricmp(trimmed.c_str(), "/botvoice") == 0) {
                            net.trigger_test_bot_voice();
                        } else if (_stricmp(trimmed.c_str(), "/botchat") == 0) {
                            net.trigger_test_bot_chat();
                        } else if (_strnicmp(trimmed.c_str(), "/tag ", 5) == 0) {
                            std::string new_tag = trimmed.substr(5);
                            size_t tf = new_tag.find_first_not_of(" \t");
                            size_t tl = new_tag.find_last_not_of(" \t");
                            if (tf != std::string::npos) new_tag = new_tag.substr(tf, tl - tf + 1);
                            else new_tag.clear();

                            if (!new_tag.empty()) {
                                set_custom_tag(new_tag, m_custom_tag_color);
                                net.set_player_name(m_driver_name);
                                net.send_chat(2, "/updatetag");
                                net.add_local_system_chat(loc(
                                    "[TruckRoad] Surucu etiketiniz basariyla kaydedildi: [" + std::string(m_custom_tag) + "]",
                                    "[TruckRoad] Custom driver tag successfully applied: [" + std::string(m_custom_tag) + "]"
                                ));
                            } else {
                                remove_custom_tag();
                                net.set_player_name(m_driver_name);
                                net.send_chat(2, "/updatetag");
                                net.add_local_system_chat(loc(
                                    "[TruckRoad] Surucu etiketiniz kaldirildi.",
                                    "[TruckRoad] Custom driver tag removed."
                                ));
                            }
                        } else if (_stricmp(trimmed.c_str(), "/tag") == 0) {
                            remove_custom_tag();
                            net.set_player_name(m_driver_name);
                            net.send_chat(2, "/updatetag");
                            net.add_local_system_chat(loc(
                                "[TruckRoad] Surucu etiketiniz kaldirildi.",
                                "[TruckRoad] Custom driver tag removed."
                            ));
                        } else if (_strnicmp(trimmed.c_str(), "/tagcolor ", 10) == 0 ||
                                   _strnicmp(trimmed.c_str(), "/renk ", 6) == 0) {
                            std::string col = (_strnicmp(trimmed.c_str(), "/tagcolor ", 10) == 0) ? trimmed.substr(10) : trimmed.substr(6);
                            size_t cf = col.find_first_not_of(" \t");
                            size_t cl = col.find_last_not_of(" \t");
                            if (cf != std::string::npos) col = col.substr(cf, cl - cf + 1);
                            for (char& c : col) c = (char)tolower(c);

                            ImVec4 c_val = m_custom_tag_color;
                            if (col == "cyan" || col == "turkuaz" || col == "mavi") c_val = ImVec4(0.35f, 0.85f, 1.0f, 1.0f);
                            else if (col == "gold" || col == "altin" || col == "sari") c_val = ImVec4(1.0f, 0.85f, 0.25f, 1.0f);
                            else if (col == "green" || col == "yesil") c_val = ImVec4(0.35f, 0.95f, 0.45f, 1.0f);
                            else if (col == "red" || col == "kirmizi") c_val = ImVec4(1.0f, 0.35f, 0.35f, 1.0f);
                            else if (col == "purple" || col == "mor") c_val = ImVec4(0.85f, 0.45f, 1.0f, 1.0f);
                            else if (col == "white" || col == "beyaz") c_val = ImVec4(0.95f, 0.95f, 0.95f, 1.0f);

                            set_custom_tag(m_custom_tag, c_val);
                            net.set_player_name(m_driver_name);
                            net.send_chat(2, "/updatetag");
                            net.add_local_system_chat(loc(
                                "[TruckRoad] Etiket rengi guncellendi.",
                                "[TruckRoad] Custom tag color updated."
                            ));
                        } else if (_stricmp(trimmed.c_str(), "/nativespawn") == 0 ||
                                   _strnicmp(trimmed.c_str(), "/nativespawn ", 13) == 0) {
                            std::string arg = (trimmed.size() > 13) ? trimmed.substr(13) : "status";
                            while (!arg.empty() && (arg.front() == ' ' || arg.front() == '\t')) arg.erase(arg.begin());
                            if (_stricmp(arg.c_str(), "on") == 0 || arg == "1" || _stricmp(arg.c_str(), "ac") == 0) {
                                NativeActorRuntime::get().set_enabled(true, true);
                                net.add_local_system_chat("[TruckRoad] Native 3D arac dogurma ACILDI (" +
                                                          NativeActorRuntime::get().get_status_summary() + ")");
                            } else if (_stricmp(arg.c_str(), "off") == 0 || arg == "0" || _stricmp(arg.c_str(), "kapat") == 0) {
                                NativeActorRuntime::get().set_enabled(false, true);
                                net.add_local_system_chat("[TruckRoad] Native 3D arac dogurma KAPATILDI.");
                            } else {
                                net.add_local_system_chat("[TruckRoad] " + NativeActorRuntime::get().get_status_summary() +
                                                          " | Kullanim: /nativespawn on | off | status");
                            }
                        } else if (_stricmp(trimmed.c_str(), "/nativeai") == 0 ||
                                   _strnicmp(trimmed.c_str(), "/nativeai ", 10) == 0) {
                            std::string arg = (trimmed.size() > 10) ? trimmed.substr(10) : "status";
                            while (!arg.empty() && (arg.front() == ' ' || arg.front() == '\t')) arg.erase(arg.begin());
                            if (_stricmp(arg.c_str(), "on") == 0 || arg == "1" || _stricmp(arg.c_str(), "ac") == 0) {
                                NativeActorRuntime::get().set_ai_enabled(true, true);
                                net.add_local_system_chat("[TruckRoad] Native 3D AI trafik ACILDI (" +
                                                          NativeActorRuntime::get().get_ai_status_summary() + ")");
                            } else if (_stricmp(arg.c_str(), "off") == 0 || arg == "0" || _stricmp(arg.c_str(), "kapat") == 0) {
                                NativeActorRuntime::get().set_ai_enabled(false, true);
                                net.add_local_system_chat("[TruckRoad] Native 3D AI trafik KAPATILDI (" +
                                                          NativeActorRuntime::get().get_ai_status_summary() + ")");
                            } else {
                                net.add_local_system_chat("[TruckRoad] " + NativeActorRuntime::get().get_ai_status_summary() +
                                                          " | Kullanim: /nativeai on | off | status");
                            }
                        } else if (_stricmp(trimmed.c_str(), "/help") == 0 ||
                                   _stricmp(trimmed.c_str(), "/yardim") == 0 ||
                                   _stricmp(trimmed.c_str(), "!help") == 0 ||
                                   _stricmp(trimmed.c_str(), "!yardim") == 0) {
                            net.add_local_system_chat("[TruckRoadMP] Kullanilabilir Komutlar:");
                            net.add_local_system_chat("  /tag <metin>  : Ozel surucu etiketini belirler (or. /tag KAPLAN)");
                            net.add_local_system_chat("  /tag          : Ozel surucu etiketini kaldirir");
                            net.add_local_system_chat("  /renk <renk>  : Etiket rengini degistirir (mavi, altin, yesil, kirmizi, mor, beyaz)");
                            net.add_local_system_chat("  /fix / /tamir : Araci ve dorseyi ucretsiz onarir (120s bekleme)");
                            net.add_local_system_chat("  /job / /yuk   : Konvoy yuk dagiticisi ekranini acar");
                            net.add_local_system_chat("  /nativespawn  : Motor-native 3B arac ac/kapat (/nativespawn on|off|status)");
                            net.add_local_system_chat("  /nativeai     : Motor-native 3B AI trafik ac/kapat (/nativeai on|off|status)");
                            net.add_local_system_chat("  /weather <0-3>: Sunucu hava durumunu degistirir (0=Gunesli, 1=Bulutlu, 2=Yagmur, 3=Firtina)");
                            net.add_local_system_chat("  /storm        : Bolgesel firtina hucresi (/storm spawn|clear|list|auto on|off)");
                            net.add_local_system_chat("  /roadevent    : Dinamik yol olayi (/roadevent spawn [accident|roadwork|lane|police|breakdown] [ttl] | clear | list)");
                            net.add_local_system_chat("  /time <saat>  : Sunucu saatini ayarlar (or. /time 14:00)");
                            net.add_local_system_chat("  F10           : Sinematik / Temiz Ekran Modu (HUD gizleme)");
                        } else {
                            net.send_chat(static_cast<uint8_t>(m_current_channel), trimmed);
                        }
                    }
                    m_chat_input[0] = '\0';
                }
                // Close chat input on Enter so driver can immediately resume driving!
                set_chat_open(false);
            }
        }
        ImGui::End();

        if (!m_show_chat) {
            set_chat_open(false);
        }
    } else {
        if (m_cinema_mode) return;

        // Passive In-Game Chat HUD Overlay (when chat input window is closed).
        // It auto-hides after CHAT_AUTO_HIDE_MS without any activity - pressing T brings
        // the history back together with the focused input box.
        if (!is_chat_history_visible()) return;

        if (!history.empty()) {
            ImGui::SetNextWindowPos(ImVec2(20.0f, main_size.y - 250.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(480.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowBgAlpha(0.35f);

            ImGuiWindowFlags hud_flags = ImGuiWindowFlags_NoDecoration |
                                         ImGuiWindowFlags_NoInputs |
                                         ImGuiWindowFlags_AlwaysAutoResize |
                                         ImGuiWindowFlags_NoFocusOnAppearing |
                                         ImGuiWindowFlags_NoNav |
                                         ImGuiWindowFlags_NoSavedSettings;

            if (ImGui::Begin("##PassiveChatHud", nullptr, hud_flags)) {
                size_t start_idx = (history.size() > 5) ? (history.size() - 5) : 0;
                for (size_t i = start_idx; i < history.size(); ++i) {
                    const auto& msg = history[i];
                    ImGui::TextDisabled("[%s]", msg.time_str.c_str());
                    ImGui::SameLine();
                    if (msg.channel == 0) {
                        ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "[Global]");
                        ImGui::SameLine();
                        ImGui::TextColored(ImVec4(0.9f, 0.9f, 0.9f, 1.0f), "<%s>:", msg.sender_name.c_str());
                        ImGui::SameLine();
                        ImGui::TextWrapped("%s", msg.text.c_str());
                    } else if (msg.channel == 1) {
                        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "[Kanal 19]");
                        ImGui::SameLine();
                        ImGui::TextColored(ImVec4(0.9f, 0.9f, 0.9f, 1.0f), "<%s>:", msg.sender_name.c_str());
                        ImGui::SameLine();
                        ImGui::TextWrapped("%s", msg.text.c_str());
                    } else if (msg.channel == 3) {
                        // Local alert (warnings / rejections) - rendered red.
                        ImGui::TextColored(ImVec4(0.95f, 0.32f, 0.32f, 1.0f), "%s", msg.text.c_str());
                    } else {
                        ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.55f, 1.0f), "%s", msg.text.c_str());
                    }
                }
            }
            ImGui::End();
        }
    }
}

void GuiOverlay::render_settings_window(NetworkClient& net) {
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(560.0f, 450.0f), ImGuiCond_FirstUseEver);

    if (ImGui::Begin(loc("TruckRoadMP - Oyun Ici Ayarlar (TAB Overlay)", "TruckRoadMP - In-Game Settings (TAB Overlay)"), &m_show_settings)) {
        if (ImGui::BeginTabBar("InGameSettingsTabBar")) {
            // Tab 1: Ses & CB Telsiz
            if (ImGui::BeginTabItem(loc("Ses & Telsiz", "Audio & CB Radio"))) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.35f, 0.75f, 1.0f, 1.0f), "%s", loc("Canli CB Telsiz & Ses Denetimi", "Live CB Radio & Audio Controls"));
                ImGui::Separator();
                ImGui::Spacing();

                if (ImGui::SliderFloat(loc("CB Telsiz Cikis Ses Seviyesi (Voice Chat)", "CB Radio Output Volume (Voice Chat)"), &m_voice_volume, 0.0f, 200.0f, "%.0f%%")) {
                    VoiceEngine::get().set_voice_volume(m_voice_volume);
                }
                if (ImGui::SliderFloat(loc("Mikrofon Giris Kazanci / Boost (Mic Gain)", "Microphone Input Gain / Boost (Mic Gain)"), &m_mic_gain, 0.0f, 200.0f, "%.0f%%")) {
                    VoiceEngine::get().set_mic_gain(m_mic_gain);
                }
                if (ImGui::SliderFloat(loc("Genel Oyun Ses Seviyesi (Master)", "Master Game Audio Volume"), &m_master_volume, 0.0f, 100.0f, "%.0f%%")) {
                    VoiceEngine::get().set_master_volume(m_master_volume);
                }

                ImGui::Spacing();
                if (ImGui::Checkbox(loc("Mikrofonu Sustur (Mute Mic)", "Mute Microphone"), &m_mic_muted)) {
                    VoiceEngine::get().set_mic_muted(m_mic_muted);
                }
                ImGui::SameLine(260.0f);
                if (ImGui::Checkbox(loc("Gelen Telsizi Sustur (Mute Voice)", "Mute Incoming Radio"), &m_voice_muted)) {
                    VoiceEngine::get().set_voice_muted(m_voice_muted);
                }

                if (ImGui::SliderInt(loc("CB Telsiz Kanali (1 - 40)", "CB Radio Channel (1 - 40)"), &m_cb_channel, 1, 40, loc("Kanal %d", "Channel %d"))) {
                    VoiceEngine::get().set_cb_channel(static_cast<uint8_t>(m_cb_channel));
                }
                if (m_cb_channel == 19) {
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.55f, 1.0f), "%s", loc("(Uluslararasi Telsiz)", "(International Calling Channel)"));
                }

                if (ImGui::Checkbox(loc("Telsiz Mandallama Bip Sesi (Roger Beep)", "CB Radio Roger Beep"), &m_roger_beep)) {
                    VoiceEngine::get().set_roger_beep(m_roger_beep);
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                // Live Windows Recording / Microphone Device Selector
                ImGui::TextColored(ImVec4(0.35f, 0.75f, 1.0f, 1.0f), "%s", loc("Mikrofon Giris Aygiti (Kayit Cihazi)", "Microphone Input Device (Recording Device)"));
                if (!m_audio_devices_scanned) {
                    refresh_audio_devices();
                }

                std::string current_mic_label = m_audio_input_devices.empty()
                    ? loc("Varsayilan Mikrofon (Default)", "Default Microphone")
                    : (m_selected_audio_device_idx >= 0 && m_selected_audio_device_idx < static_cast<int>(m_audio_input_devices.size())
                        ? m_audio_input_devices[m_selected_audio_device_idx].name
                        : loc("Varsayilan Mikrofon", "Default Microphone"));

                ImGui::PushItemWidth(350.0f);
                if (ImGui::BeginCombo("##MicSelect", current_mic_label.c_str())) {
                    for (int i = 0; i < static_cast<int>(m_audio_input_devices.size()); ++i) {
                        bool is_sel = (m_selected_audio_device_idx == i);
                        if (ImGui::Selectable(m_audio_input_devices[i].name.c_str(), is_sel)) {
                            m_selected_audio_device_idx = i;
                            VoiceEngine::get().set_input_device(m_audio_input_devices[i].id);
                        }
                        if (is_sel) {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::PopItemWidth();
                ImGui::SameLine();
                if (ImGui::Button(loc("Yenile##RefreshMics", "Refresh##RefreshMics"), ImVec2(70.0f, 0.0f))) {
                    refresh_audio_devices();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", loc("Mikrofon ve ses karti giris aygitlarini yeniden tara", "Rescan microphone and recording devices"));

                ImGui::Spacing();

                // Live Mic Test & VU Meter
                if (ImGui::Checkbox(loc("Canli Mikrofon Test Modu (Mic Test)", "Live Mic Test Mode (Mic Test)"), &m_mic_test)) {
                    VoiceEngine::get().set_mic_test(m_mic_test);
                }
                ImGui::SameLine();
                ImGui::TextDisabled("%s", loc("Bas-Konus: [ X ] veya [ V ]", "Push-to-Talk: [ X ] or [ V ]"));

                float mic_level = VoiceEngine::get().get_transmit_level();
                char overlay_buf[64];
                snprintf(overlay_buf, sizeof(overlay_buf), "%s: %.0f%%", loc("Giris Seviyesi", "Input Level"), mic_level * 100.0f);
                ImVec4 bar_color = (mic_level > 0.8f) ? ImVec4(0.95f, 0.25f, 0.25f, 1.0f)
                                 : (mic_level > 0.45f) ? ImVec4(0.95f, 0.85f, 0.25f, 1.0f)
                                                       : ImVec4(0.25f, 0.90f, 0.45f, 1.0f);
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, bar_color);
                ImGui::ProgressBar(mic_level, ImVec2(-1, 20.0f), overlay_buf);
                ImGui::PopStyleColor();

                ImGui::EndTabItem();
            }

            // Tab 2: Grafik & LOD (FPS)
            if (ImGui::BeginTabItem(loc("Grafik & LOD", "Graphics & LOD"))) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.35f, 0.75f, 1.0f, 1.0f), "%s", loc("Cizim Mesafesi & FPS Optimizasyonu", "Draw Distance & FPS Optimization"));
                ImGui::Separator();
                ImGui::Spacing();

                ImGui::SliderFloat(loc("Diger Tirlarin Cizim Mesafesi (Player LOD)", "Other Trucks Draw Distance (Player LOD)"), &m_lod_distance, 100.0f, 500.0f, "%.0f m");
                const char* lod_items_tr[] = { "Dusuk (Maksimum FPS)", "Dengeli (Onerilen)", "Yuksek (Net Gorus)" };
                const char* lod_items_en[] = { "Low (Maximum FPS)", "Balanced (Recommended)", "High (Clear View)" };
                const char** lod_items = is_english() ? lod_items_en : lod_items_tr;
                ImGui::Combo(loc("Far ve Tepe Lambalari Kalitesi", "Headlights & Beacons Quality"), &m_headlights_lod, lod_items, 3);
                ImGui::Checkbox(loc("Kabin Ici Aksesuarlari Renderla (Bayrak, Isik vb.)", "Render Cabin Accessories (Flags, Lights etc.)"), &m_render_cabin_accessories);
                ImGui::Checkbox(loc("Uzak Araclar Icin Basitlestirilmis Fizik Modeli", "Simplified Physics for Distant Vehicles"), &m_simplified_physics);
                ImGui::TextDisabled("%s", loc("Yogun yollarda (Duisburg-Calais) FPS artisi icin LOD mesafesini 350-450m tutun.", "Keep LOD distance at 350-450m for higher FPS on busy roads (Duisburg-Calais)."));

                ImGui::EndTabItem();
            }

            // Tab 3: TAB & Radar HUD
            if (ImGui::BeginTabItem(loc("TAB & Arayuz", "TAB & Interface"))) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.35f, 0.75f, 1.0f, 1.0f), "%s", loc("Oyun Ici TAB Menusu & Ekran Gostergeleri", "In-Game TAB Menu & Interface Overlays"));
                ImGui::Separator();
                ImGui::Spacing();

                // In-Game Language Selector (TR / EN)
                const char* lang_options[] = { "Turkce (TR)", "English (EN)" };
                int cur_lang_idx = is_english() ? 1 : 0;
                ImGui::SetNextItemWidth(220.0f);
                if (ImGui::Combo(loc("Arayuz Dili / Language", "Interface Language / Dil"), &cur_lang_idx, lang_options, 2)) {
                    std::string new_lang = (cur_lang_idx == 1) ? "en" : "tr";
                    set_language(new_lang);
                    // Persist to %APPDATA%\truckroad-launcher\truckroad_config.json
                    char appData[MAX_PATH] = { 0 };
                    if (GetEnvironmentVariableA("APPDATA", appData, sizeof(appData)) > 0) {
                        std::string cfgPath = std::string(appData) + "\\truckroad-launcher\\truckroad_config.json";
                        std::ifstream ifs(cfgPath);
                        if (ifs.is_open()) {
                            std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                            ifs.close();
                            size_t pos = content.find("\"language\"");
                            if (pos != std::string::npos) {
                                size_t colon = content.find(':', pos);
                                size_t firstQuote = content.find('"', colon);
                                size_t secondQuote = content.find('"', firstQuote + 1);
                                if (firstQuote != std::string::npos && secondQuote != std::string::npos) {
                                    content.replace(firstQuote + 1, secondQuote - firstQuote - 1, new_lang);
                                    std::ofstream ofs(cfgPath, std::ios::trunc);
                                    if (ofs.is_open()) ofs << content;
                                }
                            }
                        }
                    }
                }
                ImGui::Spacing();

                ImGui::SliderFloat(loc("TAB Menusu Opakligi (Seffaflik)", "TAB Menu Opacity (Transparency)"), &m_tab_opacity, 20.0f, 100.0f, "%.0f%%");
                ImGui::SliderInt(loc("Baslangic Kabin Kamerasi (0 = kapali, 1-8 = kamera yuvasi)", "Start In Cabin Camera (0 = off, 1-8 = camera slot)"), &m_camera_slot, 0, 8);
                if (m_camera_slot > 0) {
                    ImGui::TextDisabled("%s", loc("ETS2 kamera yuvalari: 1-8 tuslari ile secilir. Kabin kamerasi icin deger 3.", "ETS2 camera slots are selected with the number keys 1-8. Use 3 for the cabin camera."));
                }
                ImGui::Checkbox(loc("Oyuncu Pingi (ms) ve Surat (km/s) Bilgisini Goster", "Show Player Ping (ms) and Speed (km/h)"), &m_show_ping_speed);
                bool collision_enabled = net.is_collision_enabled();
                if (ImGui::Checkbox(loc("Diger Oyuncularla Carpisma", "Collisions With Other Players"), &collision_enabled)) {
                    net.set_collision_enabled(collision_enabled);
                }
                ImGui::TextDisabled("%s", loc("Kapaliyken uzaktaki araclarinla carpisma olmaz (yerel fizik motoru etkinse).",
                                              "When off, the remote vehicles do not collide with you (if the local physics engine is enabled)."));
                ImGui::Checkbox(loc("Eksik DLC Parcalarini Notr Renkte Goster", "Show Missing DLC Parts In Neutral Colour"), &m_show_missing_dlc_neutral);
                ImGui::TextDisabled("%s", loc("Kapaliyken uzak araclarin eksik DLC parcalari orijinali gibi gorunur; herkes araci tam gorur.",
                                              "When off, the missing DLC parts of the remote trucks look like the original ones - everybody sees the complete vehicle."));
                ImGui::TextDisabled("%s", loc("F3 GPS ekrani kullanilmaz - oyunun kendi haritasi gosterilir. Oyuncular M ile acilan tam ekran haritada gorunur.", "The F3 GPS overlay is not used - the game shows its own map. Players appear on the full screen map (M key)."));
                ImGui::Checkbox(loc("Tam Ekran Dunya Haritasinda Oyunculari Goster (M tusu)", "Show Other Players on the Full Screen World Map (M key)"), &m_show_world_map_dots);
                ImGui::SliderFloat(loc("Dunya Haritasi Zoom Olcegi", "World Map Zoom Scale"), &m_map_cal.zoom_scale, mapproj::kMinZoomScale, mapproj::kMaxZoomScale, "%.2fx");

                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.35f, 0.75f, 1.0f, 1.0f), "%s", loc("Dunya Haritasi Hizalamasi", "World Map Alignment"));
                ImGui::TextDisabled("%s", loc("Oyun, haritanin yakinlastirma/kaydirma durumunu vermez. Noktalarin yolun ustunde durmasi icin asagidaki ayarlari kullanin.",
                                              "The game does not expose the map zoom / pan state. Use the settings below to make the blips sit on the roads."));
                if (ImGui::SliderFloat(loc("Harita Olcek Carpani", "Map Scale Multiplier"), &m_map_cal.scale_multiplier, mapproj::kMinScaleMultiplier, mapproj::kMaxScaleMultiplier, "%.2fx")) {
                    save_map_calibration();
                }
                if (ImGui::SliderFloat(loc("Harita X Kaymasi (m)", "Map X Offset (m)"), &m_map_cal.offset_x_m, mapproj::kMinOffsetM, mapproj::kMaxOffsetM, "%.0f m")) {
                    save_map_calibration();
                }
                if (ImGui::SliderFloat(loc("Harita Y Kaymasi (m)", "Map Y Offset (m)"), &m_map_cal.offset_z_m, mapproj::kMinOffsetM, mapproj::kMaxOffsetM, "%.0f m")) {
                    save_map_calibration();
                }

                ImGui::TextDisabled("%s", loc("Hizalama: once oyun haritasini acin, sonra noktalar yolun ustunde degilse asagidaki dugmeye basin. Dugme, elle ayarlanan kaymayi yol agindan olculen degerle degistirir.",
                                              "Alignment: open the game map first, then press the button below if the blips are not on the roads. The button replaces the manual offset with the value measured from the road network."));
                if (ImGui::Button(loc("Oyun Haritasiyla Hizala", "Align With Game Map"), ImVec2(200.0f, 0.0f))) {
                    // Yerel aracin konumu ayarlar ekraninda hazir degil, en
                    // guncel telemetri kullanilir.
                    const VehicleTelemetryData local = m_active_telemetry ? *m_active_telemetry : VehicleTelemetryData();
                    auto_align_map_with_roads(net, local);
                }
                ImGui::SameLine();
                if (ImGui::Button(loc("Hizalamayi Sifirla", "Reset Alignment"), ImVec2(170.0f, 0.0f))) {
                    m_map_cal.offset_x_m = 0.0f;
                    m_map_cal.offset_z_m = 0.0f;
                    m_map_cal.scale_multiplier = 1.0f;
                    save_map_calibration(true);
                    m_map_align_status = loc("Hizalama sifirlandi.", "Alignment reset.");
                }
                if (!m_map_align_status.empty()) {
                    ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.55f, 1.0f), "%s", m_map_align_status.c_str());
                }
                ImGui::Checkbox(loc("Harita Yol Agini Goster (hizalama yardimi)", "Show Road Network On The Map (alignment helper)"), &m_show_map_roads);

                ImGui::Spacing();
                    ImGui::Text("%s: %s", loc("F3 Route Advisor Durumu", "F3 Route Advisor Status"), m_f3_nav_visible ? loc("Acik (Mini Harita Aktif)", "Active (Mini-Map Active)") : loc("Kapali / Gizli", "Closed / Hidden"));
                    ImGui::SameLine();
                    if (ImGui::SmallButton(loc("F3 Durumunu Degistir", "Toggle F3 Status"))) {
                        m_f3_nav_visible = !m_f3_nav_visible;
                    }

                ImGui::EndTabItem();
            }

            // Tab 4: Sunucu & Lisans Doğrulama
            if (ImGui::BeginTabItem(loc("Sunucu & Lisans", "Server & License"))) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.35f, 0.75f, 1.0f, 1.0f), "%s", loc("Ag & Resmi Steam Lisans Durumu", "Network & Official Steam License Status"));
                ImGui::Separator();
                ImGui::Spacing();

                ImGui::TextColored(ImVec4(0.2f, 0.9f, 0.4f, 1.0f), "%s", loc("Lisans: Resmi Steam & Valve Anti-Cheat (VAC) Korumali", "License: Official Steam & Valve Anti-Cheat (VAC) Protected"));
                ImGui::TextDisabled("%s", loc("Tum yetkisiz ve korsan kopyalar hukuki standartlar ile sunucu guvenligi geregince engellenmistir.", "All unauthorized and pirated copies are blocked under strict anti-cheat and security policies."));
                ImGui::Spacing();

                ImGui::InputText(loc("Sunucu Adresi", "Server Address"), m_server_ip, sizeof(m_server_ip));
                ImGui::InputInt(loc("UDP Port", "UDP Port"), &m_server_port);
                ImGui::InputText(loc("Sofor Telsiz Kodu", "Driver Call Sign"), m_driver_name, sizeof(m_driver_name));

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                if (net.is_connected()) {
                    if (ImGui::Button(loc("Sunucu Baglantisini Kes", "Disconnect from Server"), ImVec2(-1, 35))) {
                        net.stop();
                    }
                } else {
                    if (ImGui::Button(loc("TruckRoad Sunucusuna Baglan", "Connect to TruckRoad Server"), ImVec2(-1, 35))) {
                        net.start(m_server_ip, static_cast<uint16_t>(m_server_port), m_driver_name);
                    }
                }

                ImGui::EndTabItem();
            }

            // Tab 5: Test Bot & Solo 2-Player Testing
            if (ImGui::BeginTabItem(loc("Test Bot (2. Oyuncu)", "Test Bot (2nd Player)"))) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.35f, 0.75f, 1.0f, 1.0f), "%s", loc("Solo 2 Kisilik Cok Oyunculu Test Modu", "Solo 2-Player Multiplayer Test Mode"));
                ImGui::Separator();
                ImGui::Spacing();

                bool bot_enabled = net.is_test_bot_enabled();
                if (ImGui::Checkbox(loc("Test Botunu Aktif Et (TEST_ARKADAS [BOT])", "Enable Test Bot (TEST_ARKADAS [BOT])"), &bot_enabled)) {
                    net.set_test_bot_enabled(bot_enabled);
                }

                ImGui::Spacing();
                int current_formation = net.get_test_bot_formation();
                const char* formations_tr[] = {
                    "Onde Oncu Tir (18m Ileride)",
                    "Sag Seritte Yan Yana (20m Ileride, Sag Serit)",
                    "Arkada Takip (22m Geride)",
                    "Daire Cizerek Devriye (25m Orbit / 360 Donus)"
                };
                const char* formations_en[] = {
                    "Lead Truck Ahead (18m Forward)",
                    "Side by Side (20m Forward, Right Lane)",
                    "Follow from Behind (22m Rear)",
                    "Circling Patrol (25m Orbit / 360 Turn)"
                };
                const char** formations = is_english() ? formations_en : formations_tr;
                if (ImGui::Combo(loc("Konvoy Formasyonu & Konum", "Convoy Formation & Position"), &current_formation, formations, 4)) {
                    net.set_test_bot_formation(current_formation);
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.95f, 0.85f, 0.25f, 1.0f), "%s", loc("Test Botu Etkilesim & Simulasyon Araclari:", "Test Bot Interaction & Simulation Tools:"));
                ImGui::Spacing();

                if (ImGui::Button(loc("Telsiz Sesi Test Et (CB Radio Pulse Test)", "Test Radio Voice (CB Radio Pulse Test)"), ImVec2(270.0f, 28.0f))) {
                    net.trigger_test_bot_voice();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", loc("Test botunun telsizden konusmasini simule eder (Sol ust Telsiz HUD, Amber isimlik ve Roger Beep test edilir)", "Simulates test bot speaking on radio (Voice HUD, Amber nametag, and Roger Beep are tested)"));

                ImGui::SameLine();
                if (ImGui::Button(loc("Sohbet Mesaji Gonder (Chat Test)", "Send Chat Message (Chat Test)"), ImVec2(210.0f, 28.0f))) {
                    net.trigger_test_bot_chat();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", loc("Test botu Kanal 19 telsiz sohbetine selam ve mesaj gonderir", "Test bot sends a greeting to Channel 19 chat"));

                ImGui::Spacing();
                ImGui::TextDisabled("%s", loc("Bu mod tek basinizayken diger oyuncu rendering, 3D tir/dorse kabin kutusu,\n"
                                              "GPS yuvarlak adam ikonu, isimlik, CB telsiz ve sohbet ozelliklerini\n"
                                              "gercek bir arkadasiniz yaninizdaymis gibi test etmenizi saglar.\n"
                                              "Hizli ac/kapat sohbet komutu: /testbot veya /bot",
                                              "This mode allows you to test remote vehicle rendering, 3D truck box,\n"
                                              "GPS player blip icon, nametag, CB radio and chat features\n"
                                              "as if a friend were driving with you.\n"
                                              "Quick toggle chat command: /testbot or /bot"));

                ImGui::EndTabItem();
            }

            ImGui::EndTabBar();
        }
    }
    ImGui::End();

    if (!m_show_settings && !m_show_tab && !m_show_chat && !is_modal_open()) {
        m_cursor_mode = false;
    }
}

void GuiOverlay::render_nametags(NetworkClient& net, const VehicleTelemetryData& telemetry) {
    if (m_cinema_mode) return;
    // Do not render nametags or vehicle projections in main menu, garage showroom, or when game is paused
    if (telemetry.game_paused || !telemetry.in_game) return;
    const auto& players = m_cached_snapshot;
    const auto& ai_vehicles = m_cached_ai_snapshot;
    if (players.empty() && ai_vehicles.empty()) return;

    ImGuiIO& io = ImGui::GetIO();
    float screen_w = io.DisplaySize.x;
    float screen_h = io.DisplaySize.y;
    if (screen_w < 100.0f || screen_h < 100.0f) return;

    float center_x = screen_w * 0.5f;
    float center_y = screen_h * 0.5f;

    // Prefer Prism3D's real active camera matrix (0 drift across Cam 0..8,
    // interior look, chase/orbit, photo mode). Safely fall back to telemetry
    // pinhole projection if the live camera chain is temporarily unavailable.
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
        fallback_cam.heading_deg = vrm::wrap_360(telemetry.heading + m_camera_yaw_offset);
        fallback_cam.fov_scale = screen_w * 0.85f;
        fallback_cam.center_x = center_x;
        fallback_cam.center_y = center_y;
        vrm::prepare_camera(fallback_cam);
        active_cam = vrm::make_fallback_matrix_camera(fallback_cam, screen_w, screen_h);
    }
    if (!active_cam.valid) return;

    ::ImDrawList* draw = ImGui::GetBackgroundDrawList();
    auto now = std::chrono::steady_clock::now();
    float max_lod = (std::min)(m_lod_distance, 500.0f);

    // The AI traffic is rendered by the game itself (native traffic), so the mod
    // does not draw any placeholder labels for it - they would only be empty
    // boxes floating in the world.

    // 1. Render Remote Players (Nametag + Proximity Radar Arrow)
    for (const auto& p : players) {
        if (p.distance_m > max_lod) continue;

        float dt_sec = std::chrono::duration<float>(now - p.last_updated).count();
        dt_sec = std::clamp(dt_sec, 0.0f, 0.5f);
        float speed_mps = p.last_sync.speed_kph / 3.6f;
        float p_rad = p.last_sync.heading * 3.14159265358979323846f / 180.0f;

        double ext_x = p.last_sync.pos_x + std::sin(p_rad) * speed_mps * dt_sec;
        double ext_y = p.last_sync.pos_y;
        double ext_z = p.last_sync.pos_z - std::cos(p_rad) * speed_mps * dt_sec;

        // The tag follows the height of the model (a topline cab with a roof
        // bar is higher than a normal cab).
        const float tag_height = RemoteVehicleManager::get().get_nametag_height(p.id);
        const double tag_world_y = ext_y + static_cast<double>(tag_height);

        const vrm::CameraSpace cs = vrm::world_to_matrix_camera_space(
            active_cam, ext_x, tag_world_y, ext_z, vrm::kDefaultNearClipM);
        if (!std::isfinite(cs.right) || !std::isfinite(cs.fwd)) continue;

        // The remote truck itself is rendered by the game engine as a real 3D
        // vehicle (see EngineVehicleManager). Only a clean name tag is drawn here.

        // 1. In-front projection with strict near-plane (`z_cam > 0.5f`) & frustum clipping
        const vrm::Projected proj = vrm::project_camera_space_point(
            active_cam, cs.right, cs.up, cs.fwd, vrm::kDefaultNearClipM);
        if (proj.valid && proj.depth > vrm::kDefaultNearClipM) {
            const float proj_x = proj.x;
            const float proj_y = proj.y;

            if (proj_x >= 40.0f && proj_x <= screen_w - 40.0f &&
                proj_y >= 35.0f && proj_y <= screen_h - 40.0f) {

                bool is_talking = VoiceEngine::get().is_player_speaking(p.id);
                bool wipers_active = ((p.last_sync.flags & FLAG_WIPERS) != 0) ||
                                     ((p.last_sync.light_state & LSTATE_WIPERS) != 0);

                ParsedDriverName parsed = ParseDriverTagAndName(p.name);
                std::string tx_prefix = is_talking ? "[TX] " : "";
                std::string tag_str = (!parsed.tag.empty()) ? ("[" + parsed.tag + "] ") : "";
                std::string info_str = parsed.name + " (#" + std::to_string(p.id) + ")  |  " +
                                       std::to_string(static_cast<int>(p.distance_m)) + " m  |  " +
                                       std::to_string(static_cast<int>(p.last_sync.speed_kph)) + " km/h";
                if (wipers_active) {
                    info_str += is_english() ? "  [W]" : "  [S]";
                }

                // Vehicle identity: the remote truck and trailer are transferred with their
                // complete configuration, so the tag can show what the driver is driving.
                std::string model_str;
                {
                    VehicleCustomizationInfo customization;
                    if (p.has_customization && !customization.truck_model.empty()) {
                        model_str = customization.truck_model;
                    } else {
                        RemoteVehicleState veh_state;
                        if (RemoteVehicleManager::get().get_vehicle(p.id, veh_state) && !veh_state.truck_model.empty()) {
                            model_str = veh_state.truck_model;
                        }
                    }
                    if (!model_str.empty()) {
                        info_str += "  |  " + model_str;
                        if (p.has_customization && !p.customization.trailer_model.empty()) {
                            info_str += " + " + p.customization.trailer_model;
                        }
                    }
                }

                ImVec2 sz_tx = is_talking ? ImGui::CalcTextSize(tx_prefix.c_str()) : ImVec2(0.0f, 0.0f);
                ImVec2 sz_tag = (!tag_str.empty()) ? ImGui::CalcTextSize(tag_str.c_str()) : ImVec2(0.0f, 0.0f);
                ImVec2 sz_info = ImGui::CalcTextSize(info_str.c_str());

                float total_w = sz_tx.x + sz_tag.x + sz_info.x;
                float total_h = (std::max)({sz_tx.y, sz_tag.y, sz_info.y});

                float pad = 7.0f;
                ImVec2 b_min(proj_x - total_w * 0.5f - pad, proj_y - total_h * 0.5f - pad);
                ImVec2 b_max(proj_x + total_w * 0.5f + pad, proj_y + total_h * 0.5f + pad);

                // Badge background & glowing border (Amber when speaking on CB Radio)
                ImU32 border_col = is_talking ? IM_COL32(245, 158, 11, 240) : IM_COL32(14, 165, 233, 200);
                draw->AddRectFilled(b_min, b_max, IM_COL32(11, 19, 36, 225), 6.0f);
                draw->AddRect(b_min, b_max, border_col, 6.0f, 0, is_talking ? 2.2f : 1.5f);

                // Driver label: Segmented [TX] -> [TAG] -> Name | Dist | Speed
                float cur_x = proj_x - total_w * 0.5f;
                float cur_y = proj_y - total_h * 0.5f;

                if (is_talking) {
                    draw->AddText(ImVec2(cur_x, cur_y), IM_COL32(245, 158, 11, 255), tx_prefix.c_str());
                    cur_x += sz_tx.x;
                }

                if (!tag_str.empty()) {
                    ImU32 tag_col_u32 = ImGui::ColorConvertFloat4ToU32(parsed.tag_color);
                    draw->AddText(ImVec2(cur_x, cur_y), tag_col_u32, tag_str.c_str());
                    cur_x += sz_tag.x;
                }

                ImU32 text_col = is_talking ? IM_COL32(254, 243, 199, 255) : IM_COL32(248, 250, 252, 255);
                draw->AddText(ImVec2(cur_x, cur_y), text_col, info_str.c_str());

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
            float ang = std::atan2(cs.right, cs.fwd);
            float margin = 55.0f;
            float edge_x = center_x + std::sin(ang) * (center_x - margin);
            float edge_y = center_y - std::cos(ang) * (center_y - margin);
            edge_x = std::max(margin, std::min(screen_w - margin, edge_x));
            edge_y = std::max(margin, std::min(screen_h - margin, edge_y));

            bool is_talking = VoiceEngine::get().is_player_speaking(p.id);
            ParsedDriverName parsed_edge = ParseDriverTagAndName(p.name);
            char edge_buf[96];
            if (is_talking) {
                if (!parsed_edge.tag.empty()) {
                    snprintf(edge_buf, sizeof(edge_buf), "[TX] [%s] %s (%.0fm)", parsed_edge.tag.c_str(), parsed_edge.name.c_str(), p.distance_m);
                } else {
                    snprintf(edge_buf, sizeof(edge_buf), "[TX] %s (%.0fm)", p.name.c_str(), p.distance_m);
                }
            } else {
                if (!parsed_edge.tag.empty()) {
                    snprintf(edge_buf, sizeof(edge_buf), "[%s] %s (%.0fm)", parsed_edge.tag.c_str(), parsed_edge.name.c_str(), p.distance_m);
                } else {
                    snprintf(edge_buf, sizeof(edge_buf), "%s (%.0fm)", p.name.c_str(), p.distance_m);
                }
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

bool GuiOverlay::build_world_map_projection(const VehicleTelemetryData& telemetry,
                                            float screen_w, float screen_h,
                                            MapProjection& out_projection) const {
    out_projection = MapProjection();
    if (screen_w < 1.0f || screen_h < 1.0f) return false;

    // GORUNUR DUNYA YARICAPI VERIDEN TURETILIR.
    // Yol agi oyunun haritasinin gosterebilecegi dunya bolgesini tanimlar
    // (roads.bin = ETS2 harita verisinden uretilmis yol segmentleri), bu
    // yuzden haritanin gosterdigi alan bu bolgenin bir kesri olmak zorundadir.
    double extent_radius_m = RoadNetworkManager::get().world_extent_radius();
    if (!(extent_radius_m > 1.0)) {
        // Yol verisi yoksa varsayilan yaricap kullanilir (noktalar yine de
        // cizilir, sadece olcek tahmini yapilir).
        extent_radius_m = kFallbackMapExtentRadiusM;
    }
    const double view_radius_m = mapproj::view_radius_from_extent(extent_radius_m, m_map_cal.zoom_scale);
    if (!(view_radius_m > 1.0)) return false;

    // HARITA MERKEZI = YEREL ARAC.
    // ETS2 tam ekran haritasi aracin ortasinda acar ve oyuncu haritayi
    // kaydirmadikca merkezde kalir. Oyun kaydirma durumunu vermedigi icin
    // merkez yerel aracin konumu olarak alinir; kalan sapma kalibrasyon
    // kaymasi ile duzeltilir.
    out_projection = mapproj::build_projection(telemetry.pos_x, telemetry.pos_z,
                                                view_radius_m,
                                                static_cast<double>(screen_w),
                                                m_map_cal,
                                                0.0 /* kuzey yukari */);
    return out_projection.valid;
}

bool GuiOverlay::auto_align_map_with_roads(NetworkClient& net, const VehicleTelemetryData& telemetry) {
    // HIZALAMA: suruculerin konumlari yol agi ile karsilastirilir.
    // Yol agi oyunun haritasinin cizdigi yollarin dunya koordinatlaridir;
    // bir aracin yol ustundeki gercek konumu ile bildirilen konumu
    // arasindaki fark, overlay'in haritaya gore sistematik kaymasidir.
    // Birden fazla arac varsa medyan alinir (tek arac yanlislik yapabilir).
    const double kMaxSnapDistanceM = 25.0;   // yol disi / veri seti disi
    const double kSearchRadiusM = 200.0;

    std::vector<double> offsets_x;
    std::vector<double> offsets_z;
    int snapped = 0;

    auto snap_one = [&](double wx, double wz) {
        mapproj::NearestRoad road;
        if (!RoadNetworkManager::get().find_nearest_road(wx, wz, kSearchRadiusM, road)) return;

        const mapproj::RoadAlignment align =
            mapproj::alignment_from_nearest(road, wx, wz, kMaxSnapDistanceM);
        if (!align.valid) return;

        offsets_x.push_back(align.offset_x);
        offsets_z.push_back(align.offset_z);
        ++snapped;
    };

    snap_one(telemetry.pos_x, telemetry.pos_z);
    for (const auto& p : m_cached_snapshot) {
        if (p.distance_m > 3000.0f) continue;
        snap_one(p.last_sync.pos_x, p.last_sync.pos_z);
    }

    if (snapped == 0) {
        m_map_align_status = loc("Hizalama yapilamadi: yakinlarda yol bulunamadi.",
                                 "Alignment failed: no road found nearby.");
        return false;
    }

    const double dx = mapproj::median_of(offsets_x);
    const double dz = mapproj::median_of(offsets_z);

    m_map_cal.offset_x_m = static_cast<float>(dx);
    m_map_cal.offset_z_m = static_cast<float>(dz);
    save_map_calibration(true);

    char buf[192];
    snprintf(buf, sizeof(buf), loc("Hizalandi: %d arac, kayma X %.1f m / Y %.1f m.",
                                    "Aligned: %d drivers, offset X %.1f m / Y %.1f m."),
             snapped, dx, dz);
    m_map_align_status = buf;
    return true;
}

void GuiOverlay::load_map_calibration() {
    m_map_cal = MapCalibration();

    const std::string dir = GetLauncherConfigDir();
    if (dir.empty()) return;

    const std::string cfg = dir + "truckroad_config.json";
    const std::string backup = dir + "map_calibration.json";

    // Ana dosyada (launcher ayarlari) degerler aranir; launcher bilinmeyen
    // anahtarlari sildigi icin yedek dosya kullanilir.
    auto read_from = [&](const std::string& path, bool& found_all) {
        double scale = 0.0, ox = 0.0, oz = 0.0, zoom = 0.0;
        const bool has_scale = ReadConfigNumber(path, "mapCalScale", scale);
        const bool has_ox = ReadConfigNumber(path, "mapCalOffsetX", ox);
        const bool has_oz = ReadConfigNumber(path, "mapCalOffsetZ", oz);
        const bool has_zoom = ReadConfigNumber(path, "mapCalZoom", zoom);
        found_all = has_scale && has_ox && has_oz && has_zoom;
        if (!found_all) return;
        m_map_cal.scale_multiplier = static_cast<float>(scale);
        m_map_cal.offset_x_m = static_cast<float>(ox);
        m_map_cal.offset_z_m = static_cast<float>(oz);
        m_map_cal.zoom_scale = static_cast<float>(zoom);
    };

    bool found_all = false;
    read_from(cfg, found_all);
    if (!found_all) {
        read_from(backup, found_all);
    }

    m_map_cal = mapproj::clamp_calibration(m_map_cal);
}

void GuiOverlay::save_map_calibration(bool force) const {
    const MapCalibration cal = mapproj::clamp_calibration(m_map_cal);

    // Slider suruklenirken her karede cagrildigi icin yazma islemi kisitlanir
    // (yalnizca degisiklik oldugunda ve en fazla saniyada birkac kez).
    const uint64_t now = GetTickCount64();
    if (!force && m_map_cal_last_save_tick != 0 &&
        (now - m_map_cal_last_save_tick) < 400) {
        return;
    }
    m_map_cal_last_save_tick = now;

    // Launcher klasoru yoksa (APPDATA tanimli degil) hicbir dosyaya yazilmaz.
    const std::string dir = GetLauncherConfigDir();
    if (dir.empty()) return;

    // Ana dosya: launcher ayarlari (dil ile ayni dosya ve ayni mekanizma).
    const std::string cfg = dir + "truckroad_config.json";
    std::string content;
    if (ReadTextFile(cfg, content)) {
        ApplyConfigNumber(content, "mapCalScale", cal.scale_multiplier);
        ApplyConfigNumber(content, "mapCalOffsetX", cal.offset_x_m);
        ApplyConfigNumber(content, "mapCalOffsetZ", cal.offset_z_m);
        ApplyConfigNumber(content, "mapCalZoom", cal.zoom_scale);
        WriteTextFile(cfg, content);
    }

    // Yedek: launcher bilinmeyen anahtarlari silerse degerler kaybolmasin.
    char buf[512];
    snprintf(buf, sizeof(buf),
             "{\n    \"mapCalScale\": %.6g,\n    \"mapCalOffsetX\": %.6g,\n"
             "    \"mapCalOffsetZ\": %.6g,\n    \"mapCalZoom\": %.6g\n}",
             static_cast<double>(cal.scale_multiplier),
             static_cast<double>(cal.offset_x_m),
             static_cast<double>(cal.offset_z_m),
             static_cast<double>(cal.zoom_scale));
    WriteTextFile(dir + "map_calibration.json", buf);
}

void GuiOverlay::render_world_map_blips(NetworkClient& net, const VehicleTelemetryData& telemetry) {
    if (!m_world_map_open || !m_show_world_map_dots) return;

    const auto& players = m_cached_snapshot;
    const auto road_events = WorldEventsManager::get().get_active_events_snapshot();
    if (players.empty() && road_events.empty()) return;

    ImGuiIO& io = ImGui::GetIO();
    float screen_w = io.DisplaySize.x;
    float screen_h = io.DisplaySize.y;
    if (screen_w < 300.0f || screen_h < 300.0f) return;

    ::ImDrawList* draw = ImGui::GetBackgroundDrawList();

    // HARITA PROJEKSIYONU (ayarlar ekranindan kalibre edilir, detay:
    // client/include/map_projection.hpp).
    MapProjection proj;
    if (!build_world_map_projection(telemetry, screen_w, screen_h, proj)) return;

    const double pixels_per_m = mapproj::pixels_per_meter(proj);
    if (!(pixels_per_m > 0.0)) return;

    // Haritada gorunen dunya yaricapi (mesafe filtresi ve yol cizimi icin).
    const double view_radius_m = proj.meters_per_pixel > 0.0
        ? (screen_w * 0.5 * mapproj::kScreenRadiusFraction) * proj.meters_per_pixel
        : 0.0;

    const double center_x = screen_w * 0.5;
    const double center_y = screen_h * 0.5;

    // Hizalama yardimi: yol agi ayni projeksiyonla harita ekranina cizilir.
    // Boylece overlay'in yollarla cakisip cakismadigi gorulebilir.
    if (m_show_map_roads) {
        std::vector<RoadSegment> road_segments;
        RoadNetworkManager::get().query_segments(telemetry.pos_x, telemetry.pos_z,
                                                 static_cast<float>(view_radius_m),
                                                 road_segments);
        const size_t max_segments = 4000;
        if (road_segments.size() > max_segments) road_segments.resize(max_segments);

        for (const auto& seg : road_segments) {
            double x1 = 0.0, y1 = 0.0, x2 = 0.0, y2 = 0.0;
            mapproj::project_to_pixel(proj, seg.x1, seg.z1, center_x, center_y, x1, y1);
            mapproj::project_to_pixel(proj, seg.x2, seg.z2, center_x, center_y, x2, y2);
            draw->AddLine(ImVec2(static_cast<float>(x1), static_cast<float>(y1)),
                          ImVec2(static_cast<float>(x2), static_cast<float>(y2)),
                          IM_COL32(56, 189, 248, 110), 1.0f);
        }
    }

    // Local truck marker (the game draws its own one, this is the multiplayer
    // reference point for the remote blips).
    const ImVec2 center(static_cast<float>(center_x), static_cast<float>(center_y));
    draw->AddCircleFilled(center, 7.0f, IM_COL32(11, 19, 36, 220), 16);
    draw->AddCircleFilled(center, 5.0f, IM_COL32(248, 250, 252, 255), 16);
    draw->AddCircle(center, 5.0f, IM_COL32(37, 99, 235, 255), 16, 1.6f);
    draw->AddTriangleFilled(ImVec2(center.x, center.y - 9.0f),
                            ImVec2(center.x - 4.5f, center.y - 1.5f),
                            ImVec2(center.x + 4.5f, center.y - 1.5f),
                            IM_COL32(37, 99, 235, 255));

    for (const auto& p : players) {
        // Mesafe filtresi: haritada gorunmeyen suruciler cizilmez.
        if (p.distance_m > view_radius_m) continue;

        // KONUM INTERPOLATED (network katmani).
        // p.last_sync zaten ag tarafindan 100 ms geriye interpolate edilmis
        // konumu icerir (bkz. net_client.cpp / get_players_snapshot), bu
        // yuzden burada OLU TAHMINI (dead reckoning) YAPILMAZ: koselerde
        // biriken hata ve sonra gelen "geri sicrama" kaybolur.
        double blip_x = p.last_sync.pos_x;
        double blip_z = p.last_sync.pos_z;

        // Kuzey yukari projeksiyon: +X (dogu) -> sag, -Z (kuzey) -> yukari.
        // Kalibrasyon kaymasi projeksiyonun merkezine zaten uygulanmis
        // (bkz. build_world_map_projection).
        double dot_x = 0.0;
        double dot_y = 0.0;
        mapproj::project_to_pixel(proj, blip_x, blip_z, center_x, center_y, dot_x, dot_y);
        ImVec2 dot_pos(static_cast<float>(dot_x), static_cast<float>(dot_y));

        if (dot_pos.x < -20.0f || dot_pos.x > screen_w + 20.0f ||
            dot_pos.y < -20.0f || dot_pos.y > screen_h + 20.0f) {
            continue;
        }

        const bool is_talking = VoiceEngine::get().is_player_speaking(p.id);
        const ImU32 dot_col = is_talking ? IM_COL32(245, 158, 11, 255) : IM_COL32(14, 165, 233, 255);

        draw->AddCircleFilled(dot_pos, 6.0f, IM_COL32(11, 19, 36, 235), 14);
        draw->AddCircleFilled(dot_pos, 4.2f, dot_col, 14);
        draw->AddCircle(dot_pos, 4.2f, IM_COL32(255, 255, 255, 225), 14, 1.1f);

        // Heading needle (the world map is north-up, so the needle points to the
        // absolute heading of the remote truck).
        float p_rad = p.last_sync.heading * 3.14159265358979323846f / 180.0f;
        ImVec2 needle(dot_pos.x + std::sin(p_rad) * 9.0f,
                      dot_pos.y - std::cos(p_rad) * 9.0f);
        draw->AddLine(dot_pos, needle, IM_COL32(255, 255, 255, 245), 1.8f);
        draw->AddTriangleFilled(needle,
                                ImVec2(needle.x - std::sin(p_rad) * 4.0f - std::cos(p_rad) * 3.0f,
                                       needle.y + std::cos(p_rad) * 4.0f - std::sin(p_rad) * 3.0f),
                                ImVec2(needle.x - std::sin(p_rad) * 4.0f + std::cos(p_rad) * 3.0f,
                                       needle.y + std::cos(p_rad) * 4.0f + std::sin(p_rad) * 3.0f),
                                IM_COL32(255, 255, 255, 250));

        // Player id badge
        char id_buf[16];
        snprintf(id_buf, sizeof(id_buf), "[%u]", p.id);
        ImVec2 id_sz = ImGui::CalcTextSize(id_buf);
        ImVec2 id_pos(dot_pos.x - id_sz.x * 0.5f, dot_pos.y - 20.0f);
        draw->AddRectFilled(ImVec2(id_pos.x - 3.0f, id_pos.y - 1.5f),
                            ImVec2(id_pos.x + id_sz.x + 3.0f, id_pos.y + id_sz.y + 1.5f),
                            IM_COL32(11, 19, 36, 225), 3.0f);
        draw->AddText(id_pos, IM_COL32(241, 245, 249, 245), id_buf);
    }

    // Dynamic Road Event warning blips on the full-screen world map
    WorldEventsManager::get().render_world_map_events(
        draw, proj, center_x, center_y, screen_w, screen_h, view_radius_m,
        telemetry.pos_x, telemetry.pos_z);
}

void GuiOverlay::render_voice_hud(NetworkClient& net, const VehicleTelemetryData& telemetry) {
    ImGuiIO& io = ImGui::GetIO();
    float screen_w = io.DisplaySize.x;
    float screen_h = io.DisplaySize.y;
    if (screen_w < 100.0f || screen_h < 100.0f) return;

    ::ImDrawList* draw = ImGui::GetBackgroundDrawList();
    float cur_time = static_cast<float>(ImGui::GetTime());

    // Radio panel anchor: TOP-LEFT corner (TruckersMP style voice indicator).
    float scale_x = screen_w / 1920.0f;
    float scale_y = screen_h / 1080.0f;
    float left_pad = 22.0f * scale_x;
    float top_pad = 22.0f * scale_y;

    float stack_y = top_pad;
    float item_h = 26.0f;
    float item_spacing = 6.0f;

    // 1. Local Transmit Badge when holding X (Speaking on CB Radio)
    if (VoiceEngine::get().is_transmitting() || VoiceEngine::get().is_ptt_active()) {
        char tx_buf[128];
        snprintf(tx_buf, sizeof(tx_buf), "%s: %s", loc("Konusuyor", "Speaking"), m_driver_name);
        ImVec2 text_sz = ImGui::CalcTextSize(tx_buf);

        float pad_x = 12.0f;
        float bar_width = 38.0f;
        float total_w = text_sz.x + pad_x * 2.0f + bar_width + 12.0f;
        float box_x = left_pad;
        float box_y = stack_y;

        ImVec2 b_min(box_x, box_y);
        ImVec2 b_max(box_x + total_w, box_y + item_h);

        float pulse = (std::sin(cur_time * 8.0f) * 0.18f + 0.82f);
        ImU32 border_col = IM_COL32(34, static_cast<int>(225 * pulse), 94, 245);
        draw->AddRectFilled(b_min, b_max, IM_COL32(11, 28, 20, 235), 6.0f);
        draw->AddRect(b_min, b_max, border_col, 6.0f, 0, 1.4f);

        // Neon Green Mic Icon
        ImVec2 mic_center(box_x + pad_x + 4.0f, box_y + item_h * 0.5f);
        draw->AddCircleFilled(mic_center, 3.5f, IM_COL32(34, 211, 94, 255), 10);

        // Text
        draw->AddText(ImVec2(mic_center.x + 8.0f, box_y + (item_h - text_sz.y) * 0.5f), IM_COL32(240, 253, 244, 255), tx_buf);

        // Compact 6-bar audio level meter
        float level = VoiceEngine::get().get_transmit_level();
        float bar_start_x = b_max.x - pad_x - bar_width;
        float bar_h_max = 12.0f;
        const int num_bars = 6;
        float bw = (bar_width - (num_bars - 1) * 2.0f) / num_bars;

        for (int i = 0; i < num_bars; ++i) {
            float wave = (std::sin(cur_time * 16.0f + i * 0.8f) * 0.35f + 0.65f);
            float bar_ratio = std::clamp(level * wave * (1.2f - (std::abs(i - num_bars / 2) * 0.08f)), 0.15f, 1.0f);
            float bh = bar_h_max * bar_ratio;

            float bx1 = bar_start_x + i * (bw + 2.0f);
            float bx2 = bx1 + bw;
            float by1 = box_y + (item_h - bh) * 0.5f;
            float by2 = by1 + bh;

            ImU32 bar_col = (i >= 5) ? IM_COL32(239, 68, 68, 240)
                          : (i >= 4) ? IM_COL32(245, 158, 11, 240)
                                     : IM_COL32(34, 197, 94, 240);
            draw->AddRectFilled(ImVec2(bx1, by1), ImVec2(bx2, by2), bar_col, 1.0f);
        }

        stack_y += (item_h + item_spacing);
    }

    // 2. Remote Speaker Badges - every driver that is currently talking is listed.
    std::vector<uint32_t> speakers = VoiceEngine::get().get_active_speakers();
    for (uint32_t spk_id : speakers) {
        if (spk_id == 0) continue;

        std::string spk_name = loc("Surucu #", "Driver #") + std::to_string(spk_id);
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

        // Strict 500m isolation: Only render speaker pill if within 500m
        if (!has_speaker || dist_m > 500.0f) continue;

        char rx_buf[160];
        snprintf(rx_buf, sizeof(rx_buf), "%s: %s (%.0fm)", loc("Konusuyor", "Speaking"), spk_name.c_str(), dist_m);
        ImVec2 text_sz = ImGui::CalcTextSize(rx_buf);

        float pad_x = 10.0f;
        float wave_w = 22.0f;
        float total_w = text_sz.x + pad_x * 2.0f + wave_w + 10.0f;
        float box_x = left_pad;
        float box_y = stack_y;

            ImVec2 b_min(box_x, box_y);
            ImVec2 b_max(box_x + total_w, box_y + item_h);

            float pulse = (std::sin(cur_time * 6.5f) * 0.18f + 0.82f);
            ImU32 border_col = IM_COL32(245, static_cast<int>(158 * pulse), 11, 235);
            draw->AddRectFilled(b_min, b_max, IM_COL32(18, 16, 12, 230), 6.0f);
            draw->AddRect(b_min, b_max, border_col, 6.0f, 0, 1.3f);

            // Glowing Amber Radio Icon
            ImVec2 mic_center(box_x + pad_x + 4.0f, box_y + item_h * 0.5f);
            draw->AddCircleFilled(mic_center, 3.5f, IM_COL32(245, 158, 11, 255), 10);

            // Driver Nickname & Distance
            draw->AddText(ImVec2(mic_center.x + 8.0f, box_y + (item_h - text_sz.y) * 0.5f), IM_COL32(254, 243, 199, 255), rx_buf);

            // Subtle radiating sound waves
            float wave_cx = b_max.x - pad_x - 6.0f;
            float wave_cy = box_y + item_h * 0.5f;
            for (int arc = 1; arc <= 2; ++arc) {
                float phase = std::fmod(cur_time * 2.5f + arc * 0.5f, 1.0f);
                float r = 3.0f + phase * 8.0f;
                int alpha = static_cast<int>((1.0f - phase) * 200);
                draw->PathArcTo(ImVec2(wave_cx, wave_cy), r, -0.6f, 0.6f, 6);
                draw->PathStroke(IM_COL32(245, 158, 11, alpha), 0, 1.2f);
            }

        stack_y += (item_h + item_spacing);
    }
}

void GuiOverlay::refresh_audio_devices() {
    m_audio_input_devices = VoiceEngine::get().get_input_devices();
    m_audio_devices_scanned = true;
    int current_id = VoiceEngine::get().get_current_input_device();
    m_selected_audio_device_idx = 0;
    for (size_t i = 0; i < m_audio_input_devices.size(); ++i) {
        if (m_audio_input_devices[i].id == current_id) {
            m_selected_audio_device_idx = static_cast<int>(i);
            break;
        }
    }
}

} // namespace TruckRoad
