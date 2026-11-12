// Verifies that every engine entry point pattern used by the EngineProbe
// matches EXACTLY ONE location inside the ETS2/ATS game binary. A pattern that
// matches more than one location could bind the wrong code, so the real 3D
// vehicle layer must stay disabled in that case.
//
// Kullanim: test_engine_patterns.exe [path/to/eurotrucks2.exe]

#include "../client/include/engine_probe.hpp"
#include "../client/include/dynamic_scanner.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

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
        std::vector<uint8_t> bytes;
        std::string mask;
        if (!TruckRoad::Scanner::ParseIdaPattern(patterns[i].pattern, bytes, mask)) {
            std::printf("  [FAIL] %-42s pattern could not be parsed\n", patterns[i].name);
            ++failures;
            continue;
        }

        int matches = 0;
        size_t first = 0;
        const size_t length = bytes.size();
        for (size_t k = 0; k + length <= data.size(); ++k) {
            bool ok = true;
            for (size_t j = 0; j < length; ++j) {
                if (mask[j] == 'x' && data[k + j] != bytes[j]) { ok = false; break; }
            }
            if (ok) {
                ++matches;
                if (matches == 1) first = k;
            }
        }

        if (matches == 1) {
            std::printf("  [ OK ] %-42s unique match at raw 0x%llX\n",
                        patterns[i].name, static_cast<unsigned long long>(first));
        } else {
            std::printf("  [FAIL] %-42s matched %d times (must be exactly 1)\n",
                        patterns[i].name, matches);
            ++failures;
        }
    }

    std::printf("--------------------------------------------------------------\n");
    if (failures == 0) {
        std::printf("ALL %d ENGINE PATTERNS ARE UNIQUE - the real 3D vehicle layer can be bound safely.\n", count);
        return 0;
    }
    std::printf("%d PATTERN(S) FAILED - the real 3D vehicle layer stays disabled.\n", failures);
    return 1;
}
