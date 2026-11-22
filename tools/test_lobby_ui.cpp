#define TRMP_LOBBY_HEADLESS
#include "../client/include/lobby_ui.hpp"
#include "../client/include/protocol.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using namespace TruckRoad;
using namespace TruckRoad::lobby;

static int g_tests_passed = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__                \
                      << " assertion failed: " #cond << std::endl;               \
            std::exit(1);                                                        \
        }                                                                        \
    } while (0)

static void test_lobby_state_machine() {
    std::cout << "[Test 1] Lobby state machine transitions & driving auto-dismiss..." << std::endl;
    LobbyController ctrl;

    // Initial state on ETS 2 launch (main menu) + version v0.3.15
    CHECK(std::string(kLobbyVersionString) == "v0.3.15");
    CHECK(ctrl.state() == LobbyState::Welcome);
    CHECK(ctrl.is_open(false) == true);
    CHECK(ctrl.is_open(true) == false);

    // Welcome <-> ServerSelect in main menu
    CHECK(ctrl.open_server_select(false) == true);
    CHECK(ctrl.state() == LobbyState::ServerSelect);
    CHECK(ctrl.is_open(false) == true);

    CHECK(ctrl.back_to_welcome(false) == true);
    CHECK(ctrl.state() == LobbyState::Welcome);
    CHECK(ctrl.is_open(false) == true);

    // Dismiss into ETS 2 main menu
    ctrl.dismiss();
    CHECK(ctrl.state() == LobbyState::Dismissed);
    CHECK(ctrl.is_open(false) == false);

    // Reopen in main menu
    CHECK(ctrl.reopen(false, LobbyState::Welcome) == true);
    CHECK(ctrl.state() == LobbyState::Welcome);
    CHECK(ctrl.is_open(false) == true);

    // Auto-dismiss when entering driving from Welcome
    ctrl.sync_game_state(true);
    CHECK(ctrl.state() == LobbyState::Dismissed);
    CHECK(ctrl.is_open(true) == false);
    CHECK(ctrl.is_open(false) == false);

    // NEVER opens while driving (in_game == true)
    CHECK(ctrl.reopen(true, LobbyState::Welcome) == false);
    CHECK(ctrl.state() == LobbyState::Dismissed);
    CHECK(ctrl.open_server_select(true) == false);
    CHECK(ctrl.state() == LobbyState::Dismissed);
    CHECK(ctrl.back_to_welcome(true) == false);
    CHECK(ctrl.state() == LobbyState::Dismissed);

    // Auto-dismiss when entering driving from ServerSelect
    CHECK(ctrl.reopen(false, LobbyState::ServerSelect) == true);
    CHECK(ctrl.state() == LobbyState::ServerSelect);
    ctrl.sync_game_state(true);
    CHECK(ctrl.state() == LobbyState::Dismissed);

    std::cout << "  -> State transitions, auto-dismiss, and main-menu reopen [OK]" << std::endl;
    ++g_tests_passed;
}

static void test_ui_owns_mouse_rules() {
    std::cout << "[Test 2] UiOwnsMouse() lock & release rules..." << std::endl;

    // Main menu + Welcome open -> ImGui owns 100% of mouse
    {
        MouseOwnershipInput in{};
        in.in_game = false;
        in.lobby_open = true;
        in.connection_panel_open = false;
        in.cursor_mode = false;
        CHECK(ComputeUiOwnsMouse(in) == true);
    }

    // Main menu + Lobby Dismissed + no connection panel -> ETS 2 owns mouse immediately
    {
        MouseOwnershipInput in{};
        in.in_game = false;
        in.lobby_open = false;
        in.connection_panel_open = false;
        in.cursor_mode = false;
        CHECK(ComputeUiOwnsMouse(in) == false);
    }

    // Main menu + Lobby Dismissed + stale cursor_mode=true -> STILL false so ETS 2 menu works
    {
        MouseOwnershipInput in{};
        in.in_game = false;
        in.lobby_open = false;
        in.connection_panel_open = false;
        in.cursor_mode = true;
        CHECK(ComputeUiOwnsMouse(in) == false);
    }

    // Main menu + Lobby Dismissed + connection panel open -> ImGui owns mouse for panel buttons
    {
        MouseOwnershipInput in{};
        in.in_game = false;
        in.lobby_open = false;
        in.connection_panel_open = true;
        in.cursor_mode = false;
        CHECK(ComputeUiOwnsMouse(in) == true);
    }

    // Driving + no UI cursor -> game owns mouse
    {
        MouseOwnershipInput in{};
        in.in_game = true;
        in.lobby_open = false;
        in.connection_panel_open = false;
        in.cursor_mode = false;
        CHECK(ComputeUiOwnsMouse(in) == false);
    }

    // Driving + TAB RMB / Chat / Modal cursor_mode=true -> ImGui owns mouse
    {
        MouseOwnershipInput in{};
        in.in_game = true;
        in.lobby_open = false;
        in.connection_panel_open = false;
        in.cursor_mode = true;
        CHECK(ComputeUiOwnsMouse(in) == true);
    }

    // Safety invariant: even if lobby_open flag were stale while in_game=true, mouse is NOT stolen
    {
        MouseOwnershipInput in{};
        in.in_game = true;
        in.lobby_open = true;
        in.connection_panel_open = false;
        in.cursor_mode = false;
        CHECK(ComputeUiOwnsMouse(in) == false);
    }

    std::cout << "  -> Mouse lock in Welcome/ServerSelect and instant release on Dismissed [OK]" << std::endl;
    ++g_tests_passed;
}

