#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

/// ─────────────────────────────────────────────────────────────────────────────
///  SII sanitiser - makes an untrusted vehicle definition safe for the game.
///
///  The definition of a remote vehicle arrives over the network and is written
///  into the game's own vehicle loading path (a mod folder in the game root),
///  so the ENGINE parses it. That makes the text a security relevant input:
///  a hostile player could otherwise ship a file that breaks the game of
///  every client that receives it.
///
///  This sanitiser therefore:
///    * rejects anything that is not a plain SII unit,
///    * rejects control characters and NUL bytes,
///    * rejects external-file directives (`@include`, `include`, `external`,
///      `file `) outside quoted strings,
///    * parses multi-block vehicle/trailer SII exports (keeping `vehicle`,
///      `trailer`, `vehicle_accessory`, `vehicle_wheel_accessory`,
///      `vehicle_paint_job_accessory`, `vehicle_addon_accessory`,
///      `vehicle_cargo_accessory`, and `slave_trailer` chains) up to a hard
///      block-count cap, while rejecting unallowlisted unit types,
///    * renames the root block to a safe, unique identifier when needed,
///    * provides parallel `slot_name[]`/`slot_hookup[]` pair compaction and
///      `accessories[]` re-indexing for 4-tier DLC fallback stripping,
///    * and limits the size of the result.
///
///  The file is free of any platform dependency so that it can be unit tested
///  standalone:
///
///      g++ -std=c++17 -I client/include -o test.exe tools/test_sii_sanitize.cpp
/// ─────────────────────────────────────────────────────────────────────────────

namespace TruckRoad {

/// A single top-level unit block inside a `SiiNunit { ... }` file.
struct SiiBlock {
    std::string type;   ///< e.g. "vehicle", "trailer", "vehicle_addon_accessory"
    std::string name;   ///< e.g. "trump_42_truck", ".fallback.trailer.tchassis"
    std::string body;   ///< raw text inside `{ ... }`
};

/// The result of the sanitisation.
struct SiiDefinition {
    bool ok = false;                ///< true when the definition can be written
    std::string text;               ///< the sanitised definition
    std::string block_type;         ///< root block kind ("vehicle" / "trailer")
    std::string block_name;         ///< safe name of the root block
    std::vector<SiiBlock> blocks;   ///< all validated blocks in order
    std::string reason;             ///< why the input was rejected
};

namespace sii {

constexpr size_t kMaxSiiBlocks = 256u;

/// True for a byte that may appear inside a SII file.
inline bool is_allowed_byte(unsigned char c) {
    if (c == '\t' || c == '\n' || c == '\r') return true;
    if (c < 0x20) return false;       // control characters
    if (c == 0x7F) return false;      // delete
    return true;
}

/// True when the character may be part of a definition name.
inline bool is_name_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '.';
}

/// True when the text is a safe definition name (and not empty).
inline bool is_safe_name(const std::string& name) {
    if (name.empty() || name.size() > 64) return false;
    if (name.find("..") != std::string::npos) return false;
    for (char c : name) {
        if (!is_name_char(c)) return false;
    }
    return true;
}

/// True when the block type is permitted inside a vehicle/trailer export SII.
inline bool is_allowed_block_type(const std::string& block_type) {
    static const char* const kAllowed[] = {
        "vehicle",
        "trailer",
        "vehicle_accessory",
        "vehicle_wheel_accessory",
        "vehicle_paint_job_accessory",
        "vehicle_addon_accessory",
        "vehicle_cargo_accessory",
        "vehicle_sound_accessory",
        "vehicle_drv_plate_accessory",
        "accessory_chassis_data",
        "accessory_trailer_body_data",
        "accessory_cargo_data",
        "accessory_paint_job_data",
        "accessory_wheel_data",
        "accessory_cabin_data",
        "trailer_def",
    };
    for (const char* allowed : kAllowed) {
        if (block_type == allowed) return true;
    }
    return false;
}

/// Returns a lowercased copy of `text` with quoted string contents blanked out
/// (replaced by spaces) so directive checks never trigger false positives on
/// quoted vehicle/accessory paths or display names.
inline std::string strip_quoted_strings_lower(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    bool in_string = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (in_string) {
            if (c == '\\' && i + 1 < text.size()) {
                out.push_back(' ');
                out.push_back(' ');
                ++i;
                continue;
            }
            if (c == '"') {
                in_string = false;
                out.push_back('"');
            } else {
                out.push_back(' ');
            }
            continue;
        }
        if (c == '"') {
            in_string = true;
            out.push_back('"');
            continue;
        }
        out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c);
    }
    return out;
}

