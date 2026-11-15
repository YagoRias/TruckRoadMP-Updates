// Standalone tests for the cheat bridge (client/include/cheat_bridge.hpp).
//
// The bridge finds the "cheat" command node in the game image and returns the
// address of its handler. The scan has to work on the REAL game binary, so
// this test opens eurotrucks2.exe / amtrucks.exe when they are installed and
// verifies the result - without running the game.
//
//   g++ -std=c++17 -I client/include -o test.exe tools/test_cheat_bridge.cpp

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "cheat_bridge.hpp"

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
// A synthetic image, so the scan logic itself is always verified
// ---------------------------------------------------------------------------

class FakeImage : public ImageReader {
public:
    std::vector<PeRegion> m_regions;
    std::vector<uint8_t> m_ro;   // the read only part (the name "cheat")
    std::vector<uint8_t> m_rw;   // the writable part (the command node)
    uint64_t m_base = 0x1000;
    uint64_t m_end = 0x3000;

    void build(uint64_t handler_a, uint64_t handler_b, bool with_second_node) {
        m_ro.assign(0x100, 0);
        std::memcpy(m_ro.data() + 0x10, "cheat", 6);

        m_rw.assign(0x100, 0);
        // The node: the name pointer at +0x10, the handler at +0x18.
        const uint64_t name_va = m_base + 0x10;
        std::memcpy(m_rw.data() + 0x30 + 0x10, &name_va, 8);
        std::memcpy(m_rw.data() + 0x30 + 0x18, &handler_a, 8);

        if (with_second_node) {
            // A second node with a DIFFERENT handler -> the scan has to refuse.
            std::memcpy(m_rw.data() + 0x80 + 0x10, &name_va, 8);
            std::memcpy(m_rw.data() + 0x80 + 0x18, &handler_b, 8);
        }

        m_regions.clear();
        PeRegion ro;
        ro.va = m_base; ro.raw = 0; ro.size = m_ro.size();
        m_regions.push_back(ro);
        PeRegion rw;
        rw.va = 0x2000; rw.raw = 0x100; rw.size = m_rw.size();
        rw.writable = true;
        m_regions.push_back(rw);
    }

    const uint8_t* at(uint64_t va) const override {
        if (va >= m_base && va < m_base + m_ro.size()) return m_ro.data() + (va - m_base);
        if (va >= 0x2000 && va < 0x2000 + m_rw.size()) return m_rw.data() + (va - 0x2000);
        return nullptr;
    }
    const std::vector<PeRegion>& regions() const override { return m_regions; }
    uint64_t image_base() const override { return m_base; }
    uint64_t image_end() const override { return m_end; }
};

static void test_scan_logic() {
    {
        FakeImage image;
        image.build(0x1500, 0x1600, false);
        const ScanResult result = scan_cheat_handler(image);
        check(result.handler == 0x1500, "the handler of the 'cheat' node is found");
        check(result.candidates == 1, "exactly one node is counted");
        check(result.error.empty(), "a successful scan has no error");
    }
    {
        // Two nodes with different handlers -> the scan has to refuse.
        FakeImage image;
        image.build(0x1500, 0x1600, true);
        const ScanResult result = scan_cheat_handler(image);
        check(result.handler == 0, "an ambiguous result is refused");
        check(result.candidates == 2, "both nodes are counted");
        check(!result.error.empty(), "an ambiguous result has an error");
    }
    {
        // A handler outside the image -> refused.
        FakeImage image;
        image.build(0x9000, 0, false);
        const ScanResult result = scan_cheat_handler(image);
        check(result.handler == 0, "a handler outside the image is refused");
    }
    {
        // No name at all -> refused.
        FakeImage image;
        image.build(0x1500, 0, false);
        std::memset(image.m_ro.data() + 0x10, 0, 6);
        const ScanResult result = scan_cheat_handler(image);
        check(result.handler == 0, "a missing name is refused");
        check(!result.error.empty(), "a missing name has an error");
    }

    printf("  [ok] the scan logic\n");
}

// ---------------------------------------------------------------------------
// The real game binary
// ---------------------------------------------------------------------------

static void test_real_binary(const char* path, const char* label) {
    PeFileReader reader;
    if (!reader.open(path)) {
        printf("  [skip] %s is not installed (%s)\n", label, path);
        return;
    }

    const ScanResult result = scan_cheat_handler(reader);

    char message[256];
    snprintf(message, sizeof(message), "the 'cheat' handler is found in %s", label);
    check(result.handler != 0, message);
    if (result.handler == 0) {
        printf("         reason: %s\n", result.error.c_str());
        return;
    }

    snprintf(message, sizeof(message), "exactly one 'cheat' node in %s", label);
    check(result.candidates == 1, message);

    // The handler has to be code (inside an executable section).
    bool in_code = false;
    for (const PeRegion& region : reader.regions()) {
        if (!region.executable) continue;
        if (result.handler >= region.va && result.handler < region.va + region.size) {
            in_code = true;
            break;
        }
    }
    snprintf(message, sizeof(message), "the 'cheat' handler of %s is inside the code section", label);
    check(in_code, message);

    // The node has to be inside a writable section.
    bool in_data = false;
    for (const PeRegion& region : reader.regions()) {
        if (!region.writable) continue;
        if (result.node_va >= region.va && result.node_va < region.va + region.size) {
            in_data = true;
            break;
        }
    }
    snprintf(message, sizeof(message), "the 'cheat' node of %s is inside the data section", label);
    check(in_data, message);

    printf("  [ok] %s: handler=0x%llX node=0x%llX (%s)\n", label,
           (unsigned long long)result.handler, (unsigned long long)result.node_va,
           result.error.empty() ? "unique" : result.error.c_str());
}

int main() {
    printf("cheat_bridge tests\n");
    test_scan_logic();

    const char* ets2 = "D:\\Steam\\steamapps\\common\\Euro Truck Simulator 2\\bin\\win_x64\\eurotrucks2.exe";
    const char* ats = "D:\\Steam\\steamapps\\common\\American Truck Simulator\\bin\\win_x64\\amtrucks.exe";
    test_real_binary(ets2, "ETS2");
    test_real_binary(ats, "ATS");

    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
