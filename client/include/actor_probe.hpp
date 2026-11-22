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
    if (!std::isfinite(x)) x = 0.0;
    if (!std::isfinite(y)) y = 0.0;
    if (!std::isfinite(z)) z = 0.0;
    if (!(scale > 0.0f) || !std::isfinite(scale)) {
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

// ─────────────────────────────────────────────────────────────────────────────
//  Prism3D 32-byte `placement_t` and Unit Quaternion (`quat_t`)
//  Verified on BOTH ETS2 1.62.3.3s (`0x1405DCBFA`, `0x142573450`) & ATS 1.62.2.2s
// ─────────────────────────────────────────────────────────────────────────────

struct Quat {
    float w = 1.0f;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};
static_assert(sizeof(Quat) == 0x10, "unexpected quat layout");

struct Placement {
    Position pos{};   ///< +0x00 .. +0x0F (local[3] + grid[2])
    Quat     rot{};   ///< +0x10 .. +0x1F (w, x, y, z; identity = {1,0,0,0})
};
static_assert(sizeof(Placement) == 0x20, "unexpected placement layout");

inline Quat normalize_quat(Quat q) {
    const float len2 = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
    if (!(len2 > 1e-12f) || !std::isfinite(len2)) {
        return Quat{1.0f, 0.0f, 0.0f, 0.0f};
    }
    const float inv = 1.0f / std::sqrt(len2);
    return Quat{q.w * inv, q.x * inv, q.y * inv, q.z * inv};
}

/// Converts TruckRoadMP compass heading (0=North -Z, 90=East +X, CW degrees),
/// pitch (+nose up, CCW around +X, degrees), and roll (+CCW around +Z / left
/// bank, matching SCS Telemetry SDK & Prism3D `quat_to_euler`, degrees) into a
/// Prism3D right-handed unit quaternion (`q = q_y(-heading) * q_x(+pitch) * q_z(+roll)`).
///
/// Binary-verified against ETS2 1.62.3.3s:
///   - `placement_compose` (`0x1413D0570`): `{w, x, y, z}` Hamilton product `q * v * q*`
///   - `quat_to_mat4` (`0x140167720`) & `quat_to_euler` (`0x1413CF580`):
///       pitch = asin(-M[1][2]), roll = atan2(M[1][0], M[1][1]),
///       heading_ccw = atan2(M[0][2], M[2][2])
///   - `0x141694B00`: SCS telemetry turns = euler_rad / (2*pi); `telemetry.cpp`
///     maps `heading = (1 - scs_heading) * 360`, `pitch = scs_pitch * 360`,
///     `roll = scs_roll * 360`.
inline Quat euler_deg_to_quat(float heading_deg, float pitch_deg, float roll_deg) {
    if (!std::isfinite(heading_deg)) heading_deg = 0.0f;
    if (!std::isfinite(pitch_deg))   pitch_deg = 0.0f;
    if (!std::isfinite(roll_deg))    roll_deg = 0.0f;
    constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
    const float hy = -heading_deg * kDegToRad * 0.5f;
    const float hp =  pitch_deg   * kDegToRad * 0.5f;
    const float hr =  roll_deg    * kDegToRad * 0.5f;

    const float cy = std::cos(hy), sy = std::sin(hy);
    const float cp = std::cos(hp), sp = std::sin(hp);
    const float cr = std::cos(hr), sr = std::sin(hr);

    // Intrinsic Y-X-Z multiplication: Qy(-heading) * Qx(+pitch) * Qz(+roll)
    Quat q;
    q.w = cy * cp * cr + sy * sp * sr;
    q.x = cy * sp * cr + sy * cp * sr;
    q.y = sy * cp * cr - cy * sp * sr;
    q.z = cy * cp * sr - sy * sp * cr;
    return normalize_quat(q);
}

/// Shortest-arc Spherical Linear Interpolation (SLERP) between two unit
/// quaternions. Flips hemisphere when dot(a, b) < 0 so orientation never
/// spins the long way around.
inline Quat quat_slerp(Quat a, Quat b, float t) {
    a = normalize_quat(a);
    b = normalize_quat(b);
    if (t <= 0.0f) return a;
    if (t >= 1.0f) return b;

    float dot = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
    if (dot < 0.0f) {
        dot = -dot;
        b.w = -b.w; b.x = -b.x; b.y = -b.y; b.z = -b.z;
    }
    if (dot > 0.9995f) {
        return normalize_quat(Quat{
            a.w + (b.w - a.w) * t,
            a.x + (b.x - a.x) * t,
            a.y + (b.y - a.y) * t,
            a.z + (b.z - a.z) * t
        });
    }
    const float theta_0 = std::acos(dot);
    const float sin_theta_0 = std::sin(theta_0);
    const float theta = theta_0 * t;
    const float s0 = std::cos(theta) - dot * std::sin(theta) / sin_theta_0;
    const float s1 = std::sin(theta) / sin_theta_0;
    return normalize_quat(Quat{
        s0 * a.w + s1 * b.w,
        s0 * a.x + s1 * b.x,
        s0 * a.y + s1 * b.y,
        s0 * a.z + s1 * b.z
    });
}

inline Placement pack_placement(double x, double y, double z,
                                const Quat& rot, float scale = 512.0f) {
    Placement p;
    p.pos = pack_position(x, y, z, scale);
    p.rot = normalize_quat(rot);
    return p;
}

inline Placement pack_placement(double x, double y, double z,
                                float heading_deg, float pitch_deg, float roll_deg,
                                float scale = 512.0f) {
    return pack_placement(x, y, z, euler_deg_to_quat(heading_deg, pitch_deg, roll_deg), scale);
}

// ─────────────────────────────────────────────────────────────────────────────
//  Dual-verified ETS2 (1.62.3.3s) & ATS (1.62.2.2s) Engine Struct Offsets,
//  Vtable Slots, Collision Layers, and Light Bitmasks
// ─────────────────────────────────────────────────────────────────────────────

namespace offsets {
    // World & 3D Scene
    constexpr uint32_t kWorldPhysicsScene   = 0x2D90;
    constexpr uint32_t kWorldPlayerActor    = 0x31B0;
    constexpr uint32_t kWorldSceneHolder    = 0x36A8;
    constexpr uint32_t kSceneHolderScene    = 0x0020;
    constexpr uint32_t kSceneListHead       = 0x0018;
    constexpr uint32_t kSceneListSentinel   = 0x0028;
    constexpr uint32_t kSceneEntryUnit      = 0x0018;

    // Prism3D unit_t base & intrusive refcount
    constexpr uint32_t kUnitRefCount        = 0x0008;
    constexpr uint32_t kUnitSceneNode       = 0x0010;
    constexpr uint32_t kRefAliveBit         = 0x80000000u; // Verified at 0x140642104 & 0x140873C3A
    constexpr uint32_t kRefOwnerToggleMask  = 0x60000000u;
    constexpr uint32_t kRefOwnerAddValue    = 0x20000001u;
    constexpr uint32_t kRefCountMask        = 0x01FFFFFFu;

    // game_physics_vehicle (0x1668) & game_trailer_actor (0x12B0) shared layout
    constexpr uint32_t kVehChassisBody      = 0x0030;
    constexpr uint32_t kVehWheelsCtrl       = 0x0150;
    constexpr uint32_t kVehDataUnit         = 0x01F8;
    constexpr uint32_t kVehSpecData         = 0x0200;
    constexpr uint32_t kVehLightsMask       = 0x02A0;
    constexpr uint32_t kVehSteerCtrl        = 0x06C0;
    constexpr uint32_t kVehSimActive        = 0x0765;
    constexpr uint32_t kVehLoadState        = 0x0C68;
    constexpr int32_t  kVehLoadStateReady   = 6;

    // Truck-only (`game_physics_vehicle`) & Trailer-only (`game_trailer_actor`)
    constexpr uint32_t kGpvWiperModelInst   = 0x0FE0;  // model_inst_u* exterior wiper instance
    constexpr uint32_t kGpvCabinHolder      = 0x1050;  // cabin accessory handle -> get_cabin_data()
    constexpr uint32_t kGpvCabinBody        = 0x1278;
    constexpr uint32_t kGpvCoupledTrailer   = 0x1580;
    constexpr uint32_t kGtaSlaveTrailer     = 0x1058;
    constexpr uint32_t kActorTrailerHead    = 0x00C8;

    // Exterior wiper animation (`game_physics_vehicle` -> `cabin_data` / `model_inst_u`)
    constexpr uint32_t kVehDataAccList      = 0x0038;  // accessory list ptr inside vehicle_u (`[gpv + 0x1F8]`)
    constexpr uint32_t kCabinWiperAnimLhd   = 0x0288;  // const char* wiper_anim.begin (LHD front wipers)
    constexpr uint32_t kCabinRearWiperAnim  = 0x02A8;  // const char* rear_wiper_anim.begin
    constexpr uint32_t kCabinWiperAnimUk    = 0x03A8;  // const char* wiper_anim_uk.begin (RHD/UK front wipers)
    constexpr uint32_t kIntDataIsUkFlag     = 0x1112;  // uint8_t non-zero for UK/RHD interior
    constexpr uint32_t kModelInstAnimCount  = 0x0218;  // uint64_t anim_state_t count (bounds check!)

    // Wheel & Steering controller sub-arrays
    constexpr uint32_t kSpecWheelCount      = 0x0678;
    constexpr uint32_t kWheelsRotData       = 0x0310;
    constexpr uint32_t kWheelsRotCount      = 0x0318;
    constexpr uint32_t kSteerAnglesData     = 0x0038;
    constexpr uint32_t kSteerAnglesCount    = 0x0040;
    constexpr uint32_t kSteerMapData        = 0x00A8;
    constexpr uint32_t kSteerMapCount       = 0x00B0;

    // Vtable slot indices on `game_physics_vehicle` & `game_trailer_actor`
    constexpr size_t   kVtUninit               = 1;   // +0x008
    constexpr size_t   kVtPumpB                = 13;  // +0x068
    constexpr size_t   kVtInit                 = 16;  // +0x080
    constexpr size_t   kVtGetPlacement         = 31;  // +0x0F8
    constexpr size_t   kVtSetPlacement         = 34;  // +0x110
    constexpr size_t   kVtSetSimActive         = 50;  // +0x190
    constexpr size_t   kVtSetCollisionLayer    = 61;  // +0x1E8
    constexpr size_t   kVtSetPlacementAligned  = 85;  // +0x2A8
    constexpr size_t   kVtPumpA                = 88;  // +0x2C0

    // Collision layers verified at 0x1408A6E3E & 0x141689620
    constexpr uint32_t kCollLayerGhostNcz      = 0u;  // Ghost Mode / NCZ (no collision)
    constexpr uint32_t kCollLayerTruckChassis  = 6u;  // Solid truck chassis
    constexpr uint32_t kCollLayerTruckCabin    = 7u;  // Solid truck cabin
    constexpr uint32_t kCollLayerTrailer       = 8u;  // Solid trailer

    // Prism3D light bitmask (`gpv + 0x2A0` & `gta + 0x2A0`), verified at 0x140960580
    constexpr uint32_t kPrismLightParking      = 0x0001u;
    constexpr uint32_t kPrismLightLowBeam      = 0x0002u;
    constexpr uint32_t kPrismLightHighBeam     = 0x0004u;
    constexpr uint32_t kPrismLightAuxFrontHi   = 0x0008u;
    constexpr uint32_t kPrismLightAuxRoofHi    = 0x0010u;
    constexpr uint32_t kPrismLightBrake        = 0x0020u;
    constexpr uint32_t kPrismLightBlinkerL     = 0x0040u;
    constexpr uint32_t kPrismLightBlinkerR     = 0x0080u;
    constexpr uint32_t kPrismLightReverse      = 0x0100u;
    constexpr uint32_t kPrismLightBeacon       = 0x0200u;
    constexpr uint32_t kPrismLightDrl          = 0x1000u;
    constexpr uint32_t kPrismLightElectrics    = 0x4000u;
} // namespace offsets

/// Translates TruckRoadMP wire `flags` (`FLAG_*` in protocol.hpp) &
/// `light_state` (`LSTATE_*` in protocol.hpp) bits into Prism3D's native
/// `uint32_t` light mask at `[gpv/gta + 0x2A0]`.
inline uint32_t map_trmp_lights_to_prism(uint32_t flags, uint32_t light_state, bool blink_on) {
    uint32_t mask = offsets::kPrismLightElectrics | offsets::kPrismLightDrl;
    // protocol.hpp FLAG_* bit positions:
    //   0: BLINKER_LEFT, 1: BLINKER_RIGHT, 2: PARKING, 3: BEAM_LOW,
    //   4: BEAM_HIGH, 5: BEACON, 6: BRAKE, 7: REVERSE, 8: HAZARD
    // protocol.hpp LSTATE_* bit positions:
    //   0: BEACON, 1: BRAKE, 2: REVERSE, 3: BLINKER_L_TRL, 4: BLINKER_R_TRL,
    //   5: BEAM_LOW, 6: BEAM_HIGH, 7: PARKING, 8: HAZARD
    const bool parking  = (flags & (1u << 2)) != 0 || (light_state & (1u << 7)) != 0;
    const bool low_beam = (flags & (1u << 3)) != 0 || (light_state & (1u << 5)) != 0;
    const bool high_bm  = (flags & (1u << 4)) != 0 || (light_state & (1u << 6)) != 0;
    const bool beacon   = (flags & (1u << 5)) != 0 || (light_state & (1u << 0)) != 0;
    const bool brake    = (flags & (1u << 6)) != 0 || (light_state & (1u << 1)) != 0;
    const bool reverse  = (flags & (1u << 7)) != 0 || (light_state & (1u << 2)) != 0;
    const bool hazard   = (flags & (1u << 8)) != 0 || (light_state & (1u << 8)) != 0;
    const bool blink_l  = hazard || (flags & (1u << 0)) != 0 || (light_state & (1u << 3)) != 0;
    const bool blink_r  = hazard || (flags & (1u << 1)) != 0 || (light_state & (1u << 4)) != 0;

    if (parking || low_beam)   mask |= offsets::kPrismLightParking;
    if (low_beam)              mask |= offsets::kPrismLightLowBeam;
    if (high_bm)               mask |= offsets::kPrismLightHighBeam;
    if (brake)                 mask |= offsets::kPrismLightBrake;
    if (reverse)               mask |= offsets::kPrismLightReverse;
    if (blink_on && blink_l)   mask |= offsets::kPrismLightBlinkerL;
    if (blink_on && blink_r)   mask |= offsets::kPrismLightBlinkerR;
    if (beacon)                mask |= offsets::kPrismLightBeacon;
    return mask;
}

/// Scans executable sections for an IDA-style pattern (`"48 8B ? ? 05"`).
/// Returns ALL matching VAs so callers can enforce `hits.size() == 1`.
inline std::vector<uint64_t> find_ida_pattern(const cheat::ImageReader& reader,
                                              const char* ida_pattern) {
    std::vector<uint64_t> hits;
    if (!ida_pattern || !*ida_pattern) return hits;

    std::vector<uint8_t> bytes_pat;
    std::vector<uint8_t> mask;
    const char* p = ida_pattern;
    while (*p) {
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        if (*p == '?') {
            bytes_pat.push_back(0);
            mask.push_back(0);
            ++p;
            if (*p == '?') ++p;
            continue;
        }
        auto hex_val = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        const int hi = hex_val(p[0]);
        const int lo = p[1] ? hex_val(p[1]) : -1;
        if (hi < 0 || lo < 0) return {};
        bytes_pat.push_back(static_cast<uint8_t>((hi << 4) | lo));
        mask.push_back(1);
        p += 2;
    }
    if (bytes_pat.empty()) return hits;

    // Anchor on the first non-wildcard byte for fast memchr skipping.
    size_t anchor = 0;
    while (anchor < mask.size() && mask[anchor] == 0) ++anchor;
    if (anchor == mask.size()) return hits;

    const size_t pat_len = bytes_pat.size();
    const uint8_t anchor_byte = bytes_pat[anchor];

    for (const cheat::PeRegion& region : reader.regions()) {
        if (!region.executable) continue;
        const uint8_t* data = reader.at(region.va);
        if (!data) continue;
        const uint64_t limit = reader.usable_size(region);
        if (limit < pat_len) continue;

        uint64_t pos = anchor;
        const uint64_t max_anchor = limit - (pat_len - anchor);
        while (pos <= max_anchor) {
            const uint8_t* found = reinterpret_cast<const uint8_t*>(
                std::memchr(data + pos, anchor_byte, static_cast<size_t>(max_anchor - pos + 1)));
            if (!found) break;
            const uint64_t start = static_cast<uint64_t>(found - data) - anchor;
            bool ok = true;
            for (size_t k = 0; k < pat_len; ++k) {
                if (mask[k] && data[start + k] != bytes_pat[k]) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                hits.push_back(region.va + start);
            }
            pos = start + anchor + 1;
        }
    }
    return hits;
}

/// Complete set of dynamically resolved engine-native 3D vehicle bindings.
/// Every single field is resolved from unique byte patterns (ZERO hardcoded VAs).
struct NativeActorBindings {
    // Globals
    uint64_t g_world_va = 0;
    uint64_t g_default_unit_sys_idx_va = 0;
    uint64_t g_unit_sys_table_va = 0;
    float    grid_scale = 512.0f;

    // Deserialisers (`load_unit_tree<vehicle_u>` / `<trailer_u>`)
    uint64_t load_unit_tree_vehicle_va = 0;
    uint64_t load_unit_tree_trailer_va = 0;

    // Truck (`game_physics_vehicle`) lifecycle & control
    uint64_t gpv_factory_va = 0;
    uint64_t gpv_init_va = 0;
    uint64_t gpv_uninit_va = 0;
    uint64_t gpv_set_placement_va = 0;
    uint64_t gpv_get_placement_va = 0;
    uint64_t gpv_set_placement_aligned_va = 0;
    uint64_t gpv_couple_trailer_va = 0;
    uint64_t gpv_set_coll_layer_va = 0;
    uint64_t gpv_set_sim_active_va = 0;
    uint64_t gpv_apply_lights_va = 0;

    // Trailer (`game_trailer_actor`) lifecycle & control
    uint64_t gta_factory_va = 0;
    uint64_t gta_init_va = 0;
    uint64_t gta_uninit_va = 0;
    uint64_t gta_set_placement_va = 0;
    uint64_t gta_set_coll_layer_va = 0;

    // Shared helpers, scene management, physics & teardown
    uint64_t wait_until_loaded_va = 0;
    uint64_t align_truck_and_trailer_va = 0;
    uint64_t scene_add_va = 0;
    uint64_t scene_remove_va = 0;
    uint64_t unit_destroy_free_va = 0;
    uint64_t phys_actor_set_coll_layer_va = 0;
    uint64_t phys_actor_add_to_scene_va = 0;
    uint64_t phys_actor_remove_from_scene_va = 0;
    uint64_t physics_vehicle_uninit_base_va = 0;

    // Reference / diagnostic symbols
    uint64_t game_actor_teleport_va = 0;   ///< player-only (NEVER call at 60 Hz for remote!)
    uint64_t game_actor_init_va = 0;
    uint64_t wheel_rotation_getter_va = 0;
    uint64_t wheel_steering_getter_va = 0;

    // Exterior wiper animation on standalone `game_physics_vehicle` (`[gpv + 0xFE0]`)
    // Dual-verified ETS2 1.62.3.3s & ATS 1.62.2.2s (`wipers_valid` gates runtime calls).
    uint64_t gpv_set_ext_anim_phase_va = 0;
    uint64_t get_cabin_data_va = 0;
    uint64_t model_inst_add_anim_va = 0;
    uint64_t setup_ext_anims_ref_va = 0;
    uint64_t interior_type_desc_va = 0;
    uint64_t find_accessory_by_type_va = 0;
    uint64_t load_anim_pma_va = 0;
    bool wipers_valid = false;

    int resolved_count = 0;
    int total_count = 0;
    bool valid = false;
    std::string error;
};

/// Advances normalized `[0.0f, 1.0f]` exterior wiper sweep phase.
/// While `wipers_on` is true, `cycle_t` advances at `sweep_hz` and produces a
/// smooth raised-cosine back-and-forth sweep `0.0 -> 1.0 -> 0.0`. When `wipers_on`
/// turns false, `cycle_t` advances cleanly to the next integer park boundary (`0.0f`)
/// and holds parked.
inline float advance_wiper_phase_0_1(float& inout_cycle_t, bool wipers_on,
                                     float dt_sec, float sweep_hz = 0.85f) {
    if (!std::isfinite(inout_cycle_t) || inout_cycle_t < 0.0f) {
        inout_cycle_t = 0.0f;
    }
    const float clamped_dt = (std::isfinite(dt_sec) && dt_sec > 0.0f)
                                 ? (dt_sec > 0.25f ? 0.25f : dt_sec)
                                 : 0.0f;
    const float step = clamped_dt * (sweep_hz > 0.05f ? sweep_hz : 0.85f);

    if (wipers_on) {
        inout_cycle_t += step;
        if (inout_cycle_t >= 1000.0f) {
            inout_cycle_t -= std::floor(inout_cycle_t);
        }
    } else {
        const float frac = inout_cycle_t - std::floor(inout_cycle_t);
        if (frac <= 1e-4f || (1.0f - frac) <= step) {
            inout_cycle_t = 0.0f;
            return 0.0f;
        }
        inout_cycle_t += step;
    }

    const float frac = inout_cycle_t - std::floor(inout_cycle_t);
    constexpr float kTwoPi = 6.28318530717958647692f;
    const float phase = 0.5f * (1.0f - std::cos(frac * kTwoPi));
    return phase < 0.0f ? 0.0f : (phase > 1.0f ? 1.0f : phase);
}

/// Scans the game PE image (live module or offline file) for all engine-native
/// 3D vehicle spawn, 60 Hz placement, Ghost Mode/NCZ, trailer chain, lighting,
/// and clean despawn primitives. Requires exact uniqueness (`hits.size() == 1`)
/// for every pattern.
inline NativeActorBindings probe_native_actor_bindings(const cheat::ImageReader& reader) {
    NativeActorBindings b;

    auto match_unique = [&](const char* pat, const char* label, uint64_t& out_va) -> bool {
        ++b.total_count;
        const std::vector<uint64_t> hits = find_ida_pattern(reader, pat);
        if (hits.size() != 1) {
            if (b.error.empty()) {
                b.error = std::string(label) + " matched " + std::to_string(hits.size()) + " times (expected 1)";
            }
            return false;
        }
        out_va = hits[0];
        ++b.resolved_count;
        return true;
    };

    // 1. physics_vehicle_u::uninit_base -> resolves g_world_va at +0x22 (`48 8B 05 rel32`)
    if (match_unique(
            "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 20 "
            "48 8B D9 E8 ? ? ? ? 48 8B 05 ? ? ? ? 48 8B 8B 78 0F 00 00 4C 8B B0 90 2D 00 00 "
            "48 85 C9 74 0A 48 8B 01",
            "physics_vehicle_u::uninit_base", b.physics_vehicle_uninit_base_va)) {
        b.g_world_va = rip_target(reader, b.physics_vehicle_uninit_base_va + 0x22, 3, 7);
    }

    // 2. standalone_spawn_ref -> resolves g_default_unit_sys_idx (+0x21) & g_unit_sys_table (+0x3C)
    uint64_t standalone_ref_va = 0;
    if (match_unique(
            "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 54 41 56 41 57 "
            "48 81 EC 80 00 00 00 8B 05 ? ? ? ? 4D 8B F1 49 8B E8 48 8B FA 48 8B F1 83 F8 04",
            "standalone_spawn_ref", standalone_ref_va)) {
        b.g_default_unit_sys_idx_va = rip_target(reader, standalone_ref_va + 0x21, 2, 6);
        // Locate `4C 8D 25 rel32` (lea r12, [rip+disp]) within +0x30..+0x50
        const uint8_t* code = reader.at(standalone_ref_va);
        if (code) {
            for (uint32_t off = 0x30; off <= 0x50; ++off) {
                if (code[off] == 0x4C && code[off + 1] == 0x8D && code[off + 2] == 0x25) {
                    b.g_unit_sys_table_va = rip_target(reader, standalone_ref_va + off, 3, 7);
                    break;
                }
            }
        }
    }

    // 3. load_unit_tree<vehicle_u> (`E8 rel32` at match + 0x30)
    uint64_t load_veh_site = 0;
    if (match_unique(
            "75 08 48 8B CA E8 ? ? ? ? 48 8D 45 FF 48 89 7D EF 48 89 45 E7 48 8D 4D AF "
            "48 8D 05 ? ? ? ? 48 C7 45 F7 01 00 00 00 49 8B D7 48 89 45 DF E8 ? ? ? ?",
            "load_unit_tree<vehicle_u>_site", load_veh_site)) {
        b.load_unit_tree_vehicle_va = rip_target(reader, load_veh_site + 0x30, 1, 5);
    }

    // 4. load_unit_tree<trailer_u> (`E8 rel32` at match + 0x48)
    uint64_t load_trl_site = 0;
    if (match_unique(
            "48 89 9C 24 88 00 00 00 48 8D 44 24 40 48 89 44 24 28 48 8D 8C 24 98 00 00 00 "
            "48 8D 05 ? ? ? ? 48 89 AC 24 90 00 00 00 33 DB 48 89 74 24 60 48 89 44 24 20 "
            "4C 89 74 24 58 48 89 5C 24 30 48 C7 44 24 38 01 00 00 00 E8 ? ? ? ? 4C 8B 30 "
            "48 89 18 4D 85 F6",
            "load_unit_tree<trailer_u>_site", load_trl_site)) {
        b.load_unit_tree_trailer_va = rip_target(reader, load_trl_site + 0x48, 1, 5);
    }

    // 5. Truck (`game_physics_vehicle`) functions
    match_unique(
        "48 89 5C 24 08 57 48 83 EC 30 48 8B F9 48 8D 0D ? ? ? ? E8 ? ? ? ? 48 8B D8 48 85 C0 "
        "75 0B 48 8B 5C 24 40 48 83 C4 30 5F C3 48 8B D7 48 8B CB E8 ? ? ? ? "
        "4C 8D 83 88 15 00 00 33 FF 48 8D 05 ? ? ? ? 89 7C 24 28",
        "game_physics_vehicle::factory", b.gpv_factory_va);

    match_unique(
        "40 53 48 83 EC 20 48 8B D9 E8 ? ? ? ? B2 01 48 8B CB E8 ? ? ? ? "
        "48 8B 83 D0 15 00 00 48 85 C0 74 25 8B 40 08 C1 E8 1F",
        "game_physics_vehicle::init", b.gpv_init_va);

    match_unique(
        "48 89 5C 24 08 57 48 83 EC 20 48 8B D9 48 81 C1 A8 15 00 00 E8 ? ? ? ? "
        "48 8B 8B 20 16 00 00 BF FF FF FF FF 48 85 C9 74 15 8B C7 F0 0F C1 41 08",
        "game_physics_vehicle::uninit", b.gpv_uninit_va);

    match_unique(
        "40 53 48 83 EC 20 48 8B D9 0F 1F 80 00 00 00 00 8B 83 68 0C 00 00 85 C0 74 38 "
        "83 F8 06 7D 33 48 8B 03 48 8B CB FF 90 C0 02 00 00",
        "physics_vehicle::wait_until_loaded", b.wait_until_loaded_va);

    match_unique(
        "48 89 5C 24 08 57 48 83 EC 70 48 8B 81 78 12 00 00 48 8B D9 48 8B FA 48 8B C8 "
        "48 85 C0 74 7B F3 0F 10 8B 28 14 00 00 48 8D 4C 24 3C E8 ? ? ? ?",
        "game_physics_vehicle::set_placement", b.gpv_set_placement_va);

    match_unique(
        "40 53 48 83 EC 30 F3 0F 10 81 64 04 00 00 48 8B DA F3 0F 10 15 ? ? ? ? "
        "F3 0F 10 89 6C 04 00 00 0F 57 C2 F3 0F 11 44 24 20 0F 57 CA F3 0F 10 81 68 04 00 00",
        "physics_vehicle::get_placement", b.gpv_get_placement_va);

    match_unique(
        "48 8B C4 53 48 81 EC A0 00 00 00 48 89 70 18 48 8B D9 48 8B 89 C8 06 00 00 "
        "41 0F B6 F0 48 89 78 20 48 8B FA 48 85 C9 74 07 B2 01",
        "game_physics_vehicle::set_pl_aligned", b.gpv_set_placement_aligned_va);

    match_unique(
        "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 81 EC 80 00 00 00 48 8B F1 "
        "49 8B D8 48 8B 89 80 15 00 00 0F B6 EA 48 85 C9 74 18 B8 FF FF FF FF",
        "game_physics_vehicle::couple_trailer", b.gpv_couple_trailer_va);

    match_unique(
        "48 89 74 24 18 55 57 41 56 48 8D 6C 24 B9 48 81 EC A0 00 00 00 4D 8B F0 "
        "48 8B FA 48 8B F1 48 85 C9 75 0B 48 85 D2",
        "align_truck_and_trailer", b.align_truck_and_trailer_va);

    // 6. Trailer (`game_trailer_actor`) functions
    match_unique(
        "48 89 5C 24 08 57 48 83 EC 30 48 8B F9 48 8D 0D ? ? ? ? E8 ? ? ? ? 48 8B D8 "
        "48 85 C0 75 0B 48 8B 5C 24 40 48 83 C4 30 5F C3 48 8B D7 48 8B CB E8 ? ? ? ? "
        "33 FF 48 C7 83 6C 11 00 00 00 00 80 3F 4C 8D 83 88 11 00 00 48 89 BB 58 11 00 00",
        "game_trailer_actor::factory", b.gta_factory_va);

    match_unique(
        "48 89 5C 24 08 48 89 54 24 10 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 C0 "
        "48 81 EC 40 01 00 00 48 8B 9A B8 01 00 00",
        "game_trailer_actor::init", b.gta_init_va);

    match_unique(
        "40 53 48 83 EC 20 48 8B D9 E8 ? ? ? ? 48 8D 15 ? ? ? ? 48 8B CB E8 ? ? ? ? "
        "48 8D 15 ? ? ? ? 48 8B CB E8 ? ? ? ? 48 8B CB E8 ? ? ? ?",
        "game_trailer_actor::uninit", b.gta_uninit_va);

    match_unique(
        "40 53 48 83 EC 20 48 8B D9 E8 ? ? ? ? 48 83 BB 58 10 00 00 00 74 0D 48 8B CB "
        "48 83 C4 20 5B E9 ? ? ? ? 48 83 C4 20 5B",
        "game_trailer_actor::set_placement", b.gta_set_placement_va);

    // 7. Scene & unit teardown
    match_unique(
        "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 20 "
        "48 8B F1 49 8B E9 B9 50 00 00 00 4D 8B F0 48 8B FA E8 ? ? ? ?",
        "scene_add", b.scene_add_va);

    match_unique(
        "40 53 48 83 EC 20 48 8B DA 48 8B D1 48 8B 0B 48 8D 42 28 48 3B C8 74 47 "
        "48 8B 52 10 48 85 D2 74 0D 48 8B 49 10",
        "scene_remove", b.scene_remove_va);

    match_unique(
        "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 48 8B 1D ? ? ? ? 48 8B F1 "
        "48 8D 0D ? ? ? ? FF 15 ? ? ? ? 48 8B 03 48 8D 7B 10",
        "unit_destroy_free", b.unit_destroy_free_va);

    // 8. Collision / Ghost Mode / NCZ / Physics Freeze / Lights
    match_unique(
        "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 81 A1 90 00 00 00 3F F0 FF FF "
        "8B C2 48 8B 59 10 83 E0 3F C1 E0 06 8B FA 09 81 90 00 00 00 48 8B 41 18",
        "physics_actor::set_collision_layer", b.phys_actor_set_coll_layer_va);

    match_unique(
        "48 89 6C 24 20 57 48 83 EC 20 48 8B 41 58 48 8B EA 48 8B F9 48 3B C2 "
        "0F 84 ? ? ? ? 48 89 5C 24 38 48 85 C0 74 46 4C 8B 05 ? ? ? ?",
        "physics_actor::add_to_scene", b.phys_actor_add_to_scene_va);

    match_unique(
        "40 57 48 83 EC 40 48 83 79 58 00 48 8B F9 0F 84 ? ? ? ? 48 8B 41 38 "
        "48 8B 51 40 48 89 5C 24 50 48 8B D8 48 89 74 24 58 48 8D 34 D0 48 3B C6",
        "physics_actor::remove_from_scene", b.phys_actor_remove_from_scene_va);

    match_unique(
        "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 41 56 41 57 48 83 EC 20 "
        "8B EA 48 8B F9 45 84 C0 0F 84 ? ? ? ? 48 8B 49 30",
        "game_physics_vehicle::set_coll_layer", b.gpv_set_coll_layer_va);

    match_unique(
        "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 41 56 41 57 48 83 EC 20 "
        "8B FA 4C 8B F1 45 84 C0 0F 84 ? ? ? ? 48 8B 49 30",
        "game_trailer_actor::set_coll_layer", b.gta_set_coll_layer_va);

    match_unique(
        "48 89 5C 24 08 57 48 83 EC 20 0F B6 FA 48 8B D9 E8 ? ? ? ? "
        "48 8B 8B 78 12 00 00 48 85 C9 74 0D 48 8B 01",
        "game_physics_vehicle::set_sim_active", b.gpv_set_sim_active_va);

    match_unique(
        "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 60 "
        "8B 99 A0 02 00 00 48 8B F1 48 8B 89 50 10 00 00 0F 29 74 24 50 "
        "0F 29 7C 24 40 0F 28 F9 E8 ? ? ? ?",
        "game_physics_vehicle::apply_lights", b.gpv_apply_lights_va);

    // 9. Reference / diagnostic symbols
    match_unique(
        "44 88 4C 24 20 44 88 44 24 18 55 53 41 54 41 55 41 56 48 8D AC 24 20 FE FF FF "
        "48 81 EC E0 02 00 00 48 83 79 18 00 41 0F B6 D9 45 0F B6 E0 4C 8B EA 4C 8B F1",
        "game_actor_u::teleport", b.game_actor_teleport_va);

    match_unique(
        "48 8B C4 4C 89 48 20 55 57 41 55 41 56 48 8D 68 98 48 81 EC 48 01 00 00 "
        "4D 8B E8 48 8B FA 4C 8B F1 48 85 D2",
        "game_actor_u::init", b.game_actor_init_va);

    match_unique(
        "48 83 EC 28 48 8B 89 50 01 00 00 E8 ? ? ? ? F3 0F 59 05 ? ? ? ? "
        "48 8D 54 24 30 E8 ? ? ? ? 0F 57 05 ? ? ? ? 0F 57 C9 0F 2F C1 73 08",
        "wheel_rotation_getter", b.wheel_rotation_getter_va);

    match_unique(
        "48 83 EC 28 48 8B 89 C0 06 00 00 48 85 C9 74 07 E8 ? ? ? ? EB 03 "
        "0F 57 C0 F3 0F 59 05 ? ? ? ? F3 0F 10 0D ? ? ? ? 0F 2F C1",
        "wheel_steering_getter", b.wheel_steering_getter_va);

    // 10. Exterior wiper animation on standalone `game_physics_vehicle` (`[gpv + 0xFE0]`)
    match_unique(
        "48 89 5C 24 08 57 48 83 EC 30 48 8B FA 0F 29 74 24 20 41 8B D8 0F 28 F3 "
        "45 33 C0 8B D3 48 8B 0F E8 ? ? ? ? 48 8B 0F",
        "gpv::set_ext_anim_phase", b.gpv_set_ext_anim_phase_va);

    match_unique(
        "48 89 5C 24 10 57 48 83 EC 20 48 8B 41 38 48 8B F9 48 85 C0 74 19 "
        "8B 50 08 C1 EA 1F 84 D2 74 0F 48 8B 41 38",
        "get_cabin_data", b.get_cabin_data_va);

    match_unique(
        "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 41 54 41 55 41 56 41 57 "
        "48 83 EC 40 45 33 ED 4C 8B F9 48 8B 89 18 02 00 00",
        "model_inst::add_anim", b.model_inst_add_anim_va);

    if (match_unique(
            "48 89 5C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 30 "
            "48 8B 41 18 48 8B F9 48 8B 88 50 10 00 00 E8 ? ? ? ? 48 8B D8 48 8D 0D ? ? ? ?",
            "setup_ext_anims_ref", b.setup_ext_anims_ref_va)) {
        const uint8_t* code = reader.at(b.setup_ext_anims_ref_va);
        if (code) {
            // +0x2B: `48 8D 0D disp32` (`lea rcx, [rip+disp32]`) -> interior_type_desc
            if (code[0x2B] == 0x48 && code[0x2C] == 0x8D && code[0x2D] == 0x0D) {
                b.interior_type_desc_va = rip_target(reader, b.setup_ext_anims_ref_va + 0x2B, 3, 7);
            }
            // +0x41: `E8 disp32` (`call find_accessory_by_type`)
            if (code[0x41] == 0xE8) {
                b.find_accessory_by_type_va = rip_target(reader, b.setup_ext_anims_ref_va + 0x41, 1, 5);
            }
            // +0xAD: `E8 disp32` (`call load_anim_pma`)
            if (code[0xAD] == 0xE8) {
                b.load_anim_pma_va = rip_target(reader, b.setup_ext_anims_ref_va + 0xAD, 1, 5);
            }
        }
    }

    b.wipers_valid = (b.gpv_set_ext_anim_phase_va != 0) &&
                     (b.get_cabin_data_va != 0) &&
                     (b.model_inst_add_anim_va != 0) &&
                     (b.setup_ext_anims_ref_va != 0) &&
                     (b.interior_type_desc_va != 0) &&
                     (b.find_accessory_by_type_va != 0) &&
                     (b.load_anim_pma_va != 0);

    // Also pull dynamic grid scale from existing probe (fallback 512.0f if init ref matched).
    const NativeVehicleProbe base_probe = probe_native_vehicle(reader);
    if (base_probe.valid && base_probe.grid_scale > 0.0f) {
        b.grid_scale = base_probe.grid_scale;
    }

    // Require every core runtime symbol + global to be non-zero & uniquely resolved.
    b.valid = (b.resolved_count == b.total_count) &&
              b.g_world_va != 0 &&
              b.g_default_unit_sys_idx_va != 0 &&
              b.g_unit_sys_table_va != 0 &&
              b.load_unit_tree_vehicle_va != 0 &&
              b.load_unit_tree_trailer_va != 0 &&
              b.gpv_factory_va != 0 &&
              b.gpv_set_placement_va != 0 &&
              b.gta_factory_va != 0 &&
              b.scene_add_va != 0 &&
              b.scene_remove_va != 0 &&
              b.unit_destroy_free_va != 0 &&
              b.phys_actor_set_coll_layer_va != 0 &&
              b.gpv_set_coll_layer_va != 0 &&
              b.gpv_set_sim_active_va != 0 &&
              b.gpv_apply_lights_va != 0;
    if (!b.valid && b.error.empty()) {
        b.error = "one or more resolved global targets were zero";
    }
    return b;
}

} // namespace native
} // namespace TruckRoad