/// True when the text contains a directive that loads an external file
/// (`@include`, `include`, `external`, or `file `) OUTSIDE quoted strings.
inline bool has_external_directive(const std::string& text) {
    const std::string unquoted = strip_quoted_strings_lower(text);
    static const char* const kForbidden[] = { "@include", "include", "external", "file " };
    for (const char* needle : kForbidden) {
        if (unquoted.find(needle) != std::string::npos) return true;
    }
    return false;
}

/// True when `SiiNunit` appears outside quoted strings (nested unit smuggling).
inline bool has_nested_unit_outside_quotes(const std::string& text) {
    const std::string unquoted = strip_quoted_strings_lower(text);
    return unquoted.find("siinunit") != std::string::npos;
}

/// Finds the end of the block that starts at `open` (the index of the '{').
/// The scan is string aware, so a brace inside a quoted text does not end the
/// block. Returns std::string::npos when the block is not closed.
inline size_t find_block_end(const std::string& text, size_t open) {
    if (open >= text.size() || text[open] != '{') return std::string::npos;

    int depth = 0;
    bool in_string = false;
    for (size_t i = open; i < text.size(); ++i) {
        const char c = text[i];
        if (in_string) {
            if (c == '\\') { ++i; continue; }   // escaped character
            if (c == '"') in_string = false;
            continue;
        }
        if (c == '"') { in_string = true; continue; }
        if (c == '{') { ++depth; continue; }
        if (c == '}') {
            --depth;
            if (depth == 0) return i;
        }
    }
    return std::string::npos;
}

/// Skips white space AND `#` / `//` line comments in SII text.
inline size_t skip_space(const std::string& text, size_t pos) {
    while (pos < text.size()) {
        const char c = text[pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            ++pos;
            continue;
        }
        if (c == '#' || (c == '/' && pos + 1 < text.size() && text[pos + 1] == '/')) {
            while (pos < text.size() && text[pos] != '\n') ++pos;
            continue;
        }
        break;
    }
    return pos;
}

/// Reads an identifier (a letter, a digit, '_' or '.') at the given position.
inline std::string read_identifier(const std::string& text, size_t& pos) {
    const size_t start = pos;
    while (pos < text.size() && is_name_char(text[pos])) ++pos;
    return text.substr(start, pos - start);
}

/// Reads a definition path at the given position.
///
/// The name of a block IS the definition path of the vehicle
/// ("/def/vehicle/trailer/curtain_sider/krone/krone.profiliner"), so the
/// slashes have to be part of the name.
inline std::string read_path(const std::string& text, size_t& pos) {
    const size_t start = pos;
    while (pos < text.size()) {
        const char c = text[pos];
        if (c == '/' || c == '_' || c == '.' || c == '-') { ++pos; continue; }
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
            ++pos;
            continue;
        }
        break;
    }
    return text.substr(start, pos - start);
}

inline std::string trim_ascii(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) {
        --end;
    }
    return s.substr(start, end - start);
}

inline std::string unquote_ascii(const std::string& s) {
    std::string t = trim_ascii(s);
    if (t.size() >= 2 && t.front() == '"' && t.back() == '"') {
        return t.substr(1, t.size() - 2);
    }
    return t;
}

} // namespace sii

