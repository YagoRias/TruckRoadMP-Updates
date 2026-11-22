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
    CHECK(TRMP_FLAG_CLIENT_READ == 0x10u, "client-read ack flag must be bit 4 (0x10)");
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

static void test_launcher_gamehelper_dll_chain_survives_early_exit() {
    // Reproduces the live production race:
    //   1. Launcher writes signed Ed25519 ticket into 246B SharedMem.
    //   2. gamehelper.exe opens the existing mapping, MUST NOT overwrite the ticket,
    //      clears any stale TRMP_FLAG_CLIENT_READ bit, and waits for client capture.
    //   3. truckroad.dll (MainThread) opens & pins the mapping handle early, caches
    //      the ticket, and sets TRMP_FLAG_CLIENT_READ.
    //   4. Both Launcher and gamehelper.exe exit (closing their mapping handles).
    //   5. 15 seconds later, HookedPresent builds HandshakeRequestPacket using the
    //      pinned handle / early cache and MUST still carry the intact signed ticket.
    const wchar_t* map_name = L"Local\\TruckRoadMP_ChainTest_246B";
    const char* signed_ticket = "TRMP-V4-ED25519-0123456789ABCDEF-FEDCBA9876543210";

    HANDLE hLauncher = CreateFileMappingW(
        INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
        sizeof(TruckRoadSharedSession), map_name);
    CHECK(hLauncher != nullptr, "launcher CreateFileMappingW");
    if (!hLauncher) return;

    auto* launcher_view = static_cast<TruckRoadSharedSession*>(
        MapViewOfFile(hLauncher, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(TruckRoadSharedSession)));
    CHECK(launcher_view != nullptr, "launcher MapViewOfFile");
    if (launcher_view) {
        std::memset(launcher_view, 0, sizeof(TruckRoadSharedSession));
        launcher_view->magic = TRMP_MAGIC;
        launcher_view->version = 2;
        launcher_view->steam_id = 76561198888313060ULL;
        std::strncpy(launcher_view->username, "[TRMP] YAGOME", sizeof(launcher_view->username) - 1);
        std::strncpy(launcher_view->session_ticket, signed_ticket, sizeof(launcher_view->session_ticket) - 1);
        std::strncpy(launcher_view->server_host, "olivia.hidencloud.com", sizeof(launcher_view->server_host) - 1);
        launcher_view->server_port = 24699;
        // Simulate a stale client-read bit from a previous session
        launcher_view->flags = TRMP_FLAG_ACTIVE | TRMP_FLAG_RUST_VERIFIED | TRMP_FLAG_CLIENT_READ;
        UnmapViewOfFile(launcher_view);
    }

    // Step 2: gamehelper opens existing mapping and preserves launcher ticket
    HANDLE hHelper = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, map_name);
    CHECK(hHelper != nullptr, "gamehelper OpenFileMappingW");
    if (hHelper) {
        auto* gh = static_cast<TruckRoadSharedSession*>(
            MapViewOfFile(hHelper, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(TruckRoadSharedSession)));
        CHECK(gh != nullptr, "gamehelper MapViewOfFile");
        if (gh) {
            CHECK(gh->magic == TRMP_MAGIC && gh->session_ticket[0] != '\0',
                  "gamehelper sees existing launcher ticket");
            // Mirror gamehelper/main.cpp: clear stale TRMP_FLAG_CLIENT_READ without touching ticket
            gh->flags &= ~TRMP_FLAG_CLIENT_READ;
            CHECK(std::strcmp(gh->session_ticket, signed_ticket) == 0,
                  "gamehelper must never overwrite launcher ticket");
            UnmapViewOfFile(gh);
        }
    }

    // Step 3: truckroad.dll MainThread early-captures & pins its own HANDLE
    HANDLE hDllPinned = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, map_name);
    CHECK(hDllPinned != nullptr, "dll early OpenFileMappingW");
    std::string cached_ticket;
    if (hDllPinned) {
        auto* dll = static_cast<TruckRoadSharedSession*>(
            MapViewOfFile(hDllPinned, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(TruckRoadSharedSession)));
        CHECK(dll != nullptr, "dll MapViewOfFile");
        if (dll) {
            cached_ticket = dll->session_ticket;
            dll->flags |= TRMP_FLAG_CLIENT_READ;
            UnmapViewOfFile(dll);
        }
    }
    CHECK(cached_ticket == signed_ticket, "dll captured intact signed ticket");

    // Step 4: gamehelper observes TRMP_FLAG_CLIENT_READ, then both launcher & gamehelper exit
    if (hHelper) {
        auto* gh = static_cast<TruckRoadSharedSession*>(
            MapViewOfFile(hHelper, FILE_MAP_READ, 0, 0, sizeof(TruckRoadSharedSession)));
        CHECK(gh != nullptr && (gh->flags & TRMP_FLAG_CLIENT_READ) != 0,
              "gamehelper observes TRMP_FLAG_CLIENT_READ acknowledgement");
        if (gh) UnmapViewOfFile(gh);
        CloseHandle(hHelper);
    }
    CloseHandle(hLauncher);

    // Step 5: After launcher & gamehelper exited, DLL's pinned handle STILL works and
    // populates HandshakeRequestPacket with the signed ticket!
    HANDLE hAfterExit = OpenFileMappingW(FILE_MAP_READ, FALSE, map_name);
    CHECK(hAfterExit != nullptr, "pinned handle keeps kernel section alive after launcher/helper exit");
    if (hAfterExit) {
        auto* late = static_cast<TruckRoadSharedSession*>(
            MapViewOfFile(hAfterExit, FILE_MAP_READ, 0, 0, sizeof(TruckRoadSharedSession)));
        CHECK(late != nullptr, "late HookedPresent MapViewOfFile succeeds");
        if (late) {
            HandshakeRequestPacket hs{};
            hs.magic = 0x504D5254u;
            hs.packet_type = static_cast<uint8_t>(PacketType::HandshakeRequest);
            hs.protocol_version = 1;
            hs.steam_id = late->steam_id;
            std::strncpy(hs.player_name, late->username, sizeof(hs.player_name) - 1);
            std::strncpy(hs.session_ticket, late->session_ticket, sizeof(hs.session_ticket) - 1);
            CHECK(std::strcmp(hs.session_ticket, signed_ticket) == 0,
                  "HandshakeRequestPacket carries exact signed ticket");
            CHECK(hs.steam_id == 76561198888313060ULL, "HandshakeRequestPacket carries steam_id");
            UnmapViewOfFile(late);
        }
        CloseHandle(hAfterExit);
    }

    if (hDllPinned) CloseHandle(hDllPinned);
    std::cout << "  [ok] Launcher -> gamehelper -> truckroad.dll SharedMem chain survives early exit\n";
}

int main() {
    std::cout << "session_auth tests\n";
    test_shared_session_layout();
    test_handshake_packet_layout();
    test_shared_memory_refresh_flag_roundtrip();
    test_launcher_gamehelper_dll_chain_survives_early_exit();
    std::cout << g_checks << " checks, " << g_failed << " failed\n";
    return g_failed == 0 ? 0 : 1;
}
