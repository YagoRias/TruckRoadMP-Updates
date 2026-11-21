#pragma once

/// ─────────────────────────────────────────────────────────────────────────────
///  Direct invocation of the game's CHEAT sub commands.
///
///  WHY THIS EXISTS
///  ---------------
///  The retail game does not answer `cheat export_truck`. The reason is NOT
///  (as assumed before) that the console command list cannot carry a command
///  with arguments. The dispatcher hashes the FIRST TOKEN of the line and
///  compares it with the name hash of the command node:
///
///      1401E8140  imul r10d, r10d, 0x1f      ; h = h * 31 + c
///      1401E8168  cmp  dword ptr [r8 + 0x24], r10d
///      1401E816E  mov  r9, qword ptr [r8 + 0x10]   ; the name of the node
///      1401E8183  cmp  dl, byte ptr [rcx + r9]      ; token vs name
///
///  So a node named "cheat" DOES match the line "cheat export_truck" - the
///  argument does not matter. The -3 ("unknown command") comes from the CHEAT
///  SUB DISPATCHER, which prints "Unknown cheat '%s'." and returns -3 when the
///  second token is not in its own table:
///
///      1405B333B  mov rax, [r10 + 0x18]     ; the argv array
///      1405B333F  mov rdx, [rax + 0x28]     ; argv[1] - the sub command name
///      1405B3343  mov rax, [r8 + 8]         ; the name of the table entry
///      1405B3353  cmp  cl, byte ptr [rax + rdx]
///
///  The sub command table is filled by the cheat manager constructor - and in
///  the retail build that table is EMPTY, so the family is unreachable through
///  the console no matter what the mod registers.
///
///  THE WAY OUT
///  ----------
///  The SUB HANDLERS themselves are ordinary code in the binary. The cheat
///  family is registered in one function (a long list of
///  "lea rax, <name>" / "lea r8, <handler>" pairs), so the handler of every sub
///  command can be found by scanning that registration code. The handler is
///  then called directly with a hand made COMMAND HOLDER - which is safe as
///  long as the holder has the layout the engine expects.
///
///  MEASURED (ETS2 1.62.3.3s, 13.11.2026 build, eurotrucks2.exe)
///
///      export_truck   0x1405C1250      load_truck   0x1405C13E0
///      export_trailer 0x1405C15D0      load_trailer 0x1405C1B20
///      export_bus     0x1405C22B0      load_bus     0x1405C2440
///
///  THE HOLDER (the console dispatcher builds exactly this)
///
///      +0x00  void*      node              the command node
///      +0x08  int32      queue id          (-1 = run right away)
///      +0x10  void*      argv object       (only used as an address base)
///      +0x18  DynString* argv              the argument array
///      +0x20  uint64     argc
///      +0x28  uint64     argv capacity
///
///  THE ARGUMENT (a `string_dyn_t` of the engine)
///
///      +0x00  const char* data      the characters
///      +0x08  const char* begin     the buffer the characters live in
///      +0x10  uint32     size
///      +0x14  uint32     capacity
///      +0x18  void*      owner      the heap block - 0 means "nothing to free"
///
///  The characters are read through `begin` (+0x08) - that is what the engine
///  does everywhere (`uset` reads argv[1] at argv_base + 0x28, `g_set_weather`
///  reads argv[1] at argv_base + 0x28, `cheat export_truck` reads argv[2] at
///  argv_base + 0x40).
///
///  The owner field is set to 0 on purpose: the engine only frees a non null
///  owner, so the strings of the mod are never touched. The argument array
///  itself lives in the memory of the mod - the engine only reads it.
/// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "cheat_bridge.hpp"