/// True when the text may be used as a definition path.
inline bool is_safe_path(const std::string& path) {
    if (path.empty() || path.size() > 256) return false;
    for (char c : path) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '.' ||
                        c == '/' || c == '-';
        if (!ok) return false;
    }
    // No ".." may walk out of the tree.
    return path.find("..") == std::string::npos;
}

/// True when `name` is safe as a non-root SII unit name (`.fallback.tchassis`,
/// `_nameless.1234.5678`, `trailer_def.scs...`, or `/def/vehicle/...`).
inline bool is_safe_unit_name(const std::string& name) {
    if (name.empty() || name.size() > 192) return false;
    if (name.find("..") != std::string::npos) return false;
    if (name.compare(0, 13, "/def/vehicle/") == 0) return is_safe_path(name);
    for (char c : name) {
        if (!sii::is_name_char(c)) return false;
    }
    return true;
}

/// The block name IS the definition path of the vehicle - the engine loads
/// exactly that path. It is therefore kept, but only when it is a real
/// vehicle path; anything else is replaced by the given (safe) name.
inline std::string choose_block_name(const std::string& original_name,
                                     const std::string& new_name) {
    if (original_name.compare(0, 13, "/def/vehicle/") == 0 && is_safe_path(original_name)) {
        return original_name;
    }
    if (!new_name.empty() && sii::is_safe_name(new_name)) return new_name;
    return std::string();
}

/// Serialises a validated block list back into canonical `SiiNunit` text.
inline std::string serialize_sii_blocks(const std::vector<SiiBlock>& blocks) {
    std::string text = "SiiNunit\n{\n";
    for (const SiiBlock& b : blocks) {
        text += "\t";
        text += b.type;
        text += " : ";
        text += b.name;
        text += " {\n";
        text += b.body;
        if (!b.body.empty() && b.body.back() != '\n') {
            text.push_back('\n');
        }
        text += "\t}\n";
    }
    text += "}\n";
    return text;
}

/// Replaces every occurrence of `from` in `text` with `to`.
inline size_t replace_all_occurrences(std::string& text,
                                      const std::string& from,
                                      const std::string& to) {
    if (from.empty() || from == to) return 0;
    size_t count = 0;
    size_t pos = 0;
    while ((pos = text.find(from, pos)) != std::string::npos) {
        text.replace(pos, from.size(), to);
        pos += to.size();
        ++count;
    }
    return count;
}

/// Extracts the first `data_path: "..."` value from a block body, or empty.
inline std::string extract_sii_data_path(const std::string& body) {
    std::istringstream iss(body);
    std::string line;
    while (std::getline(iss, line)) {
        const std::string t = sii::trim_ascii(line);
        if (t.compare(0, 10, "data_path:") == 0) {
            return sii::unquote_ascii(t.substr(10));
        }
    }
    return std::string();
}

/// Extracts `trailer_definition: <token>` from a block body, or empty.
inline std::string extract_sii_trailer_definition(const std::string& body) {
    std::istringstream iss(body);
    std::string line;
    while (std::getline(iss, line)) {
        const std::string t = sii::trim_ascii(line);
        if (t.compare(0, 19, "trailer_definition:") == 0) {
            std::string val = sii::unquote_ascii(t.substr(19));
            const size_t sp = val.find_first_of(" \t#");
            if (sp != std::string::npos) val.resize(sp);
            return val;
        }
    }
    return std::string();
}

