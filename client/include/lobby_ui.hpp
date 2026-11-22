#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#ifndef TRMP_LOBBY_HEADLESS
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <winsock2.h>
#include <windows.h>
#include <d3d11.h>
#include "imgui.h"
#endif

namespace TruckRoad {

#ifndef TRMP_LOBBY_HEADLESS
class NetworkClient;
struct VehicleTelemetryData;
#endif

namespace lobby {

constexpr uint32_t kProtocolMagic = 0x504D5254u; // "TRMP" LE
constexpr uint8_t  kPacketLiveDirectoryQuery = 0x17u;
constexpr uint8_t  kPacketLiveDirectoryResponse = 0x18u;
constexpr size_t   kLiveDirectoryQuerySize = 17u;
constexpr const char* kLobbyVersionString = "v0.3.13";

// ============================================================================
// 1. Lobby State Machine & Mouse Ownership Rules
// ============================================================================

enum class LobbyState : uint8_t {
    Welcome      = 0,
    ServerSelect = 1,
    Dismissed    = 2
};

/// Turkish + Latin + UI symbol glyph ranges (0x0020..0x017F covers all
/// Turkish characters: g/G/s/S/i/I/o/O/u/U/c/C with diacritics).
inline constexpr uint16_t kTurkishGlyphRanges[] = {
    0x0020, 0x00FF, // Basic Latin + Latin-1 Supplement (ç, Ç, ö, Ö, ü, Ü, ·)
    0x0100, 0x017F, // Latin Extended-A (ğ, Ğ, ı, İ, ş, Ş)
    0x2010, 0x203A, // En/em dashes, quotes, ellipsis
    0x2190, 0x2193, // Arrows (←, ↑, →, ↓)
    0x25A0, 0x25CF, // Geometric shapes (●)
    0
};

inline bool IsTurkishGlyphCovered(uint32_t codepoint) {
    for (size_t i = 0; kTurkishGlyphRanges[i] != 0 && kTurkishGlyphRanges[i + 1] != 0; i += 2) {
        if (codepoint >= kTurkishGlyphRanges[i] && codepoint <= kTurkishGlyphRanges[i + 1]) {
            return true;
        }
    }
    return false;
}

/// Pure, unit-testable mirror of hook.cpp's UiOwnsMouse() decision rule.
/// - While in main menu (!in_game) and lobby is open (Welcome / ServerSelect),
///   ImGui MUST own 100% of mouse events so clicks never leak to ETS 2.
/// - The instant lobby becomes Dismissed, returns false (unless connection
///   panel is open), returning full mouse control to ETS 2's main menu.
/// - While driving (in_game), lobby is always dismissed and cursor_mode drives
///   mouse ownership (TAB RMB / Chat / Modals / Connection panel).
struct MouseOwnershipInput {
    bool in_game = false;
    bool lobby_open = false;
    bool connection_panel_open = false;
    bool cursor_mode = false;
};

inline bool ComputeUiOwnsMouse(const MouseOwnershipInput& in) {
    if (!in.in_game && in.lobby_open) {
        return true;
    }
    if (in.connection_panel_open) {
        return true;
    }
    if (in.in_game && in.cursor_mode) {
        return true;
    }
    return false;
}

// ============================================================================
// 2. Live Server Status Query (0x17 / 0x18) Wire Codec & JSON Parser
// ============================================================================

struct LiveDirectorySnapshot {
    bool valid = false;
    bool online = false;
    std::string name;
    std::string version;
    uint32_t players_online = 0;
    uint32_t max_players = 128;
    bool ai_traffic = true;
    uint32_t speed_limit_kph = 130;
    uint32_t game_time_minutes = 0;
    std::string weather;
    uint32_t ping_ms = 0;
};

inline std::array<uint8_t, kLiveDirectoryQuerySize> BuildLiveDirectoryQueryBytes(
    uint32_t sequence, uint64_t timestamp_ms) {
    std::array<uint8_t, kLiveDirectoryQuerySize> buf{};
    // [magic u32 LE][type u8 = 0x17][sequence u32 LE][timestamp_ms u64 LE]
    buf[0] = static_cast<uint8_t>(kProtocolMagic & 0xFFu);
    buf[1] = static_cast<uint8_t>((kProtocolMagic >> 8) & 0xFFu);
    buf[2] = static_cast<uint8_t>((kProtocolMagic >> 16) & 0xFFu);
    buf[3] = static_cast<uint8_t>((kProtocolMagic >> 24) & 0xFFu);
    buf[4] = kPacketLiveDirectoryQuery;
    buf[5] = static_cast<uint8_t>(sequence & 0xFFu);
    buf[6] = static_cast<uint8_t>((sequence >> 8) & 0xFFu);
    buf[7] = static_cast<uint8_t>((sequence >> 16) & 0xFFu);
    buf[8] = static_cast<uint8_t>((sequence >> 24) & 0xFFu);
    for (size_t i = 0; i < 8; ++i) {
        buf[9 + i] = static_cast<uint8_t>((timestamp_ms >> (i * 8)) & 0xFFu);
    }
    return buf;
}

namespace detail {

inline void SkipWs(const std::string& s, size_t& pos) {
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n')) {
        ++pos;
    }
}

inline bool ParseJsonString(const std::string& s, size_t& pos, std::string& out) {
    out.clear();
    if (pos >= s.size() || s[pos] != '"') return false;
    ++pos;
    while (pos < s.size()) {
        char c = s[pos++];
        if (c == '"') return true;
        if (c == '\\') {
            if (pos >= s.size()) return false;
            char esc = s[pos++];
            switch (esc) {
                case '"':  out.push_back('"');  break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/');  break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u': {
                    if (pos + 4 > s.size()) return false;
                    uint32_t cp = 0;
                    for (int i = 0; i < 4; ++i) {
                        char h = s[pos++];
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= static_cast<uint32_t>(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= static_cast<uint32_t>(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= static_cast<uint32_t>(h - 'A' + 10);
                        else return false;
                    }
                    if (cp < 0x80) {
                        out.push_back(static_cast<char>(cp));
                    } else if (cp < 0x800) {
                        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    } else {
                        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    }
                    break;
                }
                default:
                    out.push_back(esc);
                    break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

inline bool SkipJsonValue(const std::string& s, size_t& pos) {
    SkipWs(s, pos);
    if (pos >= s.size()) return false;
    char c = s[pos];
    if (c == '"') {
        std::string dummy;
        return ParseJsonString(s, pos, dummy);
    }
    if (c == '{' || c == '[') {
        char open_ch = c;
        char close_ch = (c == '{') ? '}' : ']';
        int depth = 0;
        while (pos < s.size()) {
            char cur = s[pos];
            if (cur == '"') {
                std::string dummy;
                if (!ParseJsonString(s, pos, dummy)) return false;
                continue;
            }
            if (cur == open_ch) ++depth;
            else if (cur == close_ch) {
                --depth;
                ++pos;
                if (depth == 0) return true;
                continue;
            }
            ++pos;
        }
        return false;
    }
    // Primitive (number, true, false, null)
    size_t start = pos;
    while (pos < s.size() && s[pos] != ',' && s[pos] != '}' && s[pos] != ']' &&
           s[pos] != ' ' && s[pos] != '\t' && s[pos] != '\r' && s[pos] != '\n') {
        ++pos;
    }
    return pos > start;
}

inline std::string EscapeJsonString(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (char c : in) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else out.push_back(c);
    }
    return out;
}

} // namespace detail

/// Parses top-level fields from a LiveDirectoryResponse UTF-8 JSON snapshot.
/// Ignores nested arrays/objects (such as "players": [...] or "events": [...])
/// so nested "name" fields never overwrite the top-level server name.
inline bool ParseLiveDirectoryJson(const std::string& json, LiveDirectorySnapshot& out) {
    out = LiveDirectorySnapshot{};
    size_t pos = 0;
    detail::SkipWs(json, pos);
    if (pos >= json.size() || json[pos] != '{') {
        return false;
    }
    ++pos;

    bool found_any_known_field = false;
    bool has_explicit_online = false;
    bool explicit_online_value = true;

    while (pos < json.size()) {
        detail::SkipWs(json, pos);
        if (pos >= json.size()) return false;
        if (json[pos] == '}') {
            ++pos;
            break;
        }

        std::string key;
        if (!detail::ParseJsonString(json, pos, key)) {
            return false;
        }

        detail::SkipWs(json, pos);
        if (pos >= json.size() || json[pos] != ':') {
            return false;
        }
        ++pos;
        detail::SkipWs(json, pos);
        if (pos >= json.size()) return false;

        if (key == "name" || key == "version" || key == "weather") {
            if (json[pos] == '"') {
                std::string val;
                if (!detail::ParseJsonString(json, pos, val)) return false;
                if (key == "name") {
                    out.name = val;
                    found_any_known_field = true;
                } else if (key == "version") {
                    out.version = val;
                } else if (key == "weather") {
                    out.weather = val;
                }
            } else {
                if (!detail::SkipJsonValue(json, pos)) return false;
            }
        } else if (key == "players_online" || key == "max_players" ||
                   key == "speed_limit_kph" || key == "game_time_minutes") {
            size_t start = pos;
            if (pos < json.size() && (json[pos] == '-' || json[pos] == '+')) ++pos;
            while (pos < json.size() && std::isdigit(static_cast<unsigned char>(json[pos]))) ++pos;
            if (pos > start) {
                long long parsed = std::strtoll(json.substr(start, pos - start).c_str(), nullptr, 10);
                uint32_t clamped = (parsed < 0) ? 0u : static_cast<uint32_t>(parsed);
                if (key == "players_online") {
                    out.players_online = clamped;
                    found_any_known_field = true;
                } else if (key == "max_players") {
                    out.max_players = (clamped == 0) ? 128u : clamped;
                    found_any_known_field = true;
                } else if (key == "speed_limit_kph") {
                    out.speed_limit_kph = clamped;
                } else if (key == "game_time_minutes") {
                    out.game_time_minutes = clamped;
                }
            } else {
                if (!detail::SkipJsonValue(json, pos)) return false;
            }
        } else if (key == "ai_traffic" || key == "online") {
            if (json.compare(pos, 4, "true") == 0) {
                pos += 4;
                if (key == "ai_traffic") out.ai_traffic = true;
                else {
                    has_explicit_online = true;
                    explicit_online_value = true;
                    found_any_known_field = true;
                }
            } else if (json.compare(pos, 5, "false") == 0) {
                pos += 5;
                if (key == "ai_traffic") out.ai_traffic = false;
                else {
                    has_explicit_online = true;
                    explicit_online_value = false;
                    found_any_known_field = true;
                }
            } else {
                if (!detail::SkipJsonValue(json, pos)) return false;
            }
        } else {
            if (!detail::SkipJsonValue(json, pos)) return false;
        }

        detail::SkipWs(json, pos);
        if (pos < json.size() && json[pos] == ',') {
            ++pos;
            continue;
        }
        if (pos < json.size() && json[pos] == '}') {
            ++pos;
            break;
        }
        return false;
    }

    if (!found_any_known_field) {
        out = LiveDirectorySnapshot{};
        return false;
    }

    out.valid = true;
    out.online = has_explicit_online ? explicit_online_value : true;
    if (out.max_players == 0) out.max_players = 128;
    return true;
}

/// Validates the 5-byte TRMP 0x18 response header and parses the trailing UTF-8 JSON.
inline bool ParseLiveDirectoryPacket(const uint8_t* data, size_t len,
                                     uint32_t measured_ping_ms,
                                     LiveDirectorySnapshot& out) {
    out = LiveDirectorySnapshot{};
    if (!data || len < 7) {
        return false;
    }
    const uint32_t magic = static_cast<uint32_t>(data[0]) |
                           (static_cast<uint32_t>(data[1]) << 8) |
                           (static_cast<uint32_t>(data[2]) << 16) |
                           (static_cast<uint32_t>(data[3]) << 24);
    if (magic != kProtocolMagic) {
        return false;
    }
    if (data[4] != kPacketLiveDirectoryResponse) {
        return false;
    }
    std::string json(reinterpret_cast<const char*>(data + 5), len - 5);
    if (!ParseLiveDirectoryJson(json, out)) {
        return false;
    }
    out.ping_ms = measured_ping_ms;
    return true;
}

// ============================================================================
// 3. Server Model, Background Cycling & LobbyController State Machine
// ============================================================================

struct LobbyServerEntry {
    std::string id;
    std::string region_tag_tr;
    std::string region_tag_en;
    std::string display_name;
    std::string desc_tr;
    std::string desc_en;
    std::string host;
    uint16_t    port = 24699;
    bool        queryable = true;
    bool        selectable = true;
    bool        online = false;
    bool        has_live_response = false;
    uint32_t    players_online = 0;
    uint32_t    max_players = 128;
    uint32_t    ping_ms = 0;
    bool        ai_traffic = true;
    uint32_t    speed_limit_kph = 130;
    std::string version = kLobbyVersionString;
};

struct BackgroundOption {
    std::string id;        // filename or "theme:sunset" / "theme:midnight" / "theme:twilight"
    std::string label_tr;
    std::string label_en;
    std::string path;      // non-empty if loaded from disk
    int         theme_idx = 0;
    bool        is_image = false;
};

class LobbyController {
public:
    LobbyController() {
        init_servers(false);
        set_backgrounds({});
    }

    void init_servers(bool include_local_dev_server) {
        m_dev_mode = include_local_dev_server;
        m_servers.clear();

        LobbyServerEntry eu1{};
        eu1.id = "eu1";
        eu1.region_tag_tr = "AVRUPA · ETS 2";
        eu1.region_tag_en = "EUROPE · ETS 2";
        eu1.display_name = "TruckRoad Europe 1";
        eu1.desc_tr = "Ana sunucu. Sunucu-otoriter roads.bin AI trafik, 130 km/s hız sınırı, 60 Hz.";
        eu1.desc_en = "Main server. Server-authoritative roads.bin AI traffic, 130 km/h speed limit, 60 Hz.";
        eu1.host = "olivia.hidencloud.com";
        eu1.port = 24699;
        eu1.queryable = true;
        eu1.selectable = true;
        eu1.online = true; // Optimistic until first probe resolves so player is never locked out
        eu1.has_live_response = false;
        eu1.players_online = 0;
        eu1.max_players = 128;
        m_servers.push_back(eu1);

        LobbyServerEntry events{};
        events.id = "events";
        events.region_tag_tr = "ETKİNLİK · ETS 2";
        events.region_tag_en = "EVENTS · ETS 2";
        events.display_name = "Konvoy & Etkinlik";
        events.desc_tr = "Topluluk konvoyları ve özel etkinlikler.";
        events.desc_en = "Community convoys and special events.";
        events.host = "";
        events.port = 0;
        events.queryable = false;
        events.selectable = false; // Strictly non-clickable passive card
        events.online = false;
        events.has_live_response = true;
        events.players_online = 0;
        events.max_players = 128;
        m_servers.push_back(events);

        if (include_local_dev_server) {
            LobbyServerEntry local{};
            local.id = "local";
            local.region_tag_tr = "YEREL · GELİŞTİRİCİ";
            local.region_tag_en = "LOCAL · DEVELOPER";
            local.display_name = "Yerel Test";
            local.desc_tr = "Yerel geliştirme ve test sunucusu (127.0.0.1:24699).";
            local.desc_en = "Local development and test server (127.0.0.1:24699).";
            local.host = "127.0.0.1";
            local.port = 24699;
            local.queryable = true;
            local.selectable = true;
            local.online = false;
            local.has_live_response = false;
            local.players_online = 0;
            local.max_players = 128;
            m_servers.push_back(local);
        }

        m_selected_server_idx = 0;
        apply_saved_server_selection();
    }

    // ---- State Transitions ----

    LobbyState state() const { return m_state; }

    /// Synchronizes lobby visibility with ETS 2 driving state.
    /// CRITICAL: Entering driving (in_game == true) ALWAYS auto-dismisses the lobby.
    void sync_game_state(bool in_game) {
        if (in_game && m_state != LobbyState::Dismissed) {
            m_state = LobbyState::Dismissed;
            m_exit_confirm_open = false;
        }
    }

    /// True ONLY when in main menu (!in_game) and lobby is Welcome or ServerSelect.
    bool is_open(bool in_game) const {
        return !in_game && (m_state != LobbyState::Dismissed);
    }

    bool open_server_select(bool in_game) {
        if (in_game) {
            m_state = LobbyState::Dismissed;
            return false;
        }
        m_exit_confirm_open = false;
        m_state = LobbyState::ServerSelect;
        return true;
    }

    bool back_to_welcome(bool in_game) {
        if (in_game) {
            m_state = LobbyState::Dismissed;
            return false;
        }
        m_exit_confirm_open = false;
        m_state = LobbyState::Welcome;
        return true;
    }

    void dismiss() {
        m_state = LobbyState::Dismissed;
        m_exit_confirm_open = false;
    }

    /// Reopens the lobby in main menu (!in_game). Strictly refuses while driving.
    bool reopen(bool in_game, LobbyState target = LobbyState::Welcome) {
        if (in_game) {
            m_state = LobbyState::Dismissed;
            return false;
        }
        m_exit_confirm_open = false;
        m_state = (target == LobbyState::Dismissed) ? LobbyState::Welcome : target;
        return true;
    }

    bool can_select_server(size_t idx) const {
        if (idx >= m_servers.size()) return false;
        const auto& s = m_servers[idx];
        if (!s.selectable || s.host.empty() || s.port == 0) return false;
        // If live probe explicitly marked offline, ignore clicks.
        if (s.has_live_response && !s.online) return false;
        return true;
    }

    /// Attempts to select server `idx` and dismiss the lobby.
    /// Returns false (no state change) if `in_game` or server is passive/offline.
    bool select_server(size_t idx, bool in_game, std::string& out_host, uint16_t& out_port) {
        if (in_game || !can_select_server(idx)) {
            return false;
        }
        m_selected_server_idx = idx;
        m_saved_server_id = m_servers[idx].id;
        out_host = m_servers[idx].host;
        out_port = m_servers[idx].port;
        m_state = LobbyState::Dismissed;
        m_exit_confirm_open = false;
        if (!m_prefs_path.empty()) {
            save_preferences(m_prefs_path);
        }
        return true;
    }

    /// Selects a server by host:port if present in list (used during startup sync).
    void sync_selected_server_by_target(const std::string& host, uint16_t port) {
        for (size_t i = 0; i < m_servers.size(); ++i) {
            if (m_servers[i].selectable && m_servers[i].host == host && m_servers[i].port == port) {
                m_selected_server_idx = i;
                m_saved_server_id = m_servers[i].id;
                return;
            }
        }
    }

    bool apply_live_snapshot(size_t server_idx, const LiveDirectorySnapshot& snap) {
        if (server_idx >= m_servers.size() || !m_servers[server_idx].queryable) {
            return false;
        }
        auto& s = m_servers[server_idx];
        if (!snap.valid) {
            return false;
        }
        s.has_live_response = true;
        s.online = snap.online;
        s.players_online = snap.players_online;
        s.max_players = (snap.max_players > 0) ? snap.max_players : 128;
        s.ping_ms = snap.ping_ms;
        s.ai_traffic = snap.ai_traffic;
        s.speed_limit_kph = (snap.speed_limit_kph > 0) ? snap.speed_limit_kph : 130;
        if (!snap.name.empty()) {
            s.display_name = snap.name;
        }
        if (!snap.version.empty()) {
            s.version = snap.version;
        }
        return true;
    }

    void mark_server_probe_offline(size_t server_idx, bool connected_via_session) {
        if (server_idx >= m_servers.size() || !m_servers[server_idx].queryable) {
            return;
        }
        auto& s = m_servers[server_idx];
        if (connected_via_session) {
            // Game UDP session is live even if 0x17 directory query timed out.
            s.online = true;
            return;
        }
        s.has_live_response = true;
        s.online = false;
        s.players_online = 0;
        s.ping_ms = 0;
    }

    // ---- Backgrounds & Preferences Persistence ----

    void set_backgrounds(std::vector<BackgroundOption> image_backgrounds) {
        m_backgrounds = std::move(image_backgrounds);

        // Always append 3 original TruckRoadMP procedural highway canvas themes
        // so background cycling always works with zero crash even if no images exist.
        m_backgrounds.push_back(BackgroundOption{
            "theme:sunset", "Altın Gün Batımı", "Golden Sunset Highway", "", 0, false
        });
        m_backgrounds.push_back(BackgroundOption{
            "theme:midnight", "Gece Otoyolu", "Midnight Autobahn", "", 1, false
        });
        m_backgrounds.push_back(BackgroundOption{
            "theme:twilight", "Alacakaranlık Konvoy", "Twilight Convoy", "", 2, false
        });

        m_active_bg_idx = 0;
        apply_saved_background_selection();
    }

    size_t cycle_background() {
        if (m_backgrounds.empty()) {
            return 0;
        }
        m_active_bg_idx = (m_active_bg_idx + 1) % m_backgrounds.size();
        m_saved_bg_id = m_backgrounds[m_active_bg_idx].id;
        if (!m_prefs_path.empty()) {
            save_preferences(m_prefs_path);
        }
        return m_active_bg_idx;
    }

    bool load_preferences(const std::string& path) {
        m_prefs_path = path;
        std::ifstream ifs(path);
        if (!ifs.is_open()) {
            return false;
        }
        std::string content((std::istreambuf_iterator<char>(ifs)),
                             std::istreambuf_iterator<char>());
        size_t pos = 0;
        detail::SkipWs(content, pos);
        if (pos >= content.size() || content[pos] != '{') {
            return false;
        }
        ++pos;

        bool loaded_any = false;
        while (pos < content.size()) {
            detail::SkipWs(content, pos);
            if (pos >= content.size() || content[pos] == '}') break;
            std::string key;
            if (!detail::ParseJsonString(content, pos, key)) break;
            detail::SkipWs(content, pos);
            if (pos >= content.size() || content[pos] != ':') break;
            ++pos;
            detail::SkipWs(content, pos);
            if (pos < content.size() && content[pos] == '"') {
                std::string val;
                if (!detail::ParseJsonString(content, pos, val)) break;
                if (key == "background_id") {
                    m_saved_bg_id = val;
                    loaded_any = true;
                } else if (key == "selected_server_id") {
                    m_saved_server_id = val;
                    loaded_any = true;
                }
            } else {
                if (!detail::SkipJsonValue(content, pos)) break;
            }
            detail::SkipWs(content, pos);
            if (pos < content.size() && content[pos] == ',') ++pos;
        }

        apply_saved_background_selection();
        apply_saved_server_selection();
        return loaded_any;
    }

    bool save_preferences(const std::string& path = "") {
        const std::string target = path.empty() ? m_prefs_path : path;
        if (target.empty()) return false;
        m_prefs_path = target;

        std::ofstream ofs(target, std::ios::trunc);
        if (!ofs.is_open()) return false;

        const std::string bg_id = (!m_backgrounds.empty() && m_active_bg_idx < m_backgrounds.size())
            ? m_backgrounds[m_active_bg_idx].id
            : m_saved_bg_id;
        const std::string srv_id = (!m_servers.empty() && m_selected_server_idx < m_servers.size())
            ? m_servers[m_selected_server_idx].id
            : m_saved_server_id;

        ofs << "{\n"
            << "  \"background_id\": \"" << detail::EscapeJsonString(bg_id) << "\",\n"
            << "  \"selected_server_id\": \"" << detail::EscapeJsonString(srv_id) << "\"\n"
            << "}\n";
        return ofs.good();
    }

    // ---- Accessors ----

    const std::vector<LobbyServerEntry>& servers() const { return m_servers; }
    std::vector<LobbyServerEntry>& servers_mut() { return m_servers; }
    size_t selected_server_index() const { return m_selected_server_idx; }
    const LobbyServerEntry& selected_server() const {
        return m_servers[m_selected_server_idx < m_servers.size() ? m_selected_server_idx : 0];
    }

    const std::vector<BackgroundOption>& backgrounds() const { return m_backgrounds; }
    size_t active_background_index() const { return m_active_bg_idx; }
    const BackgroundOption& active_background() const {
        return m_backgrounds[m_active_bg_idx < m_backgrounds.size() ? m_active_bg_idx : 0];
    }
    const std::string& saved_background_id() const { return m_saved_bg_id; }

    void set_player_identity(const std::string& name, uint64_t steam_id) {
        if (!name.empty()) m_player_name = name;
        if (steam_id != 0) m_steam_id = steam_id;
    }
    const std::string& player_name() const { return m_player_name; }
    uint64_t steam_id() const { return m_steam_id; }

    bool is_exit_confirm_open() const { return m_exit_confirm_open; }
    void set_exit_confirm_open(bool open) { m_exit_confirm_open = open; }

private:
    void apply_saved_background_selection() {
        if (m_saved_bg_id.empty()) return;
        for (size_t i = 0; i < m_backgrounds.size(); ++i) {
            if (m_backgrounds[i].id == m_saved_bg_id) {
                m_active_bg_idx = i;
                return;
            }
        }
    }

    void apply_saved_server_selection() {
        if (m_saved_server_id.empty()) return;
        for (size_t i = 0; i < m_servers.size(); ++i) {
            if (m_servers[i].id == m_saved_server_id && m_servers[i].selectable) {
                m_selected_server_idx = i;
                return;
            }
        }
    }

    LobbyState m_state = LobbyState::Welcome;
    std::vector<LobbyServerEntry> m_servers;
    size_t m_selected_server_idx = 0;
    std::string m_saved_server_id;

    std::vector<BackgroundOption> m_backgrounds;
    size_t m_active_bg_idx = 0;
    std::string m_saved_bg_id;
    std::string m_prefs_path;

    std::string m_player_name = "Trucker_01";
    uint64_t m_steam_id = 0;
    bool m_dev_mode = false;
    bool m_exit_confirm_open = false;
};

// ============================================================================
// 4. DX11 + ImGui + Live UDP Poller Runtime (Excluded in TRMP_LOBBY_HEADLESS)
// ============================================================================

#ifndef TRMP_LOBBY_HEADLESS

struct LobbyFonts {
    ImFont* regular = nullptr;
    ImFont* bold    = nullptr;
    ImFont* heading = nullptr;
    ImFont* hero    = nullptr;
};

struct LoadedBackgroundTexture {
    std::string path;
    ID3D11ShaderResourceView* srv = nullptr;
    int width = 0;
    int height = 0;
};

class LobbyUiRuntime {
public:
    LobbyUiRuntime();
    ~LobbyUiRuntime();

    void initialize(const LobbyFonts& fonts);
    void on_device_init(ID3D11Device* device);
    void on_device_lost();
    void shutdown();

    void set_player_identity(const std::string& name, uint64_t steam_id);
    void set_initial_server_target(const std::string& host, uint16_t port);

    /// Updates game state, background poller activity, and renders either the
    /// fullscreen lobby (Welcome / ServerSelect) or the compact top-left reopen
    /// pill when dismissed in the main menu.
    void render(NetworkClient& net, const VehicleTelemetryData& telemetry, bool is_english);

    bool is_lobby_open(bool in_game) const { return m_ctrl.is_open(in_game); }
    LobbyState state() const { return m_ctrl.state(); }

    /// Handles ESC key while lobby is open (ServerSelect -> Welcome, or closes exit confirm).
    bool handle_escape(bool in_game);

    /// Reopens lobby in main menu (e.g. via F9 or clicking the reopen pill).
    bool reopen_lobby(bool in_game, LobbyState target = LobbyState::Welcome);

    /// Returns true if the given client-space point hits the compact main-menu reopen pill.
    bool hit_test_reopen_pill(float x, float y) const;

    LobbyController& controller() { return m_ctrl; }
    const LobbyController& controller() const { return m_ctrl; }

private:
    struct PollTarget {
        size_t index = 0;
        std::string host;
        uint16_t port = 0;
    };

    struct PollResult {
        size_t index = 0;
        bool responded = false;
        LiveDirectorySnapshot snapshot{};
    };

    void release_textures();
    void scan_and_load_backgrounds(ID3D11Device* device);
    bool load_dx11_texture_from_file(ID3D11Device* device, const std::string& path,
                                     LoadedBackgroundTexture& out_tex);
    const LoadedBackgroundTexture* find_loaded_texture(const std::string& path) const;

    void start_poller();
    void stop_poller();
    void poller_thread_func();
    void trigger_immediate_poll();
    void drain_poll_results(const NetworkClient& net);

    void draw_background_canvas(ImDrawList* draw, float w, float h, bool darker_scrim);
    void draw_procedural_highway(ImDrawList* draw, float w, float h, int theme_idx);
    void draw_brand_header(ImDrawList* draw, float x, float y, bool show_back_button,
                           bool is_english, bool& out_back_clicked);
    void render_welcome_screen(NetworkClient& net, float w, float h, bool is_english);
    void render_server_select_screen(NetworkClient& net, float w, float h, bool is_english);
    void render_reopen_pill(bool is_english);
    void render_exit_confirm_modal(float w, float h, bool is_english);

    LobbyController m_ctrl;
    LobbyFonts m_fonts{};
    ID3D11Device* m_device = nullptr;
    std::vector<LoadedBackgroundTexture> m_textures;

    // Background toast when cycling wallpapers
    std::string m_bg_toast_text;
    uint64_t m_bg_toast_until_tick = 0;

    // Reopen pill hit rect (valid only when !in_game && Dismissed)
    bool m_reopen_pill_visible = false;
    ImVec2 m_reopen_pill_min{0.0f, 0.0f};
    ImVec2 m_reopen_pill_max{0.0f, 0.0f};

    // Non-blocking UDP 0x17/0x18 live directory poller (active ONLY while lobby visible)
    std::thread m_poll_thread;
    std::atomic<bool> m_poll_running{false};
    std::atomic<bool> m_poll_active{false};
    std::atomic<bool> m_poll_force_now{false};
    std::mutex m_poll_cv_mutex;
    std::condition_variable m_poll_cv;
    std::mutex m_poll_data_mutex;
    std::vector<PollTarget> m_poll_targets;
    std::vector<PollResult> m_poll_results;
    bool m_poll_results_dirty = false;
};

#endif // TRMP_LOBBY_HEADLESS

} // namespace lobby
} // namespace TruckRoad