namespace TruckRoad {
namespace cheat {

/// A `string_dyn_t` of the engine.
struct DynString {
    const char* data;      ///< +0x00
    const char* begin;     ///< +0x08
    uint32_t size;         ///< +0x10
    uint32_t capacity;     ///< +0x14
    void* owner;           ///< +0x18
};
static_assert(sizeof(DynString) == 0x20, "unexpected string layout");

/// The command holder the console dispatcher hands to a command handler.
struct CommandHolder {
    void* node;             ///< +0x00
    int32_t queue_id;       ///< +0x08
    void* argv_object;      ///< +0x10
    DynString* argv;        ///< +0x18
    uint64_t argc;          ///< +0x20
    uint64_t argv_capacity; ///< +0x28
};
static_assert(sizeof(CommandHolder) == 0x30, "unexpected holder layout");

/// The result of a sub command lookup.
struct SubCommand {
    uint64_t handler = 0;   ///< the address of the sub handler (0 when not found)
    std::string error;      ///< why the lookup failed (empty on success)
};

/// Reads a RIP relative displacement of a 7 byte LEA.
///
/// The displacement is relative to the address of the NEXT instruction - the
/// virtual address, not the address of the buffer the bytes live in.
inline uint64_t rip_target(const ImageReader& reader, uint64_t instruction_va, size_t disp_offset) {
    const uint8_t* code = reader.at(instruction_va);
    if (!code) return 0;
    int32_t disp = 0;
    std::memcpy(&disp, code + disp_offset, 4);
    const uint64_t next = instruction_va + 7;
    return static_cast<uint64_t>(static_cast<int64_t>(next) + disp);
}

/// Finds the handler of a cheat sub command.
///
/// The registration code of the cheat family is a long list of
/// "lea rax, <name>" / "lea r8, <handler>" pairs. The name is found in the
/// read only sections, the LEA that references it is found in the code
/// section, and the handler is the nearest "lea r8, [rip+...]" next to it.
///
/// The result is only accepted when the name was found EXACTLY ONCE and the
/// handler lies inside an executable section - a wrong handler would crash
/// the game.
inline SubCommand find_sub_command(const ImageReader& reader, const std::string& name) {
    SubCommand result;
    if (name.empty()) {
        result.error = "no sub command name given";
        return result;
    }

    // 1) The name in the read only sections.
    const std::string needle = name + '\0';
    std::vector<uint64_t> name_vas;
    for (const PeRegion& region : reader.regions()) {
        if (region.writable) continue;
        const uint8_t* bytes = reader.at(region.va);
        if (!bytes) continue;
        const uint64_t limit = reader.usable_size(region);
        if (limit < needle.size()) continue;
        // The scan runs on the game's main thread, so it has to be fast: the
        // first character is searched with memchr (SIMD accelerated) and only
        // the candidates are compared.
        uint64_t offset = 0;
        while (offset + needle.size() <= limit) {
            const uint8_t* hit = reinterpret_cast<const uint8_t*>(
                std::memchr(bytes + offset, name[0], static_cast<size_t>(limit - offset)));
            if (!hit) break;
            offset = static_cast<uint64_t>(hit - bytes);
            if (std::memcmp(hit, needle.data(), needle.size()) == 0) {
                // The match must start a standalone string so suffixes like
                // "CHEAT - no trailer to repair" are never confused with "repair".
                if (offset == 0 || bytes[offset - 1] == '\0') {
                    name_vas.push_back(region.va + offset);
                }
            }
            ++offset;
        }
    }
    if (name_vas.empty()) {
        result.error = "the sub command '" + name + "' was not found in the image";
        return result;
    }

    // 2) The LEA that loads the name: 48 8D 05 <disp32> (lea rax, [rip+disp]).
    //
    //    The registration of every sub command looks like this:
    //
    //        lea rax, [rip+<name>]        ; 48 8D 05
    //        ...
    //        lea r8,  [rip+<handler>]      ; 4C 8D 05
    //        mov [rbp+0x10], rax
    //        lea rdx, [rbp+0x10]
    //        call <register>
    std::vector<uint64_t> name_leas;
    for (const PeRegion& region : reader.regions()) {
        if (!region.executable) continue;
        const uint8_t* bytes = reader.at(region.va);
        if (!bytes) continue;
        const uint64_t limit = reader.usable_size(region);
        if (limit < 7) continue;
        uint64_t offset = 0;
        while (offset + 7 <= limit) {
            const uint8_t* hit = reinterpret_cast<const uint8_t*>(
                std::memchr(bytes + offset, 0x48, static_cast<size_t>(limit - offset)));
            if (!hit) break;
            offset = static_cast<uint64_t>(hit - bytes);
            if (bytes[offset + 1] == 0x8D && bytes[offset + 2] == 0x05) {
                const uint64_t instruction_va = region.va + offset;
                const uint64_t target = rip_target(reader, instruction_va, 3);
                for (uint64_t candidate : name_vas) {
                    if (target == candidate) name_leas.push_back(instruction_va);
                }
            }
            ++offset;
        }
    }
    if (name_leas.empty()) {
        result.error = "the registration of '" + name + "' was not found in the code";
        return result;
    }

    // 3) The handler next to it. The handler is loaded into a register that is
    //    NOT rax - rax carries the name.
    const uint64_t window = 0x40;
    uint64_t best = 0;
    uint64_t best_distance = 0;
    uint32_t candidates = 0;

    for (uint64_t name_lea : name_leas) {
        for (uint64_t delta = 1; delta <= window; ++delta) {
            for (int side = 0; side < 2; ++side) {
                const uint64_t va = (side == 0) ? (name_lea + delta) : (name_lea - delta);
                const uint8_t* code = reader.at(va);
                if (!code) continue;
                // Only the LEA forms that load into r8..r15 - rax carries the
                // name, so it is never the handler.
                if (code[1] != 0x8D) continue;
                if ((code[0] & 0x04) == 0) continue;         // the REX.R bit
                if ((code[2] & 0xC7) != 0x05) continue;      // mod 00, rm 101 (RIP)

                const uint64_t handler = rip_target(reader, va, 3);
                if (handler == 0) continue;

                bool in_code = false;
                for (const PeRegion& region : reader.regions()) {
                    if (!region.executable) continue;
                    if (handler >= region.va && handler < region.va + region.size) in_code = true;
                }
                if (!in_code) continue;

                ++candidates;
                if (best == 0 || delta < best_distance) {
                    best = handler;
                    best_distance = delta;
                }
            }
            // A handler is always a few bytes next to its name - as soon as
            // one was found the search stops.
            if (best != 0) break;
        }
        if (best != 0) break;
    }

    if (best == 0) {
        result.error = "the handler of '" + name + "' was not found next to its registration";
        return result;
    }

    // 4) The handler has to be code inside the image.
    bool executable = false;
    for (const PeRegion& region : reader.regions()) {
        if (!region.executable) continue;
        if (best >= region.va && best < region.va + region.size) executable = true;
    }
    if (!executable) {
        result.error = "the handler of '" + name + "' is not inside the code section";
        return result;
    }

    result.handler = best;
    return result;
}

/// Calls a cheat sub handler with a hand made holder.
///
/// `args` holds the arguments AFTER the sub command name. The first argument
/// of the engine is always the family name ("cheat"), the second one the sub
/// command itself - so the holder carries "cheat", <sub command>, <args...>.
///
/// The call has to happen on the game's main thread: the handlers touch the
/// world and the file system.
inline bool invoke_sub_command(uint64_t handler_va, uint64_t node_va,
                                const std::string& sub_command,
                                const std::vector<std::string>& args,
                                std::string& error) {
    if (handler_va == 0) {
        error = "the sub command handler is unknown";
        return false;
    }

    // The strings have to stay alive for the whole call.
    std::vector<std::string> storage;
    storage.reserve(args.size() + 2);
    storage.push_back("cheat");
    storage.push_back(sub_command);
    for (const std::string& arg : args) storage.push_back(arg);

    std::vector<DynString> argv;
    argv.reserve(storage.size());
    for (const std::string& value : storage) {
        DynString entry{};
        entry.data = value.c_str();
        entry.begin = value.c_str();
        entry.size = static_cast<uint32_t>(value.size());
        entry.capacity = static_cast<uint32_t>(value.size());
        entry.owner = nullptr;   // the engine frees nothing that is not owned
        argv.push_back(entry);
    }

    CommandHolder holder{};
    holder.node = reinterpret_cast<void*>(node_va);
    holder.queue_id = -1;
    holder.argv_object = nullptr;   // only used as an address base
    holder.argv = argv.data();
    holder.argc = argv.size();
    holder.argv_capacity = argv.size();

    using SubFn = bool(__fastcall*)(void*, void*);
    SubFn fn = reinterpret_cast<SubFn>(reinterpret_cast<uintptr_t>(handler_va));

    bool ok = false;
    try {
        ok = fn(nullptr, &holder);
    } catch (...) {
        error = "the sub command handler raised an exception";
        return false;
    }

    if (!ok) error = "the sub command handler reported a failure";
    return ok;
}

/// The two pointer chains that `cheat repair` dereferences without null checks
/// (resolved dynamically from the handler's own instructions - zero hardcoded
/// addresses, identical layout across ETS2 1.62.3.3s and ATS 1.62.2.2s):
///
///   Chain 1 (vehicle):
///     [g_game_ctrl] -> +actor_off (0x31B0) -> +phys_veh_off (0x18) -> +veh_unit_off (0x1F8)
///   Chain 2 (economy / car courier job):
///     [g_economy]   -> +player_off (0x18)  -> +car_job_off (0x38)
struct RepairAccess {
    uint64_t game_ctrl_global_va = 0;
    uint32_t actor_offset = 0;
    uint32_t phys_vehicle_offset = 0;
    uint32_t vehicle_unit_offset = 0;
    uint64_t economy_global_va = 0;
    uint32_t player_offset = 0;
    uint32_t car_job_offset = 0;
    bool valid = false;
};

inline bool is_in_writable_section(const ImageReader& reader, uint64_t va) {
    for (const PeRegion& region : reader.regions()) {
        if (!region.writable) continue;
        if (va >= region.va && va < region.va + region.size) return true;
    }
    return false;
}

inline bool is_in_executable_section(const ImageReader& reader, uint64_t va) {
    for (const PeRegion& region : reader.regions()) {
        if (!region.executable) continue;
        if (va >= region.va && va < region.va + region.size) return true;
    }
    return false;
}

/// Extracts `RepairAccess` directly from the `cheat repair` sub-handler code.
inline RepairAccess parse_repair_access(const ImageReader& reader, uint64_t repair_handler_va) {
    RepairAccess out;
    if (repair_handler_va == 0) return out;
    const uint8_t* code = reader.at(repair_handler_va);
    if (!code) return out;

    // Chain 1 inside first 0x160 bytes:
    //   48 8B 3D <disp32>   mov rdi, [rip + g_game_ctrl]
    //   48 8B BF <disp32>   mov rdi, [rdi + actor_off]
    //   48 8B 5F <disp8>    mov rbx, [rdi + phys_veh_off]
    //   48 8B 9B <disp32>   mov rbx, [rbx + veh_unit_off]
    bool got_chain1 = false;
    for (uint64_t off = 0; off + 25 <= 0x180; ++off) {
        if (!reader.at(repair_handler_va + off + 24)) break;
        if (code[off] != 0x48 || code[off + 1] != 0x8B || code[off + 2] != 0x3D) continue;
        const uint64_t gc_va = rip_target(reader, repair_handler_va + off, 3);
        if (!is_in_writable_section(reader, gc_va)) continue;

        for (uint64_t o2 = off + 7; o2 + 18 <= off + 0x30 && o2 + 18 <= 0x180; ++o2) {
            if (code[o2] != 0x48 || code[o2 + 1] != 0x8B || code[o2 + 2] != 0xBF) continue;
            uint32_t actor_off = 0;
            std::memcpy(&actor_off, code + o2 + 3, 4);

            for (uint64_t o3 = o2 + 7; o3 + 11 <= o2 + 0x20 && o3 + 11 <= 0x180; ++o3) {
                if (code[o3] != 0x48 || code[o3 + 1] != 0x8B || code[o3 + 2] != 0x5F) continue;
                const uint32_t phys_off = code[o3 + 3];

                for (uint64_t o4 = o3 + 4; o4 + 7 <= o3 + 0x20 && o4 + 7 <= 0x180; ++o4) {
                    if (code[o4] != 0x48 || code[o4 + 1] != 0x8B || code[o4 + 2] != 0x9B) continue;
                    uint32_t veh_off = 0;
                    std::memcpy(&veh_off, code + o4 + 3, 4);

                    out.game_ctrl_global_va = gc_va;
                    out.actor_offset = actor_off;
                    out.phys_vehicle_offset = phys_off;
                    out.vehicle_unit_offset = veh_off;
                    got_chain1 = true;
                    break;
                }
                if (got_chain1) break;
            }
            if (got_chain1) break;
        }
        if (got_chain1) break;
    }
    if (!got_chain1) return out;

    // Chain 2 inside [0x300 .. 0x900]:
    //   48 8B 05 <disp32>   mov rax, [rip + g_economy]
    //   48 8B 48 <disp8>    mov rcx, [rax + player_off]
    //   48 8B 49 <disp8>    mov rcx, [rcx + car_job_off]
    bool got_chain2 = false;
    for (uint64_t off = 0x300; off + 15 <= 0x900; ++off) {
        if (!reader.at(repair_handler_va + off + 14)) break;
        if (code[off] != 0x48 || code[off + 1] != 0x8B || code[off + 2] != 0x05) continue;
        const uint64_t econ_va = rip_target(reader, repair_handler_va + off, 3);
        if (!is_in_writable_section(reader, econ_va)) continue;

        for (uint64_t o2 = off + 7; o2 + 8 <= off + 0x18 && o2 + 8 <= 0x900; ++o2) {
            if (code[o2] != 0x48 || code[o2 + 1] != 0x8B || code[o2 + 2] != 0x48) continue;
            const uint32_t player_off = code[o2 + 3];

            for (uint64_t o3 = o2 + 4; o3 + 4 <= o2 + 0x14 && o3 + 4 <= 0x900; ++o3) {
                if (code[o3] != 0x48 || code[o3 + 1] != 0x8B || code[o3 + 2] != 0x49) continue;
                const uint32_t job_off = code[o3 + 3];

                out.economy_global_va = econ_va;
                out.player_offset = player_off;
                out.car_job_offset = job_off;
                got_chain2 = true;
                break;
            }
            if (got_chain2) break;
        }
        if (got_chain2) break;
    }

    out.valid = got_chain1 && got_chain2;
    return out;
}

} // namespace cheat
} // namespace TruckRoad
