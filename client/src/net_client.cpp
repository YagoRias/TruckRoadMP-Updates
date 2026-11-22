#include "net_client.hpp"
#include "vehicle_manager.hpp"
#include "voice_chat.hpp"
#include "sii_injector.hpp"
#include "actor_injector.hpp"
#include "session_shared.hpp"
#include "world_events.hpp"
#include <cmath>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <fstream>
#include <vector>

#pragma comment(lib, "ws2_32.lib")

namespace TruckRoad {

// Sunucunun hiz siniri (km/s) - ServerNotice ile gelir.
std::atomic<int> g_server_speed_limit_kph{130};

namespace {

/// Reads the session from the shared memory the launcher publishes.
///
/// The launcher REFRESHES the signed ticket there: a ticket is only valid
/// for a few minutes and the server also rejects a ticket that was already
/// used. The client therefore reads it again before every handshake -
/// otherwise every reconnect would keep using the expired ticket and would
/// be rejected with "InvalidTicket" forever.
///
/// `expected_steam_id` guards against cross-account pollution when a manual
/// CLI test session runs alongside a background launcher logged into another
/// account.
bool refresh_session_from_shared_memory(uint64_t expected_steam_id,
                                        const std::string& target_host,
                                        uint16_t target_port,
                                        std::string& user,
                                        std::string& ticket) {
    HANDLE hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, TRMP_SHARED_MEM_NAME);
    if (!hMap) return false;

    const auto* session = static_cast<const TruckRoadSharedSession*>(
        MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, sizeof(TruckRoadSharedSession)));
    bool ok = false;
    if (session && session->magic == TRMP_MAGIC) {
        const bool steam_matches =
            (expected_steam_id == 0 || session->steam_id == 0 ||
             session->steam_id == expected_steam_id);
        const bool target_matches =
            (target_host.empty() || session->server_host[0] == '\0' ||
             (target_host == session->server_host &&
              (target_port == 0 || session->server_port == 0 || target_port == session->server_port)));
        if (steam_matches) {
            if (session->username[0] != '\0') {
                user.assign(session->username, strnlen(session->username, sizeof(session->username)));
            }
            if (target_matches && session->session_ticket[0] != '\0') {
                ticket.assign(session->session_ticket, strnlen(session->session_ticket, sizeof(session->session_ticket)));
                ok = true;
            }
        }
    }
    if (session) UnmapViewOfFile(session);
    CloseHandle(hMap);
    return ok;
}

/// Signals the launcher via shared-memory `flags` bit TRMP_FLAG_REFRESH_REQUESTED
/// to fetch and publish a fresh single-use Ed25519 ticket immediately (~2 s).
bool request_ticket_refresh_in_shared_memory(uint64_t expected_steam_id) {
    HANDLE hMap = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, TRMP_SHARED_MEM_NAME);
    if (!hMap) return false;

    auto* session = static_cast<TruckRoadSharedSession*>(
        MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(TruckRoadSharedSession)));
    bool signaled = false;
    if (session && session->magic == TRMP_MAGIC) {
        const bool steam_matches =
            (expected_steam_id == 0 || session->steam_id == 0 ||
             session->steam_id == expected_steam_id);
        if (steam_matches) {
            session->flags |= TRMP_FLAG_REFRESH_REQUESTED;
            signaled = true;
        }
    }
    if (session) UnmapViewOfFile(session);
    CloseHandle(hMap);
    return signaled;
}

} // namespace

static std::vector<std::string> GetNetLogPaths() {
    std::vector<std::string> paths;
    paths.push_back("truckroad_client.log");

    char userProfile[MAX_PATH] = { 0 };
    if (GetEnvironmentVariableA("USERPROFILE", userProfile, sizeof(userProfile)) > 0) {
        paths.push_back(std::string(userProfile) + "\\Desktop\\truckroad_client.log");
    }

    char appData[MAX_PATH] = { 0 };
    if (GetEnvironmentVariableA("APPDATA", appData, sizeof(appData)) > 0) {
        paths.push_back(std::string(appData) + "\\truckroad-launcher\\client.log");
    }

    return paths;
}

static void NetLog(const std::string& msg) {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    char timeBuf[32] = { 0 };
    std::strftime(timeBuf, sizeof(timeBuf), "%Y-%m-%d %H:%M:%S", std::localtime(&tt));

    std::string formatted = "[" + std::string(timeBuf) + "] [Network] " + msg;

    for (const auto& p : GetNetLogPaths()) {
        try {
            std::ofstream ofs(p, std::ios::app);
            if (ofs.is_open()) {
                ofs << formatted << std::endl;
            }
        } catch (...) {}
    }
}

NetworkClient::NetworkClient() {
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    m_players.reserve(256);
    m_ai_vehicles.reserve(32);
    m_chat_history.reserve(256);
    m_muted_players.reserve(128);
}

NetworkClient::~NetworkClient() {
    stop();
    WSACleanup();
}

bool NetworkClient::start(const std::string& host, uint16_t port, const std::string& player_name, uint64_t steam_id, const std::string& session_ticket) {
    if (m_running.load()) {
        return true;
    }

    m_host = host;
    m_port = port;
    m_player_name = player_name;
    m_steam_id = (steam_id != 0) ? steam_id : 76561198000000000ULL;
    m_session_ticket = session_ticket;

    m_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (m_socket == INVALID_SOCKET) {
        return false;
    }

    // Set non-blocking
    u_long mode = 1;
    ioctlsocket(m_socket, FIONBIO, &mode);

    // Increase UDP receive & send kernel buffers to 512 KB to eliminate packet queue drops / 1200ms ping spikes
    int sock_buf_size = 512 * 1024;
    setsockopt(m_socket, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&sock_buf_size), sizeof(sock_buf_size));
    setsockopt(m_socket, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&sock_buf_size), sizeof(sock_buf_size));

    // Disable WSAECONNRESET on UDP socket (fixes Windows dropping UDP if ICMP port unreachable occurred)
    #define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
    BOOL bNewBehavior = FALSE;
    DWORD dwBytesReturned = 0;
    WSAIoctl(m_socket, SIO_UDP_CONNRESET, &bNewBehavior, sizeof(bNewBehavior), NULL, 0, &dwBytesReturned, NULL, NULL);

    memset(&m_server_addr, 0, sizeof(m_server_addr));
    m_server_addr.sin_family = AF_INET;
    m_server_addr.sin_port = htons(port);
    if (inet_pton(AF_INET, host.c_str(), &m_server_addr.sin_addr) <= 0) {
        // Resolve hostname (DNS resolution for e.g. olivia.hidencloud.com)
        struct addrinfo hints{}, *res = nullptr;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        if (getaddrinfo(host.c_str(), nullptr, &hints, &res) == 0 && res) {
            m_server_addr.sin_addr = reinterpret_cast<sockaddr_in*>(res->ai_addr)->sin_addr;
            freeaddrinfo(res);
        }
    }

    m_connected.store(false);
    m_reconnecting.store(false);
    m_reconnect_attempt.store(0);
    m_reconnect_countdown_sec.store(5);
    m_connection_state.store(ConnectionState::Connecting);
    m_handshake_status.store(HandshakeStatus::Connecting);
    m_has_session_token.store(false);
    m_waiting_for_fresh_ticket.store(false);
    {
        std::lock_guard<std::mutex> lock(m_auth_mutex);
        m_handshake_detail.clear();
        m_last_sent_ticket.clear();
        m_rejected_ticket.clear();
    }
    const auto start_now = std::chrono::steady_clock::now();
    m_last_reconnect_tick = start_now;
    m_last_pong_time = start_now;

    // Schedule the initial handshake exclusively on the network thread so that
    // start(), force_reconnect() and the auto-reconnect loop can NEVER race and
    // emit two identical single-use tickets simultaneously (which previously
    // caused the second packet to trigger TICKET_ALREADY_USED -> InvalidTicket!).
    m_handshake_requested.store(true);

    m_running.store(true);
    // The first periodic PlayerSync is sent one tick after the connection was
    // established (the deadline is maintained by the network thread).
    m_sync_sender.arm(start_now, std::chrono::microseconds(get_sync_interval_us()));
    m_worker_thread = std::thread(&NetworkClient::network_thread_func, this);

    return true;
}

void NetworkClient::stop() {
    if (!m_running.load()) {
        return;
    }

    // Send disconnect packet
    if (m_connected.load() && m_socket != INVALID_SOCKET) {
        uint8_t dc_pkt[5];
        memcpy(dc_pkt, &MAGIC_HEADER, 4);
        dc_pkt[4] = static_cast<uint8_t>(PacketType::Disconnect);
        send_packet_with_session_token(dc_pkt, 5);
    }

    m_running.store(false);
    if (m_worker_thread.joinable()) {
        m_worker_thread.join();
    }

    if (m_socket != INVALID_SOCKET) {
        closesocket(m_socket);
        m_socket = INVALID_SOCKET;
    }

    m_connected.store(false);
    WorldEventsManager::get().on_disconnect();
}

void NetworkClient::set_player_identity(const std::string& player_name, uint64_t steam_id) {
    {
        std::lock_guard<std::mutex> lock(m_auth_mutex);
        if (!player_name.empty()) {
            m_player_name = player_name;
        }
        if (steam_id != 0) {
            m_steam_id = steam_id;
        }
    }
    {
        std::lock_guard<std::mutex> lock(m_players_mutex);
        if (!player_name.empty()) {
            m_player_name = player_name;
        }
    }
}