/// Sanitises an untrusted .sii definition (supporting multi-block vehicle and
/// trailer exports with accessory, wheel, paint, cargo, and `slave_trailer`
/// blocks).
///
/// `new_name` is the name the root block gets when its own name is not a usable
/// vehicle path (the caller decides that name, e.g. "trump_42_trailer").
inline SiiDefinition sanitize_sii_definition(const std::string& input,
                                             const std::string& new_name,
                                             size_t max_bytes = 256u * 1024u) {
    SiiDefinition out;

    if (input.empty()) {
        out.reason = "empty definition";
        return out;
    }
    if (input.size() > max_bytes) {
        out.reason = "definition too large";
        return out;
    }

    // 1) Only printable characters (plus tab / newline) may appear.
    for (unsigned char c : input) {
        if (!sii::is_allowed_byte(c)) {
            out.reason = "control character in the definition";
            return out;
        }
    }

    // 2) The file must be a SII unit.
    constexpr const char kUnitHeader[] = "SiiNunit";
    constexpr size_t kUnitHeaderLength = sizeof(kUnitHeader) - 1;   // 8 characters
    const size_t header = input.find(kUnitHeader);
    if (header == std::string::npos || header > 64) {
        out.reason = "not a SiiNunit file";
        return out;
    }

    // 3) The root block of the unit.
    size_t pos = sii::skip_space(input, header + kUnitHeaderLength);
    if (pos >= input.size() || input[pos] != '{') {
        out.reason = "malformed unit header";
        return out;
    }
    const size_t root_end = sii::find_block_end(input, pos);
    if (root_end == std::string::npos) {
        out.reason = "unterminated unit";
        return out;
    }

    // Reject trailing `SiiNunit` smuggled after the root closing brace.
    const std::string trailing = input.substr(root_end + 1);
    if (sii::has_nested_unit_outside_quotes(trailing) || sii::has_external_directive(trailing)) {
        out.reason = "nested unit";
        return out;
    }

    // 4) Parse every block inside `{ ... }` up to `kMaxSiiBlocks`.
    pos = sii::skip_space(input, pos + 1);
    std::vector<SiiBlock> blocks;
    while (pos < root_end) {
        if (blocks.size() >= sii::kMaxSiiBlocks) {
            out.reason = "too many blocks";
            return out;
        }

        const std::string btype = sii::read_identifier(input, pos);
        if (btype.empty()) {
            out.reason = "no block type";
            return out;
        }
        if (btype == "SiiNunit") {
            out.reason = "nested unit";
            return out;
        }
        if (!sii::is_allowed_block_type(btype)) {
            out.reason = "disallowed block type: " + btype;
            return out;
        }

        pos = sii::skip_space(input, pos);
        if (pos >= root_end || input[pos] != ':') {
            out.reason = "malformed block header";
            return out;
        }
        pos = sii::skip_space(input, pos + 1);
        const std::string original_name = sii::read_path(input, pos);
        if (original_name.empty()) {
            out.reason = "no block name";
            return out;
        }
        pos = sii::skip_space(input, pos);
        if (pos >= root_end || input[pos] != '{') {
            out.reason = "malformed block";
            return out;
        }
        const size_t block_end = sii::find_block_end(input, pos);
        if (block_end == std::string::npos) {
            out.reason = "unterminated block";
            return out;
        }
        if (block_end > root_end) {
            out.reason = "block outside the unit";
            return out;
        }

        const std::string content = input.substr(pos + 1, block_end - pos - 1);

        // 5) No external directives or nested SiiNunit outside quotes.
        if (sii::has_external_directive(content)) {
            out.reason = "external directive";
            return out;
        }
        if (sii::has_nested_unit_outside_quotes(content)) {
            out.reason = "nested unit";
            return out;
        }

        std::string safe_name;
        if (blocks.empty()) {
            safe_name = choose_block_name(original_name, new_name);
        } else if (is_safe_unit_name(original_name)) {
            safe_name = original_name;
        }
        if (safe_name.empty()) {
            out.reason = "unsafe block name";
            return out;
        }

        blocks.push_back(SiiBlock{ btype, safe_name, content });
        pos = sii::skip_space(input, block_end + 1);
    }

    if (blocks.empty()) {
        out.reason = "no blocks in unit";
        return out;
    }

    // 6) Rebuild canonical SiiNunit text.
    const std::string text = serialize_sii_blocks(blocks);
    if (text.size() > max_bytes) {
        out.reason = "definition too large after sanitisation";
        return out;
    }

    out.ok = true;
    out.text = text;
    out.block_type = blocks[0].type;
    out.block_name = blocks[0].name;
    out.blocks = std::move(blocks);
    return out;
}

