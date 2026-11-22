#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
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

#include "session_shared.hpp"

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
constexpr uint16_t kDefaultServerPort = 24699u;
constexpr uint16_t kLegacyLocalServerPort = 7777u;
constexpr const char* kLobbyVersionString = "v0.3.15";

// ============================================================================
// 1. Lobby State Machine & Mouse Ownership Rules
// ============================================================================

enum class LobbyState : uint8_t {
    Welcome      = 0,
    ServerSelect = 1,
    Dismissed    = 2
};

/// On-click SharedMem v3 ticket broker + UDP handshake connection flow state.
enum class ConnectFlowState : uint8_t {
    Idle             = 0,
    RequestingTicket = 1,
    Handshaking      = 2,
    Connected        = 3
};

/// Top-of-lobby status / warning / ban banner classification.
enum class LobbyBannerKind : uint8_t {
    None     = 0,
    Progress = 1,
    Error    = 2,
    Banned   = 3
};

/// Handshake result reported to LobbyController during ConnectFlowState::Handshaking.
enum class BrokerHandshakeOutcome : uint8_t {
    Connecting     = 0,
    Accepted       = 1,
    RejectedBanned = 2,
    RejectedAuth   = 3,
    Unreachable    = 4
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
    bool chat_open = false;
    bool want_text_input = false;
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

/// Pure, unit-testable mirror of hook.cpp's UiOwnsKeyboard() decision rule.
/// - While in main menu (!in_game) and lobby is open (Welcome / ServerSelect),
///   ImGui MUST own 100% of keyboard events so typing, paste (Ctrl+V), Enter,
///   Backspace, and arrows work cleanly and NEVER leak to ETS 2 or fire in-game hotkeys.
/// - While chat or any ImGui text input is active, ImGui owns keyboard events.
/// - Once lobby is Dismissed (and no chat/text input is active), returns false so
///   ETS 2 / ATS receives full keyboard input.
inline bool ComputeUiOwnsKeyboard(const MouseOwnershipInput& in) {
    if (!in.in_game && in.lobby_open) {
        return true;
    }
    if (in.chat_open || in.want_text_input) {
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
// 3. Server Model, Custom IP:Port Parser, SharedMem v3 Broker & LobbyController
// ============================================================================

/// Pure, unit-testable `host` / `host:port` parser for custom server entry.
/// Trims leading/trailing whitespace, applies `default_port` when `:port` is
/// omitted, and rejects empty host, whitespace inside host, non-numeric ports,
/// or ports outside 1..65535.
inline bool ParseHostPort(const std::string& input,
                          std::string& out_host,
                          uint16_t& out_port,
                          uint16_t default_port = 24699) {
    out_host.clear();
    out_port = 0;

    size_t first = 0;
    while (first < input.size() &&
           (input[first] == ' ' || input[first] == '\t' || input[first] == '\r' || input[first] == '\n')) {
        ++first;
    }
    size_t last = input.size();
    while (last > first &&
           (input[last - 1] == ' ' || input[last - 1] == '\t' || input[last - 1] == '\r' || input[last - 1] == '\n')) {
        --last;
    }
    if (first >= last) {
        return false;
    }

    const std::string trimmed = input.substr(first, last - first);
    const size_t colon = trimmed.find(':');
    if (colon == std::string::npos) {
        if (default_port == 0) {
            return false;
        }
        for (char c : trimmed) {
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                return false;
            }
        }
        out_host = trimmed;
        out_port = default_port;
        return !out_host.empty();
    }

    if (trimmed.find(':', colon + 1) != std::string::npos) {
        return false;
    }

    size_t h_end = colon;
    while (h_end > 0 && (trimmed[h_end - 1] == ' ' || trimmed[h_end - 1] == '\t')) {
        --h_end;
    }
    std::string host_part = trimmed.substr(0, h_end);
    if (host_part.empty()) {
        return false;
    }
    for (char c : host_part) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            return false;
        }
    }

    size_t p_start = colon + 1;
    while (p_start < trimmed.size() && (trimmed[p_start] == ' ' || trimmed[p_start] == '\t')) {
        ++p_start;
    }
    std::string port_part = trimmed.substr(p_start);
    if (port_part.empty() || port_part.size() > 5) {
        return false;
    }
    for (char c : port_part) {
        if (!std::isdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }

    const unsigned long parsed_port = std::strtoul(port_part.c_str(), nullptr, 10);
    if (parsed_port == 0UL || parsed_port > 65535UL) {
        return false;
    }

    out_host = std::move(host_part);
    out_port = static_cast<uint16_t>(parsed_port);
    return true;
}

/// Returns true if the input string is empty or contains only ASCII whitespace.
inline bool IsBlankHostPort(const std::string& input) {
    for (char c : input) {
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
            return false;
        }
    }
    return true;
}

/// Formats the server card AI traffic badge label ("AI Açık" / "AI Kapalı").
inline const char* FormatAiTrafficBadge(bool ai_traffic, bool is_english = false) {
    if (ai_traffic) {
        return is_english ? "AI On" : "AI Açık";
    }
    return is_english ? "AI Off" : "AI Kapalı";
}

