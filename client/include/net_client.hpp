#pragma once

#include "protocol.hpp"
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
#include <winsock2.h>
#include <ws2tcpip.h>

namespace TruckRoad {

/// Connection state machine of the client.
enum class ConnectionState {
    Disconnected = 0,  // Not connected and no reconnect scheduled
    Connecting  = 1,  // Handshake in progress
    Connected   = 2,  // Handshake accepted, packets are flowing
    Reconnecting = 3, // Link lost, automatic reconnect running
    Kicked      = 4,  // Removed by an administrator
    Banned      = 5   // Banned by an administrator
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

class NetworkClient {
public:
    NetworkClient();
    ~NetworkClient();

    bool start(const std::string& host, uint16_t port, const std::string& player_name, uint64_t steam_id = 76561198000000000ULL, const std::string& session_ticket = "");
    void stop();

    bool is_connected() const { return m_connected.load(); }
    bool is_reconnecting() const { return m_reconnecting.load(); }
    uint32_t get_reconnect_countdown() const { return m_reconnect_countdown_sec.load(); }
    std::string get_last_disconnect_reason() const { return m_last_disconnect_reason; }
    void set_disconnect_reason(const std::string& reason) { m_last_disconnect_reason = reason; }

    // Connection state machine
    ConnectionState get_connection_state() const { return m_connection_state.load(); }
    bool is_kicked() const { return m_connection_state.load() == ConnectionState::Kicked; }
    bool is_banned() const { return m_connection_state.load() == ConnectionState::Banned; }
    const std::string& get_kick_reason() const { return m_kick_reason; }
    const std::string& get_ban_reason() const { return m_ban_reason; }
    uint32_t get_ban_duration_sec() const { return m_ban_duration_sec.load(); }
    uint32_t get_reconnect_attempt() const { return m_reconnect_attempt.load(); }
    uint32_t get_max_reconnect_attempts() const { return MAX_RECONNECT_ATTEMPTS; }
    uint32_t get_local_player_id() const { return m_local_player_id.load(); }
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

    void set_player_muted(uint32_t player_id, bool muted);
    bool is_player_muted(uint32_t player_id);

    /// Immediately starts a new connection attempt (used by the "Şimdi Bağlan" button).
    void force_reconnect();

    /// Stops the multiplayer connection completely (used by the "Oyundan Çık" button).
    void disconnect_permanently();

    void send_sync(const VehicleTelemetryData& data);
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
    void send_handshake();
    void send_ping();

    static constexpr uint32_t MAX_RECONNECT_ATTEMPTS = 10;

    std::string m_host;
    uint16_t m_port = 7777;
    std::string m_player_name;
    uint64_t m_steam_id = 76561198000000000ULL;
    std::string m_session_ticket;
    std::string m_server_name;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_connected{false};
    std::atomic<bool> m_reconnecting{false};
    std::atomic<uint32_t> m_reconnect_countdown_sec{0};
    std::atomic<ConnectionState> m_connection_state{ConnectionState::Disconnected};
    std::atomic<uint32_t> m_reconnect_attempt{0};
    std::atomic<uint32_t> m_ban_duration_sec{0};
    std::string m_kick_reason;
    std::string m_ban_reason;
    std::string m_last_disconnect_reason{"Sunucu baglantisi bekleniyor..."};
    std::atomic<uint32_t> m_local_player_id{0};
    std::atomic<uint32_t> m_ping_ms{0};
    std::atomic<uint8_t> m_tick_rate{60};
    std::atomic<double> m_local_pos_x{0.0};
    std::atomic<double> m_local_pos_y{0.0};
    std::atomic<double> m_local_pos_z{0.0};
    std::atomic<bool> m_has_local_pos{false};
    uint32_t m_sequence = 0;

    SOCKET m_socket = INVALID_SOCKET;
    sockaddr_in m_server_addr{};
    std::mutex m_send_mutex;

    std::thread m_worker_thread;
    mutable std::mutex m_players_mutex;
    std::unordered_map<uint32_t, RemotePlayer> m_players;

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

