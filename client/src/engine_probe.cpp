#include "engine_probe.hpp"
#include "dynamic_scanner.hpp"

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

namespace TruckRoad {

namespace {

// Unique byte patterns of the engine entry points. Every pattern was verified
// to match exactly once in the game image it was taken from, so a game update
// either resolves the function or disables the feature - it can never bind the
// wrong code. A pattern list holds the variants of both ETS2 and ATS, because
// the two games ship different builds of the same engine.
struct EnginePattern {
    const char* name;
    const char* patterns[4];
};

const EnginePattern kPatterns[] = {
    { "mp_world_controller_t::on_player_moved",
      { "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 18 A8 84 FF CC CC CC CC CC CC CC CC 4C 8B DC",
        "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 A8 AB 84 FF CC CC CC CC CC CC CC CC 4C 8B DC",
        "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 38 A8 84 FF CC CC CC CC CC CC CC CC 4C 8B DC",
        nullptr } },

    { "mp_server_t::check_create_group",
      { "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 DE F0 A2 FE CC 49 8D 4D 50 E8 04 6E A2 FE 48",
        "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 8E 0A AB FE CC 49 8D 4D 50 E8 B4 87 AA FE 48",
        "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 2E F3 A2 FE CC 49 8D 4D 50 E8 54 70 A2 FE 48",
        nullptr } },

    { "mp_client_t::get_next_object_id",
      { "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 F5 2F A4 FE CC CC CC CC CC 48 83 EC 48 4C 8B",
        "4D 88 33 D2 48 8B 01 FF 50 28 48 8D 95 B8 06 00 00 49 8B CD E8 20 8D 9B 00 8B 9D B8 06 00",
        "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 45 32 A4 FE CC CC CC CC CC 48 83 EC 48 4C 8B",
        nullptr } },

    { "mp_object_t::on_recreate_requested",
      { "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 6D B9 A3 FE CC CC CC CC CC CC CC CC CC CC CC",
        "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 1D D3 AB FE CC CC CC CC CC CC CC CC CC CC CC CC",
        "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 BD BB A3 FE CC CC CC CC CC CC CC CC CC CC CC",
        nullptr } },

    { "remote_vehicle_base_u::finalize_vehicle",
      { "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 AD BB 7B FF CC CC CC CC CC CC CC CC CC CC CC",
        "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 0D C1 7B FF CC CC CC CC CC CC CC CC CC CC CC",
        "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 AD BD 7B FF CC CC CC CC CC CC CC CC CC CC CC",
        nullptr } },

    { "physics_soft_actor_bullet_t::_set_placement",
      { "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 ED 2F AB FE CC CC CC CC CC CC CC CC CC CC CC",
        "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 7D 47 A8 FE CC CC CC CC CC CC CC CC CC CC CC",
        "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 3D 32 AB FE CC CC CC CC CC CC CC CC CC CC CC CC",
        nullptr } },
};

uintptr_t EngineBindings::* kTargets[] = {
    &EngineBindings::mp_world_on_player_moved,
    &EngineBindings::mp_server_check_create_group,
    &EngineBindings::mp_client_next_object_id,
    &EngineBindings::mp_object_on_recreate_requested,
    &EngineBindings::remote_vehicle_finalize,
    &EngineBindings::physics_set_placement,
};

/// Counts the matches of a pattern inside the module image and returns the first
/// match address (0 when the pattern is missing or ambiguous).
uintptr_t FindUniquePattern(uintptr_t base, size_t size, const char* ida_pattern) {
    std::vector<uint8_t> bytes;
    std::string mask;
    if (!Scanner::ParseIdaPattern(ida_pattern, bytes, mask)) return 0;
    if (bytes.empty() || size < bytes.size()) return 0;

    const uint8_t* scan = reinterpret_cast<const uint8_t*>(base);
    uintptr_t first = 0;
    int matches = 0;
    for (size_t i = 0; i + bytes.size() <= size; ++i) {
        bool ok = true;
        for (size_t j = 0; j < bytes.size(); ++j) {
            if (mask[j] == 'x' && scan[i + j] != bytes[j]) { ok = false; break; }
        }
        if (ok) {
            ++matches;
            if (matches == 1) first = base + i;
            if (matches > 1) return 0; // ambiguous - never bind the wrong code
        }
    }
    return matches == 1 ? first : 0;
}


void LogLine(const std::string& msg) {
    char path[MAX_PATH] = { 0 };
    DWORD n = GetEnvironmentVariableA("APPDATA", path, sizeof(path));
    std::string target;
    if (n > 0 && n < sizeof(path)) {
        target = std::string(path) + "\\truckroad-launcher\\client.log";
    } else {
        target = "truckroad_client.log";
    }
    try {
        std::ofstream ofs(target, std::ios::app);
        if (ofs.is_open()) {
            auto now = std::chrono::system_clock::now();
            std::time_t tt = std::chrono::system_clock::to_time_t(now);
            char buf[32] = { 0 };
            std::strftime(buf, sizeof(buf), "%H:%M:%S", std::localtime(&tt));
            ofs << "[" << buf << "] [EngineProbe] " << msg << std::endl;
        }
    } catch (...) {}
}

/// The engine pads its functions with 0xCC bytes, so the function that contains
/// the assert string can be located by walking backwards over the padding.
uintptr_t FindFunctionStart(uintptr_t assert_site) {
    if (!assert_site) return 0;
    uintptr_t p = assert_site;
    while (p > assert_site - 0x200) {
        const uint8_t byte = *reinterpret_cast<const uint8_t*>(p - 1);
        if (byte != 0xCC) break;
        --p;
    }
    return p;
}

} // namespace

const EnginePatternInfo* engine_probe_pattern_list(int& out_count) {
    static EnginePatternInfo list[] = {
        { "mp_world_controller_t::on_player_moved", { kPatterns[0].patterns[0], kPatterns[0].patterns[1], nullptr, nullptr } },
        { "mp_server_t::check_create_group", { kPatterns[1].patterns[0], kPatterns[1].patterns[1], nullptr, nullptr } },
        { "mp_client_t::get_next_object_id", { kPatterns[2].patterns[0], kPatterns[2].patterns[1], nullptr, nullptr } },
        { "mp_object_t::on_recreate_requested", { kPatterns[3].patterns[0], kPatterns[3].patterns[1], nullptr, nullptr } },
        { "remote_vehicle_base_u::finalize_vehicle", { kPatterns[4].patterns[0], kPatterns[4].patterns[1], nullptr, nullptr } },
        { "physics_soft_actor_bullet_t::_set_placement", { kPatterns[5].patterns[0], kPatterns[5].patterns[1], nullptr, nullptr } },
    };
    out_count = static_cast<int>(sizeof(list) / sizeof(list[0]));
    return list;
}

void EngineProbe::scan() {
    if (m_scanned) return;
    m_scanned = true;

    HMODULE game = GetModuleHandleA("eurotrucks2.exe");
    if (!game) game = GetModuleHandleA("amtrucks.exe");
    if (!game) {
        LogLine("Game module not found - engine entry points unavailable.");
        return;
    }

    m_bindings.total_count = static_cast<int>(sizeof(kPatterns) / sizeof(kPatterns[0]));

    MODULEINFO info{};
    if (!GetModuleInformation(GetCurrentProcess(), game, &info, sizeof(info))) {
        LogLine("Module information unavailable - engine entry points unresolved.");
        return;
    }
    const uintptr_t base = reinterpret_cast<uintptr_t>(info.lpBaseOfDll);
    const size_t size = info.SizeOfImage;

    int index = 0;
    for (const auto& entry : kPatterns) {
        uintptr_t site = 0;
        for (int i = 0; i < 4 && entry.patterns[i] != nullptr; ++i) {
            site = FindUniquePattern(base, size, entry.patterns[i]);
            if (site != 0) break;
        }
        const uintptr_t fn = FindFunctionStart(site);
        if (index < static_cast<int>(sizeof(kTargets) / sizeof(kTargets[0]))) {
            m_bindings.*(kTargets[index]) = fn;
        }
        ++index;

        char buf[512] = { 0 };
        if (fn) {
            m_bindings.found_count++;
            snprintf(buf, sizeof(buf), "%s: FOUND at 0x%llX (assert site 0x%llX)",
                     entry.name, static_cast<unsigned long long>(fn),
                     static_cast<unsigned long long>(site));
        } else {
            snprintf(buf, sizeof(buf), "%s: NOT FOUND (no unique pattern match)", entry.name);
        }
        LogLine(buf);
    }

    m_bindings.any_found = (m_bindings.found_count > 0);

    char summary[256] = { 0 };
    snprintf(summary, sizeof(summary),
             "Engine probe finished: %d/%d entry points resolved%s",
             m_bindings.found_count, m_bindings.total_count,
             m_bindings.any_found ? " - real 3D vehicle layer can be activated."
                                  : " - real 3D vehicle layer stays disabled (no crash risk).");
    LogLine(summary);
}

} // namespace TruckRoad