/// Formats the big right-side driver counter text of a server card:
/// "42 / 128 sürücü çevrimiçi" (ETS 2 / English: "42 / 128 drivers online").
inline std::string FormatDriverCounterLabel(uint32_t players_online,
                                            uint32_t max_players,
                                            bool is_english = false) {
    std::string out = std::to_string(players_online) + " / " + std::to_string(max_players);
    out += is_english ? " drivers online" : " sürücü çevrimiçi";
    return out;
}

/// Filled fraction (0..1) of the server card driver-capacity bar.
inline float DriverCapacityRatio(uint32_t players_online, uint32_t max_players) {
    if (max_players == 0) return 0.0f;
    const float ratio = static_cast<float>(players_online) / static_cast<float>(max_players);
    if (ratio < 0.0f) return 0.0f;
    if (ratio > 1.0f) return 1.0f;
    return ratio;
}

/// Capacity bar gradient tier: emerald -> amber -> orange -> coral.
enum class DriverCapacityTier : uint8_t {
    Low    = 0,  // emerald -> amber  (0% .. 50%)
    Medium = 1,  // amber  -> orange (50% .. 85%)
    High   = 2   // orange -> coral  (85% .. 100%)
};

inline DriverCapacityTier DriverCapacityTierFor(float ratio) {
    if (ratio >= 0.85f) return DriverCapacityTier::High;
    if (ratio >= 0.50f) return DriverCapacityTier::Medium;
    return DriverCapacityTier::Low;
}

struct LobbyServerEntry {
    std::string id;
    std::string region_tag_tr;
    std::string region_tag_en;
    std::string display_name;
    std::string desc_tr;
    std::string desc_en;
    std::string host;
    uint16_t    port = kDefaultServerPort;
    bool        queryable = true;
    bool        selectable = true;
    bool        online = false;
    bool        has_live_response = false;
    bool        is_local_auto = false;
    uint32_t    players_online = 0;
    uint32_t    max_players = 128;
    uint32_t    ping_ms = 0;
    bool        ai_traffic = true;
    uint32_t    speed_limit_kph = 130;
    std::string version = kLobbyVersionString;
    bool        banned_in_session = false;
    std::string ban_notice;
};

struct LocalProbeCandidate {
    uint16_t port = 0;
    bool responded = false;
    LiveDirectorySnapshot snapshot{};
};

/// Returns visible server indices sorted ONLINE-FIRST so live servers
/// (e.g. live Local Server or Europe 2) ALWAYS appear at the very top of the list,
/// while OFFLINE cards appear cleanly dimmed/secondary below.
/// Tier 1: Confirmed live-responding online (or currently connected) servers.
/// Tier 2: Optimistic / pending-probe online servers.
/// Tier 3: Offline / unselectable servers.
/// Preserves relative order within each tier.
inline std::vector<size_t> BuildSortedServerOrder(
    const std::vector<LobbyServerEntry>& servers,
    const std::vector<size_t>& visible_indices,
    size_t active_connected_idx = static_cast<size_t>(-1)) {
    std::vector<size_t> confirmed_online;
    std::vector<size_t> optimistic_online;
    std::vector<size_t> offline_cards;
    confirmed_online.reserve(visible_indices.size());
    optimistic_online.reserve(visible_indices.size());
    offline_cards.reserve(visible_indices.size());

    for (size_t idx : visible_indices) {
        if (idx >= servers.size()) continue;
        const auto& s = servers[idx];
        const bool is_connected = (idx == active_connected_idx);
        if (is_connected || (s.selectable && s.online && s.has_live_response)) {
            confirmed_online.push_back(idx);
        } else if (s.selectable && s.online) {
            optimistic_online.push_back(idx);
        } else {
            offline_cards.push_back(idx);
        }
    }

    std::vector<size_t> ordered;
    ordered.reserve(visible_indices.size());
    ordered.insert(ordered.end(), confirmed_online.begin(), confirmed_online.end());
    ordered.insert(ordered.end(), optimistic_online.begin(), optimistic_online.end());
    ordered.insert(ordered.end(), offline_cards.begin(), offline_cards.end());
    return ordered;
}