void NetworkClient::disconnect_clean() {
    stop();

    std::vector<uint32_t> player_ids;
    {
        std::lock_guard<std::mutex> lock(m_players_mutex);
        for (const auto& kv : m_players) {
            player_ids.push_back(kv.first);
        }
        m_players.clear();
        m_player_histories.clear();
        m_known_player_names.clear();
    }
    for (uint32_t pid : player_ids) {
        RemoteVehicleManager::get().despawn_vehicle(pid);
    }
    {
        std::lock_guard<std::mutex> lock(m_ai_mutex);
        m_ai_vehicles.clear();
    }
    AiTrafficSyncPacket empty_ai{};
    empty_ai.magic = MAGIC_HEADER;
    empty_ai.packet_type = static_cast<uint8_t>(PacketType::AiTrafficSync);
    empty_ai.count = 0;
    RemoteVehicleManager::get().update_ai_traffic_batch(empty_ai);

    m_connected.store(false);
    m_reconnecting.store(false);
    m_reconnect_attempt.store(0);
    m_reconnect_countdown_sec.store(0);
    m_connection_state.store(ConnectionState::Disconnected);
    m_handshake_status.store(HandshakeStatus::Idle);
    m_has_session_token.store(false);
    m_waiting_for_fresh_ticket.store(false);
    m_handshake_requested.store(false);
    {
        std::lock_guard<std::mutex> lock(m_auth_mutex);
        m_handshake_detail.clear();
        m_last_sent_ticket.clear();
        m_rejected_ticket.clear();
        m_ban_reason.clear();
        m_kick_reason.clear();
    }
}

bool NetworkClient::connect(const std::string& host, uint16_t port, const std::string& player_name,
                            uint64_t steam_id, const std::string& session_ticket) {
    if (host.empty() || port == 0) {
        return false;
    }
    disconnect_clean();
    const std::string effective_name = !player_name.empty() ? player_name : "Trucker_01";
    const uint64_t effective_sid = (steam_id != 0) ? steam_id : m_steam_id;
    return start(host, port, effective_name, effective_sid, session_ticket);
}

bool NetworkClient::switch_server(const std::string& host, uint16_t port) {
    if (host.empty() || port == 0) {
        return false;
    }

    std::string current_host;
    uint16_t current_port = 0;
    std::string player_name;
    uint64_t steam_id = 0;
    std::string session_ticket;
    {
        std::lock_guard<std::mutex> lock(m_auth_mutex);
        current_host = m_host;
        current_port = m_port;
        player_name = m_player_name;
        steam_id = m_steam_id;
        session_ticket = m_session_ticket;
    }

    const ConnectionState st = m_connection_state.load();
    const bool same_target = (current_host == host && current_port == port);
    if (same_target && m_running.load()) {
        if (m_connected.load() || st == ConnectionState::Connecting || st == ConnectionState::Reconnecting) {
            return true;
        }
        force_reconnect();
        return true;
    }

    NetLog("Switching server target from " + current_host + ":" + std::to_string(current_port) +
           " to " + host + ":" + std::to_string(port));

    stop();

    {
        std::lock_guard<std::mutex> lock(m_players_mutex);
        m_players.clear();
        m_player_histories.clear();
    }
    {
        std::lock_guard<std::mutex> lock(m_ai_mutex);
        m_ai_vehicles.clear();
    }

    if (player_name.empty()) {
        player_name = "Trucker_01";
    }
    return start(host, port, player_name, steam_id, session_ticket);
}

bool NetworkClient::send_handshake() {
    // The launcher refreshes the signed ticket in the shared memory while the
    // game runs - read it again before every handshake so a reconnect uses a
    // valid ticket instead of the expired or already-used one from the start.
    std::string player_name;
    std::string ticket;
    {
        std::lock_guard<std::mutex> lock(m_auth_mutex);
        std::string user = m_player_name;
        std::string shm_ticket = m_session_ticket;
        if (refresh_session_from_shared_memory(m_steam_id, m_host, m_port, user, shm_ticket)) {
            m_player_name = user;
            m_session_ticket = shm_ticket;
        }
        player_name = m_player_name;
        ticket = m_session_ticket;

        // Never resend a single-use ticket that the server has already rejected
        // with InvalidTicket! Instead request an on-demand refresh from the
        // launcher and wait for a fresh ticket to appear in shared memory.
        if (!ticket.empty() && ticket == m_rejected_ticket) {
            bool has_shm = request_ticket_refresh_in_shared_memory(m_steam_id);
            m_waiting_for_fresh_ticket.store(has_shm);
            if (has_shm) {
                NetLog("Waiting for launcher to publish a fresh ticket in shared memory (skipping known-rejected ticket).");
                return false;
            }
            // No launcher shared memory present (e.g. manual env-var launch):
            // avoid spamming a guaranteed-rejected ticket indefinitely.
            NetLog("No launcher shared memory available to refresh rejected ticket.");
            return false;
        }

        m_last_sent_ticket = ticket;
    }
    m_waiting_for_fresh_ticket.store(false);

    // Clear any stale session token from a previous session so HandshakeRequest
    // is sent cleanly without an outdated 21-byte TRMS echo trailer.
    m_has_session_token.store(false);

    HandshakeRequestPacket pkt{};
    pkt.magic = MAGIC_HEADER;
    pkt.packet_type = static_cast<uint8_t>(PacketType::HandshakeRequest);
    pkt.protocol_version = PROTOCOL_VERSION;
    pkt.steam_id = m_steam_id;
    strncpy(pkt.player_name, player_name.c_str(), sizeof(pkt.player_name) - 1);
    strncpy(pkt.session_ticket, ticket.c_str(), sizeof(pkt.session_ticket) - 1);

    NetLog("Sending HandshakeRequest to " + m_host + ":" + std::to_string(m_port) +
           " as '" + player_name + "' (SteamID: " + std::to_string(m_steam_id) +
           ", Ticket: " + (ticket.empty() ? "NONE" : "SIGNED_RUST_TICKET") + ")");
    send_packet_with_session_token(&pkt, sizeof(pkt));
    return true;
}

static uint32_t g_sync_count = 0;

void NetworkClient::send_ping() {
    PingPongPacket ping{};
    ping.magic = MAGIC_HEADER;
    ping.packet_type = static_cast<uint8_t>(PacketType::Ping);
    ping.sequence = ++m_sequence;
    ping.timestamp_ms = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count()
    );

    m_last_ping_sent = std::chrono::steady_clock::now();
    send_packet_with_session_token(&ping, sizeof(ping));
}

void NetworkClient::publish_local_telemetry(const VehicleTelemetryData& data) {
    std::lock_guard<std::mutex> lock(m_local_telemetry_mutex);
    m_local_telemetry = data;
    m_local_telemetry_stamp = std::chrono::steady_clock::now();
}

bool NetworkClient::send_packet_with_session_token_locked(const void* payload, size_t len) {
    // NOT: `m_send_mutex` ZATEN alınmış olmalıdır.
    if (!m_has_session_token.load()) {
        sendto(m_socket, reinterpret_cast<const char*>(payload), static_cast<int>(len), 0,
               reinterpret_cast<const sockaddr*>(&m_server_addr), sizeof(m_server_addr));
        return true;
    }
    // Oturum tokenı yankısı: paketin SONUNA 21 bayt eklenir (magic + version +
    // token). Paylaşılan paket yapısı değişmez.
    std::vector<uint8_t> frame(len + SESSION_TOKEN_ECHO_LEN);
    memcpy(frame.data(), payload, len);
    uint32_t tok_magic = SESSION_TOKEN_MAGIC;
    memcpy(frame.data() + len, &tok_magic, 4);
    frame[len + 4] = SESSION_TOKEN_VERSION;
    memcpy(frame.data() + len + 5, m_session_token.data(), SESSION_TOKEN_LEN);
    sendto(m_socket, reinterpret_cast<const char*>(frame.data()),
           static_cast<int>(frame.size()), 0,
           reinterpret_cast<const sockaddr*>(&m_server_addr), sizeof(m_server_addr));
    return true;
}

bool NetworkClient::send_packet_with_session_token(const void* payload, size_t len) {
    std::lock_guard<std::mutex> lock(m_send_mutex);
    return send_packet_with_session_token_locked(payload, len);
}

void NetworkClient::send_sync(const VehicleTelemetryData& data) {
    // The render thread only PUBLISHES the telemetry. The packet itself is
    // sent by the network thread (send_sync_periodic) so that the send
    // cadence does not depend on the render frame rate any more.
    publish_local_telemetry(data);

    if (m_periodic_sync_enabled.load()) {
        // The network thread owns the cadence - sending here as well would
        // double the packet rate and tie it to the frame rate again.
        return;
    }
    send_sync_now(data);
}

void NetworkClient::send_sync_now(const VehicleTelemetryData& data) {
    if (!m_connected.load() || m_socket == INVALID_SOCKET) {
        return;
    }
    // Do not broadcast driving position packets while sitting in the ETS2 Main Menu / Loading Screen
    if (!data.in_game) {
        return;
    }
    // A paused game must not keep broadcasting its position (the render
    // thread used to filter this out, the periodic sender has to do it
    // itself now).
    if (data.game_paused) {
        return;
    }
    // No valid world position yet (fresh game / main menu).
    if (std::fabs(data.pos_x) <= 0.001 && std::fabs(data.pos_z) <= 0.001) {
        return;
    }

    PlayerSyncPacket pkt{};
    pkt.magic = MAGIC_HEADER;
    pkt.packet_type = static_cast<uint8_t>(PacketType::PlayerSync);
    pkt.player_id = m_local_player_id.load();
    pkt.sequence = ++m_sequence;
    pkt.timestamp_ms = static_cast<uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count()
    );
    m_local_pos_x.store(data.pos_x);
    m_local_pos_y.store(data.pos_y);
    m_local_pos_z.store(data.pos_z);
    m_has_local_pos.store(true);

    pkt.pos_x = data.pos_x;
    pkt.pos_y = data.pos_y;
    pkt.pos_z = data.pos_z;
    pkt.heading = data.heading;
    pkt.pitch = data.pitch;
    pkt.roll = data.roll;
    pkt.speed_kph = data.speed_kph;
    pkt.steer_angle = data.steer_angle;
    pkt.flags = data.flags;
    // The collision switch: the other players may (or may not) collide with
    // this vehicle. The native (engine) path reads it - the same per player
    // switch that TruckersMP offers.
    if (m_collision_enabled.load()) {
        pkt.flags |= FLAG_COLLISION_ALLOWED;
    }
    strncpy(pkt.truck_model_id, data.truck_model[0] ? data.truck_model : "default", sizeof(pkt.truck_model_id) - 1);

    // Extended visual state: wheel rotation, trailer articulation and the
    // detailed lamp states. These let the receiving client reproduce the
    // remote truck exactly instead of only its position.
    pkt.wheel_rotation = data.wheel_rotation;
    pkt.trailer_yaw = data.trailer_yaw;
    pkt.trailer_pitch = data.trailer_pitch;
    pkt.trailer_pos_x = data.trailer_pos_x;
    pkt.trailer_pos_y = data.trailer_pos_y;
    pkt.trailer_pos_z = data.trailer_pos_z;
    pkt.light_state = data.light_state;
    // Keep wiper sync bit mirrored across both legacy FLAG_WIPERS and LSTATE_WIPERS
    if ((pkt.flags & FLAG_WIPERS) != 0) {
        pkt.light_state |= LSTATE_WIPERS;
    } else if ((pkt.light_state & LSTATE_WIPERS) != 0) {
        pkt.flags |= FLAG_WIPERS;
    }

    {
        std::lock_guard<std::mutex> lock(m_send_mutex);
        // Oturum tokenı yankısı: paketin SONUNA 21 bayt eklenir. Böylece
        // paylaşılan paket yapısı değişmez ve sunucu token'ı doğrulayabilir.
        send_packet_with_session_token_locked(&pkt, sizeof(pkt));
    }

    g_sync_count++;
}

