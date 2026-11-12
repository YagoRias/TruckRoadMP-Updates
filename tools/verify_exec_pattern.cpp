// Verifies that the console-command dispatcher signature used by the client really
// resolves inside the game image.
//
// The client locates ETS2's console dispatcher with a byte-pattern scan at runtime.
// This tool runs the same scan over the game executable and prints the resolved
// RVA, so the pattern can be validated without launching the game.
//
//   usage: verify_exec_pattern <path to eurotrucks2.exe>
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "../client/include/dynamic_scanner.hpp"

using namespace TruckRoad;

namespace {

// Same signature the client uses (see client/src/console_command.cpp).
const char* kExecCmdPattern =
    "48 89 4C 24 08 55 41 54 41 55 48 8D AC 24 00 F4 FF FF 48 81 EC 00 0D 00 00";

// Expected RVA of ETS2's console command dispatcher.
constexpr uint64_t kExpectedRva = 0x1E7F80;

// .text of eurotrucks2.exe v1.62.1.0s (image base 0x140000000).
constexpr uint64_t kTextRawOffset = 0x400;
constexpr uint64_t kTextRva = 0x1000;
constexpr uint64_t kTextRawSize = 0x1DF0C00;

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: verify_exec_pattern <path to eurotrucks2.exe>\n");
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

    if (data.size() < kTextRawOffset + kTextRawSize) {
        std::printf("image is smaller than expected\n");
        return 1;
    }

    std::vector<uint8_t> pattern_bytes;
    std::string mask;
    if (!Scanner::ParseIdaPattern(kExecCmdPattern, pattern_bytes, mask)) {
        std::printf("pattern could not be parsed\n");
        return 1;
    }

    uintptr_t base = reinterpret_cast<uintptr_t>(data.data()) + kTextRawOffset;
    uintptr_t found = Scanner::FindPattern(base, kTextRawSize, pattern_bytes.data(), mask.c_str());

    if (!found) {
        std::printf("RESULT: NOT FOUND - the console dispatcher signature does not match\n");
        return 2;
    }

    uint64_t rva = (found - base) + kTextRva;
    std::printf("RESULT: found at RVA 0x%llX (expected 0x%llX) -> %s\n",
                rva, kExpectedRva, rva == kExpectedRva ? "MATCH" : "MISMATCH");
    return rva == kExpectedRva ? 0 : 3;
}