static void test_background_cycling_and_persistence() {
    std::cout << "[Test 3] Background cycling & JSON preferences persistence round-trip..." << std::endl;

    const std::string prefs_file = "test_lobby_prefs_tmp.json";
    std::remove(prefs_file.c_str());

    // 3a. Fallback procedural themes only (0 disk images -> still 3 themes, never crashes)
    {
        LobbyController ctrl;
        ctrl.set_backgrounds({});
        CHECK(ctrl.backgrounds().size() == 3);
        CHECK(ctrl.active_background_index() == 0);
        CHECK(ctrl.active_background().id == "theme:sunset");
        CHECK(ctrl.cycle_background() == 1);
        CHECK(ctrl.active_background().id == "theme:midnight");
        CHECK(ctrl.cycle_background() == 2);
        CHECK(ctrl.active_background().id == "theme:twilight");
        CHECK(ctrl.cycle_background() == 0);
        CHECK(ctrl.active_background().id == "theme:sunset");
    }

    // 3b. Image backgrounds + procedural themes + save/load round-trip
    std::vector<BackgroundOption> disk_images = {
        BackgroundOption{"highway_01.jpg", "highway_01", "highway_01", "assets\\backgrounds\\highway_01.jpg", 0, true},
        BackgroundOption{"convoy_night.png", "convoy_night", "convoy_night", "assets\\backgrounds\\convoy_night.png", 0, true}
    };

    {
        LobbyController writer;
        writer.init_servers(true);
        writer.set_backgrounds(disk_images);
        CHECK(writer.backgrounds().size() == 5); // 2 images + 3 procedural themes
        CHECK(writer.active_background().id == "highway_01.jpg");

        // Save preferences path, then cycle twice -> "theme:sunset"
        CHECK(writer.save_preferences(prefs_file) == true);
        writer.cycle_background(); // convoy_night.png
        CHECK(writer.active_background().id == "convoy_night.png");
        writer.cycle_background(); // theme:sunset
        CHECK(writer.active_background().id == "theme:sunset");

        // Select Server 2 ("eu1") and persist
        int eu1_idx = writer.find_server_index("eu1");
        CHECK(eu1_idx >= 0);
        std::string host;
        uint16_t port = 0;
        CHECK(writer.select_server(static_cast<size_t>(eu1_idx), false, host, port) == true);
    }

    // Reload into a fresh controller
    {
        LobbyController reader;
        reader.init_servers(true);
        reader.set_backgrounds(disk_images);
        CHECK(reader.load_preferences(prefs_file) == true);
        CHECK(reader.active_background().id == "theme:sunset");
        CHECK(reader.active_background_index() == 2);
        CHECK(reader.selected_server().id == "eu1");
    }

    // Corrupt preferences file must not crash
    {
        std::ofstream ofs(prefs_file, std::ios::trunc);
        ofs << "{ not valid json !!!";
        ofs.close();

        LobbyController ctrl;
        ctrl.set_backgrounds(disk_images);
        CHECK(ctrl.load_preferences(prefs_file) == false);
        CHECK(ctrl.active_background_index() == 0);
    }

    std::remove(prefs_file.c_str());
    std::cout << "  -> Background cycle, fallback themes, and prefs persistence round-trip [OK]" << std::endl;
    ++g_tests_passed;
}

static void test_live_directory_wire_and_json_parser() {
    std::cout << "[Test 4] LiveDirectory (0x17/0x18) packet codec & JSON parsing..." << std::endl;

    // 4a. Query packet serialization (exact 17 bytes matching HAT 1 & protocol.hpp)
    static_assert(sizeof(LiveDirectoryQueryPacket) == 17, "Protocol struct must be 17 bytes");
    const uint32_t seq = 0x11223344u;
    const uint64_t ts  = 0x0102030405060708ULL;
    const auto query = BuildLiveDirectoryQueryBytes(seq, ts);
    CHECK(query.size() == 17);
    // Magic 0x504D5254 LE = "TRMP"
    CHECK(query[0] == 0x54 && query[1] == 0x52 && query[2] == 0x4D && query[3] == 0x50);
    CHECK(query[4] == 0x17);
    CHECK(query[5] == 0x44 && query[6] == 0x33 && query[7] == 0x22 && query[8] == 0x11);
    CHECK(query[9] == 0x08 && query[16] == 0x01);

    // 4b. Full valid 0x18 response with nested players/events arrays
    //     Verifies nested "name":"Driver1" does NOT overwrite top-level "name":"TruckRoad Europe 1"!
    const std::string full_json =
        "{"
        "\"name\":\"TruckRoad Europe 1\","
        "\"version\":\"v0.3.14\","
        "\"players_online\":42,"
        "\"max_players\":128,"
        "\"ai_traffic\":true,"
        "\"speed_limit_kph\":130,"
        "\"game_time_minutes\":750,"
        "\"weather\":\"clear\","
        "\"weather_id\":0,"
        "\"rain\":0.0,"
        "\"players\":[{\"id\":1,\"name\":\"Driver1\",\"x\":-1234.5,\"z\":5678.9,\"yaw\":1.57,\"speed\":85,\"ncz\":false}],"
        "\"events\":[{\"id\":1001,\"kind\":\"accident\",\"x\":1200.0,\"z\":-3400.0,\"ttl\":420}]"
        "}";

    std::vector<uint8_t> pkt(5 + full_json.size());
    pkt[0] = 0x54; pkt[1] = 0x52; pkt[2] = 0x4D; pkt[3] = 0x50;
    pkt[4] = 0x18;
    std::memcpy(pkt.data() + 5, full_json.data(), full_json.size());

    LiveDirectorySnapshot snap{};
    CHECK(ParseLiveDirectoryPacket(pkt.data(), pkt.size(), 27, snap) == true);
    CHECK(snap.valid == true);
    CHECK(snap.online == true);
    CHECK(snap.name == "TruckRoad Europe 1");
    CHECK(snap.version == "v0.3.14");
    CHECK(snap.players_online == 42);
    CHECK(snap.max_players == 128);
    CHECK(snap.ai_traffic == true);
    CHECK(snap.speed_limit_kph == 130);
    CHECK(snap.game_time_minutes == 750);
    CHECK(snap.weather == "clear");
    CHECK(snap.ping_ms == 27);

    // 4c. Minimal JSON with missing optional fields
    LiveDirectorySnapshot min_snap{};
    CHECK(ParseLiveDirectoryJson("{\"players_online\": 7, \"max_players\": 64}", min_snap) == true);
    CHECK(min_snap.valid == true);
    CHECK(min_snap.online == true);
    CHECK(min_snap.players_online == 7);
    CHECK(min_snap.max_players == 64);

    // 4d. Explicit offline JSON
    LiveDirectorySnapshot off_snap{};
    CHECK(ParseLiveDirectoryJson("{\"name\":\"Maintenance\",\"online\":false,\"players_online\":0}", off_snap) == true);
    CHECK(off_snap.valid == true);
    CHECK(off_snap.online == false);
    CHECK(off_snap.players_online == 0);

    // 4e. Corrupt magic rejected
    pkt[0] = 0xFF;
    LiveDirectorySnapshot bad{};
    CHECK(ParseLiveDirectoryPacket(pkt.data(), pkt.size(), 10, bad) == false);
    CHECK(bad.valid == false);
    CHECK(bad.online == false);

    // 4f. Wrong packet type rejected
    pkt[0] = 0x54;
    pkt[4] = 0x16;
    CHECK(ParseLiveDirectoryPacket(pkt.data(), pkt.size(), 10, bad) == false);

    // 4g. Truncated packet rejected
    uint8_t tiny[4] = {0x54, 0x52, 0x4D, 0x50};
    CHECK(ParseLiveDirectoryPacket(tiny, sizeof(tiny), 10, bad) == false);

    // 4h. Malformed / empty JSON rejected
    CHECK(ParseLiveDirectoryJson("", bad) == false);
    CHECK(ParseLiveDirectoryJson("{}", bad) == false);
    CHECK(ParseLiveDirectoryJson("{\"players_online\": 5", bad) == false);

    std::cout << "  -> 0x17 query build, 0x18 parsing, nested arrays, and corruption rejection [OK]" << std::endl;
    ++g_tests_passed;
}

