// Regression tests for TruckRoadMP session shared memory layout and
// single-handshake / on-demand ticket refresh invariants.
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>

#include "session_shared.hpp"
#include "protocol.hpp"

using namespace TruckRoad;

static int g_checks = 0;
static int g_failed = 0;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        ++g_checks;                                                           \
        if (!(cond)) {                                                        \
            ++g_failed;                                                       \
            std::cerr << "  [FAIL] " << msg << " (line " << __LINE__ << ")\n";\
        }                                                                     \
    } while (0)

static void test_shared_session_layout() {
    CHECK(sizeof(TruckRoadSharedSession) == 246, "TruckRoadSharedSession size must be 246");
    CHECK(offsetof(TruckRoadSharedSession, magic) == 0, "magic offset == 0");
    CHECK(offsetof(TruckRoadSharedSession, version) == 4, "version offset == 4");
    CHECK(offsetof(TruckRoadSharedSession, steam_id) == 8, "steam_id offset == 8");
    CHECK(offsetof(TruckRoadSharedSession, username) == 16, "username offset == 16");
    CHECK(offsetof(TruckRoadSharedSession, session_ticket) == 48, "session_ticket offset == 48");
    CHECK(offsetof(TruckRoadSharedSession, server_host) == 176, "server_host offset == 176");
    CHECK(offsetof(TruckRoadSharedSession, server_port) == 240, "server_port offset == 240");
    CHECK(offsetof(TruckRoadSharedSession, flags) == 242, "flags offset == 242");
    CHECK(TRMP_FLAG_REFRESH_REQUESTED == 0x08u, "refresh flag must be bit 3 (0x08)");
    CHECK((TRMP_FLAG_ACTIVE | TRMP_FLAG_RUST_VERIFIED) == 5u, "ready flags == 5");
    std::cout << "  [ok] TruckRoadSharedSession layout & flags\n";
}

static void test_handshake_packet_layout() {
    CHECK(sizeof(HandshakeRequestPacket) == 175, "HandshakeRequestPacket size == 175");
    CHECK(sizeof(HandshakeResponsePacket) == 61, "HandshakeResponsePacket size == 61");
    std::cout << "  [ok] Handshake packet wire sizes\n";
}

static void test_shared_memory_refresh_flag_roundtrip() {
    const wchar_t* test_map_name = L"Local\\TruckRoadMP_Session_AuthUnitTest";
    HANDLE hCreate = CreateFileMappingW(
        INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
        sizeof(TruckRoadSharedSession), test_map_name);
    CHECK(hCreate != nullptr, "CreateFileMappingW test mapping");
    if (!hCreate) return;

    auto* writer = static_cast<TruckRoadSharedSession*>(
        MapViewOfFile(hCreate, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(TruckRoadSharedSession)));
    CHECK(writer != nullptr, "MapViewOfFile writer");
    if (writer) {
        std::memset(writer, 0, sizeof(TruckRoadSharedSession));
        writer->magic = TRMP_MAGIC;
        writer->version = 2;
        writer->steam_id = 76561198888313060ULL;
        std::strncpy(writer->username, "YAGOME", sizeof(writer->username) - 1);
        std::strncpy(writer->session_ticket, "TRMP-V4-ED25519-TICKET-1", sizeof(writer->session_ticket) - 1);
        writer->flags = TRMP_FLAG_ACTIVE | TRMP_FLAG_RUST_VERIFIED;

        // Client opens mapping and sets refresh bit
        HANDLE hClient = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, test_map_name);
        CHECK(hClient != nullptr, "OpenFileMappingW client");
        if (hClient) {
            auto* client_view = static_cast<TruckRoadSharedSession*>(
                MapViewOfFile(hClient, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(TruckRoadSharedSession)));
            CHECK(client_view != nullptr, "MapViewOfFile client");
            if (client_view) {
                CHECK(client_view->magic == TRMP_MAGIC, "magic matches");
                CHECK(client_view->steam_id == 76561198888313060ULL, "steam_id matches");
                client_view->flags |= TRMP_FLAG_REFRESH_REQUESTED;
                UnmapViewOfFile(client_view);
            }
            CloseHandle(hClient);
        }

        // Launcher sees refresh bit set
        CHECK((writer->flags & TRMP_FLAG_REFRESH_REQUESTED) != 0, "launcher observes refresh request bit");

        // Launcher publishes fresh ticket and clears bit 3
        std::strncpy(writer->session_ticket, "TRMP-V4-ED25519-TICKET-2", sizeof(writer->session_ticket) - 1);
        writer->flags = TRMP_FLAG_ACTIVE | TRMP_FLAG_RUST_VERIFIED;
        CHECK((writer->flags & TRMP_FLAG_REFRESH_REQUESTED) == 0, "launcher clears refresh bit after update");
        CHECK(std::string(writer->session_ticket) == "TRMP-V4-ED25519-TICKET-2", "fresh ticket published");

        UnmapViewOfFile(writer);
    }
    CloseHandle(hCreate);
    std::cout << "  [ok] Shared memory refresh flag roundtrip\n";
}

int main() {
    std::cout << "session_auth tests\n";
    test_shared_session_layout();
    test_handshake_packet_layout();
    test_shared_memory_refresh_flag_roundtrip();
    std::cout << g_checks << " checks, " << g_failed << " failed\n";
    return g_failed == 0 ? 0 : 1;
}
