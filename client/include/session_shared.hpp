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
constexpr uint32_t TRMP_MAGIC = 0x54524D50;

} // namespace TruckRoad
