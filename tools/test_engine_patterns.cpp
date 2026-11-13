// Verifies that every engine entry point used by the EngineProbe can be
// resolved inside a game binary.
//
// The resolution works through the engine's own (stable) MSVC mangled name
// strings: the string is located in the image, the code that references it is
// found through its RIP relative displacement and the surrounding function is
// located. A game update moves the code but keeps the strings, so the check
// stays valid across updates.
//
// Kullanim: test_engine_patterns.exe [path/to/eurotrucks2.exe]

#include "../client/include/engine_probe.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

const uint64_t kImageBase = 0x140000000;

struct Section {
    std::string name;
    uint32_t va = 0;
    uint32_t vsize = 0;
    uint32_t raw = 0;
    uint32_t rsize = 0;
};

std::vector<Section> ParseSections(const std::vector<uint8_t>& d) {
    const uint32_t pe = *(uint32_t*)&d[0x3C];
    const uint16_t nsec = *(uint16_t*)&d[pe + 6];
    const uint16_t optsz = *(uint16_t*)&d[pe + 20];
    const uint32_t sec_off = pe + 24 + optsz;
    std::vector<Section> out;
    for (uint16_t i = 0; i < nsec; ++i) {
        const uint8_t* s = &d[sec_off + i * 40];
        Section sec;
        sec.name.assign(reinterpret_cast<const char*>(s), strnlen(reinterpret_cast<const char*>(s), 8));
        memcpy(&sec.vsize, s + 8, 4);
        memcpy(&sec.va, s + 12, 4);
        memcpy(&sec.rsize, s + 16, 4);
        memcpy(&sec.raw, s + 20, 4);
        out.push_back(sec);
    }
    return out;
}

uint64_t FindString(const std::vector<uint8_t>& d, const Section& sec, const char* text) {
    const size_t len = strlen(text);
    for (uint32_t i = 0; i + len < sec.rsize; ++i) {
        if (d[sec.raw + i] == (uint8_t)text[0] && memcmp(&d[sec.raw + i], text, len) == 0) {
            return kImageBase + sec.va + i;
        }
    }
    return 0;
}

uint64_t FindRipReference(const std::vector<uint8_t>& d, const Section& text, uint64_t target) {
    for (uint32_t i = 0; i + 4 < text.rsize; ++i) {
        int32_t disp = 0;
        memcpy(&disp, &d[text.raw + i], 4);
        if (disp == 0 || disp > 0x70000000 || disp < -0x70000000) continue;
        const uint64_t ref = kImageBase + text.va + i + 4 + (int64_t)disp;
        if (ref == target) {
            return kImageBase + text.va + i;
        }
    }
    return 0;
}

uint64_t FindFunctionStart(const std::vector<uint8_t>& d, const Section& text, uint64_t code_va) {
    if (!code_va) return 0;
    const uint32_t rva = static_cast<uint32_t>(code_va - kImageBase);
    uint32_t raw = text.raw + (rva - text.va);
    for (int back = 1; back <= 8; ++back) {
        const uint8_t* q = &d[raw - back];
        if ((q[0] == 0x48 || q[0] == 0x4C) && q[1] == 0x8D &&
            (q[2] == 0x05 || q[2] == 0x0D || q[2] == 0x15)) {
            raw -= back;
            break;
        }
    }
    while (raw > text.raw && d[raw - 1] == 0xCC) {
        --raw;
    }
    return kImageBase + text.va + (raw - text.raw);
}

} // namespace

int main(int argc, char** argv) {
    std::string path = (argc > 1)
        ? argv[1]
        : "D:\\Steam\\steamapps\\common\\Euro Truck Simulator 2\\bin\\win_x64\\eurotrucks2.exe";

    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        std::printf("ERROR: cannot open %s\n", path.c_str());
        return 1;
    }
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    if (data.empty()) {
        std::printf("ERROR: game binary is empty\n");
        return 1;
    }

    std::vector<Section> sections = ParseSections(data);
    const Section* rdata = nullptr;
    const Section* text = nullptr;
    for (const auto& s : sections) {
        if (s.name == ".rdata") rdata = &s;
        if (s.name == ".text") text = &s;
    }
    if (!rdata || !text) {
        std::printf("ERROR: .text/.rdata section not found\n");
        return 1;
    }

    std::printf("Game binary: %s (%zu bytes)\n", path.c_str(), data.size());
    std::printf("--------------------------------------------------------------\n");

    int count = 0;
    const TruckRoad::EngineTarget* targets = TruckRoad::engine_probe_target_list(count);

    int failures = 0;
    for (int i = 0; i < count; ++i) {
        const uint64_t str_va = FindString(data, *rdata, targets[i].mangled_name);
        uint64_t fn = 0;
        if (str_va) {
            const uint64_t ref = FindRipReference(data, *text, str_va);
            fn = FindFunctionStart(data, *text, ref);
        }
        if (fn) {
            std::printf("  [ OK ] %-42s fn RVA 0x%llX\n", targets[i].name,
                        static_cast<unsigned long long>(fn - kImageBase));
        } else {
            std::printf("  [FAIL] %-42s not resolved\n", targets[i].name);
            ++failures;
        }
    }

    std::printf("--------------------------------------------------------------\n");
    if (failures == 0) {
        std::printf("ALL %d ENGINE ENTRY POINTS RESOLVE.\n", count);
        return 0;
    }
    std::printf("%d ENTRY POINT(S) UNRESOLVED - the real 3D vehicle layer stays disabled.\n", failures);
    return 1;
}