static void test_turkish_glyph_coverage() {
    std::cout << "[Test 5] Turkish UTF-8 glyph range coverage (0x0020..0x017F)..." << std::endl;

    // Printable ASCII
    for (uint32_t cp = 0x0020; cp <= 0x007E; ++cp) {
        CHECK(IsTurkishGlyphCovered(cp) == true);
    }

    // All 12 Turkish-specific letters: ğ, Ğ, ş, Ş, ı, İ, ö, Ö, ü, Ü, ç, Ç
    const uint32_t turkish_cps[] = {
        0x011F, // ğ
        0x011E, // Ğ
        0x015F, // ş
        0x015E, // Ş
        0x0131, // ı
        0x0130, // İ
        0x00F6, // ö
        0x00D6, // Ö
        0x00FC, // ü
        0x00DC, // Ü
        0x00E7, // ç
        0x00C7  // Ç
    };
    for (uint32_t cp : turkish_cps) {
        CHECK(IsTurkishGlyphCovered(cp) == true);
    }

    // UI typography symbols used in lobby: ←, ·, ●
    CHECK(IsTurkishGlyphCovered(0x2190) == true);
    CHECK(IsTurkishGlyphCovered(0x00B7) == true);
    CHECK(IsTurkishGlyphCovered(0x25CF) == true);

    // Control characters excluded
    CHECK(IsTurkishGlyphCovered(0x0000) == false);
    CHECK(IsTurkishGlyphCovered(0x001F) == false);

    std::cout << "  -> Full Turkish diacritics (ğĞşŞıİöÖüÜçÇ) and UI symbols covered [OK]" << std::endl;
    ++g_tests_passed;
}

static void test_multi_server_cards_and_auto_local_detection() {
    std::cout << "[Test 6] Multi-server cards, 127.0.0.1:24699 auto-detection (no env vars), and AI badges..." << std::endl;

    // Regular player mode (NO TRMP_LOCAL_SERVER / TRMP_DEV_MODE env vars)
    LobbyController ctrl;
    ctrl.init_servers(false);

    // All 4 slots exist so the background 0x17 poller ALWAYS probes 127.0.0.1:24699!
    CHECK(ctrl.servers().size() == 4);
    const int s1_idx = ctrl.find_server_index("server1");
    const int s2_idx = ctrl.find_server_index("eu1");
    const int s3_idx = ctrl.find_server_index("events");
    const int loc_idx = ctrl.find_server_index("local");
    CHECK(s1_idx == 0 && s2_idx == 1 && s3_idx == 2 && loc_idx == 3);

    // Server 1 (Avrupa AI'sız): initially offline unless configured/probed, AI Kapalı
    CHECK(ctrl.servers()[s1_idx].ai_traffic == false);
    CHECK(std::string(FormatAiTrafficBadge(ctrl.servers()[s1_idx].ai_traffic, false)) == "AI Kapalı");
    CHECK(std::string(FormatAiTrafficBadge(ctrl.servers()[s1_idx].ai_traffic, true)) == "AI Off");
    CHECK(ctrl.is_server_visible(s1_idx) == true);
    CHECK(ctrl.can_select_server(s1_idx) == false);

    // Server 2 (Trafik roads.bin AI - olivia.hidencloud.com:24699): AI Açık
    CHECK(ctrl.servers()[s2_idx].host == "olivia.hidencloud.com");
    CHECK(ctrl.servers()[s2_idx].port == 24699);
    CHECK(ctrl.servers()[s2_idx].ai_traffic == true);
    CHECK(std::string(FormatAiTrafficBadge(ctrl.servers()[s2_idx].ai_traffic, false)) == "AI Açık");
    CHECK(std::string(FormatAiTrafficBadge(ctrl.servers()[s2_idx].ai_traffic, true)) == "AI On");
    CHECK(ctrl.is_server_visible(s2_idx) == true);
    CHECK(ctrl.can_select_server(s2_idx) == true);

    // Server 3 (Konvoy & Etkinlik): passive offline card
    CHECK(ctrl.servers()[s3_idx].selectable == false);
    CHECK(ctrl.servers()[s3_idx].online == false);
    CHECK(ctrl.can_select_server(s3_idx) == false);

    // Yerel Test (127.0.0.1:24699): ALWAYS queryable, hidden while offline if dev_mode=false
    CHECK(ctrl.servers()[loc_idx].host == "127.0.0.1");
    CHECK(ctrl.servers()[loc_idx].port == 24699);
    CHECK(ctrl.servers()[loc_idx].queryable == true);
    CHECK(ctrl.is_server_visible(loc_idx) == false);
    CHECK(ctrl.can_select_server(loc_idx) == false);

    // Now simulate 127.0.0.1:24699 replying to 0x17 with a 0x18 JSON snapshot (WITH NO ENV VARS!)
    LiveDirectorySnapshot local_snap{};
    CHECK(ParseLiveDirectoryJson(
        "{\"name\":\"TruckRoad Local Test\",\"version\":\"v0.3.14\",\"players_online\":3,\"max_players\":128,\"ai_traffic\":false}",
        local_snap) == true);
    local_snap.ping_ms = 1;
    CHECK(ctrl.apply_live_snapshot(loc_idx, local_snap) == true);

    // Yerel Test card automatically becomes visible, online, clickable, and updates its AI badge!
    CHECK(ctrl.is_server_visible(loc_idx) == true);
    CHECK(ctrl.can_select_server(loc_idx) == true);
    CHECK(ctrl.servers()[loc_idx].display_name == "TruckRoad Local Test");
    CHECK(ctrl.servers()[loc_idx].players_online == 3);
    CHECK(ctrl.servers()[loc_idx].ai_traffic == false);
    CHECK(std::string(FormatAiTrafficBadge(ctrl.servers()[loc_idx].ai_traffic, false)) == "AI Kapalı");

    // Flip ai_traffic to true on local server response -> badge updates to "AI Açık"
    LiveDirectorySnapshot local_ai_on{};
    CHECK(ParseLiveDirectoryJson(
        "{\"name\":\"TruckRoad Local AI\",\"players_online\":5,\"max_players\":128,\"ai_traffic\":true}",
        local_ai_on) == true);
    CHECK(ctrl.apply_live_snapshot(loc_idx, local_ai_on) == true);
    CHECK(ctrl.servers()[loc_idx].ai_traffic == true);
    CHECK(std::string(FormatAiTrafficBadge(ctrl.servers()[loc_idx].ai_traffic, false)) == "AI Açık");

    // When local server stops responding, it hides again cleanly in non-dev mode
    ctrl.mark_server_probe_offline(loc_idx, false);
    CHECK(ctrl.is_server_visible(loc_idx) == false);
    CHECK(ctrl.can_select_server(loc_idx) == false);

    std::cout << "  -> 4-card setup, automatic 127.0.0.1:24699 detection, and AI badges [OK]" << std::endl;
    ++g_tests_passed;
}

