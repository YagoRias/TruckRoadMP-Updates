#pragma once

#include "protocol.hpp"
#include "interp_math.hpp"
#include "telemetry.hpp"
#include "vehicle_customization.hpp"

#include <string>
#include <vector>
#include <mutex>
#include <atomic>
#include <thread>
#include <chrono>
#include <unordered_map>
#include <unordered_set>
#include <array>
#include <winsock2.h>
#include <ws2tcpip.h>

namespace TruckRoad {

/// Sunucunun hız sınırı (km/s) - istemciye ServerNotice ile bildirilir.
///
/// Tek bir sunucuya bağlanıldığı için süreç genelinde paylaşılır: hem
/// ağ katmanı hem arayüz aynı değeri okur. Bağlantı yokken varsayılan
/// 130 km/s geçerlidir.
extern std::atomic<int> g_server_speed_limit_kph;

/// Sunucunun hız sınırı (km/s).
inline int server_speed_limit_kph() { return g_server_speed_limit_kph.load(); }

/// Connection state machine of the client.
enum class ConnectionState {
    Disconnected = 0,  // Not connected and no reconnect scheduled
    Connecting  = 1,  // Handshake in progress
    Connected   = 2,  // Handshake accepted, packets are flowing
    Reconnecting = 3, // Link lost, automatic reconnect running
    Kicked      = 4,  // Removed by an administrator
    Banned      = 5   // Banned by an administrator
};

/// Handshake result state exposed to the in-game lobby so it knows the exact
/// moment HandshakeAccepted arrives or if a server rejects the handshake.
enum class HandshakeStatus : uint8_t {
    Idle           = 0,
    Connecting     = 1,
    Connected      = 2,
    RejectedBanned = 3,
    RejectedAuth   = 4,
    Unreachable    = 5
};

struct RemotePlayer {
    uint32_t id = 0;
    uint64_t steam_id = 0;
    std::string name;
    std::string tag; // Optional extracted clan/VTC tag
    PlayerSyncPacket last_sync{};
    float distance_m = 0.0f;
    uint32_t ping_ms = 45;
    bool is_muted = false;
    std::chrono::steady_clock::time_point last_updated;

    /// Last accepted sequence number of this player. The server sends
    /// monotonic sequences, so a packet with sequence <= last_sequence is a
    /// duplicated / out of order packet and is ignored.
    uint32_t last_sequence = 0;
    bool has_sequence = false;

    /// Complete vehicle configuration of the remote player (paint, parts, trailer).
    VehicleCustomizationInfo customization;
    bool has_customization = false;

    uint32_t get_permanent_truckroad_id() const {
        if (steam_id > 76561197960265728ULL) {
            return static_cast<uint32_t>(steam_id - 76561197960265728ULL);
        }
        if (steam_id != 0) {
            return static_cast<uint32_t>(steam_id & 0x7FFFFFFF);
        }
        uint32_t hash = 5381;
        for (char c : name) hash = ((hash << 5) + hash) + static_cast<uint8_t>(c);
        return (hash & 0x7FFFFFFF);
    }
};

struct ChatEntry {
    uint8_t channel = 0;
    uint32_t sender_id = 0;
    std::string sender_name;
    std::string text;
    std::string time_str;
};

struct ClientWorldState {
    uint32_t game_time_minutes = 810; // 13:30
    float    time_scale = 6.0f;
    uint8_t  weather_id = 0;          // 0=Clear, 1=Cloudy, 2=Rain, 3=Storm
    float    rain_intensity = 0.0f;
    float    fog_intensity = 0.05f;
    int8_t   temperature_c = 19;
    bool     ai_traffic_enabled = true;
};

struct RemoteAiVehicle {
    uint32_t ai_id = 0;
    uint8_t  vehicle_type = 0; // 0=Car, 1=Truck, 2=Bus, 3=Van
    uint8_t  flags = 0;
    double   pos_x = 0.0;
    double   pos_y = 0.0;
    double   pos_z = 0.0;
    float    heading = 0.0f;
    float    speed_kph = 0.0f;
    float    distance_m = 0.0f;
    std::chrono::steady_clock::time_point last_updated;
};

/// Monotonic deadline helper for the frame rate independent PlayerSync
/// emission.
///
/// The old implementation checked the send timer once per RENDERED FRAME, so
/// the real period was ceil(frame_time / interval) * frame_time (144 FPS ->
/// 48 Hz, 30 FPS -> 30 Hz, 60 FPS -> 30<->60 Hz jitter). This helper keeps a
/// deadline that is advanced by exactly one interval, so the cadence only
/// depends on the wall clock and never on the frame rate.
struct PeriodicSender {
    std::chrono::steady_clock::time_point next_send{};
    bool armed = false;