/// Prunes paired `slot_name[i]` / `slot_hookup[i]` entries inside a
/// `vehicle_addon_accessory` block whenever `keep_hookup(hookup_token)` returns
/// false. Enforces strict equal lengths (`slot_name.size() == slot_hookup.size()`),
/// compacts surviving indices to contiguous `0..M-1`, and updates both
/// `slot_name: M` and `slot_hookup: M` count headers.
///
/// Returns the number of pruned pairs.
template <typename KeepPredicate>
inline size_t prune_slot_hookup_pairs(SiiBlock& block, KeepPredicate keep_hookup) {
    std::vector<std::string> other_lines;
    std::vector<std::string> slot_names;
    std::vector<std::string> slot_hookups;
    bool had_slot_fields = false;

    std::istringstream iss(block.body);
    std::string raw_line;
    while (std::getline(iss, raw_line)) {
        const std::string t = sii::trim_ascii(raw_line);
        if (t.compare(0, 10, "slot_name:") == 0) {
            had_slot_fields = true;
            continue;
        }
        if (t.compare(0, 12, "slot_hookup:") == 0) {
            had_slot_fields = true;
            continue;
        }
        if (t.compare(0, 10, "slot_name[") == 0) {
            const size_t colon = t.find(':');
            if (colon != std::string::npos) {
                had_slot_fields = true;
                slot_names.push_back(sii::unquote_ascii(t.substr(colon + 1)));
                continue;
            }
        }
        if (t.compare(0, 12, "slot_hookup[") == 0) {
            const size_t colon = t.find(':');
            if (colon != std::string::npos) {
                had_slot_fields = true;
                slot_hookups.push_back(sii::unquote_ascii(t.substr(colon + 1)));
                continue;
            }
        }
        other_lines.push_back(raw_line);
    }

    if (!had_slot_fields) return 0;

    const size_t pair_count = (slot_names.size() < slot_hookups.size())
                                  ? slot_names.size()
                                  : slot_hookups.size();
    const size_t mismatch_dropped =
        (slot_names.size() > slot_hookups.size())
            ? (slot_names.size() - slot_hookups.size())
            : (slot_hookups.size() - slot_names.size());

    std::vector<std::pair<std::string, std::string>> kept;
    kept.reserve(pair_count);
    size_t pruned = mismatch_dropped;

    for (size_t i = 0; i < pair_count; ++i) {
        if (keep_hookup(slot_hookups[i])) {
            kept.emplace_back(slot_names[i], slot_hookups[i]);
        } else {
            ++pruned;
        }
    }

    std::ostringstream oss;
    oss << "\t\tslot_name: " << kept.size() << "\n";
    for (size_t i = 0; i < kept.size(); ++i) {
        oss << "\t\tslot_name[" << i << "]: \"" << kept[i].first << "\"\n";
    }
    oss << "\t\tslot_hookup: " << kept.size() << "\n";
    for (size_t i = 0; i < kept.size(); ++i) {
        oss << "\t\tslot_hookup[" << i << "]: \"" << kept[i].second << "\"\n";
    }
    for (const std::string& line : other_lines) {
        if (!sii::trim_ascii(line).empty()) {
            oss << line << "\n";
        }
    }
    block.body = oss.str();
    return pruned;
}