static void test_parse_host_port_and_custom_persistence() {
    std::cout << "[Test 7] ParseHostPort edge cases & custom server lobby_prefs.json persistence..." << std::endl;

    std::string host;
    uint16_t port = 0;

    // Valid host:port
    CHECK(ParseHostPort("127.0.0.1:24700", host, port) == true);
    CHECK(host == "127.0.0.1" && port == 24700);

    // Valid domain without port -> default 24699
    CHECK(ParseHostPort("example.com", host, port) == true);
    CHECK(host == "example.com" && port == 24699);

    // Valid with custom default port
    CHECK(ParseHostPort("play.truckroad.org", host, port, 25000) == true);
    CHECK(host == "play.truckroad.org" && port == 25000);

    // Leading/trailing and around-colon whitespace trimmed
    CHECK(ParseHostPort("   192.168.1.50 : 24699   \r\n", host, port) == true);
    CHECK(host == "192.168.1.50" && port == 24699);

    // Boundary ports 1 and 65535
    CHECK(ParseHostPort("localhost:1", host, port) == true);
    CHECK(host == "localhost" && port == 1);
    CHECK(ParseHostPort("localhost:65535", host, port) == true);
    CHECK(host == "localhost" && port == 65535);

    // Invalid ports: 0, 65536, 99999, negative, non-numeric, empty port
    CHECK(ParseHostPort("127.0.0.1:0", host, port) == false);
    CHECK(ParseHostPort("127.0.0.1:65536", host, port) == false);
    CHECK(ParseHostPort("127.0.0.1:99999", host, port) == false);
    CHECK(ParseHostPort("127.0.0.1:-80", host, port) == false);
    CHECK(ParseHostPort("127.0.0.1:abc", host, port) == false);
    CHECK(ParseHostPort("127.0.0.1:", host, port) == false);

    // Invalid hosts: empty, whitespace only, missing host before colon, internal space, multiple colons
    CHECK(ParseHostPort("", host, port) == false);
    CHECK(ParseHostPort("    \t\n ", host, port) == false);
    CHECK(ParseHostPort(":24699", host, port) == false);
    CHECK(ParseHostPort("bad host.com:24699", host, port) == false);
    CHECK(ParseHostPort("127.0.0.1:24699:24700", host, port) == false);

    // Custom server persistence round-trip in lobby_prefs.json
    const std::string prefs_file = "test_custom_srv_prefs_tmp.json";
    std::remove(prefs_file.c_str());
    {
        LobbyController writer;
        writer.set_custom_host_port("10.0.0.42:24777");
        CHECK(writer.save_preferences(prefs_file) == true);
    }
    {
        LobbyController reader;
        CHECK(reader.load_preferences(prefs_file) == true);
        CHECK(reader.custom_host_port() == "10.0.0.42:24777");
    }
    std::remove(prefs_file.c_str());

    std::cout << "  -> ParseHostPort edge cases & custom_host_port persistence round-trip [OK]" << std::endl;
    ++g_tests_passed;
}

