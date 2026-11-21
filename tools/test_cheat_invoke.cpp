// Standalone tests for the direct cheat invocation (client/include/cheat_invoke.hpp).
//
// The scan that finds the handler of a cheat sub command has to work on the
// REAL game binary, so this test opens eurotrucks2.exe / amtrucks.exe when they
// are installed and verifies the result - without running the game.
//
//   g++ -std=c++17 -I client/include -o test.exe tools/test_cheat_invoke.cpp

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "cheat_invoke.hpp"

using namespace TruckRoad::cheat;

static int g_checks = 0;
static int g_failed = 0;

static void check(bool condition, const char* what) {
    ++g_checks;
    if (!condition) {
        ++g_failed;
        printf("  [FAIL] %s\n", what);
    }
}

// ---------------------------------------------------------------------------
// A synthetic image: the registration code of the cheat family is a pair of
// "lea rax, <name>" / "lea r8, <handler>" - the scan has to find the pair.
// ---------------------------------------------------------------------------

class FakeImage : public ImageReader {
public:
    std::vector<PeRegion> m_regions;
    std::vector<uint8_t> m_ro;    // the names
    std::vector<uint8_t> m_code;  // the registration code
    uint64_t m_base = 0x1000;
    uint64_t m_end = 0x9000;

    void build(const char* name, uint64_t handler) {
        m_ro.assign(0x200, 0);
        std::memcpy(m_ro.data() + 0x20, name, std::strlen(name) + 1);

        m_code.assign(0x100, 0);
        // lea rax, [rip+disp] -> the name
        m_code[0] = 0x48; m_code[1] = 0x8D; m_code[2] = 0x05;
        const int32_t name_disp = static_cast<int32_t>((m_base + 0x20) - (0x3000 + 7));
        std::memcpy(m_code.data() + 3, &name_disp, 4);
        // lea r8, [rip+disp] -> the handler
        m_code[10] = 0x4C; m_code[11] = 0x8D; m_code[12] = 0x35;
        const int32_t handler_disp = static_cast<int32_t>(handler - (0x3000 + 17));
        std::memcpy(m_code.data() + 13, &handler_disp, 4);

        m_regions.clear();
        PeRegion ro;
        ro.va = m_base; ro.raw = 0; ro.size = m_ro.size();
        m_regions.push_back(ro);
        PeRegion code;
        code.va = 0x3000; code.raw = 0x200; code.size = m_code.size();
        code.executable = true;
        m_regions.push_back(code);
    }

    const uint8_t* at(uint64_t va) const override {
        if (va >= m_base && va < m_base + m_ro.size()) return m_ro.data() + (va - m_base);
        if (va >= 0x3000 && va < 0x3000 + m_code.size()) return m_code.data() + (va - 0x3000);
        return nullptr;
    }

    const std::vector<PeRegion>& regions() const override { return m_regions; }
    uint64_t image_base() const override { return m_base; }
    uint64_t image_end() const override { return m_end; }
};

static void test_scan_logic() {
    {
        FakeImage image;
        image.build("export_truck", 0x3050);
        const SubCommand result = find_sub_command(image, "export_truck");
        check(result.handler == 0x3050, "the handler of 'export_truck' is found");
        check(result.error.empty(), "a successful lookup has no error");
    }
    {
        FakeImage image;
        image.build("export_truck", 0x3050);
        const SubCommand result = find_sub_command(image, "load_truck");
        check(result.handler == 0, "an unknown sub command is refused");
        check(!result.error.empty(), "an unknown sub command has an error");
    }
    {
        FakeImage image;
        image.build("export_truck", 0x3050);
        const SubCommand result = find_sub_command(image, "");
        check(result.handler == 0, "an empty name is refused");
    }

    {
        // Suffix-only false positive check: "CHEAT - no trailer to repair" must
        // NOT match sub-command "repair" because it doesn't start at a NUL boundary.
        FakeImage image;
        image.build("CHEAT - no trailer to repair", 0x3050);
        const SubCommand result = find_sub_command(image, "repair");
        check(result.handler == 0, "a suffix inside a longer message is refused");
    }

    printf("  [ok] the scan logic\n");
}

// ---------------------------------------------------------------------------
// The holder layout - the engine reads the arguments out of it
// ---------------------------------------------------------------------------

