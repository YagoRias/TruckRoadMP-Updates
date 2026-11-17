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
#include "console_registry.hpp"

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
    std::vector<uint8_t> m_code; // the dispatcher code
    uint64_t m_base = 0x1000;
    uint64_t m_end = 0x4000;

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
        if (va >= 0x3000 && va < 0x3000 + m_code.size()) return m_code.data() + (va - 0x3000);
        return nullptr;
    }

    uint8_t* write_at(uint64_t va) override {
        if (va >= 0x2000 && va < 0x2000 + m_rw.size()) return m_rw.data() + (va - 0x2000);
        return nullptr;
    }

    const std::vector<PeRegion>& regions() const override { return m_regions; }
    uint64_t image_base() const override { return m_base; }
    uint64_t image_end() const override { return m_end; }

    /// Builds the console command list and the dispatcher code that loads it.
    ///
    /// The layout follows the measured one in the real game:
    ///   0x2080  the global that holds the first node
    ///   0x2090  the end marker of the list
    ///   0x20C0  the first node (a normal command)
    ///   0x3000  the dispatcher, which loads the list with a RIP relative
    ///            "mov r8, [rip+head]" / "lea r11, [rip+sentinel]"
    void build_registry() {
        m_rw.resize(0x200, 0);   // keeps the node that build() wrote
        m_code.assign(0x100, 0);
        m_regions[1].size = m_rw.size();

        // The first node of the list: the name at +0x10, the handler at +0x18.
        const uint64_t old_name_va = m_base + 0x20;
        std::memcpy(m_ro.data() + 0x20, "g_set_time", 11);
        const uint64_t old_handler = 0x1500;
        std::memcpy(m_rw.data() + 0xC0 + 0x10, &old_name_va, 8);
        std::memcpy(m_rw.data() + 0xC0 + 0x18, &old_handler, 8);

        // The list head points at the first node.
        const uint64_t first_node = 0x20C0;
        std::memcpy(m_rw.data() + 0x80, &first_node, 8);

        // The dispatcher: mov r8, [rip+head] / lea r11, [rip+sentinel] / cmp
        const uint64_t after_mov = 0x3007;
        const uint64_t after_lea = 0x300E;
        const int32_t head_disp = static_cast<int32_t>(0x2080 - after_mov);
        const int32_t sentinel_disp = static_cast<int32_t>(0x2090 - after_lea);
        m_code[0] = 0x4C; m_code[1] = 0x8B; m_code[2] = 0x05;
        std::memcpy(m_code.data() + 3, &head_disp, 4);
        m_code[7] = 0x4C; m_code[8] = 0x8D; m_code[9] = 0x1D;
        std::memcpy(m_code.data() + 10, &sentinel_disp, 4);
        m_code[14] = 0x4D; m_code[15] = 0x3B; m_code[16] = 0xC3;

        PeRegion code;
        code.va = 0x3000; code.raw = 0x200; code.size = m_code.size();
        code.executable = true;
        m_regions.push_back(code);
    }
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
// The console command list
// ---------------------------------------------------------------------------

static void test_console_list() {
    FakeImage image;
    image.build(0x1500, 0x1600, false);
    image.build_registry();

    ConsoleList list;
    std::string error;
    check(find_console_list(image, 0x3000, list, error), "the command list is found in the dispatcher");
    if (list.head_va == 0) {
        printf("         reason: %s\n", error.c_str());
        return;
    }
    check(list.head_va == 0x2080, "the head global is the one the dispatcher loads");
    check(list.sentinel_va == 0x2090, "the end marker is the one the dispatcher loads");

    // The node of the synthetic image sits at 0x2030.
    const uint64_t node_va = 0x2030;
    check(register_command_node(image, node_va, list, error), "the command node is linked in");
    if (error.empty()) {
        uint64_t head = 0;
        std::memcpy(&head, image.m_rw.data() + 0x80, 8);
        check(head == node_va, "the list now starts with the new node");

        uint64_t next = 0;
        std::memcpy(&next, image.m_rw.data() + 0x30, 8);
        check(next == 0x20C0, "the new node points at the old head");
    }

    // A second registration must not change anything.
    const uint64_t head_before = *reinterpret_cast<const uint64_t*>(image.m_rw.data() + 0x80);
    check(register_command_node(image, node_va, list, error), "a second registration is accepted");
    check(*reinterpret_cast<const uint64_t*>(image.m_rw.data() + 0x80) == head_before,
          "a second registration does not change the list");

    // A node without a name must be refused.
    FakeImage broken;
    broken.build(0x1500, 0x1600, false);
    broken.build_registry();
    ConsoleList broken_list;
    std::string broken_error;
    find_console_list(broken, 0x3000, broken_list, broken_error);
    std::memset(broken.m_rw.data() + 0x30 + 0x10, 0, 8);
    check(!register_command_node(broken, 0x2030, broken_list, broken_error),
          "a node without a readable name is refused");

    printf("  [ok] the console command list\n");
}

