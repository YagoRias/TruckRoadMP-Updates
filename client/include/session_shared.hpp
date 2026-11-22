#pragma once
#include <cstdint>
#include <windows.h>

namespace TruckRoad {

#pragma pack(push, 1)
struct TruckRoadSharedSession {
    uint32_t magic;          // 0x54524D50 ("TRMP")
    uint32_t version;        // 2
    uint64_t steam_id;       // 64-bit Steam ID
    char     username[32];   // Player display username
    char     session_ticket[128]; // Single-use 60-second HMAC-SHA256 signed ticket
    char     server_host[64];    // Target multiplayer server IP/host
    uint16_t server_port;    // Target UDP server port
    uint32_t flags;          // 1 = active, 2 = vac_checked, 4 = rust_verified
};
#pragma pack(pop)

constexpr const wchar_t* TRMP_SHARED_MEM_NAME = L"Local\\TruckRoadMP_Session_SharedMem";
constexpr const wchar_t* TRMP_LAUNCH_CONFIG_MEM_NAME = L"Local\\TruckRoadMP_LaunchConfig";
constexpr uint32_t TRMP_MAGIC = 0x54524D50;

// Shared session flags bitmask (backward-compatible with existing 246-byte layout)
constexpr uint32_t TRMP_FLAG_ACTIVE            = 1u << 0; // 0x01
constexpr uint32_t TRMP_FLAG_VAC_CHECKED       = 1u << 1; // 0x02
constexpr uint32_t TRMP_FLAG_RUST_VERIFIED     = 1u << 2; // 0x04
// Set by the in-game client when it consumes a ticket or receives InvalidTicket so
// the launcher refreshes a fresh single-use Ed25519 ticket immediately (~2s) instead
// of waiting for the periodic 45-60s timer. Cleared by launcher upon writing a new ticket.
constexpr uint32_t TRMP_FLAG_REFRESH_REQUESTED = 1u << 3; // 0x08
// Set by truckroad.dll as soon as it captures & pins the shared memory session on DLL
// startup so gamehelper.exe knows the ticket was safely handed off before exiting.
constexpr uint32_t TRMP_FLAG_CLIENT_READ       = 1u << 4; // 0x10

static_assert(sizeof(TruckRoadSharedSession) == 246, "TruckRoadSharedSession wire/SHM layout must remain 246 bytes");

} // namespace TruckRoad
