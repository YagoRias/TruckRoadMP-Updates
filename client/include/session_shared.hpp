#pragma once
#include <cstdint>
#include <windows.h>

namespace TruckRoad {

// Ticket broker status codes (TruckRoadSharedSession::ticket_status)
constexpr uint32_t TRMP_TICKET_STATUS_IDLE               = 0u;
constexpr uint32_t TRMP_TICKET_STATUS_PENDING            = 1u;
constexpr uint32_t TRMP_TICKET_STATUS_OK                 = 2u;
constexpr uint32_t TRMP_TICKET_STATUS_SERVER_UNREACHABLE = 3u;
constexpr uint32_t TRMP_TICKET_STATUS_AUTH_FAILED        = 4u;
constexpr uint32_t TRMP_TICKET_STATUS_BANNED             = 5u;

#pragma pack(push, 1)
struct TruckRoadSharedSession {
    // ── v2 legacy prefix (offsets 0..246, byte-for-byte compatible) ─────────
    uint32_t magic;                //   0..4   0x54524D50 ("TRMP")
    uint32_t version;              //   4..8   3 (dynamic lobby ticket broker)
    uint64_t steam_id;             //   8..16  64-bit Steam ID
    char     username[32];         //  16..48  Player display username (UTF-8, NUL-terminated)
    char     session_ticket[128];  //  48..176 Single-use Ed25519 signed ticket (empty until server selected)
    char     server_host[64];      // 176..240 Active / last-approved server IP/host
    uint16_t server_port;          // 240..242 Active / last-approved UDP server port
    uint32_t flags;                // 242..246 TRMP_FLAG_* bitmask

    // ── v3 dynamic lobby-driven ticket broker (offsets 246..556) ────────────
    // SECURITY: auth_secret NEVER enters SharedMem or the game process; it
    // remains exclusively inside TruckRoadLauncher.exe's local vault.
    char     language[8];          // 246..254 UI language ("tr" or "en", NUL-terminated)
    char     requested_host[128];  // 254..382 Target server host requested by in-game lobby
    uint16_t requested_port;       // 382..384 Target UDP port requested by in-game lobby
    uint32_t request_seq;          // 384..388 Incremented by client before signaling TicketReqEvent
    uint32_t response_seq;         // 388..392 Set equal to request_seq by launcher after writing reply
    uint32_t ticket_status;        // 392..396 TRMP_TICKET_STATUS_* (0..5)
    char     status_detail[160];   // 396..556 UTF-8 error or ban reason/remaining duration
};
#pragma pack(pop)

constexpr const wchar_t* TRMP_SHARED_MEM_NAME = L"Local\\TruckRoadMP_Session_SharedMem";
constexpr const wchar_t* TRMP_LAUNCH_CONFIG_MEM_NAME = L"Local\\TruckRoadMP_LaunchConfig";
constexpr const wchar_t* TRMP_TICKET_REQ_EVENT_NAME = L"Local\\TruckRoadMP_TicketReqEvent";
constexpr uint32_t TRMP_MAGIC = 0x54524D50u;
constexpr uint32_t TRMP_SESSION_VERSION = 3u;

// Shared session flags bitmask
constexpr uint32_t TRMP_FLAG_ACTIVE            = 1u << 0; // 0x01
constexpr uint32_t TRMP_FLAG_VAC_CHECKED       = 1u << 1; // 0x02
constexpr uint32_t TRMP_FLAG_RUST_VERIFIED     = 1u << 2; // 0x04
// Set by the in-game client when it consumes a ticket or receives InvalidTicket so
// the launcher refreshes a fresh single-use Ed25519 ticket immediately instead
// of waiting for the periodic 45s timer. Cleared by launcher upon writing a new ticket.
constexpr uint32_t TRMP_FLAG_REFRESH_REQUESTED = 1u << 3; // 0x08
// Set by truckroad.dll as soon as it captures & pins the shared memory session on DLL
// startup so gamehelper.exe knows the session was safely handed off before exiting.
constexpr uint32_t TRMP_FLAG_CLIENT_READ       = 1u << 4; // 0x10

static_assert(sizeof(TruckRoadSharedSession) == 556, "TruckRoadSharedSession v3 wire/SHM layout must be exactly 556 bytes");
static_assert(offsetof(TruckRoadSharedSession, flags) == 242, "v2 prefix offsets must remain unchanged");
static_assert(offsetof(TruckRoadSharedSession, language) == 246, "language offset must be 246");
static_assert(offsetof(TruckRoadSharedSession, requested_host) == 254, "requested_host offset must be 254");
static_assert(offsetof(TruckRoadSharedSession, requested_port) == 382, "requested_port offset must be 382");
static_assert(offsetof(TruckRoadSharedSession, request_seq) == 384, "request_seq offset must be 384");
static_assert(offsetof(TruckRoadSharedSession, response_seq) == 388, "response_seq offset must be 388");
static_assert(offsetof(TruckRoadSharedSession, ticket_status) == 392, "ticket_status offset must be 392");
static_assert(offsetof(TruckRoadSharedSession, status_detail) == 396, "status_detail offset must be 396");

} // namespace TruckRoad