    /// Restarts the cadence (the next send happens after one interval).
    void arm(std::chrono::steady_clock::time_point now, std::chrono::microseconds interval) {
        next_send = now + interval;
        armed = true;
    }

    /// Restarts the cadence - the next send happens immediately.
    void rearm_now(std::chrono::steady_clock::time_point now) {
        next_send = now;
        armed = true;
    }

    /// Returns true when the deadline was reached. The deadline is advanced by
    /// exactly one interval, so the average rate is exactly 1 / interval.
    /// When the caller was blocked for longer than one interval the deadline
    /// is resynchronised (no burst of catch up packets).
    bool due(std::chrono::steady_clock::time_point now, std::chrono::microseconds interval) {
        if (!armed) {
            arm(now, interval);
            return false;
        }
        if (now < next_send) {
            return false;
        }
        next_send += interval;
        if (next_send <= now) {
            next_send = now + interval;
        }
        return true;
    }

    /// Time until the next send (negative when the deadline is overdue).
    std::chrono::steady_clock::duration until(std::chrono::steady_clock::time_point now) const {
        return next_send - now;
    }
};

class NetworkClient {
public:
    NetworkClient();
    ~NetworkClient();

    bool start(const std::string& host, uint16_t port, const std::string& player_name, uint64_t steam_id = 76561198000000000ULL, const std::string& session_ticket = "");
    void stop();
    /// Configures local player identity without initiating a UDP connection.
    void set_player_identity(const std::string& player_name, uint64_t steam_id);
    /// Cleanly disconnects any active/pending session and connects to a newly chosen server.
    bool connect(const std::string& host, uint16_t port, const std::string& player_name, uint64_t steam_id, const std::string& session_ticket);
    /// Cleanly shuts down any previous session and resets handshake state.
    void disconnect_clean();
    /// Switches the target server cleanly. If already connected or connecting to
    /// the same host:port, keeps the existing session intact.
    bool switch_server(const std::string& host, uint16_t port);
    std::string get_host() const {
        std::lock_guard<std::mutex> lock(m_auth_mutex);
        return m_host;
    }
    uint16_t get_port() const {
        std::lock_guard<std::mutex> lock(m_auth_mutex);
        return m_port;
    }

    bool is_connected() const { return m_connected.load(); }
    bool is_reconnecting() const { return m_reconnecting.load(); }
    uint32_t get_reconnect_countdown() const { return m_reconnect_countdown_sec.load(); }
    std::string get_last_disconnect_reason() const { return m_last_disconnect_reason; }
    void set_disconnect_reason(const std::string& reason) { m_last_disconnect_reason = reason; }

    // Connection state machine
    ConnectionState get_connection_state() const { return m_connection_state.load(); }
    HandshakeStatus get_handshake_status() const { return m_handshake_status.load(); }
    std::string get_handshake_detail() const {
        std::lock_guard<std::mutex> lock(m_auth_mutex);
        return m_handshake_detail;
    }
    bool is_kicked() const { return m_connection_state.load() == ConnectionState::Kicked; }
    bool is_banned() const { return m_connection_state.load() == ConnectionState::Banned; }
    const std::string& get_kick_reason() const { return m_kick_reason; }
    const std::string& get_ban_reason() const { return m_ban_reason; }
    uint32_t get_ban_duration_sec() const { return m_ban_duration_sec.load(); }
    uint32_t get_reconnect_attempt() const { return m_reconnect_attempt.load(); }
    uint32_t get_max_reconnect_attempts() const { return MAX_RECONNECT_ATTEMPTS; }
    uint32_t get_local_player_id() const { return m_local_player_id.load(); }