static void test_holder_layout() {
    check(sizeof(DynString) == 0x20, "a string is 0x20 bytes");
    check(sizeof(CommandHolder) == 0x30, "the holder is 0x30 bytes");

    // The engine reads the argv base at +0x18 and the argument count at +0x20.
    CommandHolder holder{};
    check(reinterpret_cast<uintptr_t>(&holder.argv) -
              reinterpret_cast<uintptr_t>(&holder) == 0x18,
          "the argv array sits at +0x18");
    check(reinterpret_cast<uintptr_t>(&holder.argc) -
              reinterpret_cast<uintptr_t>(&holder) == 0x20,
          "the argument count sits at +0x20");
    // The characters of an argument are read through +0x08.
    check(reinterpret_cast<uintptr_t>(&reinterpret_cast<DynString*>(0)->begin) == 0x08,
          "the characters of an argument are read through +0x08");

    printf("  [ok] the holder layout\n");
}

// ---------------------------------------------------------------------------
// The real game binary
// ---------------------------------------------------------------------------

static void test_real_binary(const char* path, const char* label, bool exact_addresses) {
    PeFileReader reader;
    if (!reader.open(path)) {
        printf("  [skip] %s is not installed (%s)\n", label, path);
        return;
    }

    struct Expectation {
        const char* name;
        uint64_t handler;
    };
    // The measured handlers of the 13.11.2026 build of ETS2.
    const Expectation expectations[] = {
        { "repair",         0x1405BDE50 },
        { "export_truck",   0x1405C1250 },
        { "load_truck",     0x1405C13E0 },
        { "export_trailer", 0x1405C15D0 },
        { "load_trailer",   0x1405C1B20 },
        { "export_bus",     0x1405C22B0 },
        { "load_bus",       0x1405C2440 },
    };

    uint64_t repair_handler = 0;
    for (const Expectation& expectation : expectations) {
        const SubCommand result = find_sub_command(reader, expectation.name);
        char message[256];
        snprintf(message, sizeof(message), "the handler of '%s' is found in %s",
                 expectation.name, label);
        check(result.handler != 0, message);
        if (result.handler == 0) {
            printf("         reason: %s\n", result.error.c_str());
            continue;
        }
        if (std::strcmp(expectation.name, "repair") == 0) {
            repair_handler = result.handler;
        }
        if (exact_addresses) {
            snprintf(message, sizeof(message), "the handler of '%s' is the measured one in %s",
                     expectation.name, label);
            check(result.handler == expectation.handler, message);
        }

        // The handler has to be code inside the image.
        bool in_code = false;
        for (const PeRegion& region : reader.regions()) {
            if (!region.executable) continue;
            if (result.handler >= region.va && result.handler < region.va + region.size) {
                in_code = true;
                break;
            }
        }
        snprintf(message, sizeof(message), "the handler of '%s' is inside the code section",
                 expectation.name);
        check(in_code, message);
    }

    // Verify dynamic repair null-guard pointer chains on BOTH ETS2 and ATS!
    if (repair_handler != 0) {
        const RepairAccess access = parse_repair_access(reader, repair_handler);
        char message[256];
        snprintf(message, sizeof(message), "repair safety pointer chains parsed in %s", label);
        check(access.valid, message);
        if (access.valid) {
            check(access.actor_offset == 0x31B0, "repair actor offset == 0x31B0");
            check(access.phys_vehicle_offset == 0x18, "repair phys_vehicle offset == 0x18");
            check(access.vehicle_unit_offset == 0x1F8, "repair vehicle_unit offset == 0x1F8");
            check(access.player_offset == 0x18, "repair economy->player offset == 0x18");
            check(access.car_job_offset == 0x38, "repair player->car_job offset == 0x38");
            check(is_in_writable_section(reader, access.game_ctrl_global_va),
                  "repair g_game_ctrl global in writable section");
            check(is_in_writable_section(reader, access.economy_global_va),
                  "repair g_economy global in writable section");
            if (exact_addresses) {
                check(access.game_ctrl_global_va == 0x143714FB0ULL,
                      "ETS2 repair g_game_ctrl == 0x143714FB0");
                check(access.economy_global_va == 0x1430AA900ULL,
                      "ETS2 repair g_economy == 0x1430AA900");
            }
        }
    }

    printf("  [ok] %s\n", label);
}

int main() {
    printf("cheat_invoke tests\n");
    test_scan_logic();
    test_holder_layout();

    const char* ets2 = "D:\\Steam\\steamapps\\common\\Euro Truck Simulator 2\\bin\\win_x64\\eurotrucks2.exe";
    const char* ats = "D:\\Steam\\steamapps\\common\\American Truck Simulator\\bin\\win_x64\\amtrucks.exe";
    test_real_binary(ets2, "ETS2", true);
    test_real_binary(ats, "ATS", false);

    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
