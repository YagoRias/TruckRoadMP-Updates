#pragma once

/// ─────────────────────────────────────────────────────────────────────────────
///  The cheat bridge - reaches the console commands the retail game hides.
///
///  ETS2 / ATS contain the developer's "cheat" command family in the binary
///  (`export_truck`, `export_trailer`, `load_truck`, `load_bus`, `teleport`,
///  `repair`, ...) - but the family is NOT registered in the console command
///  table of the retail game, so `cheat export_truck` used to be answered
///  with "unknown command".
///
///  The cheat node itself however IS in the game's command data: its name
///  pointer ("cheat") and its handler sit in a 0x30 stride node table. The
///  handler takes the command holder in RCX and hands it to the sub command
///  dispatcher, which parses the rest of the line ("export_truck ...") and
///  runs the matching sub handler.
///
///  So the family is reachable in two ways:
///    * this file finds the node at runtime (the scan is verified against the
///      real game binary - see tools/test_cheat_bridge.cpp), and
///    * client/include/console_registry.hpp LINKS that node into the console
///      command list, so the game itself builds the holder and runs the
///      family. That is the safe path: no hand made holder, no crash.
///
///  Everything in this header is free of any platform dependency, so the
///  scanner can be unit tested standalone:
///
///      g++ -std=c++17 -I client/include -o test.exe tools/test_cheat_bridge.cpp
/// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace TruckRoad {
namespace cheat {

/// A section of the PE image.
struct PeRegion {
    uint64_t va = 0;         ///< the virtual address of the section
    uint64_t raw = 0;        ///< the offset of the section in the file
    uint64_t size = 0;       ///< the virtual size of the section
    uint64_t raw_size = 0;   ///< the size of the section in the file
    bool writable = false;   ///< ".data" and friends
    bool executable = false; ///< ".text"
};

/// Reads the section table of a PE image. The buffer may be the file on disk
/// or the loaded image in memory - the section table is the same in both.
inline bool parse_pe_regions(const uint8_t* data, size_t size, uint64_t& image_base,
                             std::vector<PeRegion>& out) {
    out.clear();
    if (!data || size < 0x40) return false;

    // The PE header offset lives in the DOS header.
    uint32_t pe_offset = 0;
    std::memcpy(&pe_offset, data + 0x3C, 4);
    if (pe_offset + 0x18 + 0x60 > size) return false;
    if (std::memcmp(data + pe_offset, "PE\0\0", 4) != 0) return false;

    const uint8_t* coff = data + pe_offset + 4;
    const uint16_t section_count = static_cast<uint16_t>(coff[2] | (coff[3] << 8));
    const uint16_t optional_size = static_cast<uint16_t>(coff[16] | (coff[17] << 8));

    const uint8_t* opt = coff + 20;
    const uint16_t magic = static_cast<uint16_t>(opt[0] | (opt[1] << 8));
    uint64_t base = 0;
    if (magic == 0x20B) {                       // PE32+
        std::memcpy(&base, opt + 24, 8);
    } else if (magic == 0x10B) {                // PE32
        uint32_t base32 = 0;
        std::memcpy(&base32, opt + 28, 4);
        base = base32;
    } else {
        return false;
    }
    image_base = base;

    const uint8_t* sections = opt + optional_size;
    for (uint16_t i = 0; i < section_count; ++i) {
        const uint8_t* s = sections + static_cast<size_t>(i) * 40;
        if (static_cast<size_t>(s - data) + 40 > size) break;

        uint32_t virtual_size = 0, virtual_address = 0, raw_size = 0, raw_pointer = 0, flags = 0;
        std::memcpy(&virtual_size, s + 8, 4);
        std::memcpy(&virtual_address, s + 12, 4);
        std::memcpy(&raw_size, s + 16, 4);
        std::memcpy(&raw_pointer, s + 20, 4);
        std::memcpy(&flags, s + 36, 4);

        PeRegion region;
        region.va = base + virtual_address;
        region.raw = raw_pointer;
        region.size = virtual_size ? virtual_size : raw_size;
        region.raw_size = raw_size;
        region.writable = (flags & 0x80000000u) != 0;
        region.executable = (flags & 0x20000000u) != 0;
        if (region.size == 0) continue;
        out.push_back(region);
    }
    return !out.empty();
}

/// Reads the bytes of a virtual address out of an image.
///
/// The reader hides the difference between a loaded module (a virtual address
/// is the base plus the offset) and a file on disk (a virtual address has to
/// be translated through the section table). That way ONE scan serves the
/// runtime and the test.
class ImageReader {
public:
    virtual ~ImageReader() = default;