void NetworkClient::send_sync_periodic() {
    // Called from the NETWORK thread. The cadence is driven by the monotonic
    // deadline m_next_sync_send - it is completely independent of the render
    // frame rate (the old implementation checked the timer once per rendered
    // frame, so the real period was ceil(frame_time / interval) * frame_time:
    // 144 FPS -> 48 Hz, 30 FPS -> 30 Hz, 60 FPS -> 30<->60 Hz jitter).
    VehicleTelemetryData data{};
    std::chrono::steady_clock::time_point stamp{};
    {
        std::lock_guard<std::mutex> lock(m_local_telemetry_mutex);
        data = m_local_telemetry;
        stamp = m_local_telemetry_stamp;
    }

    if (stamp == std::chrono::steady_clock::time_point{}) {
        return; // nothing published yet
    }
    const auto age = std::chrono::steady_clock::now() - stamp;
    if (age > std::chrono::milliseconds(kLocalTelemetryMaxAgeMs)) {
        // The render thread stopped publishing (game paused / not in game):
        // do not keep sending a stale position.
        return;
    }

    send_sync_now(data);
}

void NetworkClient::send_chat(uint8_t channel, const std::string& message) {
    if (message.empty()) {
        return;
    }

    // Immediately record message into local chat history for zero lag and local preview
    {
        std::lock_guard<std::mutex> lock(m_chat_mutex);
        auto now = std::time(nullptr);
        auto tm = *std::localtime(&now);
        std::ostringstream oss;
        oss << std::put_time(&tm, "%H:%M:%S");

        ChatEntry entry;
        entry.channel = channel;
        entry.sender_id = m_local_player_id.load();
        entry.sender_name = m_player_name.empty() ? "Ben" : m_player_name;
        entry.text = message;
        entry.time_str = oss.str();

        m_chat_history.push_back(entry);
        if (m_chat_history.size() > 50) {
            m_chat_history.erase(m_chat_history.begin());
        }
    }

    if (!m_connected.load() || m_socket == INVALID_SOCKET) {
        add_local_system_chat("[Sohbet] Çevrimdışı moddasınız. Sunucuya bağlanıldığında mesajlar diğer oyunculara iletilir.");
        return;
    }

    ChatPacket pkt{};
    pkt.magic = MAGIC_HEADER;
    pkt.packet_type = static_cast<uint8_t>(PacketType::ChatMessage);
    pkt.channel = channel;
    pkt.sender_id = m_local_player_id.load();
    strncpy(pkt.sender_name, m_player_name.c_str(), sizeof(pkt.sender_name) - 1);
    strncpy(pkt.message, message.c_str(), sizeof(pkt.message) - 1);

    send_packet_with_session_token(&pkt, sizeof(pkt));
}

void NetworkClient::send_voice(const uint8_t* audio_payload, uint16_t length) {
    if (!m_connected.load() || m_socket == INVALID_SOCKET || !audio_payload || length == 0) {
        return;
    }

    VoicePacket pkt{};
    pkt.magic = MAGIC_HEADER;
    pkt.packet_type = static_cast<uint8_t>(PacketType::VoiceData);
    pkt.sender_id = m_local_player_id.load();
    pkt.sequence = ++m_sequence;
    pkt.data_len = (std::min)(length, static_cast<uint16_t>(sizeof(pkt.audio_payload)));
    memcpy(pkt.audio_payload, audio_payload, pkt.data_len);

    size_t send_len = sizeof(VoicePacket);
    send_packet_with_session_token(&pkt, send_len);
}

void NetworkClient::send_admin_command(uint8_t action, uint64_t target_steam_id, uint32_t target_player_id, uint32_t duration_sec, const std::string& reason) {
    if (!m_connected.load() || m_socket == INVALID_SOCKET) {
        return;
    }

    AdminCommandPacket pkt{};
    pkt.magic = MAGIC_HEADER;
    pkt.packet_type = static_cast<uint8_t>(PacketType::AdminCommand);
    pkt.admin_steam_id = m_steam_id;
    pkt.action_type = action;
    pkt.target_steam_id = target_steam_id;
    pkt.target_player_id = target_player_id;
    pkt.duration_seconds = duration_sec;
    strncpy_s(pkt.reason, reason.c_str(), sizeof(pkt.reason) - 1);

    send_packet_with_session_token(&pkt, sizeof(pkt));
}

void NetworkClient::send_tuning(uint8_t chassis_type, uint8_t cabin_type, uint8_t r, uint8_t g, uint8_t b,
                                const std::vector<uint32_t>& accessories, const std::string& brand) {
    if (!m_connected.load()) return;

    PlayerTuningPacket pkt{};
    pkt.magic = MAGIC_HEADER;
    pkt.packet_type = static_cast<uint8_t>(PacketType::PlayerTuning);
    pkt.player_id = m_local_player_id.load();
    pkt.chassis_type = chassis_type;
    pkt.cabin_type = cabin_type;
    pkt.color_r = r;
    pkt.color_g = g;
    pkt.color_b = b;

    uint8_t count = (std::min)(static_cast<uint8_t>(accessories.size()), static_cast<uint8_t>(MAX_TUNING_ACCESSORIES));
    pkt.accessory_count = count;
    for (uint8_t i = 0; i < count; ++i) {
        pkt.accessory_ids[i] = accessories[i];
    }
    strncpy_s(pkt.truck_brand, brand.c_str(), sizeof(pkt.truck_brand) - 1);

    send_packet_with_session_token(&pkt, sizeof(pkt));
}

void NetworkClient::send_vehicle_customization(const std::vector<VehicleCustomizationPacket>& chunks) {
    if (!m_connected.load() || m_socket == INVALID_SOCKET) return;
    if (chunks.empty()) return;

    std::lock_guard<std::mutex> lock(m_send_mutex);
    for (const auto& pkt : chunks) {
        send_packet_with_session_token_locked(&pkt, sizeof(pkt));
    }
}

void NetworkClient::send_vehicle_definition(const std::vector<VehicleDefinitionPacket>& chunks) {
    if (!m_connected.load() || m_socket == INVALID_SOCKET) return;
    if (chunks.empty()) return;

    std::lock_guard<std::mutex> lock(m_send_mutex);
    for (const auto& pkt : chunks) {
        send_packet_with_session_token_locked(&pkt, sizeof(pkt));
    }
}

