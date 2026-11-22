// Regression tests for TruckRoadMP session shared memory v3 (556-byte) layout,
// on-demand ticket broker (request_seq / response_seq / ticket_status / status_detail),
// and single-handshake / refresh flag invariants.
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
    CHECK(sizeof(TruckRoadSharedSession) == 556, "TruckRoadSharedSession v3 size must be 556");
    CHECK(TRMP_SESSION_VERSION == 3u, "TRMP_SESSION_VERSION must be 3");

    // v2 prefix offsets (0..246)
    CHECK(offsetof(TruckRoadSharedSession, magic) == 0, "magic offset == 0");
    CHECK(offsetof(TruckRoadSharedSession, version) == 4, "version offset == 4");
    CHECK(offsetof(TruckRoadSharedSession, steam_id) == 8, "steam_id offset == 8");
    CHECK(offsetof(TruckRoadSharedSession, username) == 16, "username offset == 16");
    CHECK(offsetof(TruckRoadSharedSession, session_ticket) == 48, "session_ticket offset == 48");
    CHECK(offsetof(TruckRoadSharedSession, server_host) == 176, "server_host offset == 176");
    CHECK(offsetof(TruckRoadSharedSession, server_port) == 240, "server_port offset == 240");
    CHECK(offsetof(TruckRoadSharedSession, flags) == 242, "flags offset == 242");

    // v3 dynamic lobby ticket broker offsets (246..556)
    CHECK(offsetof(TruckRoadSharedSession, language) == 246, "language offset == 246");
    CHECK(offsetof(TruckRoadSharedSession, requested_host) == 254, "requested_host offset == 254");
    CHECK(offsetof(TruckRoadSharedSession, requested_port) == 382, "requested_port offset == 382");
    CHECK(offsetof(TruckRoadSharedSession, request_seq) == 384, "request_seq offset == 384");
    CHECK(offsetof(TruckRoadSharedSession, response_seq) == 388, "response_seq offset == 388");
    CHECK(offsetof(TruckRoadSharedSession, ticket_status) == 392, "ticket_status offset == 392");
    CHECK(offsetof(TruckRoadSharedSession, status_detail) == 396, "status_detail offset == 396");

    // Ticket status codes
    CHECK(TRMP_TICKET_STATUS_IDLE == 0u, "TRMP_TICKET_STATUS_IDLE == 0");
    CHECK(TRMP_TICKET_STATUS_PENDING == 1u, "TRMP_TICKET_STATUS_PENDING == 1");
    CHECK(TRMP_TICKET_STATUS_OK == 2u, "TRMP_TICKET_STATUS_OK == 2");
    CHECK(TRMP_TICKET_STATUS_SERVER_UNREACHABLE == 3u, "TRMP_TICKET_STATUS_SERVER_UNREACHABLE == 3");
    CHECK(TRMP_TICKET_STATUS_AUTH_FAILED == 4u, "TRMP_TICKET_STATUS_AUTH_FAILED == 4");
    CHECK(TRMP_TICKET_STATUS_BANNED == 5u, "TRMP_TICKET_STATUS_BANNED == 5");

    // Flags
    CHECK(TRMP_FLAG_REFRESH_REQUESTED == 0x08u, "refresh flag must be bit 3 (0x08)");
    CHECK(TRMP_FLAG_CLIENT_READ == 0x10u, "client-read ack flag must be bit 4 (0x10)");
    CHECK((TRMP_FLAG_ACTIVE | TRMP_FLAG_RUST_VERIFIED) == 5u, "ready flags == 5");
    std::cout << "  [ok] TruckRoadSharedSession v3 (556B) layout, offsets, status codes & flags\n";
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
        writer->version = TRMP_SESSION_VERSION;
        writer->steam_id = 76561198888313060ULL;
        std::strncpy(writer->username, "YAGOME", sizeof(writer->username) - 1);
        std::strncpy(writer->session_ticket, "TRMP-V4-ED25519-TICKET-1", sizeof(writer->session_ticket) - 1);
        std::strncpy(writer->language, "tr", sizeof(writer->language) - 1);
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
                CHECK(client_view->version == 3u, "version matches v3");
                CHECK(client_view->steam_id == 76561198888313060ULL, "steam_id matches");
                CHECK(std::string(client_view->language) == "tr", "language matches");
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
    const wchar_t* map_name = L"Local\\TruckRoadMP_ChainTest_556B";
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
        launcher_view->version = TRMP_SESSION_VERSION;
        launcher_view->steam_id = 76561198888313060ULL;
        std::strncpy(launcher_view->username, "[TRMP] YAGOME", sizeof(launcher_view->username) - 1);
        std::strncpy(launcher_view->session_ticket, signed_ticket, sizeof(launcher_view->session_ticket) - 1);
        std::strncpy(launcher_view->server_host, "olivia.hidencloud.com", sizeof(launcher_view->server_host) - 1);
        launcher_view->server_port = 24699;
        std::strncpy(launcher_view->language, "tr", sizeof(launcher_view->language) - 1);
        // Simulate a stale client-read bit from a previous session
        launcher_view->flags = TRMP_FLAG_ACTIVE | TRMP_FLAG_RUST_VERIFIED | TRMP_FLAG_CLIENT_READ;
        UnmapViewOfFile(launcher_view);
    }

    // Step 2: gamehelper opens existing mapping and preserves launcher ticket & v3 fields
    HANDLE hHelper = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, map_name);
    CHECK(hHelper != nullptr, "gamehelper OpenFileMappingW");
    if (hHelper) {
        auto* gh = static_cast<TruckRoadSharedSession*>(
            MapViewOfFile(hHelper, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(TruckRoadSharedSession)));
        CHECK(gh != nullptr, "gamehelper MapViewOfFile");
        if (gh) {
            CHECK(gh->magic == TRMP_MAGIC && gh->session_ticket[0] != '\0',
                  "gamehelper sees existing launcher ticket");
            gh->flags &= ~TRMP_FLAG_CLIENT_READ;
            CHECK(std::strcmp(gh->session_ticket, signed_ticket) == 0,
                  "gamehelper must never overwrite launcher ticket");
            CHECK(std::strcmp(gh->language, "tr") == 0,
                  "gamehelper preserves v3 language field");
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

    // Step 5: After launcher & gamehelper exited, DLL's pinned handle STILL works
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
            std::memcpy(hs.player_name, late->username, sizeof(hs.player_name) - 1);
            std::memcpy(hs.session_ticket, late->session_ticket, sizeof(hs.session_ticket) - 1);
            CHECK(std::strcmp(hs.session_ticket, signed_ticket) == 0,
                  "HandshakeRequestPacket carries exact signed ticket");
            CHECK(hs.steam_id == 76561198888313060ULL, "HandshakeRequestPacket carries steam_id");
            UnmapViewOfFile(late);
        }
        CloseHandle(hAfterExit);
    }

    if (hDllPinned) CloseHandle(hDllPinned);
    std::cout << "  [ok] Launcher -> gamehelper -> truckroad.dll SharedMem v3 chain survives early exit\n";
}

