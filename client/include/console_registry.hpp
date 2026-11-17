#pragma once

/// ─────────────────────────────────────────────────────────────────────────────
///  The console command list of ETS2 / ATS.
///
///  The retail game hides its developer command family (`cheat export_truck`,
///  `cheat load_truck`, ...) - but the family is NOT missing from the binary.
///  The command NODES are all there, in a table with a stride of 0x30:
///
///      node +0x00   next node (linked list, nullptr at the tail)
///      node +0x08   (unused)
///      node +0x10   const char* name        ("cheat", "g_set_weather", ...)
///      node +0x18   int (*handler)(holder)  (the command's entry point)
///      node +0x20   int queue id            (-1 = run immediately)
///      node +0x24   int                    (the dispatcher compares it with 0)
///      node +0x28   byte flag
///
///  The dispatcher walks that list from a global head pointer and compares the
///  first word of the command line with node+0x10. The `cheat` node exists and
///  is complete - it is simply not linked into the list the dispatcher walks,
///  which is why `cheat export_truck` is answered with "unknown command" (-3).
///
///  MEASURED (ETS2 1.62.3.3s, 13.11.2026 build, eurotrucks2.exe):
///
///      dispatcher   VA 0x1401E7FC0   (ETS2) / VA 0x1401E7BD0+0x40 (ATS)
///      head global  VA 0x14279B6A0   (.data, holds the first node)
///      sentinel     VA 0x14279B6B0   (.data, the end marker of the list)
///      cheat node   VA 0x142DCAC28   (name "cheat", handler 0x1405B3460)
///
///  The dispatcher loads the list like this (disassembly):
///
///      mov r8, [rip+head]        ; the first node
///      lea r11, [rip+sentinel]   ; the end marker
///      cmp r11, r8               ; an empty list?
///      ...
///      mov r9, [r8+0x10]         ; the name of the node
///      <compare with the first word of the command line>
///      mov r8, [r8]              ; the next node
///      cmp r11, r8
///
///  So the head global and the sentinel are both reachable from the
///  dispatcher's code - and the byte pattern that loads them is unique. That
///  is what this file uses: no address is hard coded, so a game update moves
///  the code without breaking the mod.
///
///  The handler is called with the command holder in RCX. The holder carries
///  the parsed arguments:
///
///      holder +0x10   the cvar manager
///      holder +0x18   the argv base
///      holder +0x20   the argument count
///
///  The `cheat` handler (0x1405B3460) moves the holder from RCX to RDX and
///  jumps into the sub command dispatcher (0x1405B3070), which reads exactly
///  those fields. THAT is why running the family through the console is safe:
///  the game builds the holder itself.
/// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "cheat_bridge.hpp"

