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
// to match exactly once in the whole game image (ETS2 1.62.1.0s), so a game
// update either resolves the function or disables the feature - it can never
// bind the wrong code.
struct EnginePattern {
    const char* name;
    const char* pattern;
    uintptr_t EngineBindings::*target;
};

const EnginePattern kPatterns[] = {
    { "mp_world_controller_t::on_player_moved",
      "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 38 A8 84 FF CC CC CC CC CC CC CC CC 4C 8B DC",
      &EngineBindings::mp_world_on_player_moved },

    { "mp_server_t::check_create_group",
      "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 2E F3 A2 FE CC 49 8D 4D 50 E8 54 70 A2 FE 48",
      &EngineBindings::mp_server_check_create_group },

    { "mp_client_t::get_next_object_id",
      "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 45 32 A4 FE CC CC CC CC CC 48 83 EC 48 4C 8B",
      &EngineBindings::mp_client_next_object_id },

    { "mp_object_t::on_recreate_requested",
      "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 BD BB A3 FE CC CC CC CC CC CC CC CC CC CC CC",
      &EngineBindings::mp_object_on_recreate_requested },

    { "remote_vehicle_base_u::finalize_vehicle",
      "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 AD BD 7B FF CC CC CC CC CC CC CC CC CC CC CC",
      &EngineBindings::remote_vehicle_finalize },

    { "physics_soft_actor_bullet_t::_set_placement",
      "4C 8D 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8 3D 32 AB FE CC CC CC CC CC CC CC CC CC CC CC CC",
      &EngineBindings::physics_set_placement },
};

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
        { "mp_world_controller_t::on_player_moved", kPatterns[0].pattern },
        { "mp_server_t::check_create_group", kPatterns[1].pattern },
        { "mp_client_t::get_next_object_id", kPatterns[2].pattern },
        { "mp_object_t::on_recreate_requested", kPatterns[3].pattern },
        { "remote_vehicle_base_u::finalize_vehicle", kPatterns[4].pattern },
        { "physics_soft_actor_bullet_t::_set_placement", kPatterns[5].pattern },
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

    for (const auto& entry : kPatterns) {
        const uintptr_t site = Scanner::FindPattern(game, entry.pattern);
        const uintptr_t fn = FindFunctionStart(site);
        m_bindings.*(entry.target) = fn;

        char buf[512] = { 0 };
        if (fn) {
            m_bindings.found_count++;
            snprintf(buf, sizeof(buf), "%s: FOUND at 0x%llX (assert site 0x%llX)",
                     entry.name, static_cast<unsigned long long>(fn),
                     static_cast<unsigned long long>(site));
        } else {
            snprintf(buf, sizeof(buf), "%s: NOT FOUND (pattern did not match)", entry.name);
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