void NetworkClient::network_thread_func() {
    char buffer[2048];
    auto last_ping_time = std::chrono::steady_clock::now();
    auto last_prune_time = std::chrono::steady_clock::now();

    while (m_running.load()) {
        sockaddr_in from{};
        int from_len = sizeof(from);
        int bytes = 0;

        // Drain ALL queued UDP packets until WSAEWOULDBLOCK so packet bursts never queue up or cause 1200ms ping spikes
        while ((bytes = recvfrom(m_socket, buffer, sizeof(buffer), 0,
                                 reinterpret_cast<sockaddr*>(&from), &from_len)) >= 5) {
            uint32_t magic = *reinterpret_cast<const uint32_t*>(buffer);

            // ── OTURUM TOKENI ÖDÜLÜ ("TRMS") ──────────────────────────────
            // Sunucu, handshake cevabından SONRA ayrı bir datagram olarak
            // oturum tokenını gönderir. Bu kanal paylaşılan paket yapısını
            // değiştirmez, eski sunucular bu datagramı yok sayar.
            //
            // Format (26 bayt): magic(4) | version(1) | kind(1) | player_id(4) | token(16)
            if (magic == SESSION_TOKEN_MAGIC && bytes >= 26) {
                if (buffer[4] == SESSION_TOKEN_VERSION && buffer[5] == 0x01) {
                    uint32_t granted_for = 0;
                    memcpy(&granted_for, buffer + 6, 4);
                    // Token yalnızca kendi oturumumuzun tokenıysa kabul edilir.
                    if (granted_for == m_local_player_id.load()) {
                        memcpy(m_session_token.data(), buffer + 10, SESSION_TOKEN_LEN);
                        m_has_session_token.store(true);
                        NetLog("Session token received from server.");
                    }
                }
                continue;
            }

            if (magic == MAGIC_HEADER) {
                // Any valid server packet confirms the server is alive and responding
                m_last_pong_time = std::chrono::steady_clock::now();

                uint8_t type = static_cast<uint8_t>(buffer[4]);

                if (type == static_cast<uint8_t>(PacketType::HandshakeResponse) && bytes >= static_cast<int>(sizeof(HandshakeResponsePacket))) {
                    const auto* resp = reinterpret_cast<const HandshakeResponsePacket*>(buffer);
                    if (resp->status == 0) {
                        m_local_player_id.store(resp->assigned_player_id);
                        m_server_name = resp->server_name;
                        if (resp->tick_rate >= 10 && resp->tick_rate <= 128) {
                            m_tick_rate.store(resp->tick_rate);
                        }
                        {
                            std::lock_guard<std::mutex> lock(m_auth_mutex);
                            m_rejected_ticket.clear();
                            m_handshake_detail.clear();
                        }
                        m_waiting_for_fresh_ticket.store(false);
                        m_connected.store(true);
                        m_reconnecting.store(false);
                        m_reconnect_countdown_sec.store(0);
                        m_reconnect_attempt.store(0);
                        m_connection_state.store(ConnectionState::Connected);
                        m_handshake_status.store(HandshakeStatus::Connected);
                        m_last_pong_time = std::chrono::steady_clock::now();
                        // Restart the periodic sync cadence with the new tick
                        // rate (the first packet goes out immediately).
                        m_sync_sender.rearm_now(std::chrono::steady_clock::now());
                        // Proactively ask the launcher to pre-stage a fresh unused
                        // single-use ticket in shared memory so any future reconnect
                        // succeeds immediately without waiting 45-60 seconds.
                        request_ticket_refresh_in_shared_memory(m_steam_id);
                        NetLog("Handshake accepted! Connected to server '" + m_server_name + "' (" + std::to_string(m_tick_rate.load()) + "Hz) as Player ID #" + std::to_string(resp->assigned_player_id));
                    } else if (m_connected.load() && resp->status != 3) {
                        // A delayed/reordered rejection (e.g. from a duplicate UDP packet)
                        // must NEVER tear down an already established authenticated session.
                        NetLog("Ignoring stale HandshakeResponse (status=" + std::to_string(resp->status) + ") while already connected as Player ID #" + std::to_string(m_local_player_id.load()));
                    } else if (resp->status == 1) {
                        std::string err = "[HATA] Sürüm Uyuşmazlığı: İstemci sürümünüz sunucu ile uyumsuz (OUTDATED_CLIENT). Lütfen en son sürüme güncelleyin!";
                        m_last_disconnect_reason = "Surum Uyusmazligi (Client Outdated)";
                        {
                            std::lock_guard<std::mutex> lock(m_auth_mutex);
                            m_handshake_detail = "Sürüm uyuşmazlığı: İstemci sürümünüz sunucu ile uyumsuz.";
                        }
                        m_handshake_status.store(HandshakeStatus::RejectedAuth);
                        m_connected.store(false);
                        m_reconnecting.store(true);
                        m_reconnect_countdown_sec.store(5);
                        NetLog("Handshake rejected: status=1 (VersionMismatch)");
                        add_local_system_chat(err);
                    } else if (resp->status == 2) {
                        std::string err = "[HATA] Sunucu Dolu: Sunucudaki maksimum oyuncu kapasitesine ulaşıldı.";
                        m_last_disconnect_reason = "Sunucu Dolu (Server Full)";
                        {
                            std::lock_guard<std::mutex> lock(m_auth_mutex);
                            m_handshake_detail = "Sunucu dolu: Maksimum oyuncu kapasitesine ulaşıldı.";
                        }
                        m_handshake_status.store(HandshakeStatus::RejectedAuth);
                        m_connected.store(false);
                        m_reconnecting.store(true);
                        m_reconnect_countdown_sec.store(5);
                        NetLog("Handshake rejected: status=2 (ServerFull)");
                        add_local_system_chat(err);
                    } else if (resp->status == 3) {
                        std::string err = "[HATA] Sunucudan Yasaklandınız: Hesabınız bu sunucudan yasaklanmıştır (BANNED).";
                        m_last_disconnect_reason = "Sunucudan Yasaklandiniz (Banned)";
                        {
                            std::lock_guard<std::mutex> lock(m_auth_mutex);
                            m_handshake_detail = "Bu sunucudan yasaklandınız (BANNED).";
                        }
                        m_handshake_status.store(HandshakeStatus::RejectedBanned);
                        m_connected.store(false);
                        m_reconnecting.store(false); // Do not auto-reconnect if banned
                        m_connection_state.store(ConnectionState::Banned);
                        m_ban_reason = "Hesap bu sunucudan yasaklanmis";
                        NetLog("Handshake rejected: status=3 (Banned)");
                        add_local_system_chat(err);
                    } else if (resp->status == 4) {
                        std::string err = "[HATA] Geçersiz Sürücü Adı: İsim uzunluğu 3-30 karakter arasında olmalıdır.";
                        m_last_disconnect_reason = "Gecersiz Surucu Adi";
                        {
                            std::lock_guard<std::mutex> lock(m_auth_mutex);
                            m_handshake_detail = "Geçersiz sürücü adı (3-30 karakter olmalıdır).";
                        }
                        m_handshake_status.store(HandshakeStatus::RejectedAuth);
                        m_connected.store(false);
                        m_reconnecting.store(true);
                        m_reconnect_countdown_sec.store(5);
                        NetLog("Handshake rejected: status=4 (InvalidName)");
                        add_local_system_chat(err);
                    } else if (resp->status == 5) {
                        std::string err = "[GÜVENLİK ENGELİ] Geçersiz veya süresi dolmuş oturum bileti! (InvalidTicket)";
                        m_last_disconnect_reason = "Gecersiz Oturum Bileti (Yeni bilet bekleniyor...)";
                        {
                            std::lock_guard<std::mutex> lock(m_auth_mutex);
                            m_rejected_ticket = m_last_sent_ticket;
                            m_handshake_detail = "Geçersiz veya süresi dolmuş oturum bileti (InvalidTicket).";
                        }
                        m_handshake_status.store(HandshakeStatus::RejectedAuth);
                        bool has_shm = request_ticket_refresh_in_shared_memory(m_steam_id);
                        m_waiting_for_fresh_ticket.store(has_shm);
                        m_connected.store(false);
                        m_reconnecting.store(true);
                        m_connection_state.store(ConnectionState::Reconnecting);
                        m_reconnect_countdown_sec.store(has_shm ? 2 : 5);
                        NetLog("Handshake rejected: status=5 (InvalidTicket); requested launcher refresh=" + std::string(has_shm ? "yes" : "no"));
                        add_local_system_chat(err);
                    } else if (resp->status == 6) {
                        std::string err = "[GÜVENLİK ENGELİ] Steam ID uyuşmazlığı tespit edildi! (SteamMismatch)";
                        m_last_disconnect_reason = "Steam ID Uyusmazligi";
                        {
                            std::lock_guard<std::mutex> lock(m_auth_mutex);
                            m_handshake_detail = "Steam ID uyuşmazlığı tespit edildi (SteamMismatch).";
                        }
                        m_handshake_status.store(HandshakeStatus::RejectedAuth);
                        m_connected.store(false);
                        m_reconnecting.store(true);
                        m_reconnect_countdown_sec.store(5);
                        NetLog("Handshake rejected: status=6 (SteamMismatch)");
                        add_local_system_chat(err);
                    } else if (resp->status == 7) {
                        std::string err = "[GÜVENLİK ENGELİ] Hesap ele geçirme engellendi! Bu kullanıcı adı başka bir Steam hesabına aittir. (AccountHijackBlocked)";
                        m_last_disconnect_reason = "Hesap Ele Gecirme Engeli";
                        {
                            std::lock_guard<std::mutex> lock(m_auth_mutex);
                            m_handshake_detail = "Hesap ele geçirme engellendi (AccountHijackBlocked).";
                        }
                        m_handshake_status.store(HandshakeStatus::RejectedAuth);
                        m_connected.store(false);
                        m_reconnecting.store(false);
                        m_connection_state.store(ConnectionState::Disconnected);
                        NetLog("Handshake rejected: status=7 (AccountHijackBlocked)");
                        add_local_system_chat(err);
                    } else {
                        std::string err = "[HATA] Sunucu bağlantısı reddedildi! Kod: " + std::to_string(resp->status);
                        m_last_disconnect_reason = "Sunucu Baglantisi Reddedildi (" + std::to_string(resp->status) + ")";
                        {
                            std::lock_guard<std::mutex> lock(m_auth_mutex);
                            m_handshake_detail = "Sunucu bağlantıyı reddetti (Kod: " + std::to_string(resp->status) + ").";
                        }
                        m_handshake_status.store(HandshakeStatus::RejectedAuth);
                        m_connected.store(false);
                        m_reconnecting.store(true);
                        m_reconnect_countdown_sec.store(5);
                        NetLog("Handshake rejected: status=" + std::to_string(resp->status));
                        add_local_system_chat(err);
                    }
                } else if (type == static_cast<uint8_t>(PacketType::Disconnect)) {
                    std::string reason = "Sunucu baglantiyi sonlandirdi (Kick / Rest)";
                    if (bytes > 5) {
                        char reason_buf[128] = {0};
                        int rlen = (std::min)(bytes - 5, 127);
                        memcpy(reason_buf, buffer + 5, rlen);
                        if (reason_buf[0] != '\0') reason = reason_buf;
                    }
                    m_last_disconnect_reason = reason;
                    m_connected.store(false);
                    m_reconnecting.store(true);
                    m_reconnect_countdown_sec.store(5);
                    m_connection_state.store(ConnectionState::Reconnecting);
                    add_local_system_chat("[SUNUCUDAN ATILDINIZ] " + reason + " - 5 saniye icinde otomatik tekrar baglanilacak...");
                } else if (type == static_cast<uint8_t>(PacketType::Pong) && bytes >= static_cast<int>(sizeof(PingPongPacket))) {
                    const auto* pong = reinterpret_cast<const PingPongPacket*>(buffer);
                    uint64_t now_ms = static_cast<uint64_t>(
                        std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now().time_since_epoch()).count()
                    );
                    if (pong->timestamp_ms > 0 && now_ms >= pong->timestamp_ms) {
                        m_ping_ms.store(static_cast<uint32_t>(now_ms - pong->timestamp_ms));
                    } else {
                        auto now = std::chrono::steady_clock::now();
                        auto diff = std::chrono::duration_cast<std::chrono::milliseconds>(now - m_last_ping_sent).count();
                        m_ping_ms.store(static_cast<uint32_t>((std::max)(int64_t(1), diff)));
                    }
                    m_last_pong_time = std::chrono::steady_clock::now();
                } else if (type == static_cast<uint8_t>(PacketType::PlayerSync) && bytes >= static_cast<int>(sizeof(PlayerSyncPacket))) {
                    const auto* sync = reinterpret_cast<const PlayerSyncPacket*>(buffer);
                    if (sync->player_id == m_local_player_id.load()) {
                        // Server-authoritative Rollback / Teleport (anti-cheat rubberband, glitch rescue, or admin TPR)
                        m_local_pos_x.store(sync->pos_x);
                        m_local_pos_y.store(sync->pos_y);
                        m_local_pos_z.store(sync->pos_z);
                        {
                            std::lock_guard<std::mutex> lock(m_rollback_mutex);
                            m_pending_rollback = *sync;
                            m_has_pending_rollback.store(true);
                        }
                    } else {
                        handle_player_sync(*sync);
                    }
                } else if (type == static_cast<uint8_t>(PacketType::PlayerSpawn) && bytes >= static_cast<int>(sizeof(PlayerSpawnPacket))) {
                    const auto* spawn = reinterpret_cast<const PlayerSpawnPacket*>(buffer);
                    if (spawn->player_id != m_local_player_id.load()) {
                        char nameBuf[33] = {0};
                        memcpy(nameBuf, spawn->player_name, 32);
                        std::string pName = nameBuf;
                        if (!pName.empty()) {
                            std::lock_guard<std::mutex> lock(m_players_mutex);
                            m_known_player_names[spawn->player_id] = pName;
                            auto existing_it = m_players.find(spawn->player_id);
                            if (existing_it != m_players.end()) {
                                existing_it->second.name = pName;
                            }
                        }

                        // The isolation radius is measured on the GROUND PLANE
                        // (see kIsolationRadiusM): a truck 300 m below on an
                        // overpass must not blink out of the world.
                        bool within_range = true;
                        if (m_has_local_pos.load()) {
                            double dx = spawn->initial_pos_x - m_local_pos_x.load();
                            double dz = spawn->initial_pos_z - m_local_pos_z.load();
                            double dy = spawn->initial_pos_y - m_local_pos_y.load();
                            double horiz_sq = dx * dx + dz * dz;
                            if (horiz_sq > (kIsolationRadiusM * kIsolationRadiusM) ||
                                std::fabs(dy) > kIsolationVerticalToleranceM) {
                                within_range = false;
                            }
                        }

                        if (within_range) {
                            if (pName.empty()) pName = "Driver #" + std::to_string(spawn->player_id);

                            char modelBuf[33] = {0};
                            memcpy(modelBuf, spawn->truck_model, 32);
                            std::string tModel = modelBuf;

                            {
                                std::lock_guard<std::mutex> lock(m_players_mutex);
                                auto& remote = m_players[spawn->player_id];
                                remote.id = spawn->player_id;
                                remote.steam_id = spawn->steam_id;
                                remote.name = pName;
                                remote.last_updated = std::chrono::steady_clock::now();
                                remote.last_sync.player_id = spawn->player_id;
                                remote.last_sync.pos_x = spawn->initial_pos_x;
                                remote.last_sync.pos_y = spawn->initial_pos_y;
                                remote.last_sync.pos_z = spawn->initial_pos_z;
                                remote.last_sync.heading = spawn->initial_heading;

                                // Seed the interpolation history with the spawn
                                // state so that the HUD has a valid sample
                                // before the first sync packet arrives.
                                interp::Sample sample;
                                sample.pos_x = spawn->initial_pos_x;
                                sample.pos_y = spawn->initial_pos_y;
                                sample.pos_z = spawn->initial_pos_z;
                                sample.heading = spawn->initial_heading;
                                sample.stamp = remote.last_updated;
                                m_player_histories[spawn->player_id].push(sample);
                            }

                            RemoteVehicleManager::get().spawn_vehicle(
                                spawn->player_id, spawn->steam_id, pName, tModel,
                                spawn->initial_pos_x, spawn->initial_pos_y, spawn->initial_pos_z, spawn->initial_heading
                            );
                        }
                    }
                } else if (type == static_cast<uint8_t>(PacketType::PlayerDespawn) && bytes >= static_cast<int>(sizeof(PlayerDespawnPacket))) {
                    const auto* despawn = reinterpret_cast<const PlayerDespawnPacket*>(buffer);
                    {
                        std::lock_guard<std::mutex> lock(m_players_mutex);
                        m_players.erase(despawn->player_id);
                        m_player_histories.erase(despawn->player_id);
                    }
                    RemoteVehicleManager::get().despawn_vehicle(despawn->player_id);
                } else if (type == static_cast<uint8_t>(PacketType::WorldStateSync) && bytes >= static_cast<int>(sizeof(WorldStateSyncPacket))) {
                    const auto* ws = reinterpret_cast<const WorldStateSyncPacket*>(buffer);
                    {
                        std::lock_guard<std::mutex> lock(m_world_mutex);
                        m_world_state.game_time_minutes = ws->game_time_minutes % 1440;
                        m_world_state.time_scale = ws->time_scale;
                        m_world_state.weather_id = ws->weather_id;
                        m_world_state.rain_intensity = ws->rain_intensity;
                        m_world_state.fog_intensity = ws->fog_intensity;
                        m_world_state.temperature_c = ws->temperature_c;
                        m_world_state.ai_traffic_enabled = (ws->ai_traffic_enabled != 0);
                    }
                    SiiInjector::get().sync_world_environment(
                        ws->game_time_minutes % 1440,
                        ws->time_scale,
                        ws->weather_id,
                        ws->rain_intensity,
                        ws->fog_intensity,
                        ws->temperature_c,
                        ws->ai_traffic_enabled != 0
                    );
                } else if (type == static_cast<uint8_t>(PacketType::AiTrafficSync) && bytes >= 10) {
                    AiTrafficSyncPacket ai_pkt{};
                    ai_pkt.magic = magic;
                    ai_pkt.packet_type = type;
                    ai_pkt.server_tick = *reinterpret_cast<const uint32_t*>(buffer + 5);
                    uint8_t raw_cnt = static_cast<uint8_t>(buffer[9]);
                    size_t avail = static_cast<size_t>(bytes - 10) / sizeof(AiTrafficVehicleEntry);
                    uint8_t cnt = static_cast<uint8_t>((std::min)(static_cast<size_t>(raw_cnt), (std::min)(avail, MAX_AI_TRAFFIC_PER_PACKET)));
                    ai_pkt.count = cnt;
                    if (cnt > 0) {
                        memcpy(ai_pkt.vehicles, buffer + 10, cnt * sizeof(AiTrafficVehicleEntry));
                    }

                    auto now_tp = std::chrono::steady_clock::now();
                    {
                        std::lock_guard<std::mutex> lock(m_ai_mutex);
                        m_ai_vehicles.clear();
                        for (uint8_t i = 0; i < cnt; ++i) {
                            const auto& e = ai_pkt.vehicles[i];
                            RemoteAiVehicle rv{};
                            rv.ai_id = e.ai_id;
                            rv.vehicle_type = e.vehicle_type;
                            rv.flags = e.flags;
                            rv.pos_x = e.pos_x;
                            rv.pos_y = e.pos_y;
                            rv.pos_z = e.pos_z;
                            rv.heading = e.heading;
                            rv.speed_kph = e.speed_kph;
                            rv.last_updated = now_tp;
                            m_ai_vehicles.push_back(rv);
                        }
                    }
                    RemoteVehicleManager::get().update_ai_traffic_batch(ai_pkt);
                } else if (type == static_cast<uint8_t>(PacketType::ChatMessage) && bytes >= static_cast<int>(sizeof(ChatPacket))) {
                    const auto* chat = reinterpret_cast<const ChatPacket*>(buffer);
                    uint32_t my_id = m_local_player_id.load();
                    if (chat->sender_id != my_id && !is_player_muted(chat->sender_id)) {
                        if (chat->sender_name[0] != '\0') {
                            std::lock_guard<std::mutex> lock(m_players_mutex);
                            m_known_player_names[chat->sender_id] = chat->sender_name;
                            auto it = m_players.find(chat->sender_id);
                            if (it != m_players.end()) {
                                it->second.name = chat->sender_name;
                            }
                        }
                        std::lock_guard<std::mutex> lock(m_chat_mutex);

                        auto now = std::time(nullptr);
                        auto tm = *std::localtime(&now);
                        std::ostringstream oss;
                        oss << std::put_time(&tm, "%H:%M:%S");

                        ChatEntry entry;
                        entry.channel = chat->channel;
                        entry.sender_id = chat->sender_id;
                        entry.sender_name = chat->sender_name;
                        entry.text = chat->message;
                        entry.time_str = oss.str();

                        m_chat_history.push_back(entry);
                        if (m_chat_history.size() > 50) {
                            m_chat_history.erase(m_chat_history.begin());
                        }
                    }
                } else if (type == static_cast<uint8_t>(PacketType::VoiceData) && bytes >= 15) {
                    const auto* voice = reinterpret_cast<const VoicePacket*>(buffer);
                    uint16_t available_payload = static_cast<uint16_t>(bytes - 15);
                    uint16_t safe_len = (std::min)(voice->data_len, available_payload);
                    safe_len = (std::min)(safe_len, static_cast<uint16_t>(sizeof(voice->audio_payload)));
                    if (voice->sender_id != m_local_player_id.load() && safe_len > 0) {
                        if (!is_player_muted(voice->sender_id)) {
                            float dist_m = 0.0f;
                            bool found_pos = false;
                            if (m_has_local_pos.load()) {
                                double lx = m_local_pos_x.load();
                                double ly = m_local_pos_y.load();
                                double lz = m_local_pos_z.load();
                                std::lock_guard<std::mutex> lock(m_players_mutex);
                                auto it = m_players.find(voice->sender_id);
                                if (it != m_players.end()) {
                                    found_pos = true;
                                    double dx = it->second.last_sync.pos_x - lx;
                                    double dy = it->second.last_sync.pos_y - ly;
                                    double dz = it->second.last_sync.pos_z - lz;
                                    dist_m = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz));
                                }
                            }
                            // Strict 500m isolation: ONLY play voice if sender position is verified and within 500m
                            if (found_pos && dist_m <= 500.0f) {
                                // The overlay has to know WHO is talking, even when the
                                // audio itself is attenuated to silence (far away driver).
                                VoiceEngine::get().notify_speaker_activity(voice->sender_id);
                                VoiceEngine::get().play_voice(voice->sender_id, voice->audio_payload, safe_len, dist_m);
                            }
                        }
                    }
                } else if (type == static_cast<uint8_t>(PacketType::PlayerTuning) && bytes >= static_cast<int>(sizeof(PlayerTuningPacket))) {
                    const auto* tuning = reinterpret_cast<const PlayerTuningPacket*>(buffer);
                    ActorInjector::get().apply_tuning(*tuning);
                } else if (type == static_cast<uint8_t>(PacketType::VehicleCustomization) &&
                           bytes >= static_cast<int>(sizeof(VehicleCustomizationPacket))) {
                    const auto* customization = reinterpret_cast<const VehicleCustomizationPacket*>(buffer);
                    if (customization->player_id != m_local_player_id.load()) {
                        std::string blob;
                        if (VehicleCustomizationSync::get().accumulate(customization->player_id, *customization, blob)) {
                            VehicleCustomizationInfo info;
                            if (VehicleCustomizationSync::parse_blob(blob, info)) {
                                // The parts are NOT filtered here. A part whose DLC
                                // is not installed locally is still drawn - as a
                                // stand-in in a neutral colour (the stand-in mask
                                // is built in apply_vehicle_configuration). The
                                // engine path (the .sii definition) is a separate
                                // packet: the game itself skips the parts it
                                // cannot load, so the vehicle still loads.

                                {
                                    std::lock_guard<std::mutex> lock(m_players_mutex);
                                    auto& remote = m_players[customization->player_id];
                                    remote.id = customization->player_id;
                                    remote.customization = info;
                                    remote.has_customization = true;
                                }
                                RemoteVehicleManager::get().apply_vehicle_configuration(customization->player_id, info);
                                NetLog("Vehicle customization applied for player #" +
                                       std::to_string(customization->player_id) + " (" +
                                       std::to_string(info.parts.size()) + " parts, model " + info.truck_model + ")");
                            }
                        }
                    }
                } else if (type == static_cast<uint8_t>(PacketType::VehicleDefinition) &&
                           bytes >= static_cast<int>(sizeof(VehicleDefinitionPacket))) {
                    const auto* definition = reinterpret_cast<const VehicleDefinitionPacket*>(buffer);
                    if (definition->player_id != m_local_player_id.load()) {
                        std::string text;
                        if (VehicleCustomizationSync::get().accumulate_definition(definition->player_id, *definition, text)) {
                            // The definition is written into the game's home directory, ready
                            // for the engine to load the remote vehicle in its original shape.
                            bool staged = VehicleCustomizationSync::stage_definition_file(
                                definition->player_id, definition->stream_id, text);
                            NetLog("Vehicle definition received for player #" +
                                   std::to_string(definition->player_id) + " (" +
                                   std::to_string(text.size()) + " bytes, stream " +
                                   std::to_string(definition->stream_id) + ")" +
                                   (staged ? " - staged" : " - STAGING FAILED"));
                        }
                    }
                } else if (type == static_cast<uint8_t>(PacketType::ServerNotice) &&
                           bytes >= static_cast<int>(sizeof(ServerNoticePacket))) {
                    const auto* notice = reinterpret_cast<const ServerNoticePacket*>(buffer);
                    char reason_buf[129] = { 0 };
                    int rlen = (std::min)(static_cast<int>(notice->reason_len), 128);
                    if (rlen > 0) {
                        memcpy(reason_buf, notice->reason, rlen);
                    }
                    std::string reason = reason_buf;

                    if (notice->notice_type ==
                        static_cast<uint8_t>(ServerNoticeType::SpeedLimit)) {
                        // Sunucunun hız sınırı. `duration_seconds` alanında
                        // km/s değeri taşınır. Bu bildirim ATMA değildir -
                        // bilinmeyen her notice "kick" sayıldığı için bu
                        // dal KICK ve BAN kontrollerinden ÖNCE gelmelidir.
                        const uint32_t limit = notice->duration_seconds;
                        if (limit >= 50 && limit <= 300) {
                            g_server_speed_limit_kph.store(static_cast<int>(limit));
                            NetLog("Server speed limit received: " + std::to_string(limit) + " km/h");
                            add_local_alert_chat("[HIZ SINIRI] Sunucu sinirini " +
                                                std::to_string(limit) +
                                                " km/s olarak ayarladi.");
                        }
                    } else if (notice->notice_type == static_cast<uint8_t>(ServerNoticeType::Ban)) {
                        m_ban_reason = reason.empty() ? std::string("Belirtilmedi") : reason;
                        m_ban_duration_sec.store(notice->duration_seconds);
                        {
                            std::lock_guard<std::mutex> lock(m_auth_mutex);
                            m_handshake_detail = "Yasaklandınız: " + m_ban_reason;
                        }
                        m_handshake_status.store(HandshakeStatus::RejectedBanned);
                        m_connection_state.store(ConnectionState::Banned);
                        m_connected.store(false);
                        m_reconnecting.store(false);
                        m_reconnect_countdown_sec.store(0);
                        m_last_disconnect_reason = "Sunucudan Yasaklandiniz (Banned)";
                        add_local_alert_chat("[SUNUCUDAN YASAKLANDINIZ] " + m_ban_reason);
                    } else {
                        m_kick_reason = reason.empty() ? std::string("Belirtilmedi") : reason;
                        m_connection_state.store(ConnectionState::Kicked);
                        m_connected.store(false);
                        m_reconnecting.store(false);
                        m_reconnect_countdown_sec.store(0);
                        m_last_disconnect_reason = "Sunucudan Atildiniz (Kicked)";
                        add_local_alert_chat("[SUNUCUDAN ATILDINIZ] " + m_kick_reason);
                    }
                } else if (type == static_cast<uint8_t>(PacketType::RoadEventSync) &&
                           bytes >= static_cast<int>(sizeof(RoadEventSyncPacket))) {
                    const auto* ev = reinterpret_cast<const RoadEventSyncPacket*>(buffer);
                    WorldEventsManager::get().on_road_event_sync(
                        *ev, m_local_pos_x.load(), m_local_pos_z.load());
                } else if (type == static_cast<uint8_t>(PacketType::RoadEventDespawn) &&
                           bytes >= static_cast<int>(sizeof(RoadEventDespawnPacket))) {
                    const auto* desp = reinterpret_cast<const RoadEventDespawnPacket*>(buffer);
                    WorldEventsManager::get().on_road_event_despawn(*desp);
                } else if (type == static_cast<uint8_t>(PacketType::RegionalWeatherSync) &&
                           bytes >= static_cast<int>(sizeof(RegionalWeatherSyncPacket))) {
                    const auto* rw = reinterpret_cast<const RegionalWeatherSyncPacket*>(buffer);
                    WorldEventsManager::get().on_regional_weather_sync(*rw);
                }
            }
            from_len = sizeof(from);
        }

        // Periodic Ping & Auto-Reconnect Watchdog (TruckersMP Style)
        auto now = std::chrono::steady_clock::now();

        // 1. Connection Timeout Check: If connected, detect lost server response (> 15 seconds without server activity)
        if (m_connected.load()) {
            auto elapsed_pong = std::chrono::duration_cast<std::chrono::seconds>(now - m_last_pong_time).count();
            if (elapsed_pong >= 15) {
                m_connected.store(false);
                m_reconnecting.store(true);
                m_reconnect_countdown_sec.store(5);
                m_last_disconnect_reason = "Sunucu yanit vermiyor (Zaman Asimi / Timeout)";
                add_local_system_chat("[BAGLANTI KOPTI] Sunucudan yanit alinamadi. Otomatik yeniden baglanilacak...");
            }
        }

        // 2. Periodic Ping (every 2 seconds when actively connected)
        if (std::chrono::duration_cast<std::chrono::seconds>(now - last_ping_time).count() >= 2) {
            last_ping_time = now;
            if (m_connected.load()) {
                send_ping();
            }
        }

        // 3. Serialized Handshake & Auto-Reconnect Tick (network thread is the SOLE sender!)
        if (m_handshake_requested.exchange(false)) {
            m_last_reconnect_tick = now;
            m_reconnect_countdown_sec.store(5);
            send_handshake();
        } else {
            const ConnectionState st = m_connection_state.load();
            const bool wants_reconnect =
                !m_connected.load() &&
                (m_reconnecting.load() || st == ConnectionState::Connecting) &&
                st != ConnectionState::Banned &&
                st != ConnectionState::Kicked &&
                st != ConnectionState::Disconnected;

            if (wants_reconnect) {
                if (std::chrono::duration_cast<std::chrono::seconds>(now - m_last_reconnect_tick).count() >= 1) {
                    m_last_reconnect_tick = now;

                    // If we are waiting for the launcher to publish a fresh ticket
                    // after InvalidTicket, poll shared memory every second and
                    // fire immediately as soon as a new ticket arrives (without
                    // burning reconnect attempts while waiting!).
                    if (m_waiting_for_fresh_ticket.load()) {
                        std::string user_probe;
                        std::string ticket_probe;
                        bool has_new_ticket = false;
                        {
                            std::lock_guard<std::mutex> lock(m_auth_mutex);
                            user_probe = m_player_name;
                            ticket_probe = m_session_ticket;
                            if (refresh_session_from_shared_memory(m_steam_id, m_host, m_port, user_probe, ticket_probe) &&
                                !ticket_probe.empty() && ticket_probe != m_rejected_ticket) {
                                m_player_name = user_probe;
                                m_session_ticket = ticket_probe;
                                has_new_ticket = true;
                            }
                        }
                        if (has_new_ticket) {
                            m_waiting_for_fresh_ticket.store(false);
                            m_reconnect_countdown_sec.store(5);
                            m_connection_state.store(ConnectionState::Reconnecting);
                            send_handshake();
                        } else {
                            request_ticket_refresh_in_shared_memory(m_steam_id);
                        }
                    } else {
                        uint32_t cd = m_reconnect_countdown_sec.load();
                        if (cd > 1) {
                            m_reconnect_countdown_sec.store(cd - 1);
                        } else if (m_reconnect_attempt.load() < MAX_RECONNECT_ATTEMPTS) {
                            m_reconnect_countdown_sec.store(5);
                            m_reconnect_attempt.fetch_add(1);
                            m_connection_state.store(ConnectionState::Reconnecting);
                            send_handshake();
                        } else {
                            // Give up after the configured amount of attempts.
                            m_reconnecting.store(false);
                            m_connection_state.store(ConnectionState::Disconnected);
                            m_last_disconnect_reason = "Yeniden baglanma denemeleri tukendi (" +
                                                      std::to_string(MAX_RECONNECT_ATTEMPTS) + " deneme)";
                            add_local_alert_chat("[TruckRoadMP] " + m_last_disconnect_reason);
                        }
                    }
                }
            }
        }

        // Prune stale players (inactive for > 2 seconds / 120 dropped 60Hz ticks)
        if (std::chrono::duration_cast<std::chrono::seconds>(now - last_prune_time).count() >= 1) {
            last_prune_time = now;
            std::vector<uint32_t> pruned_ids;
            {
                std::lock_guard<std::mutex> lock(m_players_mutex);
                for (auto it = m_players.begin(); it != m_players.end();) {
                    auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - it->second.last_updated).count();
                    if (elapsed_ms > 2000) {
                        pruned_ids.push_back(it->first);
                        m_player_histories.erase(it->first);
                        it = m_players.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
            for (uint32_t id : pruned_ids) {
                RemoteVehicleManager::get().despawn_vehicle(id);
            }
        }

        // 4. Frame rate independent PlayerSync emission.
        //    The periodic PlayerSync packets are emitted HERE (network thread)
        //    and not from the render thread: the cadence follows a monotonic
        //    deadline and is therefore independent of the render frame rate.
        if (m_connected.load()) {
            const auto interval = std::chrono::microseconds(get_sync_interval_us());
            if (m_sync_sender.due(now, interval)) {
                send_sync_periodic();
            }
        }

        // Sleep until the next deadline. The sync deadline shortens the sleep
        // so that the send cadence stays accurate (the poll interval is 3 ms,
        // the sync interval is 16.6 ms at 60 Hz).
        const auto sleep_now = std::chrono::steady_clock::now();
        auto wake = sleep_now + std::chrono::milliseconds(3);
        const auto until_sync = m_sync_sender.until(sleep_now);
        if (until_sync > std::chrono::steady_clock::duration::zero() &&
            until_sync < std::chrono::milliseconds(3)) {
            wake = sleep_now + until_sync;
        }
        if (wake <= sleep_now) {
            wake = sleep_now + std::chrono::milliseconds(1);
        }
        std::this_thread::sleep_until(wake);
    }
}