static void test_dynamic_broker_state_machine_and_ban_isolation() {
    std::cout << "[Test 8] SharedMem v3 broker state machine, Ban Isolation, and [F9] server switching..." << std::endl;

    TruckRoadSharedSession shm{};
    std::memset(&shm, 0, sizeof(shm));
    shm.magic = TRMP_MAGIC;
    shm.version = TRMP_SESSION_VERSION;
    shm.steam_id = 76561198888313060ULL;
    std::strncpy(shm.username, "YAGOME", sizeof(shm.username) - 1);
    std::strncpy(shm.language, "tr", sizeof(shm.language) - 1);
    shm.ticket_status = TRMP_TICKET_STATUS_IDLE;

    LobbyController ctrl;
    ctrl.init_servers(false);
    ctrl.attach_shared_session(&shm);

    uint32_t net_disconnect_calls = 0;
    uint32_t net_connect_calls = 0;
    std::string last_conn_host;
    uint16_t last_conn_port = 0;
    std::string last_conn_user;
    uint64_t last_conn_sid = 0;
    std::string last_conn_ticket;

    ctrl.set_network_callbacks(
        [&]() {
            ++net_disconnect_calls;
        },
        [&](const std::string& h, uint16_t p, const std::string& u, uint64_t sid, const std::string& t) {
            ++net_connect_calls;
            last_conn_host = h;
            last_conn_port = p;
            last_conn_user = u;
            last_conn_sid = sid;
            last_conn_ticket = t;
        });

    // Bring Server 1 (index 0) and Server 2 (index 1) online via 0x18 live snapshots
    LiveDirectorySnapshot s1_snap{};
    CHECK(ParseLiveDirectoryJson("{\"name\":\"Server 1 — Avrupa\",\"players_online\":4,\"max_players\":128,\"ai_traffic\":false}", s1_snap));
    CHECK(ctrl.apply_live_snapshot(0, s1_snap) == true);

    LiveDirectorySnapshot s2_snap{};
    CHECK(ParseLiveDirectoryJson("{\"name\":\"Server 2 — Trafik\",\"players_online\":18,\"max_players\":128,\"ai_traffic\":true}", s2_snap));
    CHECK(ctrl.apply_live_snapshot(1, s2_snap) == true);

    ctrl.open_server_select(false);
    CHECK(ctrl.state() == LobbyState::ServerSelect);
    CHECK(ctrl.connect_flow_state() == ConnectFlowState::Idle);

    // ------------------------------------------------------------------------
    // PART A: Click Server 1 -> Broker returns BANNED -> Ban Isolation check!
    // ------------------------------------------------------------------------
    CHECK(ctrl.begin_connect_server(0, false, 1000, false) == true);
    CHECK(ctrl.connect_flow_state() == ConnectFlowState::RequestingTicket);
    CHECK(ctrl.banner_kind() == LobbyBannerKind::Progress);
    CHECK(shm.request_seq == 1u);
    CHECK(std::string(shm.requested_host) == ctrl.servers()[0].host);
    CHECK(shm.requested_port == ctrl.servers()[0].port);

    // While response_seq != request_seq and < 6000ms, stays in RequestingTicket
    ctrl.tick_connect_flow(1500, false);
    CHECK(ctrl.connect_flow_state() == ConnectFlowState::RequestingTicket);
    CHECK(ctrl.state() == LobbyState::ServerSelect);

    // Launcher ticket broker responds with TRMP_TICKET_STATUS_BANNED (5)
    shm.ticket_status = TRMP_TICKET_STATUS_BANNED;
    std::strncpy(shm.status_detail, "Yasaklandınız: Ters Yön (Kalan: 1 saat 45 dk)",
                 sizeof(shm.status_detail) - 1);
    shm.response_seq = shm.request_seq;

    ctrl.tick_connect_flow(1600, false);

    // Verify Ban Isolation:
    // 1. Stays in Lobby (ServerSelect), connect flow returns to Idle
    // 2. Red/coral warning banner populated with ban reason & remaining duration
    // 3. Server 1 card marked with ban notice
    // 4. NO lock on Server 2 or other cards — net.connect was NEVER called for banned Server 1!
    CHECK(ctrl.state() == LobbyState::ServerSelect);
    CHECK(ctrl.connect_flow_state() == ConnectFlowState::Idle);
    CHECK(ctrl.banner_kind() == LobbyBannerKind::Banned);
    CHECK(ctrl.banner_text().find("Ters Yön") != std::string::npos);
    CHECK(ctrl.servers()[0].banned_in_session == true);
    CHECK(ctrl.servers()[1].banned_in_session == false);
    CHECK(ctrl.can_select_server(1) == true);
    CHECK(net_connect_calls == 0);

    // ------------------------------------------------------------------------
    // PART B: Immediately click Server 2 -> OK ticket -> HandshakeAccepted -> Dismissed!
    // ------------------------------------------------------------------------
    CHECK(ctrl.begin_connect_server(1, false, 2000, false) == true);
    CHECK(ctrl.connect_flow_state() == ConnectFlowState::RequestingTicket);
    CHECK(shm.request_seq == 2u);
    CHECK(std::string(shm.requested_host) == "olivia.hidencloud.com");
    CHECK(shm.requested_port == 24699);

    // Launcher ticket broker responds with TRMP_TICKET_STATUS_OK (2) and fresh Ed25519 ticket
    std::strncpy(shm.session_ticket, "TRMP-V4-ED25519-SERVER2-TICKET", sizeof(shm.session_ticket) - 1);
    shm.ticket_status = TRMP_TICKET_STATUS_OK;
    std::memset(shm.status_detail, 0, sizeof(shm.status_detail));
    shm.response_seq = shm.request_seq;

    ctrl.tick_connect_flow(2100, false);

    // Must transition to Handshaking and invoke NetClient::connect with fresh ticket
    CHECK(ctrl.connect_flow_state() == ConnectFlowState::Handshaking);
    CHECK(net_connect_calls == 1);
    CHECK(last_conn_host == "olivia.hidencloud.com");
    CHECK(last_conn_port == 24699);
    CHECK(last_conn_user == "YAGOME");
    CHECK(last_conn_sid == 76561198888313060ULL);
    CHECK(last_conn_ticket == "TRMP-V4-ED25519-SERVER2-TICKET");
    CHECK(ctrl.state() == LobbyState::ServerSelect); // Still in lobby until HandshakeAccepted!

    // Now report HandshakeAccepted from NetworkClient
    ctrl.report_handshake_outcome(BrokerHandshakeOutcome::Accepted);
    ctrl.tick_connect_flow(2200, false);

    // Lobby dismisses, ban banner is cleared, active session is recorded!
    CHECK(ctrl.connect_flow_state() == ConnectFlowState::Connected);
    CHECK(ctrl.state() == LobbyState::Dismissed);
    CHECK(ctrl.banner_kind() == LobbyBannerKind::None);
    CHECK(ctrl.has_active_session() == true);
    CHECK(ctrl.active_connected_host() == "olivia.hidencloud.com");
    CHECK(ctrl.active_connected_port() == 24699);

    // ------------------------------------------------------------------------
    // PART C: [F9] Server Switching in Main Menu (!in_game) -> Custom IP:Port
    // ------------------------------------------------------------------------
    const uint32_t disconnects_before_switch = net_disconnect_calls;
    CHECK(ctrl.reopen(false, LobbyState::ServerSelect) == true);
    CHECK(ctrl.state() == LobbyState::ServerSelect);

    // Connect to custom server 127.0.0.1:24705
    CHECK(ctrl.begin_connect_custom("127.0.0.1:24705", false, 5000, false) == true);
    // Previous session MUST have been disconnected before requesting the new ticket!
    CHECK(net_disconnect_calls == disconnects_before_switch + 1);
    CHECK(ctrl.connect_flow_state() == ConnectFlowState::RequestingTicket);
    CHECK(shm.request_seq == 3u);
    CHECK(std::string(shm.requested_host) == "127.0.0.1");
    CHECK(shm.requested_port == 24705);

    // Simulate 6-second ticket timeout -> stays in Lobby with Turkish error banner
    ctrl.tick_connect_flow(5000 + LobbyController::kTicketTimeoutMs + 10, false);
    CHECK(ctrl.connect_flow_state() == ConnectFlowState::Idle);
    CHECK(ctrl.state() == LobbyState::ServerSelect);
    CHECK(ctrl.banner_kind() == LobbyBannerKind::Error);

    // Retry custom server 127.0.0.1:24705 -> OK ticket -> HandshakeAccepted -> persists custom_host_port
    CHECK(ctrl.begin_connect_custom("  127.0.0.1:24705 ", false, 12000, false) == true);
    CHECK(shm.request_seq == 4u);
    std::strncpy(shm.session_ticket, "TRMP-V4-ED25519-CUSTOM-TICKET", sizeof(shm.session_ticket) - 1);
    shm.ticket_status = TRMP_TICKET_STATUS_OK;
    shm.response_seq = shm.request_seq;
    ctrl.tick_connect_flow(12100, false);
    CHECK(ctrl.connect_flow_state() == ConnectFlowState::Handshaking);
    ctrl.report_handshake_outcome(BrokerHandshakeOutcome::Accepted);
    ctrl.tick_connect_flow(12200, false);
    CHECK(ctrl.state() == LobbyState::Dismissed);
    CHECK(ctrl.custom_host_port() == "127.0.0.1:24705");

    std::cout << "  -> Dynamic broker (seq 1..4), Ban Isolation, 6s timeout, and [F9] switch [OK]" << std::endl;
    ++g_tests_passed;
}