    /// Sunucunun bildirdiği hız sınırı (km/s).
    ///
    /// Sınır SUNUCUNUN kararıdır: bağlantı kurulduğunda bir ServerNotice
    /// (SpeedLimit) ile gelir. Sunucuya ulaşılamıyorsa varsayılan değer
    /// kullanılır. Motor bu değere göre ayarlanır.
    int get_server_speed_limit_kph() const { return server_speed_limit_kph(); }
    uint32_t get_ping_ms() const { return m_ping_ms.load(); }
    std::string get_server_name() const { return m_server_name; }
    uint64_t get_steam_id() const { return m_steam_id; }
    void set_player_name(const std::string& name) {
        std::lock_guard<std::mutex> lock(m_players_mutex);
        m_player_name = name;
    }
    std::string get_player_name() const {
        std::lock_guard<std::mutex> lock(m_players_mutex);
        return m_player_name;
    }
    uint8_t get_tick_rate() const { return m_tick_rate.load(); }
    uint32_t get_sync_interval_us() const {
        uint8_t hz = m_tick_rate.load();
        if (hz == 0) hz = 60;
        return 1000000 / hz;
    }

    uint32_t get_local_truckroad_id() const {
        if (m_steam_id > 76561197960265728ULL) {
            return static_cast<uint32_t>(m_steam_id - 76561197960265728ULL);
        }
        if (m_steam_id != 0) {
            return static_cast<uint32_t>(m_steam_id & 0x7FFFFFFF);
        }
        return 100000 + m_local_player_id.load();
    }

    /// Oturum tokenı (128 bit) - sunucu handshake'ten sonra "TRMS" paketiyle
    /// gönderir. İstemci her paketin SONUNA ekleyerek sunucuya geri yankılar.
    ///
    /// GÜVENLİK: UDP kaynak adresi taklit edilebilir. Token, oturumun gerçek
    /// sahipliğini kanıtlar; token olmadan gelen paketler (muafiyet penceresi
    /// dışında) reddedilir.
    ///
    /// Protokolün paylaşılan paket yapısı DEĞİŞMEZ: yankı, paketin sonuna
    /// eklenen 21 baytlık ayrı bir "TRMS" imzasıdır.
    static constexpr size_t SESSION_TOKEN_LEN = 16;
    static constexpr uint32_t SESSION_TOKEN_MAGIC = 0x54524D53; // "TRMS"
    static constexpr uint8_t SESSION_TOKEN_VERSION = 0x01;
    static constexpr size_t SESSION_TOKEN_ECHO_LEN = 21; // magic(4)+ver(1)+token(16)

    void set_player_muted(uint32_t player_id, bool muted);
    bool is_player_muted(uint32_t player_id);

    /// True when the other players may collide with this vehicle.
    bool is_collision_enabled() const { return m_collision_enabled.load(); }

    /// Turns the collision with the other players on or off. The switch is
    /// sent with every sync packet, so the other clients know it.
    void set_collision_enabled(bool enabled) { m_collision_enabled.store(enabled); }

    /// True when the given remote player allows a collision with him.
    bool can_collide_with(uint32_t player_id) const;

    /// Immediately starts a new connection attempt (used by the "Şimdi Bağlan" button).
    void force_reconnect();

    /// Stops the multiplayer connection completely (used by the "Oyundan Çık" button).
    void disconnect_permanently();

    /// Publishes the latest local telemetry.
    ///
    /// The PlayerSync packets are NOT sent by the render thread any more: the
    /// render thread only publishes the telemetry here and the NETWORK thread
    /// emits the packets on its own monotonic schedule. The send cadence is
    /// therefore independent of the render frame rate (it used to be
    /// quantised to whole frames: 144 FPS -> 48 Hz, 30 FPS -> 30 Hz,
    /// 60 FPS -> 30<->60 Hz jitter).
    void publish_local_telemetry(const VehicleTelemetryData& data);

    /// Sends the local state immediately (legacy API).
    ///
    /// While the periodic sender is enabled (default) the call only publishes
    /// the telemetry - the network thread sends it with the next tick (max.
    /// one tick interval later). Disable the periodic sender to get the old
    /// "send right now" behaviour back.
    void send_sync(const VehicleTelemetryData& data);