void NetworkClient::handle_player_sync(const PlayerSyncPacket& raw_sync) {
    PlayerSyncPacket sync = raw_sync;
    // Preserve & mirror wiper state across both FLAG_WIPERS and LSTATE_WIPERS
    if ((sync.flags & FLAG_WIPERS) != 0) {
        sync.light_state |= LSTATE_WIPERS;
    } else if ((sync.light_state & LSTATE_WIPERS) != 0) {
        sync.flags |= FLAG_WIPERS;
    }
    const auto now = std::chrono::steady_clock::now();

    // --- Isolation check ------------------------------------------------
    // The radius is measured on the GROUND PLANE. A driver 400 m ahead and
    // 300 m below (motorway overpass) is NOT too far away - the old 3D
    // Euclidean check dropped it and the truck blinked out of the world.
    bool within_range = true;
    if (m_has_local_pos.load()) {
        const double dx = sync.pos_x - m_local_pos_x.load();
        const double dz = sync.pos_z - m_local_pos_z.load();
        const double dy = sync.pos_y - m_local_pos_y.load();
        const double horiz_sq = dx * dx + dz * dz;
        if (horiz_sq > (kIsolationRadiusM * kIsolationRadiusM) ||
            std::fabs(dy) > kIsolationVerticalToleranceM) {
            within_range = false;
        }
    }

    if (!within_range) {
        // The driver left the bubble: despawn it immediately.
        {
            std::lock_guard<std::mutex> lock(m_players_mutex);
            m_players.erase(sync.player_id);
            m_player_histories.erase(sync.player_id);
        }
        RemoteVehicleManager::get().despawn_vehicle(sync.player_id);
        return;
    }

    // --- Sequence check + state update ----------------------------------
    {
        std::lock_guard<std::mutex> lock(m_players_mutex);
        auto& remote = m_players[sync.player_id];
        if (remote.has_sequence && sync.sequence <= remote.last_sequence) {
            // Out of order / duplicated packet: the server sends monotonic
            // sequences, so this state is older than the one we already have
            // and must not overwrite it.
            return;
        }
        remote.has_sequence = true;
        remote.last_sequence = sync.sequence;

        remote.id = sync.player_id;
        remote.last_sync = sync;
        remote.last_updated = now;
        if (remote.name.empty() || remote.name.rfind("Driver #", 0) == 0) {
            auto kn = m_known_player_names.find(sync.player_id);
            if (kn != m_known_player_names.end() && !kn->second.empty()) {
                remote.name = kn->second;
            } else if (remote.name.empty()) {
                remote.name = "Driver #" + std::to_string(sync.player_id);
            }
        }

        // Interpolation history: the last N received states together with
        // their LOCAL receive timestamp.
        interp::Sample sample;
        sample.pos_x = sync.pos_x;
        sample.pos_y = sync.pos_y;
        sample.pos_z = sync.pos_z;
        sample.heading = sync.heading;
        sample.pitch = sync.pitch;
        sample.roll = sync.roll;
        sample.speed_kph = sync.speed_kph;
        sample.steer_angle = sync.steer_angle;
        sample.flags = sync.flags;
        sample.stamp = now;
        m_player_histories[sync.player_id].push(sample);
    }

    // Replicate vehicle actor in Prism3D world
    RemoteVehicleManager::get().update_vehicle_sync(sync);
}