/// Drops Tier 4 cosmetic accessory blocks named in `removed_unit_names` and
/// re-indexes `accessories: N` / `accessories[k]:` (or `accessories[]:`) on all
/// parent `vehicle` / `trailer` blocks while keeping `slave_trailer` chains intact.
///
/// Returns the number of blocks removed.
inline size_t remove_accessory_blocks_and_reindex(
    std::vector<SiiBlock>& blocks,
    const std::unordered_set<std::string>& removed_unit_names) {
    if (removed_unit_names.empty() || blocks.empty()) return 0;

    std::vector<SiiBlock> kept_blocks;
    kept_blocks.reserve(blocks.size());
    size_t removed_count = 0;

    for (size_t idx = 0; idx < blocks.size(); ++idx) {
        const SiiBlock& b = blocks[idx];
        // Never remove root block or any vehicle/trailer chain member.
        const bool protected_block =
            (idx == 0) || (b.type == "vehicle") || (b.type == "trailer");
        if (!protected_block && removed_unit_names.count(b.name) > 0) {
            ++removed_count;
            continue;
        }
        kept_blocks.push_back(b);
    }

    // Re-index `accessories` arrays inside every vehicle/trailer block.
    for (SiiBlock& b : kept_blocks) {
        if (b.type != "vehicle" && b.type != "trailer") continue;

        std::vector<std::string> other_lines;
        std::vector<std::string> kept_accs;
        bool had_indexed_count = false;
        bool had_unindexed_acc = false;
        bool had_any_acc = false;

        std::istringstream iss(b.body);
        std::string raw_line;
        while (std::getline(iss, raw_line)) {
            const std::string t = sii::trim_ascii(raw_line);
            if (t.compare(0, 12, "accessories:") == 0) {
                had_indexed_count = true;
                had_any_acc = true;
                continue;
            }
            if (t.compare(0, 12, "accessories[") == 0) {
                const size_t colon = t.find(':');
                if (colon != std::string::npos) {
                    had_any_acc = true;
                    if (t.compare(0, 14, "accessories[]:") == 0) {
                        had_unindexed_acc = true;
                    }
                    std::string unit_ref = sii::trim_ascii(t.substr(colon + 1));
                    const size_t sp = unit_ref.find_first_of(" \t#");
                    if (sp != std::string::npos) unit_ref.resize(sp);
                    if (removed_unit_names.count(unit_ref) == 0) {
                        kept_accs.push_back(unit_ref);
                    }
                    continue;
                }
            }
            other_lines.push_back(raw_line);
        }

        if (!had_any_acc) continue;

        std::ostringstream oss;
        for (const std::string& line : other_lines) {
            if (!sii::trim_ascii(line).empty()) {
                oss << line << "\n";
            }
        }
        if (had_indexed_count || !had_unindexed_acc) {
            oss << "\t\taccessories: " << kept_accs.size() << "\n";
            for (size_t i = 0; i < kept_accs.size(); ++i) {
                oss << "\t\taccessories[" << i << "]: " << kept_accs[i] << "\n";
            }
        } else {
            for (const std::string& ref : kept_accs) {
                oss << "\t\taccessories[]: " << ref << "\n";
            }
        }
        b.body = oss.str();
    }

    blocks.swap(kept_blocks);
    return removed_count;
}

/// Collects every definition path ("/def/...") of a definition.
///
/// The paths are the assets the game has to load. When one of them is not
/// installed locally the game CRASHES as soon as it loads the definition -
/// which is exactly what happens on a multiplayer client that does not own
/// the DLC of the other driver. The paths are therefore checked before a
/// definition is handed to the engine.
inline std::vector<std::string> collect_definition_paths(const std::string& text) {
    std::vector<std::string> paths;
    size_t pos = 0;
    while (pos < text.size()) {
        const size_t start = text.find('"', pos);
        if (start == std::string::npos) break;
        const size_t end = text.find('"', start + 1);
        if (end == std::string::npos) break;
        const std::string token = text.substr(start + 1, end - start - 1);
        pos = end + 1;
        if (token.size() > 5 && token.compare(0, 5, "/def/") == 0) {
            bool known = false;
            for (const std::string& existing : paths) {
                if (existing == token) { known = true; break; }
            }
            if (!known) paths.push_back(token);
        }
    }
    return paths;
}

} // namespace TruckRoad