    /// Enables / disables the network thread driven periodic PlayerSync.
    void set_periodic_sync_enabled(bool enabled) { m_periodic_sync_enabled.store(enabled); }
    bool is_periodic_sync_enabled() const { return m_periodic_sync_enabled.load(); }

    void send_chat(uint8_t channel, const std::string& message);
    void send_voice(const uint8_t* audio_payload, uint16_t length);
    void send_admin_command(uint8_t action, uint64_t target_steam_id, uint32_t target_player_id, uint32_t duration_sec, const std::string& reason);
    void send_tuning(uint8_t chassis_type, uint8_t cabin_type, uint8_t r, uint8_t g, uint8_t b, const std::vector<uint32_t>& accessories, const std::string& brand);
    /// Sends the complete local vehicle configuration (chunked).
    void send_vehicle_customization(const std::vector<VehicleCustomizationPacket>& chunks);
    /// Sends the exported vehicle definition (.sii) of the local truck / trailer.
    void send_vehicle_definition(const std::vector<VehicleDefinitionPacket>& chunks);
    void add_local_system_chat(const std::string& message);
    /// Local only alert message (rendered red in the chat - warnings and rejections).
    void add_local_alert_chat(const std::string& message);

    std::vector<RemotePlayer> get_players_snapshot(double local_x, double local_y, double local_z, float local_heading = 0.0f, float local_speed_kph = 0.0f);
    void get_players_snapshot(std::vector<RemotePlayer>& out, double local_x, double local_y, double local_z, float local_heading = 0.0f, float local_speed_kph = 0.0f);
    void get_ai_traffic_snapshot(std::vector<RemoteAiVehicle>& out, double local_x, double local_y, double local_z);
    ClientWorldState get_world_state() const;
    bool consume_pending_rollback(PlayerSyncPacket& out_rollback);
    std::vector<ChatEntry> get_chat_history();

    // Test Bot (Solo 2-Player Testing Simulation Mode)
    void set_test_bot_enabled(bool enabled);
    bool is_test_bot_enabled() const { return m_test_bot_enabled.load(); }
    void toggle_test_bot();
    void set_test_bot_formation(int mode) { m_test_bot_formation.store(mode); }
    int get_test_bot_formation() const { return m_test_bot_formation.load(); }
    void trigger_test_bot_voice();
    void trigger_test_bot_chat(const std::string& custom_text = "");

private:
    void network_thread_func();
    bool send_handshake();
    void send_ping();

    /// Sends a packet, appending the session-token echo when the server has
    /// granted one. Takes `m_send_mutex` itself.
    bool send_packet_with_session_token(const void* payload, size_t len);

    /// Same as above but the caller already holds `m_send_mutex`.
    bool send_packet_with_session_token_locked(const void* payload, size_t len);

    /// Builds and sends a PlayerSync packet right now.
    void send_sync_now(const VehicleTelemetryData& data);
    /// Network thread tick: sends the local state when the periodic deadline
    /// is reached (frame rate independent).
    void send_sync_periodic();
    /// Handles an incoming PlayerSync packet of a remote player.
    void handle_player_sync(const PlayerSyncPacket& sync);

    static constexpr uint32_t MAX_RECONNECT_ATTEMPTS = 10;

    /// The isolation radius is measured on the GROUND PLANE: a truck that
    /// drives 300 m below on a motorway overpass is not "too far away" and
    /// must not blink out of the world.
    static constexpr double kIsolationRadiusM = 500.0;
    /// Generous vertical tolerance of the isolation check (multi level
    /// interchanges are ~40 m apart, 400 m covers every map).
    static constexpr double kIsolationVerticalToleranceM = 400.0;
    /// A published local telemetry sample older than this is ignored (the
    /// render thread stopped publishing -> the game is paused / not in game).
    static constexpr int kLocalTelemetryMaxAgeMs = 250;

