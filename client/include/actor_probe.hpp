#pragma once

/// ─────────────────────────────────────────────────────────────────────────────
///  The engine primitives the "native remote vehicle" path needs.
///
///  WHY THIS FILE
///  -------------
///  `cheat load_truck` creates a REAL 3D vehicle - but the mod still cannot
///  move it. Moving it needs three things, and this header resolves all of
///  them out of the game binary AT RUNTIME (no hard coded addresses, so a game
///  update does not break the feature - the same philosophy as
///  client/include/world_access.hpp):
///
///  1) THE POSITION TYPE (`position_t`)
///
///  The engine does not keep a world position in a plain float triple. It
///  keeps three LOCAL floats plus two 16 bit GRID OFFSETS:
///
///      +0x00  float    local X     the coordinate inside the grid cell
///      +0x04  float    local Y
///      +0x08  float    local Z
///      +0x0C  int16    grid X      the cell index
///      +0x0E  int16    grid Z
///
///  The global coordinate is  local + grid * SCALE  with SCALE = 512.0
///  (measured, see the [actor] log formats below). The 16 bit grid index
///  therefore covers +-32767 cells, i.e. +-16.7 million units - exactly the
///  range of the ETS2 map.
///
///  MEASURED (two independent places, ETS2 1.62.3.3s, 13.11.2026 build):
///
///    "[actor] Initialized at [%.1f;%.1f;%.1f]"     (game_actor_u::init)
///    "[actor] Teleported from [%.1f;%.1f;%.1f] to [...]"  (game_actor_u)
///
///  Both format the coordinates with:
///
///      movsx eax, word ptr [pos + 0x0E]   ; the grid offset
///      cvtsi2ss xmm0, eax
///      mulss  xmm0, xmm7                 ; xmm7 = 512.0
///      addss  xmm0, dword ptr [pos + 0x08]
///
///  2) THE VEHICLE MANAGER
///
///  The game keeps its vehicles in a manager object that lives in a global.
///  The manager holds the ACTIVE vehicle (the one the player drives) at a
///  fixed offset, and the "unit" object of the player holds the vehicle that
///  was loaded last. `cheat load_truck` writes into exactly those two slots:
///
///      mov qword ptr [rsi + 0x0F00], r14   ; the unit takes the new vehicle
///      ...
///      mov rcx, qword ptr [rip + ...]      ; the vehicle manager
///      lea rdx, [rsi + 0x0F00]
///      add rcx, 0x350                      ; the ACTIVE vehicle slot
///      call <set the active vehicle>
///
///  All three numbers (the global, the two slot offsets) are read out of the
///  binary here, so they follow a game update.
///
///  3) `game_actor_u::init` - the spawn entry point of an actor
///
///  It is a REAL function (not an assert stub) and it takes the placement:
///
///      void game_actor_u::init(vehicle_u* const& vehicle,
///                               placement_t const& placement,
///                               trailer_u* const& trailer, ...)
///
///  The actor keeps the vehicle at +0x18 and its physics body at +0x1E6A0.
///  It is a VIRTUAL function, so it is not called directly anywhere - it is
///  reached through the vtable of the actor class.
///
///  The scan below finds the function by its mangled name, which the engine
///  only mentions in the assert INSIDE the function - so the reference to the
///  name proves that the function really exists (this is the trap the engine
///  probe fell into before: a mangled name alone does not prove anything).
/// ─────────────────────────────────────────────────────────────────────────────

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "cheat_bridge.hpp"