/// Pure, unit-testable game-specific default wallpaper selector.
/// - For ETS 2 (is_ats == false): ALWAYS prefers European trucks (`ets2_sunset` first,
///   then `ets2_convoy_night` / any `ets2_*`), NEVER defaulting to `ats_*` if an ETS 2
///   wallpaper is available.
/// - For ATS (is_ats == true): prefers `ats_highway_dusk`, then any `ats_*`.
inline size_t SelectDefaultBackgroundIndex(bool is_ats, const std::vector<std::string>& names) {
    if (names.empty()) {
        return 0;
    }

    std::vector<std::string> lowered;
    lowered.reserve(names.size());
    for (const auto& n : names) {
        std::string low = n;
        std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        lowered.push_back(std::move(low));
    }

    auto find_containing = [&](const char* needle) -> size_t {
        for (size_t i = 0; i < lowered.size(); ++i) {
            if (lowered[i].find(needle) != std::string::npos) {
                return i;
            }
        }
        return lowered.size();
    };

    if (is_ats) {
        size_t idx = find_containing("ats_highway_dusk");
        if (idx < lowered.size()) return idx;
        idx = find_containing("ats_");
        if (idx < lowered.size()) return idx;
        idx = find_containing("ats");
        if (idx < lowered.size()) return idx;
        return 0;
    }

    // ETS 2: European trucks first (ets2_sunset -> ets2_convoy -> any ets2 -> any non-ats)
    size_t idx = find_containing("ets2_sunset");
    if (idx < lowered.size()) return idx;
    idx = find_containing("ets2_convoy");
    if (idx < lowered.size()) return idx;
    idx = find_containing("ets2");
    if (idx < lowered.size()) return idx;
    for (size_t i = 0; i < lowered.size(); ++i) {
        if (lowered[i].find("ats") == std::string::npos) {
            return i;
        }
    }
    return 0;
}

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
    static constexpr uint64_t kTicketTimeoutMs = 6000ULL;
    static constexpr uint64_t kHandshakeTimeoutMs = 5000ULL;
    static constexpr size_t   kCustomServerIndex = static_cast<size_t>(-1);

    using DisconnectCallback = std::function<void()>;
    using ConnectCallback = std::function<void(const std::string& host,
                                               uint16_t port,
                                               const std::string& username,
                                               uint64_t steam_id,
                                               const std::string& ticket)>;

    LobbyController() {
        init_servers(false);
        set_backgrounds({});
    }

    void init_servers(bool include_local_dev_server = false) {
        m_dev_mode = include_local_dev_server;
        m_servers.clear();

        auto read_env_str = [](const char* name) -> std::string {
            const char* v = std::getenv(name);
            return (v && v[0] != '\0') ? std::string(v) : std::string();
        };
        auto read_env_port = [](const char* name, uint16_t fallback) -> uint16_t {
            const char* v = std::getenv(name);
            if (!v || v[0] == '\0') return fallback;
            long p = std::strtol(v, nullptr, 10);
            return (p > 0 && p <= 65535) ? static_cast<uint16_t>(p) : fallback;
        };

        // 1. Server 1 — Avrupa (AI'sız / Serbest)
        LobbyServerEntry srv1{};
        srv1.id = "server1";
        srv1.region_tag_tr = "SUNUCU 1 · AVRUPA (AI'SIZ)";
        srv1.region_tag_en = "SERVER 1 · EUROPE (NO AI)";
        srv1.display_name = "Server 1 — Avrupa (AI'sız / Serbest)";
        srv1.desc_tr = "130 km/s · AI trafiksiz serbest sürüş sunucusu, 60 Hz senkron.";
        srv1.desc_en = "130 km/h · Free-roam server without AI traffic, 60 Hz sync.";
        const std::string env_s1_host = read_env_str("TRMP_SERVER1_HOST");
        srv1.host = !env_s1_host.empty() ? env_s1_host : "olivia.hidencloud.com";
        srv1.port = read_env_port("TRMP_SERVER1_PORT", 24700);
        srv1.queryable = true;
        srv1.selectable = true;
        srv1.online = !env_s1_host.empty();
        srv1.has_live_response = !srv1.online;
        srv1.ai_traffic = false;
        srv1.speed_limit_kph = 130;
        srv1.players_online = 0;
        srv1.max_players = 128;
        m_servers.push_back(srv1);

        // 2. Server 2 — Trafik (roads.bin AI) — olivia.hidencloud.com:24699
        LobbyServerEntry eu1{};
        eu1.id = "eu1";
        eu1.region_tag_tr = "SUNUCU 2 · TRAFİK (ROADS.BIN AI)";
        eu1.region_tag_en = "SERVER 2 · TRAFFIC (ROADS.BIN AI)";
        eu1.display_name = "Server 2 — Trafik (roads.bin AI)";
        eu1.desc_tr = "130 km/s · Sunucu-otoriter roads.bin AI trafik, 60 Hz senkron.";
        eu1.desc_en = "130 km/h · Server-authoritative roads.bin AI traffic, 60 Hz sync.";
        const std::string env_s2_host = read_env_str("TRMP_SERVER2_HOST");
        eu1.host = !env_s2_host.empty() ? env_s2_host : "olivia.hidencloud.com";
        eu1.port = read_env_port("TRMP_SERVER2_PORT", 24699);
        eu1.queryable = true;
        eu1.selectable = true;
        eu1.online = true; // Optimistic until first probe resolves so player is never locked out
        eu1.has_live_response = false;
        eu1.ai_traffic = true;
        eu1.speed_limit_kph = 130;
        eu1.players_online = 0;
        eu1.max_players = 128;
        m_servers.push_back(eu1);

        // 3. Server 3 — Konvoy & Etkinlik
        LobbyServerEntry events{};
        events.id = "events";
        events.region_tag_tr = "SUNUCU 3 · ETKİNLİK";
        events.region_tag_en = "SERVER 3 · EVENTS";
        events.display_name = "Server 3 — Konvoy & Etkinlik";
        events.desc_tr = "Topluluk konvoyları ve özel etkinlikler.";
        events.desc_en = "Community convoys and special events.";
        events.host = read_env_str("TRMP_SERVER3_HOST");
        events.port = read_env_port("TRMP_SERVER3_PORT", 0);
        events.queryable = (!events.host.empty() && events.port != 0);
        events.selectable = events.queryable;
        events.online = false;
        events.has_live_response = true;
        events.ai_traffic = false;
        events.players_online = 0;
        events.max_players = 128;
        m_servers.push_back(events);

        // 4. Yerel Sunucu (127.0.0.1:24699 / 127.0.0.1:7777) — ALWAYS probed on BOTH ports
        // by background 0x17 poller with NO env vars needed!
        // Automatically appears online & clickable with its exact responding port.
        LobbyServerEntry local{};
        local.id = "local";
        local.region_tag_tr = "YEREL · GELİŞTİRİCİ";
        local.region_tag_en = "LOCAL · DEVELOPER";
        local.display_name = "Yerel Sunucu";
        local.desc_tr = "Yerel geliştirme ve test sunucusu (127.0.0.1:24699).";
        local.desc_en = "Local development and test server (127.0.0.1:24699).";
        local.host = "127.0.0.1";
        local.port = kDefaultServerPort;
        local.queryable = true;
        local.selectable = true;
        local.is_local_auto = true;
        local.online = false;
        local.has_live_response = true;
        local.ai_traffic = true;
        local.speed_limit_kph = 130;
        local.players_online = 0;
        local.max_players = 128;
        m_servers.push_back(local);

        // Default selection is Server 2 (olivia.hidencloud.com:24699)
        m_selected_server_idx = 1;
        apply_saved_server_selection();
    }

    int find_server_index(const std::string& id) const {
        for (size_t i = 0; i < m_servers.size(); ++i) {
            if (m_servers[i].id == id) {
                return static_cast<int>(i);
            }
            if ((id == "server2" || id == "eu1") && m_servers[i].id == "eu1") {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    /// True if server card `idx` should be rendered in ServerSelect.
    /// - Regular cards (Server 1, Server 2, Server 3) are always visible.
    /// - Yerel Test (127.0.0.1:24699) is automatically visible whenever it
    ///   responds to 0x17/0x18 (`online == true`), OR when `TRMP_DEV_MODE=1` is set.
    bool is_server_visible(size_t idx) const {
        if (idx >= m_servers.size()) return false;
        const auto& s = m_servers[idx];
        if (s.is_local_auto) {
            return s.online || m_dev_mode;
        }
        return true;
    }

    // ---- State Transitions ----

    LobbyState state() const { return m_state; }

    /// Synchronizes lobby visibility with ETS 2 driving state.
    /// CRITICAL: Entering driving (in_game == true) ALWAYS auto-dismisses the lobby.
    void sync_game_state(bool in_game) {
        if (in_game && m_state != LobbyState::Dismissed) {
            m_state = LobbyState::Dismissed;
            m_exit_confirm_open = false;
            m_connect_flow_state = ConnectFlowState::Idle;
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
        if (m_connect_flow_state == ConnectFlowState::Connected) {
            m_connect_flow_state = ConnectFlowState::Idle;
        }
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

    /// Direct synchronous selection helper (also used by legacy unit tests).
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
                if (m_servers[i].is_local_auto && !m_servers[i].online && !m_dev_mode) {
                    continue;
                }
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

    /// Evaluates dual local-port probes (127.0.0.1:24699 + 127.0.0.1:7777).
    /// Prefers kDefaultServerPort (24699) when both respond; otherwise adopts whichever
    /// local port responded (e.g. 7777), updating the "Yerel Sunucu" card with its exact
    /// responding port, live server name, AI badge, and player count.
    bool apply_dual_local_probe(const std::vector<LocalProbeCandidate>& candidates,
                                bool connected_via_session = false,
                                uint16_t connected_port = 0) {
        const int loc_idx = find_server_index("local");
        if (loc_idx < 0) {
            return false;
        }
        const size_t idx = static_cast<size_t>(loc_idx);

        const LocalProbeCandidate* winner = nullptr;
        for (const auto& c : candidates) {
            if (c.responded && c.snapshot.valid && c.snapshot.online && c.port == kDefaultServerPort) {
                winner = &c;
                break;
            }
        }
        if (!winner) {
            for (const auto& c : candidates) {
                if (c.responded && c.snapshot.valid && c.snapshot.online && c.port != 0) {
                    winner = &c;
                    break;
                }
            }
        }

        auto& s = m_servers[idx];
        if (winner) {
            s.host = "127.0.0.1";
            s.port = winner->port;
            s.desc_tr = "Yerel geliştirme ve test sunucusu (127.0.0.1:" + std::to_string(winner->port) + ").";
            s.desc_en = "Local development and test server (127.0.0.1:" + std::to_string(winner->port) + ").";
            return apply_live_snapshot(idx, winner->snapshot);
        }

        if (connected_via_session && connected_port != 0) {
            s.host = "127.0.0.1";
            s.port = connected_port;
            s.desc_tr = "Yerel geliştirme ve test sunucusu (127.0.0.1:" + std::to_string(connected_port) + ").";
            s.desc_en = "Local development and test server (127.0.0.1:" + std::to_string(connected_port) + ").";
        }
        mark_server_probe_offline(idx, connected_via_session);
        return false;
    }

    // ---- SharedMem v3 On-Click Ticket Auth, Ban Isolation & [F9] Switching ----

    void attach_shared_session(TruckRoadSharedSession* shm, HANDLE req_event = nullptr) {
        m_attached_shm = shm;
        m_attached_event = req_event;
    }

    void set_network_callbacks(DisconnectCallback on_disconnect, ConnectCallback on_connect) {
        m_on_disconnect = std::move(on_disconnect);
        m_on_connect = std::move(on_connect);
    }

    /// Initiates non-blocking SharedMem v3 ticket request + UDP handshake for card `idx`.
    bool begin_connect_server(size_t idx, bool in_game, uint64_t now_ms = 0, bool is_english = false) {
        if (in_game || !can_select_server(idx)) {
            return false;
        }
        m_selected_server_idx = idx;
        return start_ticket_request(m_servers[idx].host, m_servers[idx].port,
                                    idx, false, now_ms, is_english);
    }

    /// Initiates non-blocking SharedMem v3 ticket request + UDP handshake for custom `IP:Port`.
    /// If `raw_host_port` is blank/whitespace-only, does NOT show a red error banner — instead
    /// sets the custom input focus request flag so the cursor jumps directly into the input box.
    bool begin_connect_custom(const std::string& raw_host_port, bool in_game,
                              uint64_t now_ms = 0, bool is_english = false) {
        if (in_game) {
            return false;
        }
        if (IsBlankHostPort(raw_host_port)) {
            m_custom_input_focus_requested = true;
            return false;
        }
        std::string host;
        uint16_t port = 0;
        if (!ParseHostPort(raw_host_port, host, port, kDefaultServerPort)) {
            m_banner_kind = LobbyBannerKind::Error;
            m_banner_text = is_english
                ? "Invalid server address or port (example: 127.0.0.1:24699)."
                : "Geçersiz sunucu adresi veya port (örnek: 127.0.0.1:24699).";
            return false;
        }
        return start_ticket_request(host, port, kCustomServerIndex, true, now_ms, is_english);
    }

    bool consume_custom_input_focus_request() {
        const bool req = m_custom_input_focus_requested;
        m_custom_input_focus_requested = false;
        return req;
    }
    bool is_custom_input_focus_requested() const { return m_custom_input_focus_requested; }

    void cancel_connect_flow() {
        if (m_connect_flow_state == ConnectFlowState::Handshaking && m_on_disconnect) {
            m_on_disconnect();
        }
        m_connect_flow_state = ConnectFlowState::Idle;
        if (m_banner_kind == LobbyBannerKind::Progress) {
            m_banner_kind = LobbyBannerKind::None;
            m_banner_text.clear();
        }
    }

    void report_handshake_outcome(BrokerHandshakeOutcome outcome, const std::string& detail = "") {
        m_handshake_outcome = outcome;
        if (!detail.empty()) {
            m_handshake_detail = detail;
        }
    }

    /// Non-blocking per-frame poll of the SharedMem v3 ticket broker and NetClient handshake.
    void tick_connect_flow(uint64_t now_ms, bool is_english = false) {
        if (m_connect_flow_state == ConnectFlowState::RequestingTicket) {
            bool got_response = false;
            uint32_t ticket_status = TRMP_TICKET_STATUS_PENDING;
            std::string status_detail;
            std::string fresh_ticket;

            with_shared_session(false, [&](TruckRoadSharedSession* shm) {
                MemoryBarrier();
                if (shm->response_seq == m_expected_request_seq) {
                    got_response = true;
                    ticket_status = shm->ticket_status;
                    status_detail.assign(shm->status_detail,
                                         strnlen(shm->status_detail, sizeof(shm->status_detail)));
                    fresh_ticket.assign(shm->session_ticket,
                                        strnlen(shm->session_ticket, sizeof(shm->session_ticket)));
                    if (shm->username[0] != '\0') {
                        m_player_name.assign(shm->username,
                                             strnlen(shm->username, sizeof(shm->username)));
                    }
                    if (shm->steam_id != 0) {
                        m_steam_id = shm->steam_id;
                    }
                }
            });

            if (got_response) {
                if (ticket_status == TRMP_TICKET_STATUS_OK) {
                    m_last_approved_ticket = fresh_ticket;
                    m_connect_flow_state = ConnectFlowState::Handshaking;
                    m_flow_stage_start_ms = now_ms;
                    m_handshake_outcome = BrokerHandshakeOutcome::Connecting;
                    m_handshake_detail.clear();
                    m_banner_kind = LobbyBannerKind::Progress;
                    m_banner_text = is_english
                        ? "Connecting to server..."
                        : "Sunucuya bağlanılıyor...";
                    if (m_on_connect) {
                        m_on_connect(m_pending_host, m_pending_port,
                                     m_player_name, m_steam_id, fresh_ticket);
                    }
                    return;
                }

                // Ticket request rejected (BANNED, SERVER_UNREACHABLE, AUTH_FAILED):
                // Stay in Lobby, never exit game, never lock other cards!
                m_connect_flow_state = ConnectFlowState::Idle;
                if (m_state == LobbyState::Welcome) {
                    m_state = LobbyState::ServerSelect;
                }

                if (ticket_status == TRMP_TICKET_STATUS_BANNED) {
                    m_banner_kind = LobbyBannerKind::Banned;
                    m_banner_text = !status_detail.empty()
                        ? status_detail
                        : (is_english ? "You are banned from this server."
                                      : "Bu sunucudan yasaklandınız.");
                    if (!m_pending_is_custom && m_pending_server_idx < m_servers.size()) {
                        m_servers[m_pending_server_idx].banned_in_session = true;
                        m_servers[m_pending_server_idx].ban_notice = m_banner_text;
                    }
                } else if (ticket_status == TRMP_TICKET_STATUS_SERVER_UNREACHABLE) {
                    m_banner_kind = LobbyBannerKind::Error;
                    m_banner_text = !status_detail.empty()
                        ? status_detail
                        : (is_english ? "Server unreachable (connection timed out)."
                                      : "Sunucuya ulaşılamıyor (zaman aşımı).");
                } else {
                    m_banner_kind = LobbyBannerKind::Error;
                    m_banner_text = !status_detail.empty()
                        ? status_detail
                        : (is_english ? "Server authentication failed."
                                      : "Sunucu kimlik doğrulaması başarısız oldu.");
                }
                return;
            }

            if (now_ms >= m_flow_stage_start_ms &&
                (now_ms - m_flow_stage_start_ms) >= kTicketTimeoutMs) {
                m_connect_flow_state = ConnectFlowState::Idle;
                if (m_state == LobbyState::Welcome) {
                    m_state = LobbyState::ServerSelect;
                }
                m_banner_kind = LobbyBannerKind::Error;
                m_banner_text = is_english
                    ? "Server unreachable (authorization request timed out after 6s)."
                    : "Sunucuya ulaşılamıyor (onay isteği 6 saniye içinde yanıt vermedi).";
                return;
            }
            return;
        }

        if (m_connect_flow_state == ConnectFlowState::Handshaking) {
            if (m_handshake_outcome == BrokerHandshakeOutcome::Accepted) {
                if (m_pending_is_custom) {
                    m_custom_host_port = m_pending_host + ":" + std::to_string(m_pending_port);
                    m_saved_server_id = "custom";
                } else if (m_pending_server_idx < m_servers.size()) {
                    m_selected_server_idx = m_pending_server_idx;
                    m_saved_server_id = m_servers[m_pending_server_idx].id;
                    m_servers[m_pending_server_idx].banned_in_session = false;
                    m_servers[m_pending_server_idx].ban_notice.clear();
                }
                m_active_connected_host = m_pending_host;
                m_active_connected_port = m_pending_port;
                m_has_active_session = true;
                if (!m_prefs_path.empty()) {
                    save_preferences(m_prefs_path);
                }
                m_banner_kind = LobbyBannerKind::None;
                m_banner_text.clear();
                m_connect_flow_state = ConnectFlowState::Connected;
                m_state = LobbyState::Dismissed;
                m_exit_confirm_open = false;
                return;
            }

            if (m_handshake_outcome == BrokerHandshakeOutcome::RejectedBanned) {
                if (m_on_disconnect) {
                    ++m_disconnect_count;
                    m_on_disconnect();
                }
                m_has_active_session = false;
                m_connect_flow_state = ConnectFlowState::Idle;
                if (m_state == LobbyState::Welcome) {
                    m_state = LobbyState::ServerSelect;
                }
                m_banner_kind = LobbyBannerKind::Banned;
                m_banner_text = !m_handshake_detail.empty()
                    ? m_handshake_detail
                    : (is_english ? "You are banned from this server."
                                  : "Bu sunucudan yasaklandınız.");
                if (!m_pending_is_custom && m_pending_server_idx < m_servers.size()) {
                    m_servers[m_pending_server_idx].banned_in_session = true;
                    m_servers[m_pending_server_idx].ban_notice = m_banner_text;
                }
                return;
            }

            if (m_handshake_outcome == BrokerHandshakeOutcome::RejectedAuth ||
                m_handshake_outcome == BrokerHandshakeOutcome::Unreachable) {
                if (m_on_disconnect) {
                    ++m_disconnect_count;
                    m_on_disconnect();
                }
                m_has_active_session = false;
                m_connect_flow_state = ConnectFlowState::Idle;
                if (m_state == LobbyState::Welcome) {
                    m_state = LobbyState::ServerSelect;
                }
                m_banner_kind = LobbyBannerKind::Error;
                m_banner_text = !m_handshake_detail.empty()
                    ? m_handshake_detail
                    : (is_english ? "Server rejected the connection."
                                  : "Sunucu bağlantıyı reddetti.");
                return;
            }

            if (now_ms >= m_flow_stage_start_ms &&
                (now_ms - m_flow_stage_start_ms) >= kHandshakeTimeoutMs) {
                if (m_on_disconnect) {
                    ++m_disconnect_count;
                    m_on_disconnect();
                }
                m_has_active_session = false;
                m_connect_flow_state = ConnectFlowState::Idle;
                if (m_state == LobbyState::Welcome) {
                    m_state = LobbyState::ServerSelect;
                }
                m_banner_kind = LobbyBannerKind::Error;
                m_banner_text = is_english
                    ? "Server unreachable (UDP handshake timed out)."
                    : "Sunucuya ulaşılamıyor (UDP bağlantı zaman aşımı).";
                return;
            }
        }
    }

    // ---- Backgrounds & Preferences Persistence ----

    void set_is_ats(bool is_ats) {
        m_is_ats = is_ats;
        if (!m_backgrounds.empty() && m_saved_bg_id.empty()) {
            apply_default_background_selection();
        }
    }
    bool is_ats() const { return m_is_ats; }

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

        apply_default_background_selection();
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
                } else if (key == "custom_host_port" || key == "custom_server") {
                    m_custom_host_port = val;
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

        // Only persist an explicit background preference once the user has chosen one
        // (via "Arka Planı Değiştir") or loaded one from prefs — otherwise leave empty so
        // ETS 2 / ATS automatically selects its game-specific default wallpaper!
        const std::string bg_id = m_saved_bg_id;
        const std::string srv_id = (!m_saved_server_id.empty() && m_saved_server_id == "custom")
            ? std::string("custom")
            : ((!m_servers.empty() && m_selected_server_idx < m_servers.size())
                ? m_servers[m_selected_server_idx].id
                : m_saved_server_id);

        ofs << "{\n"
            << "  \"background_id\": \"" << detail::EscapeJsonString(bg_id) << "\",\n"
            << "  \"selected_server_id\": \"" << detail::EscapeJsonString(srv_id) << "\",\n"
            << "  \"custom_host_port\": \"" << detail::EscapeJsonString(m_custom_host_port) << "\"\n"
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

    const std::string& custom_host_port() const { return m_custom_host_port; }
    void set_custom_host_port(const std::string& hp) { m_custom_host_port = hp; }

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

    ConnectFlowState connect_flow_state() const { return m_connect_flow_state; }
    LobbyBannerKind banner_kind() const { return m_banner_kind; }
    const std::string& banner_text() const { return m_banner_text; }
    void clear_banner() {
        m_banner_kind = LobbyBannerKind::None;
        m_banner_text.clear();
    }

    uint32_t expected_request_seq() const { return m_expected_request_seq; }
    const std::string& pending_host() const { return m_pending_host; }
    uint16_t pending_port() const { return m_pending_port; }
    bool pending_is_custom() const { return m_pending_is_custom; }
    size_t pending_server_index() const { return m_pending_server_idx; }
    uint32_t disconnect_count() const { return m_disconnect_count; }
    const std::string& last_approved_ticket() const { return m_last_approved_ticket; }
    const std::string& active_connected_host() const { return m_active_connected_host; }
    uint16_t active_connected_port() const { return m_active_connected_port; }
    bool has_active_session() const { return m_has_active_session; }

private:
    template <typename Fn>
    bool with_shared_session(bool writable, Fn&& fn) {
        if (m_attached_shm) {
            if (m_attached_shm->magic == TRMP_MAGIC) {
                fn(m_attached_shm);
                return true;
            }
            return false;
        }
        const DWORD access = writable ? FILE_MAP_ALL_ACCESS : FILE_MAP_READ;
        HANDLE hMap = OpenFileMappingW(access, FALSE, TRMP_SHARED_MEM_NAME);
        if (!hMap) return false;
        auto* shm = static_cast<TruckRoadSharedSession*>(
            MapViewOfFile(hMap, access, 0, 0, sizeof(TruckRoadSharedSession)));
        bool ok = false;
        if (shm && shm->magic == TRMP_MAGIC) {
            fn(shm);
            ok = true;
        }
        if (shm) UnmapViewOfFile(shm);
        CloseHandle(hMap);
        return ok;
    }

    bool start_ticket_request(const std::string& host, uint16_t port,
                              size_t srv_idx, bool is_custom,
                              uint64_t now_ms, bool is_english) {
        // Step 1: Cleanly disconnect any previous session before requesting a new ticket
        ++m_disconnect_count;
        m_has_active_session = false;
        if (m_on_disconnect) {
            m_on_disconnect();
        }

        // Step 2: Enter non-blocking RequestingTicket state
        m_pending_host = host;
        m_pending_port = port;
        m_pending_server_idx = srv_idx;
        m_pending_is_custom = is_custom;
        m_connect_flow_state = ConnectFlowState::RequestingTicket;
        m_flow_stage_start_ms = now_ms;
        m_handshake_outcome = BrokerHandshakeOutcome::Connecting;
        m_handshake_detail.clear();
        m_banner_kind = LobbyBannerKind::Progress;
        m_banner_text = is_english
            ? "Requesting server authorization..."
            : "Sunucudan onay alınıyor...";

        // Step 3: Write target host/port to SharedMem v3, atomically increment request_seq,
        // and signal Local\TruckRoadMP_TicketReqEvent.
        bool wrote_shm = with_shared_session(true, [&](TruckRoadSharedSession* shm) {
            std::memset(shm->requested_host, 0, sizeof(shm->requested_host));
            std::strncpy(shm->requested_host, host.c_str(), sizeof(shm->requested_host) - 1);
            shm->requested_port = port;
            shm->ticket_status = TRMP_TICKET_STATUS_PENDING;
            std::memset(shm->status_detail, 0, sizeof(shm->status_detail));
            MemoryBarrier();
            const LONG seq = InterlockedIncrement(reinterpret_cast<volatile LONG*>(&shm->request_seq));
            m_expected_request_seq = static_cast<uint32_t>(seq);
        });

        if (!wrote_shm) {
            ++m_expected_request_seq;
        }

        if (m_attached_event) {
            SetEvent(m_attached_event);
        } else {
            HANDLE hEv = OpenEventW(EVENT_MODIFY_STATE, FALSE, TRMP_TICKET_REQ_EVENT_NAME);
            if (hEv) {
                SetEvent(hEv);
                CloseHandle(hEv);
            }
        }
        return true;
    }

    void apply_default_background_selection() {
        std::vector<std::string> image_names;
        for (const auto& bg : m_backgrounds) {
            if (bg.is_image) {
                image_names.push_back(bg.id);
            }
        }
        if (!image_names.empty()) {
            m_active_bg_idx = SelectDefaultBackgroundIndex(m_is_ats, image_names);
            if (m_active_bg_idx >= m_backgrounds.size()) {
                m_active_bg_idx = 0;
            }
        } else {
            m_active_bg_idx = 0;
        }
    }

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
                if (m_servers[i].is_local_auto && !m_servers[i].online && !m_dev_mode) {
                    continue;
                }
                m_selected_server_idx = i;
                return;
            }
        }
    }

    LobbyState m_state = LobbyState::Welcome;
    std::vector<LobbyServerEntry> m_servers;
    size_t m_selected_server_idx = 1;
    std::string m_saved_server_id;
    std::string m_custom_host_port;

    std::vector<BackgroundOption> m_backgrounds;
    size_t m_active_bg_idx = 0;
    std::string m_saved_bg_id;
    std::string m_prefs_path;

    std::string m_player_name = "Trucker_01";
    uint64_t m_steam_id = 0;
    bool m_dev_mode = false;
    bool m_is_ats = false;
    bool m_exit_confirm_open = false;
    bool m_custom_input_focus_requested = false;

    // SharedMem v3 broker & non-blocking connect flow state
    TruckRoadSharedSession* m_attached_shm = nullptr;
    HANDLE m_attached_event = nullptr;
    DisconnectCallback m_on_disconnect;
    ConnectCallback m_on_connect;
    ConnectFlowState m_connect_flow_state = ConnectFlowState::Idle;
    LobbyBannerKind m_banner_kind = LobbyBannerKind::None;
    std::string m_banner_text;
    uint32_t m_expected_request_seq = 0;
    uint64_t m_flow_stage_start_ms = 0;
    std::string m_pending_host;
    uint16_t m_pending_port = 0;
    size_t m_pending_server_idx = 0;
    bool m_pending_is_custom = false;
    BrokerHandshakeOutcome m_handshake_outcome = BrokerHandshakeOutcome::Connecting;
    std::string m_handshake_detail;
    std::string m_last_approved_ticket;
    std::string m_active_connected_host;
    uint16_t m_active_connected_port = 0;
    bool m_has_active_session = false;
    uint32_t m_disconnect_count = 0;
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

    /// Immediately wakes the background 0x17 UDP poller to probe all servers
    /// (including dual local ports 24699 + 7777) without waiting for the 4s interval.
    void ForceRefreshNow();

    /// Returns true if the given client-space point hits the compact main-menu reopen pill.
    bool hit_test_reopen_pill(float x, float y) const;

    LobbyController& controller() { return m_ctrl; }
    const LobbyController& controller() const { return m_ctrl; }

private:
    struct PollTarget {
        size_t index = 0;
        std::string host;
        uint16_t port = 0;
        bool is_local_dual = false;
    };

    struct PollResult {
        size_t index = 0;
        bool is_local_dual = false;
        bool responded = false;
        LiveDirectorySnapshot snapshot{};
        std::vector<LocalProbeCandidate> local_candidates;
    };

    void release_textures();
    void scan_and_load_backgrounds(ID3D11Device* device);
    bool load_brand_logo(ID3D11Device* device);
    bool load_dx11_texture_from_file(ID3D11Device* device, const std::string& path,
                                     LoadedBackgroundTexture& out_tex);
    const LoadedBackgroundTexture* find_loaded_texture(const std::string& path) const;
    const LoadedBackgroundTexture* find_loaded_texture_containing(const char* needle) const;
    const LoadedBackgroundTexture* pick_card_texture(const LobbyServerEntry& srv,
                                                     size_t visual_idx,
                                                     float& out_band_center_v) const;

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
    NetworkClient* m_active_net = nullptr;
    std::vector<LoadedBackgroundTexture> m_textures;
    // Real TRUCKROAD MP brand mark, embedded into the DLL as RCDATA and decoded
    // with stb_image. The DLL is injected into the ETS 2 / ATS folder, so no
    // asset directory can be relied on - the mark has to travel with the binary.
    ID3D11ShaderResourceView* m_brand_logo_srv = nullptr;
    int m_brand_logo_w = 0;
    int m_brand_logo_h = 0;
    char m_custom_addr_buf[128] = {0};
    bool m_is_ats = false;
    bool m_focus_custom_input = false;
    uint64_t m_last_refresh_click_tick = 0;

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
