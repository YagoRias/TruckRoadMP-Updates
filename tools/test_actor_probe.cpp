// Standalone tests for the native vehicle probe (client/include/actor_probe.hpp).
//
// The probe resolves the vehicle manager, its vehicle slots, the grid scale of
// the engine's position type and game_actor_u::init out of the REAL game
// binary - so the test opens eurotrucks2.exe / amtrucks.exe when they are
// installed and verifies the result, without running the game.
//
//   g++ -std=c++17 -I client/include -o test.exe tools/test_actor_probe.cpp

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "actor_probe.hpp"

using namespace TruckRoad::native;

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
// The position type: three local floats and two grid offsets
// ---------------------------------------------------------------------------

static void test_position_layout() {
    check(sizeof(Position) == 0x10, "a position is 0x10 bytes");
    check(reinterpret_cast<uintptr_t>(&reinterpret_cast<Position*>(0)->local[0]) == 0x00,
          "the local X sits at +0x00");
    check(reinterpret_cast<uintptr_t>(&reinterpret_cast<Position*>(0)->local[1]) == 0x04,
          "the local Y sits at +0x04");
    check(reinterpret_cast<uintptr_t>(&reinterpret_cast<Position*>(0)->local[2]) == 0x08,
          "the local Z sits at +0x08");
    check(reinterpret_cast<uintptr_t>(&reinterpret_cast<Position*>(0)->grid[0]) == 0x0C,
          "the grid X sits at +0x0C");
    check(reinterpret_cast<uintptr_t>(&reinterpret_cast<Position*>(0)->grid[1]) == 0x0E,
          "the grid Z sits at +0x0E");

    printf("  [ok] the position layout\n");
}

// ---------------------------------------------------------------------------
// The pack / unpack round trip - the engine has to read back the same world
// coordinates that were written
// ---------------------------------------------------------------------------

static void test_pack_unpack() {
    const float scale = 512.0f;

    struct Sample {
        double x, y, z;
    };
    const Sample samples[] = {
        {0.0, 0.0, 0.0},
        {1.5, -2.25, 3.75},
        {123456.0, 42.0, -98765.0},
        {16777216.0, 0.0, -16777216.0},   // the edge of the 16 bit grid range
    };

    for (const Sample& sample : samples) {
        const Position packed = pack_position(sample.x, sample.y, sample.z, scale);
        double x = 0.0, y = 0.0, z = 0.0;
        unpack_position(packed, scale, x, y, z);

        char message[256];
        snprintf(message, sizeof(message),
                 "the position (%.1f;%.1f;%.1f) survives the round trip",
                 sample.x, sample.y, sample.z);
        check(std::fabs(x - sample.x) < 0.01 && std::fabs(y - sample.y) < 0.01 &&
                  std::fabs(z - sample.z) < 0.01,
              message);
    }

    // A position without a scale keeps the plain floats.
    const Position plain = pack_position(1.0, 2.0, 3.0, 0.0f);
    check(plain.local[0] == 1.0f && plain.local[1] == 2.0f && plain.local[2] == 3.0f,
          "a position without a scale keeps the plain coordinates");

    printf("  [ok] the pack / unpack round trip\n");
}

// ---------------------------------------------------------------------------
// The real game binary
// ---------------------------------------------------------------------------

static void test_real_binary(const char* path, const char* label, bool exact_values) {
    TruckRoad::cheat::PeFileReader reader;
    if (!reader.open(path)) {
        printf("  [skip] %s is not installed (%s)\n", label, path);
        return;
    }

    const NativeVehicleProbe probe = probe_native_vehicle(reader);

    char message[256];
    snprintf(message, sizeof(message), "the probe succeeds in %s", label);
    check(probe.valid, message);
    if (!probe.valid) {
        printf("         reason: %s\n", probe.error.c_str());
        return;
    }

    // The vehicle manager is a global in a writable section.
    bool writable = false;
    for (const TruckRoad::cheat::PeRegion& region : reader.regions()) {
        if (!region.writable) continue;
        if (probe.manager_global_va >= region.va &&
            probe.manager_global_va < region.va + region.size) {
            writable = true;
        }
    }
    snprintf(message, sizeof(message), "the vehicle manager global is writable in %s", label);
    check(writable, message);

    // The slots have to be plausible offsets inside their object.
    snprintf(message, sizeof(message), "the active vehicle slot is a sane offset in %s", label);
    check(probe.manager_active_slot > 0 && probe.manager_active_slot < 0x10000, message);
    snprintf(message, sizeof(message), "the loaded vehicle slot is a sane offset in %s", label);
    check(probe.unit_loaded_slot > 0 && probe.unit_loaded_slot < 0x10000, message);

    // The grid scale of the position type.
    snprintf(message, sizeof(message), "the grid scale is positive in %s", label);
    check(probe.grid_scale > 0.0f, message);
    snprintf(message, sizeof(message), "the grid scale is 512.0 in %s", label);
    check(std::fabs(probe.grid_scale - 512.0f) < 0.0001f, message);

    // game_actor_u::init has to be inside the code section.
    bool in_code = false;
    for (const TruckRoad::cheat::PeRegion& region : reader.regions()) {
        if (!region.executable) continue;
        if (probe.actor_init_ref_va >= region.va &&
            probe.actor_init_ref_va < region.va + region.size) {
            in_code = true;
        }
    }
    snprintf(message, sizeof(message), "game_actor_u::init is inside the code section in %s",
             label);
    check(in_code, message);

    if (exact_values) {
        // The measured values of the 13.11.2026 build of ETS2.
        snprintf(message, sizeof(message), "the vehicle manager global is the measured one in %s",
                 label);
        check(probe.manager_global_va == 0x143715020, message);
        snprintf(message, sizeof(message), "the active vehicle slot is the measured one in %s",
                 label);
        check(probe.manager_active_slot == 0x350, message);
        snprintf(message, sizeof(message), "the loaded vehicle slot is the measured one in %s",
                 label);
        check(probe.unit_loaded_slot == 0xF00, message);
    }

    printf("  [ok] %s (manager=0x%llX active=0x%X loaded=0x%X scale=%.1f init=0x%llX)\n",
           label, static_cast<unsigned long long>(probe.manager_global_va),
           probe.manager_active_slot, probe.unit_loaded_slot,
           static_cast<double>(probe.grid_scale),
           static_cast<unsigned long long>(probe.actor_init_ref_va));
}

int main() {
    printf("actor_probe tests\n");
    test_position_layout();
    test_pack_unpack();

    const char* ets2 = "D:\\Steam\\steamapps\\common\\Euro Truck Simulator 2\\bin\\win_x64\\eurotrucks2.exe";
    const char* ats = "D:\\Steam\\steamapps\\common\\American Truck Simulator\\bin\\win_x64\\amtrucks.exe";
    test_real_binary(ets2, "ETS2", true);
    test_real_binary(ats, "ATS", false);

    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