    /// The bytes at a virtual address (nullptr when it is outside the image).
    virtual const uint8_t* at(uint64_t va) const = 0;

    /// A WRITABLE pointer to the bytes at a virtual address.
    ///
    /// The default implementation refuses every write - only a reader that
    /// knows the image is writable (the loaded game module, or a copy of the
    /// file in memory) returns a pointer here. The command list registration
    /// uses this to link a command node into the game's list.
    virtual uint8_t* write_at(uint64_t va) { (void)va; return nullptr; }

    /// The sections of the image.
    virtual const std::vector<PeRegion>& regions() const = 0;

    /// The number of bytes of a section that can really be read. In a file
    /// the virtual size can be bigger than the data on disk (the BSS padding),
    /// so the scan must not walk past the end of the file.
    virtual uint64_t usable_size(const PeRegion& region) const { return region.size; }

    /// The base and the end of the image.
    virtual uint64_t image_base() const = 0;
    virtual uint64_t image_end() const = 0;
};

/// The MSVC std::string layout that the game uses for the command holder.
struct GameString {
    const char* data;      ///< +0x00
    char        pad[8];    ///< +0x08  (the small string buffer of the object)
    uint64_t    size;      ///< +0x10
    uint64_t    capacity;  ///< +0x18
};
static_assert(sizeof(GameString) == 0x20, "unexpected GameString layout");

/// The result of the scan.
struct ScanResult {
    uintptr_t handler = 0;      ///< the address of the cheat handler (0 when not found)
    uint64_t  node_va = 0;      ///< the address of the node the handler belongs to
    uint32_t  candidates = 0;   ///< how many nodes named "cheat" were found
    std::string error;          ///< why the scan failed (empty on success)
};

/// Searches the image for a command node by its name.
///
/// The scan looks for the name in the read only sections, then for the
/// pointer to that name in the writable sections (the command nodes live
/// there). Every candidate is validated: the node has to carry the name and a
/// handler inside the image. The handler is only accepted when EXACTLY ONE
/// node was found - an ambiguous result disables the feature instead of
/// calling the wrong code.
inline ScanResult scan_command_node(const ImageReader& reader, const char* wanted_name) {
    ScanResult result;

    if (!wanted_name || !*wanted_name) {
        result.error = "no command name given";
        return result;
    }

    // 1) The name in the read only sections.
    const size_t name_length = std::strlen(wanted_name) + 1;   // with the terminating zero

    std::vector<uint64_t> name_vas;
    for (const PeRegion& region : reader.regions()) {
        if (region.writable) continue;
        const uint8_t* bytes = reader.at(region.va);
        if (!bytes) continue;
        const uint64_t limit = reader.usable_size(region);
        if (limit < name_length) continue;
        for (uint64_t offset = 0; offset + name_length <= limit; ++offset) {
            if (std::memcmp(bytes + offset, wanted_name, name_length) != 0) continue;
            const uint64_t va = region.va + offset;
            // A name that is not at the start of a string is not a command name.
            if (offset > 0 && bytes[offset - 1] != '\0') continue;
            bool known = false;
            for (uint64_t known_va : name_vas) {
                if (known_va == va) { known = true; break; }
            }
            if (!known) name_vas.push_back(va);
        }
    }

    if (name_vas.empty()) {
        result.error = std::string("the command name '") + wanted_name +
                       "' was not found in the image";
        return result;
    }

    // 2) The pointer to the name in the writable sections - the node holds it
    //    at offset 0x10, the handler at offset 0x18.
    constexpr uint64_t kNameOffset = 0x10;
    constexpr uint64_t kHandlerOffset = 0x18;

    std::vector<uint64_t> handlers;
    std::vector<uint64_t> nodes;

    for (const PeRegion& region : reader.regions()) {
        if (!region.writable) continue;
        const uint8_t* bytes = reader.at(region.va);
        if (!bytes) continue;
        const uint64_t limit = reader.usable_size(region);

        for (uint64_t offset = 0; offset + 8 <= limit; ++offset) {
            uint64_t pointer = 0;
            std::memcpy(&pointer, bytes + offset, 8);
            bool is_name = false;
            for (uint64_t va : name_vas) {
                if (pointer == va) { is_name = true; break; }
            }
            if (!is_name) continue;

            // The node starts 0x10 bytes before the name pointer.
            if (offset < kNameOffset) continue;
            const uint64_t node_va = region.va + offset - kNameOffset;

            const uint8_t* node = reader.at(node_va);
            if (!node) continue;

            uint64_t node_name = 0, handler = 0;
            std::memcpy(&node_name, node + kNameOffset, 8);
            std::memcpy(&handler, node + kHandlerOffset, 8);
            if (node_name != pointer) continue;
            if (handler == 0) continue;
            // The handler has to be code inside the image.
            if (handler < reader.image_base() || handler >= reader.image_end()) continue;

            bool known = false;
            for (uint64_t existing : nodes) {
                if (existing == node_va) { known = true; break; }
            }
            if (known) continue;
            nodes.push_back(node_va);

            bool handler_known = false;
            for (uint64_t existing : handlers) {
                if (existing == handler) { handler_known = true; break; }
            }
            if (!handler_known) handlers.push_back(handler);
        }
    }

    result.candidates = static_cast<uint32_t>(nodes.size());
    if (nodes.empty()) {
        result.error = std::string("no command node named '") + wanted_name + "' was found";
        return result;
    }
    if (handlers.size() != 1) {
        result.error = std::string("the '") + wanted_name + "' command is ambiguous (" +
                       std::to_string(handlers.size()) + " different handlers)";
        return result;
    }

    result.handler = static_cast<uintptr_t>(handlers[0]);
    result.node_va = nodes[0];
    return result;
}

/// Searches the image for the "cheat" command node.
///
/// The scan looks for the name "cheat" in the read only sections, then for the
/// pointer to that name in the writable sections (the command nodes live
/// there). Every candidate is validated: the node has to carry the name and a
/// handler inside the image. The handler is only accepted when EXACTLY ONE
/// node was found - an ambiguous result disables the feature instead of
/// calling the wrong code.
inline ScanResult scan_cheat_handler(const ImageReader& reader) {
    return scan_command_node(reader, "cheat");
}

/// A reader for a PE file on disk. Used by the test to verify the scan
/// against the real game binary without running the game.
class PeFileReader : public ImageReader {
public:
    PeFileReader() = default;