namespace TruckRoad {
namespace cheat {

/// The console command list of the game.
struct ConsoleList {
    uint64_t head_va = 0;      ///< the global that holds the first node
    uint64_t sentinel_va = 0;  ///< the end marker of the list
};

/// The byte pattern of the dispatcher that loads the command list.
///
///     4C 8B 05 xx xx xx xx   mov r8, [rip+head]
///     4C 8D 1D yy yy yy yy   lea r11, [rip+sentinel]
///     4D 3B C3               cmp r11, r8
constexpr uint8_t kListPattern[] = {
    0x4C, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00,   // mov r8, [rip+disp32]
    0x4C, 0x8D, 0x1D, 0x00, 0x00, 0x00, 0x00,   // lea r11, [rip+disp32]
    0x4D, 0x3B, 0xC3                            // cmp r11, r8
};
constexpr size_t kListPatternLength = sizeof(kListPattern);
static_assert(kListPatternLength == 17, "the list pattern has to be 17 bytes long");

/// The prologues of the dispatcher. The same list the console command module
/// uses - the first pattern is the specific one, the last the generic one.
constexpr const char* kDispatcherPatterns[] = {
    "48 89 4C 24 08 55 41 54 41 55 48 8D AC 24 00 F4 FF FF 48 81 EC 00 0D 00 00",
    "48 89 4C 24 08 55 41 54 41 55 48 8D AC 24 00 F4 FF FF",
    "48 89 4C 24 08 55 41 54 41 55 48 8D AC 24",
    "48 89 4C 24 08 55 41 54 41 55",
};

/// Parses a "48 8B ..." style pattern into bytes (0 = any byte).
inline bool parse_pattern(const char* text, std::vector<uint8_t>& out) {
    out.clear();
    while (*text) {
        while (*text == ' ') ++text;
        if (!*text) break;
        char buffer[3] = { 0, 0, 0 };
        buffer[0] = text[0];
        buffer[1] = text[1];
        text += 2;
        out.push_back(buffer[0] == '?' ? 0 : static_cast<uint8_t>(std::strtoul(buffer, nullptr, 16)));
    }
    return !out.empty();
}

/// Searches the image for a byte pattern. Returns the number of matches and
/// the address of the only match (if there is exactly one).
inline uint32_t find_pattern(const ImageReader& reader, const std::vector<uint8_t>& pattern,
                             uint64_t& found_va) {
    uint32_t matches = 0;
    uint64_t found = 0;
    for (const PeRegion& region : reader.regions()) {
        if (!region.executable) continue;
        const uint8_t* bytes = reader.at(region.va);
        if (!bytes) continue;
        const uint64_t limit = reader.usable_size(region);
        if (limit < pattern.size()) continue;
        for (uint64_t offset = 0; offset + pattern.size() <= limit; ++offset) {
            bool hit = true;
            for (size_t i = 0; i < pattern.size(); ++i) {
                if (pattern[i] == 0) continue;
                if (bytes[offset + i] != pattern[i]) { hit = false; break; }
            }
            if (!hit) continue;
            ++matches;
            found = region.va + offset;
        }
    }
    if (matches == 1) found_va = found;
    return matches;
}

/// Finds the console command dispatcher. Only a pattern that matches EXACTLY
/// ONCE is accepted - binding the wrong code would crash the game.
inline bool find_dispatcher(const ImageReader& reader, uint64_t& out_va, std::string& error) {
    for (const char* text : kDispatcherPatterns) {
        std::vector<uint8_t> pattern;
        if (!parse_pattern(text, pattern)) continue;
        uint64_t found = 0;
        const uint32_t matches = find_pattern(reader, pattern, found);
        if (matches == 1) {
            out_va = found;
            return true;
        }
    }
    error = "the console command dispatcher was not found (or is ambiguous)";
    return false;
}

/// Finds the console command list in the dispatcher.
///
/// The pattern is searched inside the dispatcher only: the list is loaded
/// there, and the surrounding code is unique enough.
inline bool find_console_list(const ImageReader& reader, uint64_t dispatcher_va,
                              ConsoleList& out, std::string& error) {
    const uint8_t* code = reader.at(dispatcher_va);
    if (!code) {
        error = "the dispatcher is not readable";
        return false;
    }

    // The list is loaded a few hundred bytes into the function at most. The
    // scan never leaves the section the dispatcher lives in.
    const PeRegion* home = nullptr;
    for (const PeRegion& region : reader.regions()) {
        if (dispatcher_va >= region.va && dispatcher_va < region.va + region.size) {
            home = &region;
            break;
        }
    }
    if (!home) {
        error = "the dispatcher is not inside a known section";
        return false;
    }
    uint64_t scan_limit = home->va + home->size - dispatcher_va;
    const uint64_t usable = reader.usable_size(*home);
    if (usable < scan_limit) scan_limit = usable;
    if (scan_limit > 0x400) scan_limit = 0x400;

    for (uint64_t offset = 0; offset + kListPatternLength <= scan_limit; ++offset) {
        bool hit = true;
        for (size_t i = 0; i < kListPatternLength; ++i) {
            if (kListPattern[i] == 0) continue;
            if (code[offset + i] != kListPattern[i]) { hit = false; break; }
        }
        if (!hit) continue;

        int32_t head_disp = 0;
        int32_t sentinel_disp = 0;
        std::memcpy(&head_disp, code + offset + 3, 4);
        std::memcpy(&sentinel_disp, code + offset + 10, 4);

        const uint64_t after_mov = dispatcher_va + offset + 7;
        const uint64_t after_lea = dispatcher_va + offset + 14;
        const uint64_t head_va = static_cast<uint64_t>(static_cast<int64_t>(after_mov) + head_disp);
        const uint64_t sentinel_va = static_cast<uint64_t>(static_cast<int64_t>(after_lea) + sentinel_disp);

        // Both have to live in a writable section.
        bool head_writable = false;
        bool sentinel_writable = false;
        for (const PeRegion& region : reader.regions()) {
            if (!region.writable) continue;
            if (head_va >= region.va && head_va < region.va + region.size) head_writable = true;
            if (sentinel_va >= region.va && sentinel_va < region.va + region.size) sentinel_writable = true;
        }
        if (!head_writable || !sentinel_writable) continue;

        out.head_va = head_va;
        out.sentinel_va = sentinel_va;
        return true;
    }

    error = "the console command list was not found in the dispatcher";
    return false;
}

/// True when the address points to a readable string.
inline bool looks_like_string(const ImageReader& reader, uint64_t va) {
    const uint8_t* bytes = reader.at(va);
    if (!bytes) return false;
    for (int i = 0; i < 64; ++i) {
        const uint8_t c = bytes[i];
        if (c == 0) return i > 0;
        if (c < 0x20 || c > 0x7E) return false;
    }
    return false;
}

/// A command node that lives in the mod's own memory.
///
/// The game hashes the WHOLE command line and compares it with the hash of
/// the command node; afterwards it compares the whole line with the name of
/// the node. A node whose name is exactly "cheat export_truck" therefore
/// matches the command line "cheat export_truck" - the node does NOT need to
/// be called "cheat".
///
/// The node is allocated by the mod (the game never frees it) and it is linked
/// into the list right before the command runs - the game rebuilds its command
/// table while it loads, which drops the link again.
struct OwnedCommandNode {
    uint64_t next = 0;                          // +0x00
    uint64_t reserved = 0;                      // +0x08
    const char* name = nullptr;                 // +0x10
    uint64_t handler = 0;                       // +0x18
    uint64_t queue = 0xFFFFFFFFFFFFFFFFull;     // +0x20 (queue id -1)
    uint32_t hash = 0;                          // +0x24
    uint32_t flag = 1;                          // +0x28
};
static_assert(sizeof(OwnedCommandNode) == 0x30, "the node layout has to match the game's");

/// Links the mod's own node into the console command list.
inline bool link_owned_node(ImageReader& reader, const ConsoleList& list, OwnedCommandNode& node) {
    uint8_t* head_slot = reader.write_at(list.head_va);
    if (!head_slot) return false;

    uint64_t old_head = 0;
    std::memcpy(&old_head, head_slot, 8);

    const uint64_t self = reinterpret_cast<uint64_t>(&node);
    if (old_head == self) return true;  // already linked
    if (old_head == 0) return false;
    if (old_head == list.sentinel_va) {
        node.next = old_head;
        std::memcpy(head_slot, &self, 8);
        return true;
    }

    // The current head has to be a command node (a readable name).
    const uint8_t* head = reader.at(old_head);
    if (!head) return false;
    uint64_t head_name = 0;
    std::memcpy(&head_name, head + 0x10, 8);
    if (!looks_like_string(reader, head_name)) return false;

    node.next = old_head;
    std::memcpy(head_slot, &self, 8);
    return true;
}

/// The name of the command node (for the log).
inline std::string node_name(const ImageReader& reader, uint64_t node_va) {
    const uint8_t* node = reader.at(node_va);
    if (!node) return std::string();
    uint64_t name_va = 0;
    std::memcpy(&name_va, node + 0x10, 8);
    const uint8_t* name = reader.at(name_va);
    if (!name) return std::string();
    size_t length = 0;
    while (length < 64 && name[length] != 0) ++length;
    return std::string(reinterpret_cast<const char*>(name), length);
}

/// Formats an address for the log.
inline std::string to_hex(uint64_t value) {
    char buffer[32] = { 0 };
    std::snprintf(buffer, sizeof(buffer), "0x%llX", static_cast<unsigned long long>(value));
    return std::string(buffer);
}

/// The hash of a command name - the way the dispatcher computes it.
///
/// The dispatcher hashes the first word of the command line
/// (`h = h * 31 + c`, the classic Java string hash) and compares it with the
/// hash stored in the command node (+0x24). A node whose hash field is empty
/// is therefore NEVER found - the name is only compared afterwards.
inline uint32_t command_name_hash(const std::string& name) {
    uint32_t hash = 0;
    for (unsigned char c : name) hash = hash * 31u + static_cast<uint32_t>(c);
    return hash;
}

/// Links a command node into the console command list.
///
/// The node is validated before anything is written:
///   * it has to live in a writable section,
///   * its name has to point to a readable string,
///   * its handler has to be code inside the image,
///   * the int the dispatcher compares with 0 has to be 0,
///   * and the current head of the list has to be a command node as well.
///
/// The write itself is two stores: the node points to the old head, the head
/// global points to the node. Nothing else in the list is touched, so the
/// game keeps working with every command it had before.
inline bool register_command_node(ImageReader& reader, uint64_t node_va, const ConsoleList& list,
                                  std::string& error) {
    uint8_t* node = reader.write_at(node_va);
    uint8_t* head_slot = reader.write_at(list.head_va);
    if (!node || !head_slot) {
        error = "the command list is not writable";
        return false;
    }

    uint64_t name_va = 0;
    uint64_t handler = 0;
    int32_t gate = 0;
    std::memcpy(&name_va, node + 0x10, 8);
    std::memcpy(&handler, node + 0x18, 8);
    std::memcpy(&gate, node + 0x24, 4);

    if (!looks_like_string(reader, name_va)) {
        error = "the command node has no readable name";
        return false;
    }
    if (handler < reader.image_base() || handler >= reader.image_end()) {
        error = "the command node has no handler inside the image";
        return false;
    }

    // The dispatcher compares the hash of the command name with the hash field
    // of the node (+0x24). The static table has that field empty - it has to
    // be filled in here, otherwise the node is never found.
    const std::string name = node_name(reader, node_va);
    const uint32_t expected_gate = command_name_hash(name);
    if (gate != 0 && static_cast<uint32_t>(gate) != expected_gate) {
        error = "the command node carries a different name hash";
        return false;
    }
    std::memcpy(node + 0x24, &expected_gate, 4);

    uint64_t old_head = 0;
    std::memcpy(&old_head, head_slot, 8);

    // Already registered -> nothing to do.
    if (old_head == node_va) return true;

    if (old_head == 0) {
        error = "the console command list is empty";
        return false;
    }

    // An empty list: the head points at the end marker. The node is linked
    // in front of the marker - the dispatcher stops there as well.
    if (old_head == list.sentinel_va) {
        uint64_t next = old_head;
        std::memcpy(node + 0x00, &next, 8);
        std::memcpy(head_slot, &node_va, 8);
        return true;
    }

    // The head has to be a command node: a writable address whose name field
    // points to a readable string.
    uint64_t head_name = 0;
    const uint8_t* head = reader.at(old_head);
    if (!head) {
        error = "the current head of the list is not readable";
        return false;
    }
    std::memcpy(&head_name, head + 0x10, 8);
    if (!looks_like_string(reader, head_name)) {
        error = "the current head of the list is not a command node";
        return false;
    }

    // The node may already sit somewhere in the list (the game rebuilds the
    // command table while it loads - the registration is then lost and has to
    // be repeated). Linking it a second time would create a cycle, so the
    // list is walked first.
    {
        uint64_t cursor = old_head;
        for (int step = 0; step < 4096; ++step) {
            if (cursor == node_va) return true;  // already in the list
            if (cursor == 0 || cursor == list.sentinel_va) break;
            const uint8_t* current = reader.at(cursor);
            if (!current) break;
            uint64_t next = 0;
            std::memcpy(&next, current + 0x00, 8);
            cursor = next;
        }
    }

    // Link the node in front of the old head.
    uint64_t next = old_head;
    std::memcpy(node + 0x00, &next, 8);
    std::memcpy(head_slot, &node_va, 8);
    return true;
}

/// Describes the console command list (diagnostics).
///
/// The list is walked from the head pointer the dispatcher uses and the first
/// few command names are listed. That shows whether the registration really
/// reached the list the dispatcher walks.
inline std::string describe_list(const ImageReader& reader, const ConsoleList& list, int max_nodes = 6) {
    std::string out = "head global " + to_hex(list.head_va) + " = ";
    const uint8_t* head_slot = reader.at(list.head_va);
    if (!head_slot) return out + "<okunamadi>";
    uint64_t cursor = 0;
    std::memcpy(&cursor, head_slot, 8);
    out += to_hex(cursor);

    uint64_t sentinel = 0;
    const uint8_t* sentinel_bytes = reader.at(list.sentinel_va);
    if (sentinel_bytes) {
        std::memcpy(&sentinel, sentinel_bytes + 0x08, 8);
        out += ", sentinel " + to_hex(list.sentinel_va) + " back=" + to_hex(sentinel);
    }

    for (int i = 0; i < max_nodes; ++i) {
        if (cursor == 0 || cursor == list.sentinel_va) break;
        const uint8_t* node = reader.at(cursor);
        if (!node) { out += " | <okunamayan dugum>"; break; }
        uint64_t next = 0;
        int32_t gate = 0;
        uint8_t flag = 0;
        std::memcpy(&next, node + 0x00, 8);
        std::memcpy(&gate, node + 0x24, 4);
        std::memcpy(&flag, node + 0x28, 1);
        out += " | " + node_name(reader, cursor) + " @" + to_hex(cursor) +
               " gate=" + std::to_string(gate) + " flag=" + std::to_string(static_cast<int>(flag));
        cursor = next;
    }
    return out;
}

} // namespace cheat
} // namespace TruckRoad