// ---------------------------------------------------------------------------
// v0.3.15 — HAT 3 new unit suites (dual local port, keyboard ownership,
//           ETS2/ATS wallpaper selection, online-first ordering, port autocompletion)
// ---------------------------------------------------------------------------

static LocalProbeCandidate MakeProbeCandidate(uint16_t port, bool responded, uint32_t players) {
    LocalProbeCandidate c{};
    c.port = port;
    c.responded = responded;
    c.snapshot.valid = responded;
    c.snapshot.online = responded;
    c.snapshot.name = "TruckRoad Local";
    c.snapshot.version = kLobbyVersionString;
    c.snapshot.players_online = players;
    c.snapshot.max_players = 128;
    c.snapshot.ping_ms = responded ? 2u : 0u;
    return c;
}

static void test_dual_local_port_probe_24699_and_7777() {
    std::cout << "[Test 9] Dual local port probe: 24699 wins over legacy 7777..." << std::endl;

    // (a) ONLY the legacy 7777 answers -> the "Yerel Sunucu" card adopts port 7777
    {
        LobbyController ctrl;
        ctrl.init_servers(false);
        const int loc = ctrl.find_server_index("local");
        CHECK(loc >= 0);

        std::vector<LocalProbeCandidate> cands = {
            MakeProbeCandidate(kDefaultServerPort, false, 0),      // 24699 silent
            MakeProbeCandidate(kLegacyLocalServerPort, true, 7),    // 7777 answers
        };
        ctrl.apply_dual_local_probe(cands, false, 0);

        CHECK(ctrl.servers()[loc].host == "127.0.0.1");
        CHECK(ctrl.servers()[loc].port == 7777);
        CHECK(ctrl.servers()[loc].port == kLegacyLocalServerPort);
        CHECK(ctrl.servers()[loc].online == true);
        CHECK(ctrl.servers()[loc].players_online == 7);
        CHECK(ctrl.can_select_server(loc) == true);
    }

    // (b) ONLY 24699 answers -> the card stays on the default 24699
    {
        LobbyController ctrl;
        ctrl.init_servers(false);
        const int loc = ctrl.find_server_index("local");
        CHECK(loc >= 0);

        std::vector<LocalProbeCandidate> cands = {
            MakeProbeCandidate(kDefaultServerPort, true, 3),       // 24699 answers
            MakeProbeCandidate(kLegacyLocalServerPort, false, 0),  // 7777 silent
        };
        ctrl.apply_dual_local_probe(cands, false, 0);

        CHECK(ctrl.servers()[loc].port == 24699);
        CHECK(ctrl.servers()[loc].port == kDefaultServerPort);
        CHECK(ctrl.servers()[loc].online == true);
        CHECK(ctrl.servers()[loc].players_online == 3);
    }

    // (c) BOTH answer -> 24699 has priority (even when 7777 is listed FIRST in the list!)
    {
        LobbyController ctrl;
        ctrl.init_servers(false);
        const int loc = ctrl.find_server_index("local");
        CHECK(loc >= 0);

        std::vector<LocalProbeCandidate> cands = {
            MakeProbeCandidate(kLegacyLocalServerPort, true, 9),    // 7777 answers first in list
            MakeProbeCandidate(kDefaultServerPort, true, 2),        // 24699 answers too -> wins
        };
        ctrl.apply_dual_local_probe(cands, false, 0);

        CHECK(ctrl.servers()[loc].port == 24699);
        CHECK(ctrl.servers()[loc].players_online == 2);            // 24699 snapshot wins, not 7777
    }

    // (d) NEITHER answers -> the card keeps the default 24699 and stays offline/unclickable
    {
        LobbyController ctrl;
        ctrl.init_servers(false);
        const int loc = ctrl.find_server_index("local");
        CHECK(loc >= 0);

        std::vector<LocalProbeCandidate> cands = {
            MakeProbeCandidate(kDefaultServerPort, false, 0),      // 24699 silent
            MakeProbeCandidate(kLegacyLocalServerPort, false, 0),  // 7777 silent
        };
        ctrl.apply_dual_local_probe(cands, false, 0);

        CHECK(ctrl.servers()[loc].port == 24699);
        CHECK(ctrl.servers()[loc].online == false);
        CHECK(ctrl.servers()[loc].players_online == 0);
        CHECK(ctrl.can_select_server(loc) == false);
    }

    std::cout << "  -> Dual probe: 24699 priority, 7777 fallback, default 24699 when silent [OK]" << std::endl;
    ++g_tests_passed;
}

static void test_default_server_port_is_24699() {
    std::cout << "[Test 10] Default server port 24699 / legacy local port 7777..." << std::endl;

    CHECK(kDefaultServerPort == 24699u);
    CHECK(kLegacyLocalServerPort == 7777u);
    CHECK(kDefaultServerPort != kLegacyLocalServerPort);

    // A default-constructed lobby entry uses the modern default port.
    LobbyServerEntry entry{};
    CHECK(entry.port == 24699u);

    LobbyController ctrl;
    ctrl.init_servers(false);

    const int loc = ctrl.find_server_index("local");
    CHECK(loc >= 0);
    CHECK(ctrl.servers()[loc].port == kDefaultServerPort);      // 24699 out of the box
    CHECK(ctrl.servers()[loc].host == "127.0.0.1");

    std::cout << "  -> kDefaultServerPort=24699, kLegacyLocalServerPort=7777, entry default 24699 [OK]" << std::endl;
    ++g_tests_passed;
}

