#pragma once

/// ─────────────────────────────────────────────────────────────────────────────
///  Is the game's world ready for the environment commands?
///
///  `g_set_weather` does not write the weather itself - it hands the request to
///  the WEATHER CONTROLLER of the running world:
///
///      140500873  mov  rcx, [rip+...]      ; the game world state
///      14050087A  mov  rcx, [rcx+0x998]   ; the weather controller
///      140500881  call 0x1404FC280        ; the setter
///
///  The setter writes into that controller:
///
///      1404FC2B7  mov  dword ptr [rcx+0x3E78], edx
///
///  In the main menu (and in the garage) the world exists but the weather
///  controller does NOT - the pointer is null and the game crashes with an
///  access violation. That is exactly what the live test on 21.11.2026 showed:
///  the command was finally found, the handler ran, and the game died on a
///  null pointer.
///
///  Both the world state global and the controller offset are read out of the
///  `g_set_weather` handler itself, so a game update that moves them does not
///  break the check - the scan simply fails and the command stays disabled.
/// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <cstring>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "cheat_bridge.hpp"

namespace TruckRoad {

/// Safely reads `T` from a live in-process address (including heap objects
/// outside the PE image). Uses `VirtualQuery` on Windows so a dangling or
/// unmapped pointer can never trigger an access violation.
template <typename T>
inline bool safe_read_live_memory(uint64_t address, T& out) {
    if (address < 0x10000ULL) return false;
#ifdef _WIN32
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(static_cast<uintptr_t>(address)),
                     &mbi, sizeof(mbi)) != sizeof(mbi)) {
        return false;
    }
    if (mbi.State != MEM_COMMIT) return false;
    const DWORD prot = mbi.Protect & 0xFFu;
    if ((mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return false;
    const bool readable =
        prot == PAGE_READONLY || prot == PAGE_READWRITE ||
        prot == PAGE_WRITECOPY || prot == PAGE_EXECUTE_READ ||
        prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY;
    if (!readable) return false;
    const uintptr_t region_start = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    const uintptr_t region_end = region_start + mbi.RegionSize;
    const uintptr_t req_start = static_cast<uintptr_t>(address);
    if (req_start < region_start || req_start + sizeof(T) > region_end) return false;
    std::memcpy(&out, reinterpret_cast<const void*>(req_start), sizeof(T));
    return true;
#else
    (void)address;
    (void)out;
    return false;
#endif
}

/// Reads `T` from either `reader` (for PE globals and offline/synthetic test
/// readers) or live process heap memory (for runtime heap pointers that lie
/// outside the PE image range `[image_base, image_end)`).
template <typename T>
inline bool read_ptr_or_live(const cheat::ImageReader& reader, uint64_t va, T& out) {
    if (const uint8_t* p = reader.at(va)) {
        std::memcpy(&out, p, sizeof(T));
        return true;
    }
    return safe_read_live_memory(va, out);
}

/// The pointers the `g_set_weather` handler uses.
struct WorldAccess {
    uint64_t world_state_va = 0;   ///< the global that holds the world state
    uint32_t controller_offset = 0;///< the offset of the weather controller
    bool valid = false;
};

/// Verified offsets inside Prism3D's weather/environment controller
/// (`[g_game_ctrl + 0x998]`, ETS2 1.62.3.3s & ATS 1.62.2.2s):
///   +0x3E80 : uint32_t time_of_day_min (0..1439)
///   +0x457C : uint8_t  weather_transition_active (1 while blending)
constexpr uint32_t kWeatherCtrlTimeOfDayMinOffset = 0x3E80;
constexpr uint32_t kWeatherCtrlTransitionActiveOffset = 0x457C;

/// Reads the world access out of a command handler.
///
/// The handler contains the two instructions in a row:
///
///     48 8B 0D xx xx xx xx   mov  rcx, [rip+disp]      -> the world state
///     48 8B 89 xx xx xx xx   mov  rcx, [rcx+disp]       -> the controller
///
/// The controller instruction is searched first, then the nearest world state
/// load in front of it.
inline WorldAccess read_world_access(const cheat::ImageReader& reader, uint64_t handler_va) {
    WorldAccess access;
    if (handler_va == 0) return access;

    // The handler is a few hundred bytes long at most.
    const uint64_t limit = 0x400;
    const uint8_t* code = reader.at(handler_va);
    if (!code) return access;

    for (uint64_t offset = 0; offset + 7 <= limit; ++offset) {
        // mov rcx, [rcx + disp32]
        if (code[offset] != 0x48 || code[offset + 1] != 0x8B || code[offset + 2] != 0x89) continue;

        uint32_t controller_offset = 0;
        std::memcpy(&controller_offset, code + offset + 3, 4);

        // The nearest "mov rcx, [rip+disp32]" in front of it.
        for (int back = 1; back <= 64; ++back) {
            if (offset < static_cast<uint64_t>(back)) break;
            const uint64_t at = offset - static_cast<uint64_t>(back);
            if (code[at] != 0x48 || code[at + 1] != 0x8B || code[at + 2] != 0x0D) continue;
            int32_t disp = 0;
            std::memcpy(&disp, code + at + 3, 4);
            const uint64_t next = handler_va + at + 7;
            access.world_state_va = static_cast<uint64_t>(static_cast<int64_t>(next) + disp);
            access.controller_offset = controller_offset;
            access.valid = true;
            return access;
        }
    }
    return access;
}

/// Returns the live weather controller pointer, or 0 when the world is not
/// loaded yet (main menu / garage / loading screen).
inline uint64_t read_weather_controller_ptr(const cheat::ImageReader& reader, uint64_t handler_va) {
    const WorldAccess access = read_world_access(reader, handler_va);
    if (!access.valid) return 0;

    uint64_t world_state = 0;
    if (!read_ptr_or_live(reader, access.world_state_va, world_state) || world_state == 0) {
        return 0;
    }

    uint64_t controller = 0;
    if (!read_ptr_or_live(reader, world_state + access.controller_offset, controller)) {
        return 0;
    }
    return controller;
}

/// True when the weather controller of the running world exists.
///
/// `handler_va` is the address of the `g_set_weather` handler (0 when it is
/// unknown - then the check fails and the command stays disabled).
inline bool is_world_weather_available(const cheat::ImageReader& reader, uint64_t handler_va) {
    return read_weather_controller_ptr(reader, handler_va) != 0;
}

/// Reads the engine's current time-of-day (0..1439 minutes) and weather
/// transition flag directly from the live weather controller.
inline bool read_world_clock_and_weather_state(const cheat::ImageReader& reader,
                                               uint64_t handler_va,
                                               uint32_t& out_tod_minutes,
                                               bool& out_transition_active) {
    const uint64_t ctrl = read_weather_controller_ptr(reader, handler_va);
    if (ctrl == 0) return false;

    uint32_t raw_tod = 0;
    if (!read_ptr_or_live(reader, ctrl + kWeatherCtrlTimeOfDayMinOffset, raw_tod)) {
        return false;
    }
    if (raw_tod > 1000000u) return false;
    out_tod_minutes = raw_tod % 1440u;

    uint8_t trans = 0;
    if (read_ptr_or_live(reader, ctrl + kWeatherCtrlTransitionActiveOffset, trans)) {
        out_transition_active = (trans != 0);
    } else {
        out_transition_active = false;
    }
    return true;
}

} // namespace TruckRoad
