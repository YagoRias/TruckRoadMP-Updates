#pragma once

/// ─────────────────────────────────────────────────────────────────────────────
///  A reader for the LOADED game module.
///
///  In memory a virtual address is the base of the module plus the offset, so
///  the lookup is a bounds check - and the section table is read out of the
///  image itself. That way the same scan works on the loaded game and on the
///  binary on disk (see cheat_bridge.hpp).
/// ─────────────────────────────────────────────────────────────────────────────

#include <windows.h>
#include <psapi.h>

#include <cstdint>

#include "cheat_bridge.hpp"

namespace TruckRoad {

class LoadedModuleReader : public cheat::ImageReader {
public:
    bool open(HMODULE module) {
        MODULEINFO info{};
        if (!GetModuleInformation(GetCurrentProcess(), module, &info, sizeof(info))) return false;
        m_base = reinterpret_cast<uintptr_t>(info.lpBaseOfDll);
        m_size = info.SizeOfImage;
        uint64_t image_base = 0;
        if (!cheat::parse_pe_regions(reinterpret_cast<const uint8_t*>(m_base), m_size,
                                     image_base, m_regions)) {
            return false;
        }
        return true;
    }

    /// Opens the game module (ETS2 or ATS).
    bool open_game() {
        HMODULE game = GetModuleHandleA("eurotrucks2.exe");
        if (!game) game = GetModuleHandleA("amtrucks.exe");
        if (!game) return false;
        return open(game);
    }

    const uint8_t* at(uint64_t va) const override {
        if (va < m_base || va >= m_base + m_size) return nullptr;
        return reinterpret_cast<const uint8_t*>(va);
    }

    /// The loaded image is writable in its data sections - that is where the
    /// console command list lives.
    uint8_t* write_at(uint64_t va) override {
        if (va < m_base || va >= m_base + m_size) return nullptr;
        return reinterpret_cast<uint8_t*>(va);
    }

    const std::vector<cheat::PeRegion>& regions() const override { return m_regions; }
    uint64_t image_base() const override { return m_base; }
    uint64_t image_end() const override { return m_base + m_size; }

private:
    std::vector<cheat::PeRegion> m_regions;
    uintptr_t m_base = 0;
    size_t m_size = 0;
};

} // namespace TruckRoad