static void test_compute_ui_owns_keyboard_rules() {
    std::cout << "[Test 11] ComputeUiOwnsKeyboard: lobby/chat/text-input own the keyboard..." << std::endl;

    // Lobby open in the main menu (!in_game) -> ImGui owns the keyboard (no ETS 2 leak)
    {
        MouseOwnershipInput in{};
        in.in_game = false;
        in.lobby_open = true;
        CHECK(ComputeUiOwnsKeyboard(in) == true);
    }

    // Lobby dismissed in the main menu -> ETS 2 owns the keyboard again
    {
        MouseOwnershipInput in{};
        in.in_game = false;
        in.lobby_open = false;
        CHECK(ComputeUiOwnsKeyboard(in) == false);
    }

    // Driving (in_game) -> the lobby can never steal the keyboard from the game
    {\
        MouseOwnershipInput in{};
        in.in_game = true;
        in.lobby_open = false;
        CHECK(ComputeUiOwnsKeyboard(in) == false);
    }

    // Even if a stale lobby_open flag survives while driving, the game keeps the keys
    {
        MouseOwnershipInput in{};
        in.in_game = true;
        in.lobby_open = true;
        CHECK(ComputeUiOwnsKeyboard(in) == false);
    }

    // Chat open -> owned
    {
        MouseOwnershipInput in{};
        in.in_game = true;
        in.chat_open = true;
        CHECK(ComputeUiOwnsKeyboard(in) == true);
    }

    // ImGui text input (custom IP:Port box) -> owned
    {
        MouseOwnershipInput in{};
        in.in_game = true;
        in.want_text_input = true;
        CHECK(ComputeUiOwnsKeyboard(in) == true);
    }

    // Nothing active -> the game owns the keyboard
    {
        MouseOwnershipInput in{};
        CHECK(ComputeUiOwnsKeyboard(in) == false);
    }

    std::cout << "  -> Lobby/chat/text-input keyboard ownership rules verified [OK]" << std::endl;
    ++g_tests_passed;
}

static void test_select_default_background_ets2_vs_ats() {
    std::cout << "[Test 12] SelectDefaultBackgroundIndex: ETS 2 never falls back to an ATS wallpaper..." << std::endl;

    // Real shipped wallpapers (assets/backgrounds)
    const std::vector<std::string> names = {
        "ats_highway_dusk.jpg", "ets2_convoy_night.jpg", "ets2_sunset.jpg"
    };

    // ETS 2 -> ets2_sunset (NEVER an ats_* entry, even though one is present!)
    const size_t ets_idx = SelectDefaultBackgroundIndex(false, names);
    CHECK(ets_idx < names.size());
    CHECK(names[ets_idx].find("ets2_sunset") != std::string::npos);
    CHECK(names[ets_idx].find("ats") == std::string::npos);

    // ATS -> ats_highway_dusk
    const size_t ats_idx = SelectDefaultBackgroundIndex(true, names);
    CHECK(ats_idx < names.size());
    CHECK(names[ats_idx].find("ats_highway_dusk") != std::string::npos);

    // ETS 2 with ets2_convoy_night as its only ETS 2 wallpaper -> convoy wins over ats_*
    const std::vector<std::string> convoy = { "ats_highway_dusk.jpg", "ets2_convoy_night.jpg" };
    const size_t convoy_idx = SelectDefaultBackgroundIndex(false, convoy);
    CHECK(convoy[convoy_idx].find("ets2_convoy") != std::string::npos);

    // ETS 2 with ONLY an ATS wallpaper available must NOT pick it -> falls back to index 0
    const std::vector<std::string> only_ats = { "ats_highway_dusk.jpg" };
    CHECK(SelectDefaultBackgroundIndex(false, only_ats) == 0);

    // ATS with ONLY ETS 2 wallpapers -> index 0 (no ats entry available, never a crash)
    const std::vector<std::string> only_ets = { "ets2_sunset.jpg", "ets2_convoy_night.jpg" };
    CHECK(SelectDefaultBackgroundIndex(true, only_ets) == 0);

    // Empty list -> index 0 for both games
    CHECK(SelectDefaultBackgroundIndex(false, {}) == 0);
    CHECK(SelectDefaultBackgroundIndex(true, {}) == 0);

    // A mixed deployment still resolves per game without cross-contamination
    const std::vector<std::string> mixed = { "ats_highway_dusk.jpg", "ets2_sunset.jpg" };
    CHECK(mixed[SelectDefaultBackgroundIndex(false, mixed)].find("ets2") != std::string::npos);
    CHECK(mixed[SelectDefaultBackgroundIndex(true, mixed)].find("ats") != std::string::npos);

    std::cout << "  -> ETS2 prefers ets2_sunset/convoy, ATS prefers ats_highway_dusk, no cross-fallback [OK]" << std::endl;
    ++g_tests_passed;
}

static void test_online_first_server_ordering() {
    std::cout << "[Test 13] BuildSortedServerOrder: live servers always float to the top..." << std::endl;

    std::vector<LobbyServerEntry> servers(5);
    servers[0].id = "off1"; servers[0].selectable = true; servers[0].online = false; servers[0].has_live_response = true;
    servers[1].id = "on1";  servers[1].selectable = true; servers[1].online = true;  servers[1].has_live_response = true;
    servers[2].id = "off2"; servers[2].selectable = true; servers[2].online = false; servers[2].has_live_response = true;
    servers[3].id = "on2";  servers[3].selectable = true; servers[3].online = true;  servers[3].has_live_response = false; // optimistic
    servers[4].id = "off3"; servers[4].selectable = true; servers[4].online = false; servers[4].has_live_response = true;

    const std::vector<size_t> visible = { 0, 1, 2, 3, 4 };
    const std::vector<size_t> order = BuildSortedServerOrder(servers, visible);

    CHECK(order.size() == 5u);
    CHECK(order[0] == 1u);   // confirmed live first
    CHECK(order[1] == 3u);   // then optimistic online
    CHECK(order[2] == 0u);   // then offline, original relative order kept
    CHECK(order[3] == 2u);
    CHECK(order[4] == 4u);

    // The currently connected card always belongs to the confirmed (top) tier.
    const std::vector<size_t> order_connected = BuildSortedServerOrder(servers, visible, 4u);
    CHECK(order_connected.size() == 5u);
    CHECK(order_connected[0] == 1u);
    CHECK(order_connected[1] == 4u);   // connected card promoted into the top tier
    CHECK(order_connected[2] == 3u);

    // Not-selectable cards can never reach the online tier.
    std::vector<LobbyServerEntry> tiered(6);
    tiered[0].online = false; tiered[0].has_live_response = true;  tiered[0].selectable = true;
    tiered[1].online = true;  tiered[1].has_live_response = true;  tiered[1].selectable = true;
    tiered[2].online = false; tiered[2].has_live_response = true;  tiered[2].selectable = true;
    tiered[3].online = true;  tiered[3].has_live_response = true;  tiered[3].selectable = true;
    tiered[4].online = true;  tiered[4].has_live_response = true;  tiered[4].selectable = false; // not selectable -> offline tier
    tiered[5].online = true;  tiered[5].has_live_response = false; tiered[5].selectable = true;  // optimistic

    const std::vector<size_t> vis2 = { 0, 1, 2, 3, 4, 5 };
    const std::vector<size_t> o2 = BuildSortedServerOrder(tiered, vis2);
    CHECK(o2.size() == 6u);
    CHECK(o2[0] == 1u);
    CHECK(o2[1] == 3u);
    CHECK(o2[2] == 5u);   // optimistic online above every offline card
    CHECK(o2[3] == 0u);
    CHECK(o2[4] == 2u);
    CHECK(o2[5] == 4u);   // not selectable -> bottom

    std::cout << "  -> Confirmed online -> optimistic online -> offline, relative order preserved [OK]" << std::endl;
    ++g_tests_passed;
}

