#pragma once

#include <windows.h>
#include <psapi.h>
#include <cstdint>
#include <vector>
#include <string>
#include <sstream>
#include <iomanip>
#include <iostream>

namespace TruckRoad {
namespace Scanner {

// Parse hex character to nibble
inline int HexCharToInt(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Convert IDA pattern (e.g. "48 8B 05 ? ? ? ? 48 85 C0" or "48 89 5C 24 ?? 57") into bytes and wildcard mask
inline bool ParseIdaPattern(const std::string& ida_pattern, std::vector<uint8_t>& out_bytes, std::string& out_mask) {
    out_bytes.clear();
    out_mask.clear();

    std::istringstream stream(ida_pattern);
    std::string token;

    while (stream >> token) {
        if (token == "?" || token == "??") {
            out_bytes.push_back(0);
            out_mask.push_back('?');
        } else if (token.length() == 2) {
            int h1 = HexCharToInt(token[0]);
            int h2 = HexCharToInt(token[1]);
            if (h1 >= 0 && h2 >= 0) {
                out_bytes.push_back(static_cast<uint8_t>((h1 << 4) | h2));
                out_mask.push_back('x');
            } else {
                return false;
            }
        } else if (token.length() == 1) {
            int h = HexCharToInt(token[0]);
            if (h >= 0) {
                out_bytes.push_back(static_cast<uint8_t>(h));
                out_mask.push_back('x');
            } else {
                return false;
            }
        } else {
            return false;
        }
    }

    return !out_bytes.empty() && out_bytes.size() == out_mask.size();
}

// Fast pattern scanner in memory range
inline uintptr_t FindPattern(uintptr_t base_address, size_t size, const uint8_t* pattern, const char* mask) {
    if (!base_address || size == 0 || !pattern || !mask) return 0;
    size_t pattern_len = strlen(mask);
    if (pattern_len == 0 || size < pattern_len) return 0;

    const uint8_t* scan_start = reinterpret_cast<const uint8_t*>(base_address);
    const size_t max_scan = size - pattern_len;

    for (size_t i = 0; i <= max_scan; ++i) {
        bool match = true;
        for (size_t j = 0; j < pattern_len; ++j) {
            if (mask[j] == 'x' && scan_start[i + j] != pattern[j]) {
                match = false;
                break;
            }
        }
        if (match) {
            return base_address + i;
        }
    }

    return 0;
}

// Scan entire loaded module by module handle (defaulting to main game executable)
inline uintptr_t FindPattern(HMODULE module, const char* ida_pattern) {
    if (!module) {
        module = GetModuleHandleA(nullptr);
    }
    if (!module || !ida_pattern) return 0;

    MODULEINFO mod_info{};
    if (!GetModuleInformation(GetCurrentProcess(), module, &mod_info, sizeof(mod_info))) {
        return 0;
    }

    std::vector<uint8_t> bytes;
    std::string mask;
    if (!ParseIdaPattern(ida_pattern, bytes, mask)) {
        return 0;
    }

    return FindPattern(reinterpret_cast<uintptr_t>(mod_info.lpBaseOfDll), mod_info.SizeOfImage, bytes.data(), mask.c_str());
}

// Resolve relative offset (RIP-relative addressing in x64: e.g. 48 8B 05 [disp32])
inline uintptr_t ResolveRelative(uintptr_t instruction_address, int offset_to_displacement, int instruction_size) {
    if (!instruction_address) return 0;
    int32_t disp = *reinterpret_cast<const int32_t*>(instruction_address + offset_to_displacement);
    return instruction_address + instruction_size + disp;
}

// Dynamic VTable method resolution
inline void* GetVTableFunction(void* instance, size_t index) {
    if (!instance) return nullptr;
    void** vtable = *reinterpret_cast<void***>(instance);
    if (!vtable) return nullptr;
    return vtable[index];
}

} // namespace Scanner
} // namespace TruckRoad
