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

// The engine entry points are located through their (stable) MSVC mangled
// assert strings instead of byte patterns. A game update moves the code around
// - and with it every byte pattern - but the mangled names stay in .rdata.
// That makes the resolution survive game updates.
//
// If the strings ever disappear the feature disables itself (no crash, the
// probe simply reports "not found").

const EngineTarget kTargets[] = {
    { "mp_world_controller_t::on_player_moved",
      "?on_player_moved@mp_world_controller_t@prism@@",
      &EngineBindings::mp_world_on_player_moved },
    { "mp_server_t::check_create_group",
      "?check_create_group@mp_server_t@prism@@",
      &EngineBindings::mp_server_check_create_group },
    { "mp_client_t::get_next_object_id",
      "?get_next_object_id@mp_client_t@prism@@",
      &EngineBindings::mp_client_next_object_id },
    { "mp_object_t::on_recreate_requested",
      "?on_recreate_requested@mp_object_t@prism@@",
      &EngineBindings::mp_object_on_recreate_requested },
    { "remote_vehicle_base_u::finalize_vehicle",
      "?finalize_vehicle@remote_vehicle_base_u@prism@@",
      &EngineBindings::remote_vehicle_finalize },
    { "physics_soft_actor_bullet_t::_set_placement",
      "?_set_placement@physics_soft_actor_bullet_t@prism@@",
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

/// Finds an ASCII string inside the module image.
uintptr_t FindStringInImage(uintptr_t base, size_t size, const char* text) {
    const size_t len = std::strlen(text);
    if (len == 0) return 0;
    const uint8_t* p = reinterpret_cast<const uint8_t*>(base);
    for (size_t i = 0; i + len <= size; ++i) {
        if (p[i] == (uint8_t)text[0] && std::memcmp(p + i, text, len) == 0) {
            return base + i;
        }
    }
    return 0;
}

/// Finds the code location that references the given address with a RIP
/// relative displacement. Returns the address of the displacement field.
uintptr_t FindRipReference(uintptr_t base, size_t size, uintptr_t target) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(base);
    for (size_t i = 0; i + 4 <= size; ++i) {
        int32_t disp = 0;
        std::memcpy(&disp, p + i, 4);
        if (disp == 0) continue;
        if (disp > 0x70000000 || disp < -0x70000000) continue;
        const uintptr_t ref = base + i + 4 + (int64_t)disp;
        if (ref == target) {
            return base + i;
        }
    }
    return 0;
}

/// Returns the start of the function that contains the given code address.
uintptr_t FindFunctionStart(uintptr_t code_address) {
    if (!code_address) return 0;
    uintptr_t p = code_address;
    // The reference usually lives in a "lea rcx, [string]" instruction. Walk
    // back to the start of that instruction first.
    for (int back = 1; back <= 8; ++back) {
        const uint8_t* q = reinterpret_cast<const uint8_t*>(p - back);
        if ((q[0] == 0x48 || q[0] == 0x4C) && q[1] == 0x8D &&
            (q[2] == 0x05 || q[2] == 0x0D || q[2] == 0x15)) {
            p = p - back;
            break;
        }
    }
    // Now walk over the 0xCC padding to the function prologue.
    uintptr_t start = p;
    while (start > p - 0x400) {
        const uint8_t byte = *reinterpret_cast<const uint8_t*>(start - 1);
        if (byte != 0xCC) break;
        --start;
    }
    return start;
}

/// True when the given code address belongs to an ASSERT STUB.
///
/// SCS generates a stub for every function that is not implemented in the
/// build. The stub does not contain the function - it only reports the
/// mangled name of the missing function to the assert handler:
///
///     sub rsp, 0x28
///     lea r9,  [rip+file]
///     mov edx, line
///     lea r8,  [rip+mangled_name]   <- the reference the probe found
///     lea rcx, [rip+message]
///     call assert
///     int3 ...
///
/// Binding such an address would call the assert handler instead of the
/// function, so the probe has to recognise the pattern and refuse.
bool IsAssertStub(uintptr_t site) {
    if (!site) return false;

    // The mangled name is loaded by "lea r8, [rip+disp]" - that instruction
    // starts three bytes in front of the displacement.
    const uint8_t* lea_r8 = reinterpret_cast<const uint8_t*>(site - 3);
    const auto is_rip_lea = [](const uint8_t* q) {
        return (q[0] == 0x4C || q[0] == 0x48) && q[1] == 0x8D && (q[2] & 0x07) == 0x05;
    };
    if (!is_rip_lea(lea_r8)) return false;

    // In front of it stands the line number of the assert ("mov edx, imm32").
    const uint8_t* edx = lea_r8 - 5;
    if (edx[0] != 0xBA) return false;

    // Behind it stands the message and the call of the assert handler:
    //     lea rcx, [rip+message]      48 8D 0D
    //     call assert                  E8
    const uint8_t* rcx = lea_r8 + 7;
    const uint8_t* call = rcx + 7;
    const bool ok = is_rip_lea(rcx) && call[0] == 0xE8;
    if (ok) return true;

    // Some stubs put the file name behind the message - walk a little further
    // and look for the same signature.
    for (int shift = 7; shift <= 21; shift += 7) {
        const uint8_t* q = lea_r8 + shift;
        if (is_rip_lea(q) && q[7] == 0xE8) return true;
    }
    return false;
}

} // namespace