static void test_blank_host_port_and_port_autocomplete() {
    std::cout << "[Test 14] IsBlankHostPort + automatic :24699 port completion..." << std::endl;

    // Blank / whitespace-only detection (no red banner, only focus the input box)
    CHECK(IsBlankHostPort("") == true);
    CHECK(IsBlankHostPort("   ") == true);
    CHECK(IsBlankHostPort("\t\r\n ") == true);
    CHECK(IsBlankHostPort("127.0.0.1") == false);
    CHECK(IsBlankHostPort(" 127.0.0.1 ") == false);

    // A bare host automatically completes to the default port 24699.
    std::string host;
    uint16_t port = 0;
    CHECK(ParseHostPort("127.0.0.1", host, port) == true);
    CHECK(host == "127.0.0.1");
    CHECK(port == 24699u);
    CHECK(port == kDefaultServerPort);

    // An explicit legacy port is preserved untouched.
    CHECK(ParseHostPort("127.0.0.1:7777", host, port) == true);
    CHECK(host == "127.0.0.1");
    CHECK(port == 7777u);

    // The controller must apply the very same completion when connecting.
    {
        TruckRoadSharedSession shm{};
        std::memset(&shm, 0, sizeof(shm));
        shm.magic = TRMP_MAGIC;
        shm.version = TRMP_SESSION_VERSION;

        LobbyController ctrl;
        ctrl.init_servers(false);
        ctrl.attach_shared_session(&shm);

        // Bare host -> auto-completed to :24699
        CHECK(ctrl.begin_connect_custom("127.0.0.1", false, 1000, false) == true);
        CHECK(ctrl.pending_host() == "127.0.0.1");
        CHECK(ctrl.pending_port() == 24699u);

        // Explicit legacy port -> kept as-is
        CHECK(ctrl.begin_connect_custom("127.0.0.1:7777", false, 2000, false) == true);
        CHECK(ctrl.pending_host() == "127.0.0.1");
        CHECK(ctrl.pending_port() == 7777u);

        // Blank box -> focus request, NO red error banner, no connect attempt.
        CHECK(ctrl.begin_connect_custom("   ", false, 3000, false) == false);
        CHECK(ctrl.is_custom_input_focus_requested() == true);
        CHECK(ctrl.banner_kind() != LobbyBannerKind::Error);
        CHECK(ctrl.consume_custom_input_focus_request() == true);
        CHECK(ctrl.consume_custom_input_focus_request() == false); // one-shot flag
    }

    std::cout << "  -> Blank detection + automatic :24699 completion, explicit :7777 preserved [OK]" << std::endl;
    ++g_tests_passed;
}

static void test_driver_counter_label_and_capacity_tier() {
    std::cout << "[Test 15] Big driver counter label + capacity bar tiers..." << std::endl;

    // Counter label rendered on the right side of the card.
    CHECK(FormatDriverCounterLabel(42, 128, false) == "42 / 128 sürücü çevrimiçi");
    CHECK(FormatDriverCounterLabel(42, 128, true) == "42 / 128 drivers online");
    CHECK(FormatDriverCounterLabel(0, 128, false) == "0 / 128 sürücü çevrimiçi");

    // Capacity ratio stays inside 0..1 and never divides by zero.
    CHECK(DriverCapacityRatio(0, 128) == 0.0f);
    CHECK(DriverCapacityRatio(64, 128) == 0.5f);
    CHECK(DriverCapacityRatio(128, 128) == 1.0f);
    CHECK(DriverCapacityRatio(999, 128) == 1.0f);   // clamped, never > 1.0f (bar overflow guard)
    CHECK(DriverCapacityRatio(10, 0) == 0.0f);      // zero max players -> no division by zero

    // Gradient tier progression: emerald -> amber -> coral.
    CHECK(DriverCapacityTierFor(0.10f) == DriverCapacityTier::Low);
    CHECK(DriverCapacityTierFor(0.49f) == DriverCapacityTier::Low);
    CHECK(DriverCapacityTierFor(0.50f) == DriverCapacityTier::Medium);
    CHECK(DriverCapacityTierFor(0.84f) == DriverCapacityTier::Medium);
    CHECK(DriverCapacityTierFor(0.85f) == DriverCapacityTier::High);
    CHECK(DriverCapacityTierFor(1.00f) == DriverCapacityTier::High);

    std::cout << "  -> Counter label text + clamped capacity ratio + gradient tiers [OK]" << std::endl;
    ++g_tests_passed;
}

int main() {
    std::cout << "=== TruckRoadMP In-Game Fullscreen Lobby UI Unit Tests (v0.3.15) ===" << std::endl;
    test_lobby_state_machine();
    test_ui_owns_mouse_rules();
    test_background_cycling_and_persistence();
    test_live_directory_wire_and_json_parser();
    test_turkish_glyph_coverage();
    test_multi_server_cards_and_auto_local_detection();
    test_parse_host_port_and_custom_persistence();
    test_dynamic_broker_state_machine_and_ban_isolation();
    test_dual_local_port_probe_24699_and_7777();
    test_default_server_port_is_24699();
    test_compute_ui_owns_keyboard_rules();
    test_select_default_background_ets2_vs_ats();
    test_online_first_server_ordering();
    test_blank_host_port_and_port_autocomplete();
    test_driver_counter_label_and_capacity_tier();
    std::cout << "=== ALL " << g_tests_passed << "/15 LOBBY UI TEST SUITES PASSED ===" << std::endl;
    return 0;
}