static void test_shared_memory_v3_ticket_broker_roundtrip() {
    const wchar_t* map_name = L"Local\\TruckRoadMP_BrokerTest_556B";
    const wchar_t* ev_name  = L"Local\\TruckRoadMP_BrokerEventTest";

    HANDLE hMap = CreateFileMappingW(
        INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
        sizeof(TruckRoadSharedSession), map_name);
    HANDLE hEv = CreateEventW(nullptr, FALSE, FALSE, ev_name);
    CHECK(hMap != nullptr, "broker CreateFileMappingW");
    CHECK(hEv != nullptr, "broker CreateEventW");
    if (!hMap || !hEv) {
        if (hMap) CloseHandle(hMap);
        if (hEv) CloseHandle(hEv);
        return;
    }

    auto* shm = static_cast<TruckRoadSharedSession*>(
        MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(TruckRoadSharedSession)));
    CHECK(shm != nullptr, "broker MapViewOfFile");
    if (shm) {
        // 1. Launcher initializes SharedMem v3 with empty ticket and IDLE status
        std::memset(shm, 0, sizeof(TruckRoadSharedSession));
        shm->magic = TRMP_MAGIC;
        shm->version = TRMP_SESSION_VERSION;
        shm->steam_id = 76561198888313060ULL;
        std::strncpy(shm->username, "YAGOME", sizeof(shm->username) - 1);
        std::strncpy(shm->language, "tr", sizeof(shm->language) - 1);
        shm->ticket_status = TRMP_TICKET_STATUS_IDLE;
        shm->request_seq = 0;
        shm->response_seq = 0;
        CHECK(shm->session_ticket[0] == '\0', "initial session_ticket is empty before server selection");

        // 2. Client requests ticket for Server 1 (where player is banned)
        std::strncpy(shm->requested_host, "127.0.0.1", sizeof(shm->requested_host) - 1);
        shm->requested_port = 24700;
        shm->ticket_status = TRMP_TICKET_STATUS_PENDING;
        LONG seq1 = InterlockedIncrement(reinterpret_cast<volatile LONG*>(&shm->request_seq));
        CHECK(seq1 == 1, "first request_seq == 1");

        HANDLE hClientEv = OpenEventW(EVENT_MODIFY_STATE, FALSE, ev_name);
        CHECK(hClientEv != nullptr, "client OpenEventW");
        if (hClientEv) {
            CHECK(SetEvent(hClientEv) != FALSE, "client SetEvent");
            CloseHandle(hClientEv);
        }
        CHECK(WaitForSingleObject(hEv, 100) == WAIT_OBJECT_0, "launcher wakes on TicketReqEvent");

        // Launcher responds BANNED for request_seq=1
        shm->ticket_status = TRMP_TICKET_STATUS_BANNED;
        std::strncpy(shm->status_detail, "Yasaklandınız: Kasıtlı Çarpma (Kalan: 2 saat)",
                     sizeof(shm->status_detail) - 1);
        shm->response_seq = shm->request_seq;
        CHECK(shm->response_seq == 1u && shm->ticket_status == TRMP_TICKET_STATUS_BANNED,
              "client observes BANNED status for request_seq=1");

        // 3. Client immediately switches to Server 2 (olivia.hidencloud.com:24699)
        std::memset(shm->requested_host, 0, sizeof(shm->requested_host));
        std::strncpy(shm->requested_host, "olivia.hidencloud.com", sizeof(shm->requested_host) - 1);
        shm->requested_port = 24699;
        shm->ticket_status = TRMP_TICKET_STATUS_PENDING;
        LONG seq2 = InterlockedIncrement(reinterpret_cast<volatile LONG*>(&shm->request_seq));
        CHECK(seq2 == 2, "second request_seq == 2");

        // Launcher responds OK with fresh single-use Ed25519 ticket
        std::strncpy(shm->session_ticket, "TRMP-V4-ED25519-SERVER2-FRESH", sizeof(shm->session_ticket) - 1);
        std::memcpy(shm->server_host, shm->requested_host, sizeof(shm->server_host) - 1);
        shm->server_port = shm->requested_port;
        shm->ticket_status = TRMP_TICKET_STATUS_OK;
        std::memset(shm->status_detail, 0, sizeof(shm->status_detail));
        shm->response_seq = shm->request_seq;

        CHECK(shm->response_seq == 2u && shm->ticket_status == TRMP_TICKET_STATUS_OK,
              "client observes OK status for request_seq=2");
        CHECK(std::string(shm->session_ticket) == "TRMP-V4-ED25519-SERVER2-FRESH",
              "client reads fresh Ed25519 ticket for Server 2");

        UnmapViewOfFile(shm);
    }

    CloseHandle(hEv);
    CloseHandle(hMap);
    std::cout << "  [ok] SharedMem v3 dynamic request_seq/response_seq ticket broker roundtrip\n";
}

int main() {
    std::cout << "session_auth tests\n";
    test_shared_session_layout();
    test_handshake_packet_layout();
    test_shared_memory_refresh_flag_roundtrip();
    test_launcher_gamehelper_dll_chain_survives_early_exit();
    test_shared_memory_v3_ticket_broker_roundtrip();
    std::cout << g_checks << " checks, " << g_failed << " failed\n";
    return g_failed == 0 ? 0 : 1;
}