void NetworkClient::set_player_muted(uint32_t player_id, bool muted) {
    std::lock_guard<std::mutex> lock(m_muted_mutex);
    if (muted) {
        m_muted_players.insert(player_id);
    } else {
        m_muted_players.erase(player_id);
    }
}

void NetworkClient::force_reconnect() {
    if (m_connection_state.load() == ConnectionState::Banned) return;
    m_reconnect_attempt.store(0);
    m_reconnecting.store(true);
    m_connection_state.store(ConnectionState::Reconnecting);
    m_reconnect_countdown_sec.store(5);
    request_ticket_refresh_in_shared_memory(m_steam_id);
    // Delegate the actual send to the network thread (single-writer guarantee)
    // so UI clicks can never race with the auto-reconnect loop and emit duplicate
    // single-use tickets.
    m_handshake_requested.store(true);
}

void NetworkClient::disconnect_permanently() {
    m_reconnecting.store(false);
    m_reconnect_attempt.store(0);
    m_connection_state.store(ConnectionState::Disconnected);
    m_connected.store(false);
    m_reconnect_countdown_sec.store(0);
    m_last_disconnect_reason = "Baglanti kapatildi";
}

bool NetworkClient::is_player_muted(uint32_t player_id) {
    std::lock_guard<std::mutex> lock(m_muted_mutex);
    return m_muted_players.find(player_id) != m_muted_players.end();
}

