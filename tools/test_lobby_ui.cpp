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

    // Initial state on ETS 2 launch (main menu)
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

        // Also select server 0 and persist
        std::string host;
        uint16_t port = 0;
        CHECK(writer.select_server(0, false, host, port) == true);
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
        "\"version\":\"v0.3.13\","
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
    CHECK(snap.version == "v0.3.13");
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

static void test_server_card_clickability() {
    std::cout << "[Test 6] Server card clickability (online vs passive offline vs dev local)..." << std::endl;

    // Default (no dev mode): Card 0 = Europe 1 (live), Card 1 = Konvoy & Etkinlik (passive offline)
    {
        LobbyController ctrl;
        ctrl.init_servers(false);
        CHECK(ctrl.servers().size() == 2);
        CHECK(ctrl.servers()[0].host == "olivia.hidencloud.com");
        CHECK(ctrl.servers()[0].port == 24699);
        CHECK(ctrl.servers()[1].selectable == false);
        CHECK(ctrl.servers()[1].online == false);

        CHECK(ctrl.open_server_select(false) == true);

        // Clicking passive offline Card 1 MUST be ignored (state stays ServerSelect)
        std::string host;
        uint16_t port = 0;
        CHECK(ctrl.can_select_server(1) == false);
        CHECK(ctrl.select_server(1, false, host, port) == false);
        CHECK(ctrl.state() == LobbyState::ServerSelect);
        CHECK(host.empty());

        // Apply live snapshot to Card 0 and click -> selects & dismisses
        LiveDirectorySnapshot snap{};
        CHECK(ParseLiveDirectoryJson("{\"name\":\"TruckRoad Europe 1\",\"players_online\":19,\"max_players\":128}", snap));
        snap.ping_ms = 31;
        CHECK(ctrl.apply_live_snapshot(0, snap) == true);
        CHECK(ctrl.servers()[0].players_online == 19);
        CHECK(ctrl.servers()[0].ping_ms == 31);
        CHECK(ctrl.can_select_server(0) == true);

        CHECK(ctrl.select_server(0, false, host, port) == true);
        CHECK(host == "olivia.hidencloud.com");
        CHECK(port == 24699);
        CHECK(ctrl.state() == LobbyState::Dismissed);
    }

    // Dev mode: includes Card 2 = Yerel Test (127.0.0.1:24699)
    {
        LobbyController ctrl;
        ctrl.init_servers(true);
        CHECK(ctrl.servers().size() == 3);
        CHECK(ctrl.servers()[2].host == "127.0.0.1");
        CHECK(ctrl.servers()[2].port == 24699);
        CHECK(ctrl.open_server_select(false) == true);

        // When local server probe times out (offline), card is NOT clickable
        ctrl.mark_server_probe_offline(2, false);
        CHECK(ctrl.can_select_server(2) == false);
        std::string host;
        uint16_t port = 0;
        CHECK(ctrl.select_server(2, false, host, port) == false);
        CHECK(ctrl.state() == LobbyState::ServerSelect);

        // When local server responds online, card becomes clickable and dismisses on click
        LiveDirectorySnapshot local_snap{};
        CHECK(ParseLiveDirectoryJson("{\"name\":\"Yerel Test\",\"players_online\":2,\"max_players\":128}", local_snap));
        CHECK(ctrl.apply_live_snapshot(2, local_snap) == true);
        CHECK(ctrl.can_select_server(2) == true);
        CHECK(ctrl.select_server(2, false, host, port) == true);
        CHECK(host == "127.0.0.1");
        CHECK(port == 24699);
        CHECK(ctrl.state() == LobbyState::Dismissed);
    }

    std::cout << "  -> Online selection dismisses; passive/offline cards safely ignored [OK]" << std::endl;
    ++g_tests_passed;
}

int main() {
    std::cout << "=== TruckRoadMP In-Game Fullscreen Lobby UI Unit Tests ===" << std::endl;
    test_lobby_state_machine();
    test_ui_owns_mouse_rules();
    test_background_cycling_and_persistence();
    test_live_directory_wire_and_json_parser();
    test_turkish_glyph_coverage();
    test_server_card_clickability();
    std::cout << "=== ALL " << g_tests_passed << "/6 LOBBY UI TEST SUITES PASSED ===" << std::endl;
    return 0;
}