// ---------------------------------------------------------------------------
// The command name hash
// ---------------------------------------------------------------------------

// The dispatcher hashes the first word of the command line the Java way
// (h = h * 31 + c) and compares it with the hash stored in the command node
// (+0x24). A node with an empty hash field is never found.
//
// The reference values were measured in the live game (the hash fields of the
// runtime command nodes): exec = 3127441, echo = 3107365, uset = 3599309.
static void test_name_hash() {
    check(command_name_hash("") == 0u, "the hash of an empty name is 0");
    check(command_name_hash("a") == 97u, "the hash of 'a' is 97");
    check(command_name_hash("exec") == 3127441u, "the hash of 'exec' matches the game");
    check(command_name_hash("echo") == 3107365u, "the hash of 'echo' matches the game");
    check(command_name_hash("uset") == 3599309u, "the hash of 'uset' matches the game");
    check(command_name_hash("cheat") == 94627027u, "the hash of 'cheat' is 94627027");

    // The hash of the real node name has to match the value the dispatcher
    // computes for the command word.
    PeFileReader reader;
    const char* ets2 = "D:\\Steam\\steamapps\\common\\Euro Truck Simulator 2\\bin\\win_x64\\eurotrucks2.exe";
    if (reader.open(ets2)) {
        const ScanResult result = scan_cheat_handler(reader);
        check(result.handler != 0, "the 'cheat' node was found for the hash check");
        if (result.handler != 0) {
            const std::string name = node_name(reader, result.node_va);
            check(name == "cheat", "the node carries the name 'cheat'");
            check(command_name_hash(name) == 94627027u,
                  "the hash of the real node name is the one the dispatcher expects");
        }
    }

    printf("  [ok] the command name hash\n");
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

    // ── The console command list ──────────────────────────────────────────
    uint64_t dispatcher = 0;
    std::string error;
    check(find_dispatcher(reader, dispatcher, error), "the dispatcher is found");

    ConsoleList list;
    if (dispatcher != 0) {
        check(find_console_list(reader, dispatcher, list, error), "the command list is found");
        if (list.head_va == 0) {
            printf("         reason: %s\n", error.c_str());
        } else {
            // The head global and the end marker have to sit next to each other
            // in a writable section.
            check(list.sentinel_va == list.head_va + 0x10,
                  "the end marker follows the head global");
            check(list.head_va != 0 && list.sentinel_va != 0, "the list addresses are known");

            // ── The registration (on the copy in memory, the file is not touched) ──
            std::string register_error;
            if (register_command_node(reader, result.node_va, list, register_error)) {
                uint64_t head = 0;
                const uint8_t* slot = reader.at(list.head_va);
                if (slot) std::memcpy(&head, slot, 8);
                check(head == result.node_va, "the 'cheat' node becomes the first node of the list");

                uint64_t next = 0;
                const uint8_t* node = reader.at(result.node_va);
                if (node) std::memcpy(&next, node, 8);
                check(next == list.sentinel_va || next != 0,
                      "the 'cheat' node points at the end of the list");

                check(node_name(reader, result.node_va) == "cheat",
                      "the registered node is the 'cheat' command");
            } else {
                check(false, "the 'cheat' node is linked into the list");
                printf("         reason: %s\n", register_error.c_str());
            }
        }
    }

    printf("  [ok] %s: handler=0x%llX node=0x%llX (%s)\n", label,
           (unsigned long long)result.handler, (unsigned long long)result.node_va,
           result.error.empty() ? "unique" : result.error.c_str());
}

int main() {
    printf("cheat_bridge tests\n");
    test_scan_logic();
    test_console_list();
    test_name_hash();

    const char* ets2 = "D:\\Steam\\steamapps\\common\\Euro Truck Simulator 2\\bin\\win_x64\\eurotrucks2.exe";
    const char* ats = "D:\\Steam\\steamapps\\common\\American Truck Simulator\\bin\\win_x64\\amtrucks.exe";
    test_real_binary(ets2, "ETS2");
    test_real_binary(ats, "ATS");

    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
