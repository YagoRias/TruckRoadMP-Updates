#pragma once

#include <cstdint>
#include <cstring>
#include <string>

namespace TruckRoad {

constexpr uint32_t MAGIC_HEADER = 0x504D5254; // "TRMP"
constexpr uint16_t PROTOCOL_VERSION = 1;

/// Server-authoritative speed limit in km/h.
///
/// The dedicated server uses the same value (SPEED_LIMIT) for its anti-cheat and
/// the client applies it to the game engine through the `g_truck_speed_limit`
/// configuration variable, so the limit is enforced by the physics itself and
/// not only by the network layer.
constexpr float TRUCKROAD_SPEED_LIMIT_KPH = 130.0f;

// Vehicle & Light Flags
constexpr uint32_t FLAG_BLINKER_LEFT    = 1 << 0;
constexpr uint32_t FLAG_BLINKER_RIGHT   = 1 << 1;
constexpr uint32_t FLAG_LIGHTS_PARKING  = 1 << 2;
constexpr uint32_t FLAG_LIGHTS_BEAM_LOW = 1 << 3;
constexpr uint32_t FLAG_LIGHTS_BEAM_HIGH= 1 << 4;
constexpr uint32_t FLAG_LIGHTS_BEACON   = 1 << 5;
constexpr uint32_t FLAG_LIGHTS_BRAKE    = 1 << 6;
constexpr uint32_t FLAG_LIGHTS_REVERSE  = 1 << 7;
constexpr uint32_t FLAG_LIGHTS_HAZARD   = 1 << 8;
constexpr uint32_t FLAG_TRAILER_ATTACHED= 1 << 9;
constexpr uint32_t FLAG_HORN            = 1 << 10;
constexpr uint32_t FLAG_AIR_HORN        = 1 << 11;
constexpr uint32_t FLAG_WIPERS          = 1 << 12;
constexpr uint32_t FLAG_IN_NCZ          = 1 << 13; // Inside No Collision Zone (Company/Service/Port)
constexpr uint32_t FLAG_GHOST_MODE      = 1 << 14; // Temporary Spawn/Teleport Ghost Protection
/// The player allows the other players to collide with his vehicle. The
/// native (engine) path uses it to enable or disable the collision between
/// the vehicles - the same switch that TruckersMP offers per player.
constexpr uint32_t FLAG_COLLISION_ALLOWED = 1 << 15;

enum class PacketType : uint8_t {
    HandshakeRequest  = 0x01,
    HandshakeResponse = 0x02,
    Ping              = 0x03,
    Pong              = 0x04,
    PlayerSync        = 0x05,
    PlayerSpawn       = 0x06,
    PlayerDespawn     = 0x07,
    ChatMessage       = 0x08,
    Disconnect        = 0x09,
    VoiceData         = 0x0A,
    AdminCommand      = 0x0B,
    WorldStateSync    = 0x0C,
    AiTrafficSync     = 0x0D,
    PlayerTuning      = 0x0E,
    WorldStateQuery   = 0x0F,
    VehicleCustomization = 0x10,
    ServerNotice      = 0x11,
    VehicleDefinition = 0x12,
    Unknown           = 0xFF
};

enum class AdminAction : uint8_t {
    Kick = 1,
    Ban  = 2,
    TPR  = 3,
    TPRK = 4
};

enum class HandshakeStatusCode : uint8_t {
    Ok                   = 0,
    VersionMismatch      = 1,
    ServerFull           = 2,
    Banned               = 3,
    InvalidName          = 4,
    InvalidTicket        = 5,
    SteamMismatch        = 6,
    AccountHijackBlocked = 7
};

#pragma pack(push, 1)

struct VoicePacket {
    uint32_t magic;             // 0x504D5254 ("TRMP")
    uint8_t  packet_type;       // 0x0A
    uint32_t sender_id;
    uint32_t sequence;
    uint16_t data_len;
    uint8_t  audio_payload[960]; // 16-bit 16kHz PCM audio chunk, ~30ms
};

struct HandshakeRequestPacket {
    uint32_t magic;             // 0x504D5254
    uint8_t  packet_type;       // 0x01
    uint16_t protocol_version;  // 1
    uint64_t steam_id;
    char     player_name[32];
    char     session_ticket[128]; // Cryptographically signed session ticket
};

struct HandshakeResponsePacket {
    uint32_t magic;             // 0x504D5254
    uint8_t  packet_type;       // 0x02
    uint8_t  status;            // 0=OK
    uint32_t assigned_player_id;
    uint8_t  tick_rate;
    uint16_t aoi_radius_m;
    char     server_name[48];
};

struct PlayerSyncPacket {
    uint32_t magic;             // 0x504D5254 ("TRMP")
    uint8_t  packet_type;       // 0x05
    uint32_t player_id;         // Assigned by server
    uint32_t sequence;          // Incrementing counter
    uint32_t timestamp_ms;      // Local game time
    double   pos_x;             // ETS2 World coordinates
    double   pos_y;             // Altitude / Height
    double   pos_z;
    float    heading;           // Yaw (steering orientation)
    float    pitch;
    float    roll;
    float    speed_kph;         // Vehicle speed in km/h
    float    steer_angle;       // Normalized steer (-1.0 to +1.0)
    uint32_t flags;             // Bitflags for lights/signals/trailer
    char     truck_model_id[16];// e.g. "scania_s"
    // ── Extended visual state (exact remote replication) ──────────────────
    float    wheel_rotation;    // Accumulated wheel spin angle (radians)
    float    trailer_yaw;       // Trailer articulation vs truck heading (degrees)
    float    trailer_pitch;     // Trailer pitch/roll (degrees)
    double   trailer_pos_x;     // Trailer pivot position (world space)
    double   trailer_pos_y;
    double   trailer_pos_z;
    uint32_t light_state;       // LSTATE_* extended light bits
};

// Extended light state (LSTATE_*). The classic FLAG_* bitmask above is kept
// unchanged for backwards compatibility; these bits carry the additional
// lamp states needed to reproduce a remote truck exactly.
constexpr uint32_t LSTATE_BEACON_ON          = 1 << 0;  // rotating beacon / hazard bar
constexpr uint32_t LSTATE_BRAKE_LIGHT        = 1 << 1;  // brake lamp lit
constexpr uint32_t LSTATE_REVERSE           = 1 << 2;  // reverse lamps
constexpr uint32_t LSTATE_BLINKER_LEFT_TRL   = 1 << 3;  // trailer left blinker
constexpr uint32_t LSTATE_BLINKER_RIGHT_TRL  = 1 << 4;  // trailer right blinker
constexpr uint32_t LSTATE_HEADLIGHT_LOW      = 1 << 5;
constexpr uint32_t LSTATE_HEADLIGHT_HIGH     = 1 << 6;
constexpr uint32_t LSTATE_PARKING            = 1 << 7;
constexpr uint32_t LSTATE_HAZARD             = 1 << 8;
constexpr uint32_t LSTATE_WIPERS             = 1 << 9;
constexpr uint32_t LSTATE_HORN               = 1 << 10;
constexpr uint32_t LSTATE_ENGINE_ON          = 1 << 11;

// Compile-time guards: the Rust side (shared/src/packet.rs) MUST declare the
// exact same layout. A mismatch is a wire-format break, so it fails the build
// here instead of silently corrupting the stream.
static_assert(sizeof(PlayerSyncPacket) == 121, "PlayerSyncPacket layout must match shared/src/packet.rs");

struct PlayerSpawnPacket {
    uint32_t magic;             // 0x504D5254 ("TRMP")
    uint8_t  packet_type;       // 0x06
    uint32_t player_id;
    uint64_t steam_id;
    char     player_name[32];
    char     truck_model[32];
    char     trailer_model[32];
    double   initial_pos_x;
    double   initial_pos_y;
    double   initial_pos_z;
    float    initial_heading;
};

struct PlayerDespawnPacket {
    uint32_t magic;             // 0x504D5254 ("TRMP")
    uint8_t  packet_type;       // 0x07
    uint32_t player_id;
};

struct ChatPacket {
    uint32_t magic;             // 0x504D5254
    uint8_t  packet_type;       // 0x08
    uint8_t  channel;           // 0=Global, 1=Local, 2=System
    uint32_t sender_id;
    char     sender_name[24];
    char     message[128];
};

struct PingPongPacket {
    uint32_t magic;             // 0x504D5254
    uint8_t  packet_type;       // 0x03 (Ping) or 0x04 (Pong)
    uint32_t sequence;
    uint64_t timestamp_ms;      // Ping: istemci saati. Pong: SUNUCU saati (epoch ms).
};

struct AdminCommandPacket {
    uint32_t magic;             // 0x504D5254 ("TRMP")
    uint8_t  packet_type;       // 0x0B (AdminCommand)
    uint64_t admin_steam_id;
    uint8_t  action_type;       // 1=Kick, 2=Ban, 3=TPR, 4=TPRK
    uint64_t target_steam_id;
    uint32_t target_player_id;
    uint32_t duration_seconds;  // 0 for permanent, or seconds for temporary ban
    char     reason[64];
};

struct WorldStateSyncPacket {
    uint32_t magic;             // 0x504D5254 ("TRMP")
    uint8_t  packet_type;       // 0x0C (WorldStateSync)
    uint32_t server_tick;
    uint32_t game_time_minutes; // Minutes since midnight (0..1439)
    float    time_scale;        // Time progression multiplier
    uint8_t  weather_id;        // 0=Clear, 1=Cloudy, 2=Rain, 3=Storm
    float    rain_intensity;    // 0.0f .. 1.0f
    float    fog_intensity;     // 0.0f .. 1.0f
    int8_t   temperature_c;     // Celsius
    uint8_t  ai_traffic_enabled;// 1=Active, 0=Disabled
};

constexpr size_t MAX_AI_TRAFFIC_PER_PACKET = 16;

struct AiTrafficVehicleEntry {
    uint32_t ai_id;             // 900000 + index
    uint8_t  vehicle_type;      // 0=Car, 1=Truck, 2=Bus, 3=Van
    uint8_t  flags;             // Bit 0: headlights, Bit 1: brake, Bit 2: blinker_l, Bit 3: blinker_r
    double   pos_x;
    double   pos_y;
    double   pos_z;
    float    heading;           // Degrees 0..360
    float    speed_kph;         // km/h
};

struct AiTrafficSyncPacket {
    uint32_t magic;             // 0x504D5254 ("TRMP")
    uint8_t  packet_type;       // 0x0D (AiTrafficSync)
    uint32_t server_tick;
    uint8_t  count;             // 0..16
    AiTrafficVehicleEntry vehicles[MAX_AI_TRAFFIC_PER_PACKET];
};

constexpr size_t MAX_TUNING_ACCESSORIES = 32;

struct PlayerTuningPacket {
    uint32_t magic;             // 0x504D5254 ("TRMP")
    uint8_t  packet_type;       // 0x0E (PlayerTuning)
    uint32_t player_id;
    uint8_t  chassis_type;      // 0=4x2, 1=6x2, 2=6x4, 3=8x4
    uint8_t  cabin_type;        // 0=Normal/Day, 1=Highline/Sleeper, 2=Topline/XXL
    uint8_t  color_r;           // RGB Paint Tint
    uint8_t  color_g;
    uint8_t  color_b;
    uint8_t  accessory_count;   // Anti-crash clamped <= 32
    uint32_t accessory_ids[MAX_TUNING_ACCESSORIES]; // Accessory IDs
    char     truck_brand[16];   // e.g. "scania", "volvo", "mercedes", "man", "daf"
};

// ---------------------------------------------------------------------------
// Vehicle Customization Packet (0x10)
// ---------------------------------------------------------------------------
// Full local vehicle configuration (truck + trailer). The configuration is
// serialized as a compact text blob and transferred in UDP sized chunks, so a
// complete accessory list (bumper, led bars, wheels, paint, plate, cabin
// accessories, ...) always fits into the protocol without a fixed limit.
//
// The blob is produced from the game's own "cheat export_truck" /
// "cheat export_trailer" output, which contains the original definition paths
// of every selected part. Paths are applied as they are: no DLC ownership
// check and no fallback model is used, so a Krone/Schwarzmueller trailer or a
// tuning pack shows up in its original shape on clients without that DLC.
// ---------------------------------------------------------------------------
constexpr uint16_t VEHICLE_CUSTOMIZATION_CHUNK_SIZE = 1000;
constexpr uint8_t  VEHICLE_CUSTOMIZATION_MAX_CHUNKS = 16;

struct VehicleCustomizationPacket {
    uint32_t magic;             // 0x504D5254 ("TRMP")
    uint8_t  packet_type;       // 0x10 (VehicleCustomization)
    uint8_t  chunk_index;       // 0..chunk_count-1
    uint8_t  chunk_count;       // total number of chunks
    uint16_t payload_len;       // valid bytes in payload[]
    uint32_t player_id;         // authoritative id (server rewrites it)
    uint32_t config_hash;       // FNV-1a hash of the complete blob
    char     payload[VEHICLE_CUSTOMIZATION_CHUNK_SIZE];
};

// ---------------------------------------------------------------------------
// Server Notice Packet (0x11) - kick / ban information
// ---------------------------------------------------------------------------
enum class ServerNoticeType : uint8_t {
    Kick = 1,
    Ban  = 2,
    /// Sunucunun hız sınırı. `duration_seconds` alanında km/s değeri taşınır
    /// (ör. 130). İstemci bunu motora uygular: sınır sunucunun kararıdır,
    /// istemcideki sabit değer yalnızca bağlantı öncesi varsayılandır.
    SpeedLimit = 3
};

struct ServerNoticePacket {
    uint32_t magic;             // 0x504D5254 ("TRMP")
    uint8_t  packet_type;       // 0x11 (ServerNotice)
    uint8_t  notice_type;       // 1=Kick, 2=Ban
    uint16_t reason_len;        // length of the reason text
    uint32_t duration_seconds;  // ban duration (0 = permanent)
    char     reason[128];
};

// ---------------------------------------------------------------------------
// Vehicle Definition Packet (0x12)
// ---------------------------------------------------------------------------
// The complete vehicle definition of a remote player (the raw .sii that the game
// itself produces with "cheat export_truck" / "cheat export_trailer").
//
// The definition is the only way to reproduce a remote truck with ALL of its
// modifications (bumper, led bars, wheels, paint, plate, cabin equipment and the
// complete trailer) inside the game engine, because the engine loads the
// vehicle from exactly such a definition file.
// ---------------------------------------------------------------------------
constexpr uint16_t VEHICLE_DEFINITION_CHUNK_SIZE = 1000;
constexpr uint8_t  VEHICLE_DEFINITION_MAX_CHUNKS = 96; // up to 96 KB per definition
constexpr uint8_t  VEHICLE_DEFINITION_STREAM_TRUCK = 0;
constexpr uint8_t  VEHICLE_DEFINITION_STREAM_TRAILER = 1;

struct VehicleDefinitionPacket {
    uint32_t magic;             // 0x504D5254 ("TRMP")
    uint8_t  packet_type;       // 0x12 (VehicleDefinition)
    uint8_t  stream_id;         // 0 = truck definition, 1 = trailer definition
    uint8_t  chunk_index;       // 0..chunk_count-1
    uint8_t  chunk_count;       // total number of chunks
    uint16_t payload_len;       // valid bytes in payload[]
    uint32_t player_id;         // authoritative id (server rewrites it)
    char     payload[VEHICLE_DEFINITION_CHUNK_SIZE];
};

#pragma pack(pop)

} // namespace TruckRoad