    std::string m_host;
    uint16_t m_port = 7777;
    std::string m_player_name;
    uint64_t m_steam_id = 76561198000000000ULL;
    std::string m_session_ticket;
    std::string m_server_name;
    mutable std::mutex m_auth_mutex;
    std::string m_last_sent_ticket;
    std::string m_rejected_ticket;
    std::atomic<bool> m_handshake_requested{false};
    std::atomic<bool> m_waiting_for_fresh_ticket{false};

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_connected{false};
    std::atomic<bool> m_reconnecting{false};
    std::atomic<uint32_t> m_reconnect_countdown_sec{0};
    std::atomic<ConnectionState> m_connection_state{ConnectionState::Disconnected};
    std::atomic<HandshakeStatus> m_handshake_status{HandshakeStatus::Idle};
    std::string m_handshake_detail;
    std::atomic<uint32_t> m_reconnect_attempt{0};
    std::atomic<uint32_t> m_ban_duration_sec{0};
    std::string m_kick_reason;
    std::string m_ban_reason;
    std::string m_last_disconnect_reason{"Sunucu baglantisi bekleniyor..."};
    std::atomic<uint32_t> m_local_player_id{0};
    std::atomic<uint32_t> m_ping_ms{0};
    /// True when the other players may collide with this vehicle. The flag is
    /// sent with every sync packet (FLAG_COLLISION_ALLOWED) and the native
    /// (engine) path uses it.
    std::atomic<bool> m_collision_enabled{true};

    /// Sunucudan alınan oturum tokenı (128 bit). `m_has_session_token` true
    /// olduğunda her gönderilen paketin sonuna yankı olarak eklenir.
    std::array<uint8_t, SESSION_TOKEN_LEN> m_session_token{};
    std::atomic<bool> m_has_session_token{false};
    std::atomic<uint8_t> m_tick_rate{60};
    std::atomic<double> m_local_pos_x{0.0};
    std::atomic<double> m_local_pos_y{0.0};
    std::atomic<double> m_local_pos_z{0.0};
    std::atomic<bool> m_has_local_pos{false};
    std::atomic<uint32_t> m_sequence{0};

    /// Latest local telemetry published by the render thread. The network
    /// thread sends it on its own schedule.
    std::mutex m_local_telemetry_mutex;
    VehicleTelemetryData m_local_telemetry{};
    std::chrono::steady_clock::time_point m_local_telemetry_stamp{};
    std::atomic<bool> m_periodic_sync_enabled{true};
    /// Deadline of the next periodic PlayerSync (network thread only).
    PeriodicSender m_sync_sender;

    SOCKET m_socket = INVALID_SOCKET;
    sockaddr_in m_server_addr{};
    std::mutex m_send_mutex;

    std::thread m_worker_thread;
    mutable std::mutex m_players_mutex;
    std::unordered_map<uint32_t, RemotePlayer> m_players;
    /// Persistent player_id -> display name cache (guarded by m_players_mutex)
    /// populated from PlayerSpawn and ChatMessage packets regardless of AOI range
    /// so players never show up as "Driver #N" when PlayerSync arrives first.
    std::unordered_map<uint32_t, std::string> m_known_player_names;
    /// Interpolation history of the remote players (guarded by
    /// m_players_mutex): the last N received states with their local receive
    /// timestamp.
    std::unordered_map<uint32_t, interp::History> m_player_histories;

    std::mutex m_ai_mutex;
    std::vector<RemoteAiVehicle> m_ai_vehicles;

    mutable std::mutex m_world_mutex;
    ClientWorldState m_world_state{};

    std::mutex m_rollback_mutex;
    PlayerSyncPacket m_pending_rollback{};
    std::atomic<bool> m_has_pending_rollback{false};

    std::mutex m_chat_mutex;
    std::vector<ChatEntry> m_chat_history;

    std::mutex m_muted_mutex;
    std::unordered_set<uint32_t> m_muted_players;

    std::chrono::steady_clock::time_point m_last_ping_sent;
    std::chrono::steady_clock::time_point m_last_pong_time{};
    std::chrono::steady_clock::time_point m_last_reconnect_tick{};

    // Solo 2-Player Test Bot State
    std::atomic<bool> m_test_bot_enabled{false};
    std::atomic<int> m_test_bot_formation{0}; // 0=Ahead, 1=Right Lane, 2=Behind, 3=Orbit
    uint64_t m_bot_start_time = 0;
};

} // namespace TruckRoad

