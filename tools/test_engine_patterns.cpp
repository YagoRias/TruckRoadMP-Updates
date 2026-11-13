// Verifies that every engine entry point used by the EngineProbe resolves to a
// UNIQUE location inside a game binary. A pattern that matches more than one
// location could bind the wrong code, so the real 3D vehicle layer must stay
// disabled in that case.
//
// Each engine function has several pattern variants (ETS2 and ATS ship
// different builds of the same engine), so at least ONE variant has to match
// exactly once.
//
// Kullanim: test_engine_patterns.exe [path/to/eurotrucks2.exe]

#include "../client/include/engine_probe.hpp"
#include "../client/include/dynamic_scanner.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

int CountMatches(const std::vector<uint8_t>& data, const std::vector<uint8_t>& bytes,
                 const std::string& mask) {
    int count = 0;
    const size_t length = bytes.size();
    for (size_t k = 0; k + length <= data.size(); ++k) {
        bool ok = true;
        for (size_t j = 0; j < length; ++j) {
            if (mask[j] == 'x' && data[k + j] != bytes[j]) { ok = false; break; }
        }
        if (ok) {
            ++count;
            if (count > 1) break;
        }
    }
    return count;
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

    std::printf("Game binary: %s (%zu bytes)\n", path.c_str(), data.size());
    std::printf("--------------------------------------------------------------\n");

    int count = 0;
    const TruckRoad::EnginePatternInfo* patterns = TruckRoad::engine_probe_pattern_list(count);

    int failures = 0;
    for (int i = 0; i < count; ++i) {
        bool resolved = false;
        for (int v = 0; v < 4 && patterns[i].patterns[v] != nullptr; ++v) {
            std::vector<uint8_t> bytes;
            std::string mask;
            if (!TruckRoad::Scanner::ParseIdaPattern(patterns[i].patterns[v], bytes, mask)) continue;
            const int matches = CountMatches(data, bytes, mask);
            if (matches == 1) {
                std::printf("  [ OK ] %-42s unique (variant %d)\n", patterns[i].name, v + 1);
                resolved = true;
                break;
            }
        }
        if (!resolved) {
            std::printf("  [FAIL] %-42s no variant matched exactly once\n", patterns[i].name);
            ++failures;
        }
    }

    std::printf("--------------------------------------------------------------\n");
    if (failures == 0) {
        std::printf("ALL %d ENGINE ENTRY POINTS RESOLVE UNIQUELY.\n", count);
        return 0;
    }
    std::printf("%d ENTRY POINT(S) UNRESOLVED - the real 3D vehicle layer stays disabled.\n", failures);
    return 1;
}
