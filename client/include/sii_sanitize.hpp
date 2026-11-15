#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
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
///    * rejects the directives that pull in an external file
///      (include / external / file),
///    * keeps only the FIRST block (a definition with a second block in it
///      would smuggle data past the checks above),
///    * renames the block to a safe, unique identifier,
///    * and limits the size of the result.
///
///  The file is free of any platform dependency so that it can be unit tested
///  standalone:
///
///      g++ -std=c++17 -I client/include -o test.exe tools/test_sii_sanitize.cpp
/// ─────────────────────────────────────────────────────────────────────────────

#include <cstddef>
#include <string>

namespace TruckRoad {

/// The result of the sanitisation.
struct SiiDefinition {
    bool ok = false;              ///< true when the definition can be written
    std::string text;             ///< the sanitised definition
    std::string block_type;       ///< "vehicle" / "trailer" (the block kind)
    std::string block_name;       ///< the (safe) name of the block
    std::string reason;           ///< why the input was rejected
};

namespace sii {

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
    for (char c : name) {
        if (!is_name_char(c)) return false;
    }
    return true;
}

/// True when the text contains a directive that loads an external file.
inline bool has_external_directive(const std::string& text) {
    static const char* const kForbidden[] = { "include", "external", "file " };
    std::string lower;
    lower.reserve(text.size());
    for (char c : text) {
        lower.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c);
    }
    for (const char* needle : kForbidden) {
        if (lower.find(needle) != std::string::npos) return true;
    }
    return false;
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

/// Skips the white space of a text.
inline size_t skip_space(const std::string& text, size_t pos) {
    while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' ||
                                  text[pos] == '\r' || text[pos] == '\n')) {
        ++pos;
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

} // namespace sii

/// Sanitises an untrusted .sii definition.
///
/// `new_name` is the name the block gets (e.g. "trump_42"); it must be a safe
/// identifier. When it is empty the original name is kept.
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

/// Sanitises an untrusted .sii definition.
///
/// `new_name` is the name the block gets when its own name is not a usable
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

    // 4) The first block inside the unit: "<type> : <name> { ... }".
    pos = sii::skip_space(input, pos + 1);
    const std::string block_type = sii::read_identifier(input, pos);
    if (block_type.empty()) {
        out.reason = "no block type";
        return out;
    }
    pos = sii::skip_space(input, pos);
    if (pos >= input.size() || input[pos] != ':') {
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
    if (pos >= input.size() || input[pos] != '{') {
        out.reason = "malformed block";
        return out;
    }
    const size_t block_end = sii::find_block_end(input, pos);
    if (block_end == std::string::npos) {
        out.reason = "unterminated block";
        return out;
    }
    // The block has to be INSIDE the unit - a block that reaches beyond it
    // would smuggle data past the checks.
    if (block_end > root_end) {
        out.reason = "block outside the unit";
        return out;
    }

    const std::string content = input.substr(pos + 1, block_end - pos - 1);

    // 5) The content may not pull in an external file and may not contain a
    //    second unit (that would smuggle data past the checks).
    if (sii::has_external_directive(content)) {
        out.reason = "external directive";
        return out;
    }
    if (content.find("SiiNunit") != std::string::npos) {
        out.reason = "nested unit";
        return out;
    }

    // 6) The name of the block: the original vehicle path is kept (the engine
    //    loads exactly that path), anything else is replaced by the given
    //    safe name.
    const std::string name = choose_block_name(original_name, new_name);
    if (name.empty()) {
        out.reason = "unsafe block name";
        return out;
    }

    // 7) Rebuild the file with the single, renamed block.
    std::string text = "SiiNunit\n{\n\t";
    text += block_type;
    text += " : ";
    text += name;
    text += " {\n";
    text += content;
    text += "\n\t}\n}\n";

    if (text.size() > max_bytes) {
        out.reason = "definition too large after sanitisation";
        return out;
    }

    out.ok = true;
    out.text = text;
    out.block_type = block_type;
    out.block_name = name;
    return out;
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
