// Verifies that the console-command dispatcher signature used by the client really
// resolves inside a game image.
//
// The client locates the console dispatcher with a byte-pattern scan at runtime
// (several signatures, only a unique match is accepted). This tool runs the same
// scan over a game executable and prints the resolved RVA, so the pattern can be
// validated without launching the game.
//
//   usage: verify_exec_pattern <path to eurotrucks2.exe | amtrucks.exe>
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "../client/include/dynamic_scanner.hpp"

using namespace TruckRoad;

namespace {

// The signatures the client tries, most specific first (see
// client/src/console_command.cpp).
const char* kExecCmdPatterns[] = {
    "48 89 4C 24 08 55 41 54 41 55 48 8D AC 24 00 F4 FF FF 48 81 EC 00 0D 00 00",
    "48 89 4C 24 08 55 41 54 41 55 48 8D AC 24 00 F4 FF FF",
    "48 89 4C 24 08 55 41 54 41 55 48 8D AC 24",
    "48 89 4C 24 08 55 41 54 41 55",
};

// Known RVAs (informational only - a different build simply reports a new RVA).
struct KnownRva {
    const char* name;
    uint64_t rva;
};
const KnownRva kKnownRvas[] = {
    { "ETS2 1.62.1.0s", 0x1E7F80 },
    { "ATS  1.62.x",    0x1E7BD0 },
};

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: verify_exec_pattern <path to eurotrucks2.exe | amtrucks.exe>\n");
        return 1;
    }

    HANDLE file = CreateFileA(argv[1], GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        std::printf("cannot open %s (error %lu)\n", argv[1], GetLastError());
        return 1;
    }

    LARGE_INTEGER file_size{};
    GetFileSizeEx(file, &file_size);

    std::vector<uint8_t> data((size_t)file_size.QuadPart);
    DWORD read = 0;
    if (!ReadFile(file, data.data(), (DWORD)data.size(), &read, nullptr)) {
        std::printf("read failed\n");
        CloseHandle(file);
        return 1;
    }
    CloseHandle(file);

    // The PE image base is 0x140000000 for both games; the dispatcher RVA is
    // therefore the offset inside the file plus the section RVA. The .text
    // section starts at file offset 0x400 / RVA 0x1000 in both builds, but the
    // file offset is derived from the PE headers to stay correct for updates.
    uint32_t text_raw = 0;
    uint32_t text_rva = 0;
    uint32_t text_size = 0;
    {
        uint32_t pe_off = *(uint32_t*)&data[0x3C];
        uint16_t num_sections = *(uint16_t*)&data[pe_off + 6];
        uint16_t opt_size = *(uint16_t*)&data[pe_off + 20];
        uint32_t sec_off = pe_off + 24 + opt_size;
        for (uint16_t i = 0; i < num_sections; ++i) {
            const uint8_t* s = &data[sec_off + i * 40];
            if (memcmp(s, ".text", 5) == 0) {
                text_rva = *(uint32_t*)&s[12];
                text_size = *(uint32_t*)&s[16];
                text_raw = *(uint32_t*)&s[20];
                break;
            }
        }
    }
    if (text_size == 0) {
        std::printf("could not locate the .text section\n");
        return 1;
    }

    std::printf("%s\n  .text raw=0x%X rva=0x%X size=0x%X\n", argv[1], text_raw, text_rva, text_size);

    int failures = 0;
    for (const char* pattern : kExecCmdPatterns) {
        std::vector<uint8_t> pattern_bytes;
        std::string mask;
        if (!Scanner::ParseIdaPattern(pattern, pattern_bytes, mask)) {
            std::printf("  pattern could not be parsed\n");
            ++failures;
            continue;
        }

        const uint8_t* base = data.data() + text_raw;
        int matches = 0;
        uintptr_t first = 0;
        for (size_t i = 0; i + pattern_bytes.size() <= text_size; ++i) {
            bool ok = true;
            for (size_t j = 0; j < pattern_bytes.size(); ++j) {
                if (mask[j] == 'x' && base[i + j] != pattern_bytes[j]) { ok = false; break; }
            }
            if (ok) {
                ++matches;
                if (matches == 1) first = (uintptr_t)(base + i);
                if (matches > 1) break;
            }
        }

        if (matches == 1) {
            uint64_t rva = (first - reinterpret_cast<uintptr_t>(base)) + text_rva;
            std::printf("  [UNIQUE] RVA 0x%llX  <- %s\n", rva, pattern);
            for (const auto& known : kKnownRvas) {
                if (known.rva == rva) {
                    std::printf("           (known build: %s)\n", known.name);
                }
            }
            return 0;
        }
        std::printf("  [SKIP]   %d matches (pattern '%s')\n", matches, pattern);
    }

    std::printf("RESULT: NO UNIQUE MATCH - the console dispatcher signature needs an update\n");
    return 2;
}