const EngineTarget* engine_probe_target_list(int& out_count) {
    static EngineTarget list[] = {
        { "mp_world_controller_t::on_player_moved", "?on_player_moved@mp_world_controller_t@prism@@", &EngineBindings::mp_world_on_player_moved },
        { "mp_server_t::check_create_group", "?check_create_group@mp_server_t@prism@@", &EngineBindings::mp_server_check_create_group },
        { "mp_client_t::get_next_object_id", "?get_next_object_id@mp_client_t@prism@@", &EngineBindings::mp_client_next_object_id },
        { "mp_object_t::on_recreate_requested", "?on_recreate_requested@mp_object_t@prism@@", &EngineBindings::mp_object_on_recreate_requested },
        { "remote_vehicle_base_u::finalize_vehicle", "?finalize_vehicle@remote_vehicle_base_u@prism@@", &EngineBindings::remote_vehicle_finalize },
        { "physics_soft_actor_bullet_t::_set_placement", "?_set_placement@physics_soft_actor_bullet_t@prism@@", &EngineBindings::physics_set_placement },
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

    MODULEINFO info{};
    if (!GetModuleInformation(GetCurrentProcess(), game, &info, sizeof(info))) {
        LogLine("Module information unavailable - engine entry points unresolved.");
        return;
    }
    const uintptr_t base = reinterpret_cast<uintptr_t>(info.lpBaseOfDll);
    const size_t size = info.SizeOfImage;

    m_bindings.total_count = static_cast<int>(sizeof(kTargets) / sizeof(kTargets[0]));

    for (const auto& entry : kTargets) {
        const uintptr_t str_va = FindStringInImage(base, size, entry.mangled_name);
        uintptr_t fn = 0;
        uintptr_t site = 0;

        if (str_va) {
            site = FindRipReference(base, size, str_va);
            if (site) {
                // The reference can sit in an ASSERT STUB - SCS keeps the
                // mangled name of every function that is not implemented in the
                // build. Such an address is not the function: calling it would
                // raise the assert instead of doing the work. The stub is
                // detected and the entry stays unbound.
                if (IsAssertStub(site)) {
                    LogLine(std::string(entry.name) +
                            ": the mangled name only appears in an assert stub - the function "
                            "is not implemented in this build, it stays unbound.");
                } else {
                    fn = FindFunctionStart(site);
                }
            }
        }

        m_bindings.*(entry.target) = fn;

        char buf[512] = { 0 };
        if (fn) {
            m_bindings.found_count++;
            snprintf(buf, sizeof(buf), "%s: FOUND at 0x%llX (mangled 0x%llX, ref 0x%llX)",
                     entry.name, static_cast<unsigned long long>(fn),
                     static_cast<unsigned long long>(str_va),
                     static_cast<unsigned long long>(site));
        } else {
            snprintf(buf, sizeof(buf), "%s: NOT FOUND (mangled name or code reference missing)",
                     entry.name);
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