    /// Opens the file and reads its section table.
    bool open(const std::string& path) {
        std::FILE* file = std::fopen(path.c_str(), "rb");
        if (!file) return false;
        std::fseek(file, 0, SEEK_END);
        const long size = std::ftell(file);
        std::fseek(file, 0, SEEK_SET);
        if (size <= 0) { std::fclose(file); return false; }

        m_data.resize(static_cast<size_t>(size));
        const size_t read = std::fread(m_data.data(), 1, m_data.size(), file);
        std::fclose(file);
        if (read != m_data.size()) return false;

        uint64_t base = 0;
        if (!parse_pe_regions(m_data.data(), m_data.size(), base, m_regions)) return false;
        m_base = base;
        return true;
    }

    const uint8_t* at(uint64_t va) const override {
        for (const PeRegion& region : m_regions) {
            if (va < region.va || va >= region.va + region.size) continue;
            const uint64_t offset = region.raw + (va - region.va);
            if (offset >= m_data.size()) return nullptr;
            return m_data.data() + offset;
        }
        return nullptr;
    }

    /// The file is read into memory, so the bytes can be written as well. The
    /// test uses this to check the list registration without touching the
    /// game on disk.
    uint8_t* write_at(uint64_t va) override {
        for (const PeRegion& region : m_regions) {
            if (va < region.va || va >= region.va + region.size) continue;
            const uint64_t offset = region.raw + (va - region.va);
            if (offset >= m_data.size()) return nullptr;
            return m_data.data() + offset;
        }
        return nullptr;
    }

    /// In a file the virtual size can be bigger than the data on disk (the BSS
    /// padding), so only the raw part may be read.
    uint64_t usable_size(const PeRegion& region) const override {
        const uint64_t raw = region.raw_size ? region.raw_size : region.size;
        return raw < region.size ? raw : region.size;
    }

    const std::vector<PeRegion>& regions() const override { return m_regions; }
    uint64_t image_base() const override { return m_base; }

    uint64_t image_end() const override {
        uint64_t end = m_base;
        for (const PeRegion& region : m_regions) {
            const uint64_t region_end = region.va + region.size;
            if (region_end > end) end = region_end;
        }
        return end;
    }

private:
    std::vector<uint8_t> m_data;
    std::vector<PeRegion> m_regions;
    uint64_t m_base = 0;
};

} // namespace cheat
} // namespace TruckRoad
