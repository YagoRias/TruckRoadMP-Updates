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

#include "cheat_bridge.hpp"

namespace TruckRoad {

/// The pointers the `g_set_weather` handler uses.
struct WorldAccess {
    uint64_t world_state_va = 0;   ///< the global that holds the world state
    uint32_t controller_offset = 0;///< the offset of the weather controller
    bool valid = false;
};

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

/// True when the weather controller of the running world exists.
///
/// `handler_va` is the address of the `g_set_weather` handler (0 when it is
/// unknown - then the check fails and the command stays disabled).
inline bool is_world_weather_available(const cheat::ImageReader& reader, uint64_t handler_va) {
    const WorldAccess access = read_world_access(reader, handler_va);
    if (!access.valid) return false;

    const uint8_t* global = reader.at(access.world_state_va);
    if (!global) return false;

    uint64_t world_state = 0;
    std::memcpy(&world_state, global, 8);
    if (world_state == 0) return false;

    const uint8_t* controller_slot =
        reader.at(world_state + access.controller_offset);
    if (!controller_slot) return false;

    uint64_t controller = 0;
    std::memcpy(&controller, controller_slot, 8);
    return controller != 0;
}

} // namespace TruckRoad