bool NetworkClient::can_collide_with(uint32_t player_id) const {
    // The local player has to allow the collision AND the remote one too.
    if (!m_collision_enabled.load()) return false;
    std::lock_guard<std::mutex> lock(m_players_mutex);
    auto it = m_players.find(player_id);
    if (it == m_players.end()) return false;
    return (it->second.last_sync.flags & FLAG_COLLISION_ALLOWED) != 0;
}

void NetworkClient::set_test_bot_enabled(bool enabled) {
    m_test_bot_enabled.store(enabled);
    if (enabled) {
        m_bot_start_time = GetTickCount64();
        add_local_system_chat("[BOT] Test Arkadasi (2. Oyuncu) AKTIF EDILDI! TEST_ARKADAS [BOT] yakininizda suruyor.");
    } else {
        RemoteVehicleManager::get().despawn_vehicle(9999);
        add_local_system_chat("[BOT] Test Arkadasi (2. Oyuncu) DEVRE DISI BIRAKILDI.");
    }
}

void NetworkClient::toggle_test_bot() {
    set_test_bot_enabled(!m_test_bot_enabled.load());
}

void NetworkClient::trigger_test_bot_voice() {
    if (!m_test_bot_enabled.load()) {
        set_test_bot_enabled(true);
    }
    VoiceEngine::get().simulate_speaker_pulse(9999, 3000);
}