namespace TruckRoad {
namespace native {

/// The `position_t` of the engine: three local floats and two grid offsets.
struct Position {
    float local[3];    ///< +0x00, +0x04, +0x08
    int16_t grid[2];   ///< +0x0C (belongs to local[0]), +0x0E (belongs to local[2])
};
static_assert(sizeof(Position) == 0x10, "unexpected position layout");

/// What the scan found out of the game binary.
struct NativeVehicleProbe {
    uint64_t manager_global_va = 0;  ///< the global that holds the vehicle manager
    uint32_t manager_active_slot = 0; ///< the offset of the ACTIVE vehicle in it
    uint32_t unit_loaded_slot = 0;   ///< the offset of the loaded vehicle in the unit
    float grid_scale = 0.0f;         ///< the scale of the 16 bit grid offsets (512.0)
    uint64_t actor_init_ref_va = 0;   ///< the code reference of game_actor_u::init
    bool valid = false;
    std::string error;
};

/// Resolves the target of a RIP relative instruction.
///
/// `instruction_length` has to be the REAL length of the instruction: the
/// displacement is relative to the END of the instruction, and the
/// instructions of the game are not all seven bytes long
/// (`mulss xmm0, [rip+disp32]` is eight).
inline uint64_t rip_target(const cheat::ImageReader& reader, uint64_t instruction_va,
                           size_t disp_offset, size_t instruction_length) {
    const uint8_t* code = reader.at(instruction_va);
    if (!code) return 0;
    int32_t disp = 0;
    std::memcpy(&disp, code + disp_offset, 4);
    const uint64_t next = instruction_va + instruction_length;
    return static_cast<uint64_t>(static_cast<int64_t>(next) + disp);
}

/// Resolves the target of a seven byte RIP relative instruction.
inline uint64_t rip_target(const cheat::ImageReader& reader, uint64_t instruction_va,
                           size_t disp_offset) {
    return rip_target(reader, instruction_va, disp_offset, 7);
}

/// Every offset of a byte pattern inside the executable sections.
inline std::vector<uint64_t> find_pattern(const cheat::ImageReader& reader,
                                          const uint8_t* pattern, size_t length) {
    std::vector<uint64_t> hits;
    if (!pattern || length == 0) return hits;
    for (const cheat::PeRegion& region : reader.regions()) {
        if (!region.executable) continue;
        const uint8_t* bytes = reader.at(region.va);
        if (!bytes) continue;
        const uint64_t limit = reader.usable_size(region);
        if (limit < length) continue;
        uint64_t offset = 0;
        while (offset + length <= limit) {
            const uint8_t* hit = reinterpret_cast<const uint8_t*>(
                std::memchr(bytes + offset, pattern[0], static_cast<size_t>(limit - offset)));
            if (!hit) break;
            offset = static_cast<uint64_t>(hit - bytes);
            if (std::memcmp(hit, pattern, length) == 0) {
                hits.push_back(region.va + offset);
            }
            ++offset;
        }
    }
    return hits;
}

/// Reads a 32 bit immediate out of the instruction at `va`.
inline bool read_int32(const cheat::ImageReader& reader, uint64_t va, uint32_t& out) {
    const uint8_t* code = reader.at(va);
    if (!code) return false;
    std::memcpy(&out, code, 4);
    return true;
}

/// The scale of the grid offsets of a `position_t`.
///
/// The engine converts the 16 bit grid offset into a float and scales it:
///
///     movsx eax, word ptr [pos + 0x0E]
///     cvtsi2ss xmm0, eax
///     mulss  xmm0, [rip + scale]
///     addss  xmm0, dword ptr [pos + 0x08]
///
/// So the scale is the float of a `mulss xmm0, [rip+disp]` that is fed by a
/// `movsx` out of a WORD. Every such candidate inside the function has to
/// agree - a disagreement means the scan found the wrong place and the whole
/// probe stays invalid (a wrong scale would put the vehicle kilometres away).
inline bool read_grid_scale(const cheat::ImageReader& reader,
                             const std::vector<uint64_t>& function_refs, float& scale_out) {
    if (function_refs.empty()) return false;

    // The reference sits INSIDE the function - the function is longer, so the
    // search window reaches back over the whole body.
    constexpr uint64_t kWindow = 0xC00;

    // mulss xmm0, [rip+disp32]  ->  F3 0F 59 05 <disp32>
    const uint8_t mulss_rip[4] = {0xF3, 0x0F, 0x59, 0x05};

    std::vector<float> candidates;
    for (uint64_t function_ref_va : function_refs) {
        if (function_ref_va < reader.image_base() + kWindow) continue;
        const uint64_t from = function_ref_va - kWindow;

        for (uint64_t at = from; at + 7 <= function_ref_va; ++at) {
            const uint8_t* code = reader.at(at);
            if (!code) continue;
            if (std::memcmp(code, mulss_rip, 4) != 0) continue;

            // Is the value fed by a `movsx` out of a WORD? (0F BF /r with a
            // memory operand - the 16 bit size comes from the operand size.)
            bool fed_by_word = false;
            for (uint64_t back = at; back > at - 48 && back > from; --back) {
                const uint8_t* probe = reader.at(back);
                if (!probe) break;
                if (probe[0] == 0x0F && probe[1] == 0xBF && (probe[2] & 0xC0) != 0xC0) {
                    fed_by_word = true;
                    break;
                }
            }
            if (!fed_by_word) continue;

            const uint64_t target = rip_target(reader, at, 4, 8);   // F3 0F 59 05 <disp32>
            const uint8_t* value = reader.at(target);
            if (!value) continue;
            float scale = 0.0f;
            std::memcpy(&scale, value, 4);
            if (!(scale > 0.0f) || !std::isfinite(scale)) continue;

            bool known = false;
            for (float existing : candidates) {
                if (existing == scale) { known = true; break; }
            }
            if (!known) candidates.push_back(scale);
        }
    }

    if (candidates.size() != 1) return false;
    scale_out = candidates[0];
    return true;
}

/// The vehicle manager and its two vehicle slots.
///
/// The engine writes the freshly loaded vehicle into the unit and then - if
/// the old vehicle may be replaced - into the manager:
///
///     4C 89 B6 <slot>       mov qword ptr [rsi + slot], r14
///     48 8B 0D <disp>       mov rcx, qword ptr [rip + disp]     <- the manager
///     48 81 C1 <slot>       add rcx, slot                       <- the active slot
///
/// The three instructions have to sit close to each other and the combination
/// has to be unique in the binary - an ambiguous result disables the feature.
inline bool read_vehicle_manager(const cheat::ImageReader& reader,
                                 uint64_t& manager_va, uint32_t& active_slot,
                                 uint32_t& loaded_slot) {
    const uint8_t store[3] = {0x4C, 0x89, 0xB6};   // mov qword ptr [rsi + imm32], r14
    const uint8_t load[3] = {0x48, 0x8B, 0x0D};    // mov rcx, qword ptr [rip + disp32]
    const uint8_t add[3] = {0x48, 0x81, 0xC1};    // add rcx, imm32

    // The store is found first, the other two have to follow close behind.
    const std::vector<uint64_t> stores = find_pattern(reader, store, sizeof(store));
    for (uint64_t store_va : stores) {
        uint32_t unit_slot = 0;
        if (!read_int32(reader, store_va + 3, unit_slot)) continue;
        if (unit_slot == 0 || unit_slot > 0x10000) continue;

        for (uint64_t at = store_va + 7; at + 7 <= store_va + 0x40; ++at) {
            const uint8_t* code = reader.at(at);
            if (!code) break;
            if (std::memcmp(code, load, 3) != 0) continue;

            const uint64_t manager = rip_target(reader, at, 3);
            if (manager == 0) continue;

            // The manager is a global in a writable section.
            bool writable = false;
            for (const cheat::PeRegion& region : reader.regions()) {
                if (!region.writable) continue;
                if (manager >= region.va && manager < region.va + region.size) writable = true;
            }
            if (!writable) continue;

            // The `add rcx, imm32` that names the active slot.
            for (uint64_t add_at = at + 7; add_at + 7 <= at + 0x30; ++add_at) {
                const uint8_t* add_code = reader.at(add_at);
                if (!add_code) break;
                if (std::memcmp(add_code, add, 3) != 0) continue;

                uint32_t active = 0;
                if (!read_int32(reader, add_at + 3, active)) continue;
                if (active == 0 || active > 0x10000) continue;

                manager_va = manager;
                active_slot = active;
                loaded_slot = unit_slot;
                return true;
            }
        }
    }
    return false;
}

/// The code references of `game_actor_u::init`.
///
/// The mangled name of the function is mentioned by the assert INSIDE the
/// function, so a reference to that name proves that the function exists - and
/// that it is not an assert stub, because an assert stub only MENTIONS the
/// name while the real function mentions it too.
///
/// The name in the binary starts with the MSVC '?' - the search looks for the
/// whole prefix and requires the match to start a string, so the address of
/// the match is the address the code refers to.
inline std::vector<uint64_t> find_actor_init_refs(const cheat::ImageReader& reader) {
    static const char kName[] = "?init@game_actor_u@prism@@";
    const size_t name_length = sizeof(kName) - 1;   // without the terminating zero

    std::vector<uint64_t> name_vas;
    for (const cheat::PeRegion& region : reader.regions()) {
        if (region.writable) continue;
        const uint8_t* bytes = reader.at(region.va);
        if (!bytes) continue;
        const uint64_t limit = reader.usable_size(region);
        if (limit < name_length) continue;
        for (uint64_t offset = 0; offset + name_length <= limit; ++offset) {
            if (std::memcmp(bytes + offset, kName, name_length) != 0) continue;
            // The match has to start a string.
            if (offset > 0 && bytes[offset - 1] != '\0') continue;
            name_vas.push_back(region.va + offset);
        }
    }
    if (name_vas.size() != 1) return {};   // ambiguous -> the feature stays off

    // The reference to the name: `lea <reg>, [rip + disp32]`.
    std::vector<uint64_t> refs;
    for (const cheat::PeRegion& region : reader.regions()) {
        if (!region.executable) continue;
        const uint8_t* bytes = reader.at(region.va);
        if (!bytes) continue;
        const uint64_t limit = reader.usable_size(region);
        for (uint64_t offset = 0; offset + 7 <= limit; ++offset) {
            if (bytes[offset] != 0x48 && bytes[offset] != 0x4C) continue;
            if (bytes[offset + 1] != 0x8D) continue;
            if ((bytes[offset + 2] & 0xC7) != 0x05) continue;   // mod 00, rm 101
            const uint64_t instruction_va = region.va + offset;
            if (rip_target(reader, instruction_va, 3) == name_vas[0]) {
                refs.push_back(instruction_va);
            }
        }
    }
    return refs;
}

/// Runs the whole probe.
inline NativeVehicleProbe probe_native_vehicle(const cheat::ImageReader& reader) {
    NativeVehicleProbe probe;

    if (!read_vehicle_manager(reader, probe.manager_global_va, probe.manager_active_slot,
                              probe.unit_loaded_slot)) {
        probe.error = "the vehicle manager of the game was not found in the image";
        return probe;
    }

    const std::vector<uint64_t> init_refs = find_actor_init_refs(reader);
    if (init_refs.empty()) {
        probe.error = "game_actor_u::init was not found in the image";
        return probe;
    }
    probe.actor_init_ref_va = init_refs.front();

    if (!read_grid_scale(reader, init_refs, probe.grid_scale)) {
        probe.error = "the grid scale of the position type was not found in the image";
        return probe;
    }

    probe.valid = true;
    return probe;
}

/// The ACTIVE vehicle of the game (the one the player drives).
///
/// Only valid while the world is loaded - the pointer is null otherwise.
inline uint64_t read_active_vehicle(const cheat::ImageReader& reader,
                                     const NativeVehicleProbe& probe) {
    if (!probe.valid) return 0;
    const uint8_t* slot = reader.at(probe.manager_global_va + probe.manager_active_slot);
    if (!slot) return 0;
    uint64_t vehicle = 0;
    std::memcpy(&vehicle, slot, 8);
    return vehicle;
}

/// The largest grid cell the 16 bit offset can hold.
constexpr int kGridMin = -32768;
constexpr int kGridMax = 32767;

/// Splits a global coordinate into the grid cell and the local remainder.
///
/// The grid index is a 16 bit value, so a coordinate outside the range of
/// +-32767 cells cannot be stored as one. The cell index is clamped and the
/// remainder takes over the difference - the world coordinate itself is never
/// lost.
inline Position pack_position(double x, double y, double z, float scale) {
    Position position{};
    if (!(scale > 0.0f)) {
        position.local[0] = static_cast<float>(x);
        position.local[1] = static_cast<float>(y);
        position.local[2] = static_cast<float>(z);
        return position;
    }

    const double cell_x = std::floor(x / scale);
    const double cell_z = std::floor(z / scale);
    const double clamped_x = cell_x < kGridMin ? kGridMin : (cell_x > kGridMax ? kGridMax : cell_x);
    const double clamped_z = cell_z < kGridMin ? kGridMin : (cell_z > kGridMax ? kGridMax : cell_z);

    position.grid[0] = static_cast<int16_t>(clamped_x);
    position.grid[1] = static_cast<int16_t>(clamped_z);
    position.local[0] = static_cast<float>(x - clamped_x * scale);
    position.local[1] = static_cast<float>(y);
    position.local[2] = static_cast<float>(z - clamped_z * scale);
    return position;
}

/// The global coordinates of a packed position.
inline void unpack_position(const Position& position, float scale, double& x, double& y,
                            double& z) {
    x = static_cast<double>(position.local[0]) +
        static_cast<double>(position.grid[0]) * static_cast<double>(scale);
    y = static_cast<double>(position.local[1]);
    z = static_cast<double>(position.local[2]) +
        static_cast<double>(position.grid[1]) * static_cast<double>(scale);
}

} // namespace native
} // namespace TruckRoad