void NetworkClient::trigger_test_bot_chat(const std::string& custom_text) {
    if (!m_test_bot_enabled.load()) {
        set_test_bot_enabled(true);
    }
    std::string text = custom_text;
    if (text.empty()) {
        static int msg_counter = 0;
        const char* msgs[] = {
            "Selam reis, konvoydayim! Takipteyim.",
            "Telsiz sesin cok net geliyor, Kanal 19 dinlemedeyim.",
            "Ileride radar var mi usta? Hizi 90'a sabitledim.",
            "Calais kavsagina yaklasiyoruz, dikkatli sur.",
            "Arka tamponundayim reis, iyi yolculuklar!"
        };
        text = msgs[msg_counter % 5];
        msg_counter++;
    }

    std::time_t now_c = std::time(nullptr);
    std::tm now_tm{};
    localtime_s(&now_tm, &now_c);
    char time_str[16];
    std::strftime(time_str, sizeof(time_str), "%H:%M", &now_tm);

    ChatEntry entry;
    entry.channel = 1; // Kanal 19 Local
    entry.sender_id = 9999;
    entry.sender_name = "TEST_ARKADAS [BOT]";
    entry.text = text;
    entry.time_str = time_str;

    {
        std::lock_guard<std::mutex> lock(m_chat_mutex);
        m_chat_history.push_back(entry);
        if (m_chat_history.size() > 100) {
            m_chat_history.erase(m_chat_history.begin());
        }
    }
}

void NetworkClient::get_players_snapshot(std::vector<RemotePlayer>& out, double local_x, double local_y, double local_z, float local_heading, float local_speed_kph) {
    out.clear();
    std::lock_guard<std::mutex> lock(m_players_mutex);
    std::lock_guard<std::mutex> lock_muted(m_muted_mutex);

    size_t needed = m_players.size() + (m_test_bot_enabled.load() ? 1 : 0);
    if (out.capacity() < needed) {
        out.reserve((std::max)(needed, static_cast<size_t>(128)));
    }

    // The remote players are rendered 100 ms in the past, so that the state
    // that is shown can be interpolated between two neighbouring packets.
    const auto now = std::chrono::steady_clock::now();
    const auto render_time = now - std::chrono::milliseconds(interp::kInterpolationDelayMs);

    for (const auto& pair : m_players) {
        RemotePlayer p = pair.second;

        // The INTERPOLATED state is the single source of truth for the HUD.
        // Without it the nametags / radar blips step at exactly the server
        // broadcast rate (the new packet was simply drawn on top of the old
        // one).
        auto hit = m_player_histories.find(pair.first);
        if (hit != m_player_histories.end()) {
            interp::Sample sample;
            if (hit->second.sample_at(render_time, sample)) {
                p.last_sync.pos_x = sample.pos_x;
                p.last_sync.pos_y = sample.pos_y;
                p.last_sync.pos_z = sample.pos_z;
                p.last_sync.heading = sample.heading;
                p.last_sync.pitch = sample.pitch;
                p.last_sync.roll = sample.roll;
                p.last_sync.speed_kph = sample.speed_kph;
                p.last_sync.steer_angle = sample.steer_angle;
                p.last_sync.flags = sample.flags;

                // The GUI still applies a small dead reckoning extrapolation
                // from `last_updated`. Pointing it at the exact render time
                // of the interpolation bounds its residual by the
                // interpolation delay (100 ms) instead of the previous 500 ms:
                // the HUD now extrapolates only the tiny remainder that the
                // interpolation cannot cover, and a driver that stops sending
                // does not drift away any more.
                p.last_updated = render_time;
            }
        }

        // The distance is measured on the ground plane: a driver on an
        // overpass below is not "500 m away" (see kIsolationRadiusM).
        double dx = p.last_sync.pos_x - local_x;
        double dz = p.last_sync.pos_z - local_z;
        p.distance_m = static_cast<float>(std::sqrt(dx * dx + dz * dz));
        p.is_muted = (m_muted_players.find(p.id) != m_muted_players.end());
        out.push_back(p);
    }

    // Inject simulated 2nd player when Test Bot mode is enabled
    if (m_test_bot_enabled.load()) {
        float heading_rad = local_heading * 3.14159265358979323846f / 180.0f;
        float cos_h = std::cos(heading_rad);
        float sin_h = std::sin(heading_rad);

        int formation = m_test_bot_formation.load();
        float fwd = 18.0f;
        float right = 0.0f;
        float bot_heading = local_heading;

        if (formation == 1) {
            // Right Lane (Adjacent convoy partner)
            fwd = 20.0f;
            right = 4.5f;
            bot_heading = local_heading;
        } else if (formation == 2) {
            // Behind (Follower)
            fwd = -22.0f;
            right = 0.0f;
            bot_heading = local_heading;
        } else if (formation == 3) {
            // Orbit / Patrol circle (25m radius)
            double elapsed = (GetTickCount64() - m_bot_start_time) / 1000.0;
            float orbit_ang = static_cast<float>(elapsed * 0.75); // ~8.3 sec per full turn
            fwd = std::cos(orbit_ang) * 24.0f;
            right = std::sin(orbit_ang) * 24.0f;
            bot_heading = std::fmod(local_heading + (orbit_ang * 57.2958f) + 90.0f, 360.0f);
            if (bot_heading < 0.0f) bot_heading += 360.0f;
        }

        double bot_x = local_x + (fwd * sin_h + right * cos_h);
        double bot_y = local_y;
        double bot_z = local_z + (-fwd * cos_h + right * sin_h);

        double dx = bot_x - local_x;
        double dy = bot_y - local_y;
        double dz = bot_z - local_z;
        float dist = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz));

        RemotePlayer bot;
        bot.id = 9999;
        bot.steam_id = 76561198999999999ULL;
        bot.name = "[TRMP] TEST_ARKADAS";
        bot.tag = "TRMP";
        bot.distance_m = dist;
        bot.ping_ms = 24;
        bot.is_muted = (m_muted_players.find(bot.id) != m_muted_players.end());
        bot.last_updated = std::chrono::steady_clock::now();

        // The simulated driver needs a monotonic sequence as well - the remote
        // vehicle manager ignores duplicated / out of order states.
        static uint32_t bot_sequence = 0;
        bot.last_sync.sequence = ++bot_sequence;
        bot.last_sync.player_id = bot.id;
        bot.last_sync.pos_x = bot_x;
        bot.last_sync.pos_y = bot_y;
        bot.last_sync.pos_z = bot_z;
        bot.last_sync.heading = bot_heading;
        bot.last_sync.speed_kph = local_speed_kph;
        bot.last_sync.flags = FLAG_LIGHTS_BEAM_LOW | FLAG_TRAILER_ATTACHED;
        if (local_speed_kph < 1.0f) {
            bot.last_sync.flags |= FLAG_LIGHTS_BRAKE;
        }
        strncpy_s(bot.last_sync.truck_model_id, "scania.s_2016", sizeof(bot.last_sync.truck_model_id) - 1);
        RemoteVehicleManager::get().update_vehicle_sync(bot.last_sync);

        out.push_back(bot);
    }
}

std::vector<RemotePlayer> NetworkClient::get_players_snapshot(double local_x, double local_y, double local_z, float local_heading, float local_speed_kph) {
    std::vector<RemotePlayer> result;
    get_players_snapshot(result, local_x, local_y, local_z, local_heading, local_speed_kph);
    return result;
}

void NetworkClient::get_ai_traffic_snapshot(std::vector<RemoteAiVehicle>& out, double local_x, double local_y, double local_z) {
    out.clear();
    std::lock_guard<std::mutex> lock(m_ai_mutex);
    for (const auto& ai : m_ai_vehicles) {
        RemoteAiVehicle item = ai;
        double dx = item.pos_x - local_x;
        double dy = item.pos_y - local_y;
        double dz = item.pos_z - local_z;
        item.distance_m = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz));
        if (item.distance_m <= 500.0f) {
            out.push_back(item);
        }
    }
}

ClientWorldState NetworkClient::get_world_state() const {
    std::lock_guard<std::mutex> lock(m_world_mutex);
    return m_world_state;
}

bool NetworkClient::consume_pending_rollback(PlayerSyncPacket& out_rollback) {
    if (!m_has_pending_rollback.load()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(m_rollback_mutex);
    if (!m_has_pending_rollback.load()) {
        return false;
    }
    out_rollback = m_pending_rollback;
    m_has_pending_rollback.store(false);
    return true;
}

std::vector<ChatEntry> NetworkClient::get_chat_history() {
    std::lock_guard<std::mutex> lock(m_chat_mutex);
    return m_chat_history;
}

void NetworkClient::add_local_system_chat(const std::string& message) {
    std::lock_guard<std::mutex> lock(m_chat_mutex);
    auto now = std::time(nullptr);
    auto tm = *std::localtime(&now);
    std::ostringstream oss;
    oss << std::put_time(&tm, "%H:%M:%S");

    ChatEntry entry;
    entry.channel = 2; // System channel
    entry.sender_id = 0;
    entry.sender_name = "TruckRoad";
    entry.text = message;
    entry.time_str = oss.str();

    m_chat_history.push_back(entry);
    if (m_chat_history.size() > 50) {
        m_chat_history.erase(m_chat_history.begin());
    }
}

void NetworkClient::add_local_alert_chat(const std::string& message) {
    std::lock_guard<std::mutex> lock(m_chat_mutex);
    auto now = std::time(nullptr);
    auto tm = *std::localtime(&now);
    std::ostringstream oss;
    oss << std::put_time(&tm, "%H:%M:%S");

    ChatEntry entry;
    entry.channel = 3; // Local alert channel (rendered red)
    entry.sender_id = 0;
    entry.sender_name = "TruckRoad";
    entry.text = message;
    entry.time_str = oss.str();

    m_chat_history.push_back(entry);
    if (m_chat_history.size() > 50) {
        m_chat_history.erase(m_chat_history.begin());
    }
}

} // namespace TruckRoad

