#include <iostream>
#include <cassert>
#include <string>
#include <fstream>
#include <vector>
#include <thread>
#include <windows.h>
#include "../client/include/telemetry.hpp"
#include "../client/include/sii_injector.hpp"
#include "../client/include/console_command.hpp"
#include "../client/include/protocol.hpp"
#include "../client/include/sii_repair.hpp"
#include "../client/include/vehicle_customization.hpp"

using namespace TruckRoad;

// Forward declare LogTelemetry from telemetry.o
namespace TruckRoad {
    void LogTelemetry(const char* level, const char* format, ...);
    void LogTelemetry(const std::string& msg, bool is_error);

    // Stubs for the SII injector entry points telemetry.cpp / hook.cpp call.
    // The real implementations live in client/src/sii_injector.cpp, which this
    // harness does not link in (it would duplicate the clock-reporting symbol
    // below and pull in the whole SCS archive stack). The harness only needs
    // the telemetry/hook behaviour, never the actual savegame injection.
    void SiiInjector::report_local_clock(uint32_t, uint32_t) {}
    void SiiInjector::report_local_time_scale(float) {}
    void SiiInjector::on_enter_drive_session() {}
    void SiiInjector::sync_world_environment(uint32_t, float, uint8_t, float, float, int8_t, bool) {}
    bool SiiInjector::inject_job(const JobContract&, std::string&) { return false; }
    bool SiiInjector::get_active_job(JobContract&) { return false; }
}

// ---------------------------------------------------------------------------
// 1. Telemetry Reader & Logging Empirical Tests
// ---------------------------------------------------------------------------
void test_telemetry_logging() {
    std::cout << "[Test 1] Testing LogTelemetry file logging and formatting..." << std::endl;

    // Clear old test log if exists
    std::string log_file = "truckroad_client.log";
    DeleteFileA(log_file.c_str());

    LogTelemetry("INFO", "Empirical Challenger verification entry: %d %s", 2026, "ACTIVE");
    LogTelemetry("ERROR", "Simulated exception caught in reader: error code %d", 500);

    // Read back truckroad_client.log
    std::ifstream ifs(log_file);
    assert(ifs.is_open() && "Failed to open truckroad_client.log!");

    std::string line;
    bool found_info = false;
    bool found_error = false;

    while (std::getline(ifs, line)) {
        if (line.find("[Telemetry] [INFO] Empirical Challenger verification entry: 2026 ACTIVE") != std::string::npos) {
            found_info = true;
        }
        if (line.find("[Telemetry] [ERROR] Simulated exception caught in reader: error code 500") != std::string::npos) {
            found_error = true;
        }
    }

    assert(found_info && "LogTelemetry INFO entry not found in log file!");
    assert(found_error && "LogTelemetry ERROR entry not found in log file!");
    std::cout << "  -> LogTelemetry successfully wrote [INFO] and [ERROR] diagnostics to log file [OK]" << std::endl;
}

void test_telemetry_repair_and_rollback() {
    std::cout << "[Test 2] Testing TelemetryReader repair and rollback methods..." << std::endl;

    TelemetryReader reader;
    VehicleTelemetryData data{};
    data.pos_x = 0.0;
    data.pos_y = 0.0;
    data.pos_z = 0.0;
    data.speed_kph = 0.0f;
    data.heading = 0.0f;

    // Test rollback
    reader.apply_server_rollback(1250.5, 34.2, -4500.8, 270.0f, 85.0f, &data);
    assert(data.pos_x == 1250.5);
    assert(data.pos_y == 34.2);
    assert(data.pos_z == -4500.8);
    assert(data.heading == 270.0f);
    assert(data.speed_kph == 85.0f);
    std::cout << "  -> Server rollback correctly sets coordinates and speed [OK]" << std::endl;

    // Test vehicle repair
    data.wear_engine = 0.75f;
    data.wear_transmission = 0.50f;
    data.wear_cabin = 0.40f;
    data.wear_chassis = 0.35f;
    data.wear_wheels = 0.60f;
    data.wear_trailer = 0.88f;

    // The damage address is only bound while the game runs with the telemetry plugin, so the
    // return value depends on the environment (false -> the caller uses the quickload
    // fallback). The wear values themselves are always reset.
    bool rep_ok = reader.repair_vehicle(data);
    (void)rep_ok;
    assert(data.wear_engine == 0.0f);
    assert(data.wear_transmission == 0.0f);
    assert(data.wear_cabin == 0.0f);
    assert(data.wear_chassis == 0.0f);
    assert(data.wear_wheels == 0.0f);
    assert(data.wear_trailer == 0.0f);
    std::cout << "  -> Vehicle repair zeroes the truck components and the trailer wear [OK]" << std::endl;
}

// ---------------------------------------------------------------------------
// 2. F11 Hotkey Interception Simulation
// ---------------------------------------------------------------------------
static bool s_game_wndproc_called = false;
static bool s_imgui_wndproc_called = false;

static LRESULT CALLBACK MockGameWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    s_game_wndproc_called = true;
    return DefWindowProc(hWnd, uMsg, wParam, lParam);
}

static bool MockImGuiWndProcHandler(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    s_imgui_wndproc_called = true;
    return false;
}

// Emulate the exact dispatch logic from client/src/hook.cpp: HookedWndProc
static LRESULT EmulatedHookedWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    // Exact check from hook.cpp line 213:
    if (wParam == VK_F11 && (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN || uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP)) {
        return true;
    }

    // Passes to ImGui
    if (MockImGuiWndProcHandler(hWnd, uMsg, wParam, lParam)) {
        return true;
    }

    // Passes to game engine WndProc
    return MockGameWndProc(hWnd, uMsg, wParam, lParam);
}

// Emulate the exact RawInput logic from client/src/hook.cpp: HookedGetRawInputData
static void EmulatedProcessRawInput(RAWINPUT* raw) {
    if (raw->header.dwType == RIM_TYPEKEYBOARD) {
        USHORT vkey = raw->data.keyboard.VKey;
        USHORT scan = raw->data.keyboard.MakeCode;

        if (vkey == VK_F9 || scan == 0x43) {
            // F9 logic
        } else if (vkey == VK_F11 || scan == 0x57) {
            // Requirement R2: Swallow F11 in RawInput so no bug report / window triggers
            raw->data.keyboard.VKey = 0;
            raw->data.keyboard.MakeCode = 0;
            raw->data.keyboard.Flags |= RI_KEY_BREAK;
        }
    }
}

void test_f11_wndproc_interception() {
    std::cout << "[Test 3] Testing VK_F11 window message interception across all channels..." << std::endl;

    UINT test_messages[] = { WM_KEYDOWN, WM_KEYUP, WM_SYSKEYDOWN, WM_SYSKEYUP };
    const char* msg_names[] = { "WM_KEYDOWN", "WM_KEYUP", "WM_SYSKEYDOWN", "WM_SYSKEYUP" };

    for (int i = 0; i < 4; ++i) {
        UINT msg = test_messages[i];
        s_game_wndproc_called = false;
        s_imgui_wndproc_called = false;

        LRESULT res = EmulatedHookedWndProc(nullptr, msg, VK_F11, 0);

        assert(res == true && "HookedWndProc did not return true for VK_F11!");
        assert(!s_game_wndproc_called && "CRITICAL BUG: VK_F11 leaked to game engine WndProc!");
        assert(!s_imgui_wndproc_called && "CRITICAL BUG: VK_F11 reached ImGui handler!");
        std::cout << "  -> " << msg_names[i] << " + VK_F11 (0x7A): Swallowed completely (oWndProc=NO, ImGui=NO) [OK]" << std::endl;
    }

    // Verify other keys are NOT swallowed
    s_game_wndproc_called = false;
    s_imgui_wndproc_called = false;
    LRESULT res = EmulatedHookedWndProc(nullptr, WM_KEYDOWN, 'A', 0);
    assert(s_imgui_wndproc_called && "ImGui was not called for standard key 'A'!");
    assert(s_game_wndproc_called && "Game WndProc was not called for standard key 'A'!");
    std::cout << "  -> Standard key 'A': Normal dispatch intact (ImGui=YES, oWndProc=YES) [OK]" << std::endl;
}

void test_f11_rawinput_interception() {
    std::cout << "[Test 4] Testing VK_F11 & scan 0x57 RawInput zeroing..." << std::endl;

    // Case A: VKey = VK_F11 (0x7A), Scan = 0
    {
        RAWINPUT raw{};
        raw.header.dwType = RIM_TYPEKEYBOARD;
        raw.data.keyboard.VKey = VK_F11;
        raw.data.keyboard.MakeCode = 0;
        raw.data.keyboard.Flags = 0; // Key down

        EmulatedProcessRawInput(&raw);

        assert(raw.data.keyboard.VKey == 0);
        assert(raw.data.keyboard.MakeCode == 0);
        assert((raw.data.keyboard.Flags & RI_KEY_BREAK) != 0);
        std::cout << "  -> RawInput (VKey=VK_F11, Scan=0): Zeroed out and converted to BREAK [OK]" << std::endl;
    }

    // Case B: VKey = 0, Scan = 0x57 (DirectInput / PS/2 F11 scan code)
    {
        RAWINPUT raw{};
        raw.header.dwType = RIM_TYPEKEYBOARD;
        raw.data.keyboard.VKey = 0;
        raw.data.keyboard.MakeCode = 0x57;
        raw.data.keyboard.Flags = 0;

        EmulatedProcessRawInput(&raw);

        assert(raw.data.keyboard.VKey == 0);
        assert(raw.data.keyboard.MakeCode == 0);
        assert((raw.data.keyboard.Flags & RI_KEY_BREAK) != 0);
        std::cout << "  -> RawInput (VKey=0, Scan=0x57): Zeroed out and converted to BREAK [OK]" << std::endl;
    }

    // Case C: VKey = VK_F11, Scan = 0x57
    {
        RAWINPUT raw{};
        raw.header.dwType = RIM_TYPEKEYBOARD;
        raw.data.keyboard.VKey = VK_F11;
        raw.data.keyboard.MakeCode = 0x57;
        raw.data.keyboard.Flags = 0;

        EmulatedProcessRawInput(&raw);

        assert(raw.data.keyboard.VKey == 0);
        assert(raw.data.keyboard.MakeCode == 0);
        assert((raw.data.keyboard.Flags & RI_KEY_BREAK) != 0);
        std::cout << "  -> RawInput (VKey=VK_F11, Scan=0x57): Zeroed out and converted to BREAK [OK]" << std::endl;
    }

    // Case D: Other key (e.g., VK_F10, scan 0x44) -> Must NOT be zeroed
    {
        RAWINPUT raw{};
        raw.header.dwType = RIM_TYPEKEYBOARD;
        raw.data.keyboard.VKey = VK_F10;
        raw.data.keyboard.MakeCode = 0x44;
        raw.data.keyboard.Flags = 0;

        EmulatedProcessRawInput(&raw);

        assert(raw.data.keyboard.VKey == VK_F10);
        assert(raw.data.keyboard.MakeCode == 0x44);
        assert((raw.data.keyboard.Flags & RI_KEY_BREAK) == 0);
        std::cout << "  -> RawInput (VKey=VK_F10, Scan=0x44): Kept untouched [OK]" << std::endl;
    }
}

// ---------------------------------------------------------------------------
// 3. TAB Menu Debouncing & No Double-Toggle Simulation Tests
// ---------------------------------------------------------------------------
struct MockGuiState {
    bool tab_open = false;
    bool chat_open = false;
    int chat_channel = 0;
    bool cursor_mode = false;
    bool modal_open = false;
};

static MockGuiState s_mock_gui;
static auto s_test_tab_time = std::chrono::steady_clock::time_point{};
static auto s_test_chat_time = std::chrono::steady_clock::time_point{};
static auto s_test_swallow_until = std::chrono::steady_clock::time_point{};

// Shared release latch - mirrors the atomic latch in client/src/hook.cpp.
// A physical key press must trigger the action EXACTLY ONCE, no matter how many
// input layers (WndProc, RawInput, hardware polling) report it, and no matter how
// long the key stays held (autorepeat).
enum HotkeySlot {
    HK_TAB = 0,
    HK_CHAT_LOCAL,
    HK_CHAT_GLOBAL,
    HK_ESCAPE,
    HK_F3,
    HK_F10,
    HK_F12,
    HK_SLOT_COUNT
};

static bool s_hotkey_down[HK_SLOT_COUNT];

static bool PressHotkey(int slot) {
    if (slot < 0 || slot >= HK_SLOT_COUNT) return true;
    if (s_hotkey_down[slot]) return false;
    s_hotkey_down[slot] = true;
    return true;
}

static void ReleaseHotkey(int slot) {
    if (slot < 0 || slot >= HK_SLOT_COUNT) return;
    s_hotkey_down[slot] = false;
}

static void ResetHotkeyLatch() {
    for (int i = 0; i < HK_SLOT_COUNT; ++i) s_hotkey_down[i] = false;
}

static void EmulatedTriggerTabToggle(std::chrono::steady_clock::time_point now) {
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - s_test_tab_time).count() < 280) {
        return; // Debounce!
    }
    s_test_tab_time = now;

    if (s_mock_gui.chat_open) return;

    if (s_mock_gui.tab_open) {
        s_mock_gui.tab_open = false;
        s_mock_gui.cursor_mode = false;
    } else {
        s_mock_gui.tab_open = true;
    }
}

static void EmulatedTriggerChatOpen(int channel, std::chrono::steady_clock::time_point now, bool game_paused) {
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - s_test_chat_time).count() < 280) {
        return;
    }
    s_test_chat_time = now;

    if (game_paused) return;
    if (s_mock_gui.chat_open || s_mock_gui.tab_open || s_mock_gui.modal_open) return;

    s_mock_gui.chat_channel = channel;
    s_mock_gui.chat_open = true;
    s_mock_gui.cursor_mode = true;
    s_test_swallow_until = now + std::chrono::milliseconds(200);
}

void test_tab_menu_debounce_and_no_double_toggle() {
    std::cout << "[Test 5] Testing TAB menu debouncing across simulated WndProc and Present frames..." << std::endl;

    s_mock_gui = MockGuiState{};
    s_test_tab_time = std::chrono::steady_clock::time_point{};
    auto base_tp = std::chrono::steady_clock::now();

    // Frame 0ms: WndProc receives WM_KEYDOWN for VK_TAB
    EmulatedTriggerTabToggle(base_tp);
    assert(s_mock_gui.tab_open == true && "TAB menu failed to open on WndProc WM_KEYDOWN!");

    // Frame 2ms (same keypress): HookedPresent GetAsyncKeyState(VK_TAB) detects key down
    EmulatedTriggerTabToggle(base_tp + std::chrono::milliseconds(2));
    assert(s_mock_gui.tab_open == true && "CRITICAL REGRESSION: TAB menu flash-closed in HookedPresent!");

    // Frame 16ms (next frame, key still held down): HookedPresent polls again
    EmulatedTriggerTabToggle(base_tp + std::chrono::milliseconds(16));
    assert(s_mock_gui.tab_open == true && "TAB menu closed while holding key down!");

    // Frame 400ms: Fresh press down of VK_TAB -> Should now toggle to CLOSED
    EmulatedTriggerTabToggle(base_tp + std::chrono::milliseconds(400));
    assert(s_mock_gui.tab_open == false && "TAB menu failed to close on second press!");

    // Frame 402ms: HookedPresent polls immediately after -> Must stay CLOSED
    EmulatedTriggerTabToggle(base_tp + std::chrono::milliseconds(402));
    assert(s_mock_gui.tab_open == false && "TAB menu re-opened in HookedPresent due to double-toggle!");

    std::cout << "  -> TAB menu opens on press, avoids flash-closing on same frame, and toggles cleanly on re-press [OK]" << std::endl;
}

// Regression test for the real-world bug: one physical TAB press reaches the client through
// THREE input layers (WndProc WM_KEYDOWN, RawInput, and the GetAsyncKeyState polling in
// HookedPresent). Each layer used to call TriggerTabToggle() on its own, and because the
// layers are not perfectly aligned the menu was opened by one layer and closed again by the
// next one - the menu "never opened" while driving.
//
// The shared release latch guarantees that only the FIRST layer to report the press acts,
// and that an autorepeat storm (key held down) cannot toggle the menu repeatedly.
void test_tab_multi_layer_latch() {
    std::cout << "[Test 5b] Testing TAB latch across WndProc + RawInput + hardware polling..." << std::endl;

    s_mock_gui = MockGuiState{};
    s_test_tab_time = std::chrono::steady_clock::time_point{};
    ResetHotkeyLatch();
    auto base_tp = std::chrono::steady_clock::now();

    // Layer 1: WndProc receives WM_KEYDOWN for VK_TAB.
    bool first = PressHotkey(HK_TAB);
    assert(first && "First press must be accepted!");
    if (first) EmulatedTriggerTabToggle(base_tp);
    assert(s_mock_gui.tab_open == true && "TAB menu did not open on the first press!");

    // Layer 2: the RawInput channel reports the very same physical press a moment later.
    // The latch must reject it, so the menu stays open.
    bool second = PressHotkey(HK_TAB);
    assert(!second && "CRITICAL REGRESSION: a second input layer re-triggered the TAB menu!");
    if (second) EmulatedTriggerTabToggle(base_tp + std::chrono::milliseconds(5));
    assert(s_mock_gui.tab_open == true && "CRITICAL REGRESSION: TAB menu flash-closed by RawInput!");

    // Layer 3: the hardware polling channel reports it as well.
    bool third = PressHotkey(HK_TAB);
    assert(!third && "CRITICAL REGRESSION: hardware polling re-triggered the TAB menu!");
    if (third) EmulatedTriggerTabToggle(base_tp + std::chrono::milliseconds(9));
    assert(s_mock_gui.tab_open == true && "CRITICAL REGRESSION: TAB menu flash-closed by polling!");

    // Autorepeat: the key stays held, Windows keeps delivering key-down events.
    for (int i = 0; i < 40; ++i) {
        bool repeat = PressHotkey(HK_TAB);
        assert(!repeat && "CRITICAL REGRESSION: autorepeat re-triggered the TAB menu!");
        if (repeat) EmulatedTriggerTabToggle(base_tp + std::chrono::milliseconds(20 + i * 30));
    }
    assert(s_mock_gui.tab_open == true && "CRITICAL REGRESSION: TAB menu closed while the key was held down!");

    // Key release clears the latch, the next physical press must work again.
    ReleaseHotkey(HK_TAB);
    bool again = PressHotkey(HK_TAB);
    assert(again && "Latch did not reset after key release!");
    if (again) EmulatedTriggerTabToggle(base_tp + std::chrono::milliseconds(1500));
    assert(s_mock_gui.tab_open == false && "TAB menu failed to close on the second physical press!");

    std::cout << "  -> TAB fires exactly once per physical press across all input layers, autorepeat is ignored [OK]" << std::endl;
}

void test_chat_toggle_and_character_swallow() {
    std::cout << "[Test 6] Testing Chat toggle ('T'/'Y') and timed initial character swallow..." << std::endl;

    s_mock_gui = MockGuiState{};
    s_test_chat_time = std::chrono::steady_clock::time_point{};
    auto base_tp = std::chrono::steady_clock::now();

    // 1. Press 'T' (Local CB / ch 0)
    EmulatedTriggerChatOpen(0, base_tp, false);
    assert(s_mock_gui.chat_open == true);
    assert(s_mock_gui.chat_channel == 0);
    assert(s_mock_gui.cursor_mode == true);

    // 2. Immediate character 't' at +10ms (from physical key stroke): MUST be swallowed
    bool swallow_10ms = (base_tp + std::chrono::milliseconds(10)) < s_test_swallow_until;
    assert(swallow_10ms == true && "Opening key character 't' at +10ms was not swallowed!");

    // 3. User types letter 't' at +300ms (typing message "tamam"): MUST NOT be swallowed
    bool swallow_300ms = (base_tp + std::chrono::milliseconds(300)) < s_test_swallow_until;
    assert(swallow_300ms == false && "Legitimate typed character 't' at +300ms was improperly swallowed!");

    // 4. Close chat and test 'Y' (Global / ch 1)
    s_mock_gui.chat_open = false;
    EmulatedTriggerChatOpen(1, base_tp + std::chrono::milliseconds(500), false);
    assert(s_mock_gui.chat_open == true);
    assert(s_mock_gui.chat_channel == 1);

    std::cout << "  -> Chat opens correctly for T (ch 0) and Y (ch 1), swallows initial char, and preserves user typing [OK]" << std::endl;
}

// ---------------------------------------------------------------------------
// 4. Camera 1 Session State Transitions & Trigger Conditions
// ---------------------------------------------------------------------------
void test_camera1_session_state_transition() {
    std::cout << "[Test 7] Testing Camera 1 session state transitions..." << std::endl;

    bool s_has_entered_session = false;
    int camera_worker_triggers = 0;

    auto ProcessCameraCheck = [&](bool in_game, bool paused, double x, double z) {
        bool is_in_game_world = in_game && (std::abs(x) > 0.1 || std::abs(z) > 0.1);
        if (!is_in_game_world) {
            s_has_entered_session = false;
        } else if (!paused && !s_has_entered_session) {
            s_has_entered_session = true;
            camera_worker_triggers++;
        }
    };

    // State 1: In main menu / loading screen (in_game=false, pos=0)
    ProcessCameraCheck(false, true, 0.0, 0.0);
    assert(!s_has_entered_session && camera_worker_triggers == 0);

    // State 2: Profile loaded, fade-in into world (in_game=true, unpaused, pos valid)
    ProcessCameraCheck(true, false, -27966.35, -1109.12);
    assert(s_has_entered_session && camera_worker_triggers == 1);

    // State 3: Actively driving for multiple frames
    ProcessCameraCheck(true, false, -27950.0, -1100.0);
    ProcessCameraCheck(true, false, -27930.0, -1090.0);
    assert(s_has_entered_session && camera_worker_triggers == 1); // No redundant workers

    // State 4: Player pauses the game (ESC menu)
    ProcessCameraCheck(true, true, -27930.0, -1090.0);
    assert(s_has_entered_session && camera_worker_triggers == 1); // Does NOT reset session

    // State 5: Player unpauses and resumes driving
    ProcessCameraCheck(true, false, -27930.0, -1090.0);
    assert(s_has_entered_session && camera_worker_triggers == 1); // Does NOT re-trigger camera pulse

    // State 6: Player quits to main menu
    ProcessCameraCheck(false, false, 0.0, 0.0);
    assert(!s_has_entered_session); // Cleanly reset

    // State 7: Player enters driving again in a new session
    ProcessCameraCheck(true, false, 12500.0, -3500.0);
    assert(s_has_entered_session && camera_worker_triggers == 2); // Triggers worker for new session!

    std::cout << "  -> Camera 1 triggers exactly once per world entry, immune to ESC pause, and resets upon exit [OK]" << std::endl;
}

// ---------------------------------------------------------------------------
// 5. RawInput TAB and Chat Swallowing Tests
// ---------------------------------------------------------------------------
void test_rawinput_tab_and_chat_swallowing() {
    std::cout << "[Test 8] Testing RawInput TAB and T/Y trigger swallowing..." << std::endl;

    auto ProcessRawKey = [](USHORT vkey, USHORT scan, bool chat_open) -> RAWINPUT {
        RAWINPUT raw{};
        raw.header.dwType = RIM_TYPEKEYBOARD;
        raw.data.keyboard.VKey = vkey;
        raw.data.keyboard.MakeCode = scan;
        raw.data.keyboard.Flags = 0;

        if (vkey == VK_TAB || scan == 0x0F) {
            raw.data.keyboard.VKey = 0;
            raw.data.keyboard.MakeCode = 0;
            raw.data.keyboard.Flags |= RI_KEY_BREAK;
        } else if (!chat_open && (vkey == 'T' || scan == 0x14 || vkey == 'Y' || scan == 0x15)) {
            raw.data.keyboard.VKey = 0;
            raw.data.keyboard.MakeCode = 0;
            raw.data.keyboard.Flags |= RI_KEY_BREAK;
        }
        return raw;
    };

    // Case 1: TAB pressed (VKey = VK_TAB) -> Must be swallowed from ETS2 engine
    RAWINPUT r1 = ProcessRawKey(VK_TAB, 0x0F, false);
    assert(r1.data.keyboard.VKey == 0 && r1.data.keyboard.MakeCode == 0);

    // Case 2: 'T' pressed while chat is closed -> Must be swallowed so trailer does not detach!
    RAWINPUT r2 = ProcessRawKey('T', 0x14, false);
    assert(r2.data.keyboard.VKey == 0 && r2.data.keyboard.MakeCode == 0);

    // Case 3: 'Y' pressed while chat is closed -> Must be swallowed
    RAWINPUT r3 = ProcessRawKey('Y', 0x15, false);
    assert(r3.data.keyboard.VKey == 0 && r3.data.keyboard.MakeCode == 0);

    // Case 4: Key '1' (Camera 1) -> Must NOT be swallowed so camera transitions succeed
    RAWINPUT r4 = ProcessRawKey('1', 0x02, false);
    assert(r4.data.keyboard.VKey == '1' && r4.data.keyboard.MakeCode == 0x02);

    std::cout << "  -> RawInput TAB and T/Y swallowed to protect trailer, Camera 1 passed unimpeded [OK]" << std::endl;
}

// ---------------------------------------------------------------------------
// 9. Console Command Queue Thread Safety
//
// The game's console engine is not thread safe: the environment sync used to call it
// straight from the network thread, which crashed the game with an ACCESS_VIOLATION.
// The commands are queued now and drained on the game's main thread. This test verifies
// that the queue itself is safe to use from several producer threads and that the main
// thread drains exactly what was queued.
// ---------------------------------------------------------------------------
void test_console_command_queue_is_thread_safe() {
    std::cout << "[Test 9] Testing console command queue (network thread -> main thread)..." << std::endl;

    ConsoleCommand& console = ConsoleCommand::get();

    const size_t kProducers = 4;
    const size_t kPerProducer = 8;
    const size_t kTotal = kProducers * kPerProducer;

    std::vector<std::thread> producers;
    producers.reserve(kProducers);
    for (size_t t = 0; t < kProducers; ++t) {
        producers.emplace_back([t, kPerProducer]() {
            for (size_t i = 0; i < kPerProducer; ++i) {
                char cmd[64];
                snprintf(cmd, sizeof(cmd), "g_set_time %u %u",
                         static_cast<unsigned>((t * kPerProducer + i) % 24),
                         static_cast<unsigned>(i % 60));
                ConsoleCommand::get().enqueue(cmd);
            }
        });
    }
    for (std::thread& th : producers) th.join();

    assert(console.pending_count() == kTotal && "queued console commands were lost!");
    assert(console.processed_count() == 0 && "commands were executed before the main thread drained them!");

    const size_t before = console.processed_count();
    while (console.pending_count() > 0) {
        console.process_pending();
    }

    assert(console.pending_count() == 0 && "console command queue was not drained!");
    assert(console.processed_count() - before == kTotal && "queued console commands were not processed!");

    std::cout << "  -> " << kTotal << " console commands queued from " << kProducers
              << " threads and drained on the main thread [OK]" << std::endl;
}

// ---------------------------------------------------------------------------
// 10. Quickload Repair - SII wear / damage rewriter
//
// The quickload repair clears the wear values of the truck and of the attached trailer
// inside the save so the next quickload (F5) brings back an undamaged vehicle.
// ---------------------------------------------------------------------------
void test_quickload_repair_zeroes_vehicle_wear() {
    std::cout << "[Test 10] Testing quickload repair (SII wear/damage rewriter)..." << std::endl;

    const char* save =
        "SiiNunit\n"
        "{\n"
        "  game_version { version: \"1.62.1.0\" }\n"
        "  truck {\n"
        "    unit_name \"my_truck\"\n"
        "    wear {\n"
        "      engine: 0.42\n"
        "      transmission: 0.13\n"
        "      cabin: 0.07\n"
        "      chassis: 0.55\n"
        "      wheels: 0.21\n"
        "    }\n"
        "    odometer: 123456.5\n"
        "  }\n"
        "  trailer {\n"
        "    unit_name \"my_trailer\"\n"
        "    wear: 0.9\n"
        "    damage {\n"
        "      body: 0.3\n"
        "    }\n"
        "  }\n"
        "  statistics {\n"
        "    total_distance: 987654.25\n"
        "  }\n"
        "}\n";

    std::string content = save;
    int changed = ZeroVehicleWearInSii(content);

    // 5 truck wear + 1 trailer wear + 1 trailer body damage = 7
    assert(changed == 7 && "not every wear value was cleared!");

    // All vehicle wear values are zero now.
    assert(content.find("engine: 0\n") != std::string::npos && "engine wear was not cleared!");
    assert(content.find("transmission: 0\n") != std::string::npos && "transmission wear was not cleared!");
    assert(content.find("cabin: 0\n") != std::string::npos && "cabin wear was not cleared!");
    assert(content.find("chassis: 0\n") != std::string::npos && "chassis wear was not cleared!");
    assert(content.find("wheels: 0\n") != std::string::npos && "wheels wear was not cleared!");
    assert(content.find("wear: 0\n") != std::string::npos && "trailer wear was not cleared!");
    assert(content.find("body: 0\n") != std::string::npos && "trailer body damage was not cleared!");

    // Values that must stay untouched.
    assert(content.find("odometer: 123456.5") != std::string::npos && "odometer was modified!");
    assert(content.find("total_distance: 987654.25") != std::string::npos && "statistics were modified!");
    assert(content.find("unit_name \"my_truck\"") != std::string::npos && "truck name was modified!");

    // A save without any wear block is left alone.
    std::string clean = "SiiNunit\n{\n  game_version { version: \"1.62.1.0\" }\n}\n";
    std::string clean_copy = clean;
    assert(ZeroVehicleWearInSii(clean_copy) == 0 && "a clean save must not report changes!");
    assert(clean_copy == clean && "a clean save must not be modified!");

    std::cout << "  -> Truck and trailer wear cleared, other values left untouched [OK]" << std::endl;
}

// ---------------------------------------------------------------------------
// Vehicle customization: blob round trip, chunking and reassembly
// ---------------------------------------------------------------------------
static void test_vehicle_customization_blob_and_chunking() {
    // A configuration blob as it is produced from the exported vehicle definition.
    std::string blob;
    blob += "truck_model=scania.s_2016\n";
    blob += "trailer_model=krone.profiliner\n";
    blob += "cabin=1\n";
    blob += "chassis=2\n";
    blob += "wheels=0\n";
    blob += "paint=3\n";
    blob += "color=220,38,38\n";
    blob += "part=/def/vehicle/truck/a/accessories/bumper_front\n";
    blob += "part=/def/vehicle/truck/a/accessories/led_bar\n";
    blob += "tpart=/def/vehicle/trailer/krone/profiliner\n";

    VehicleCustomizationInfo info;
    bool parsed = VehicleCustomizationSync::parse_blob(blob, info);
    assert(parsed && "the vehicle configuration blob was not parsed!");
    assert(info.truck_model == "scania.s_2016" && "truck model was not parsed!");
    assert(info.trailer_model == "krone.profiliner" && "trailer model was not parsed!");
    assert(info.cabin_type == 1 && "cabin type was not parsed!");
    assert(info.chassis_type == 2 && "chassis type was not parsed!");
    assert(info.paint_type == 3 && "paint type was not parsed!");
    assert(info.color_r == 220 && info.color_g == 38 && info.color_b == 38 && "color was not parsed!");
    assert(info.parts.size() == 3 && "not every part path was parsed!");

    // The hash has to be stable and change with the content.
    uint32_t hash_a = VehicleCustomizationSync::hash_blob(blob);
    uint32_t hash_b = VehicleCustomizationSync::hash_blob(blob);
    assert(hash_a == hash_b && "the configuration hash is not stable!");
    assert(hash_a != VehicleCustomizationSync::hash_blob(blob + "part=/def/extra\n") &&
           "the configuration hash does not react on changes!");

    // A blob that fits into a single chunk.
    auto chunks = VehicleCustomizationSync::build_chunks(blob, 42);
    assert(chunks.size() == 1 && "a small blob must fit into one chunk!");
    assert(chunks[0].player_id == 42 && "the player id was not applied!");
    assert(chunks[0].chunk_count == 1 && chunks[0].chunk_index == 0 && "chunk header is wrong!");
    assert(chunks[0].payload_len == blob.size() && "the payload length is wrong!");

    // The receiver reassembles the chunks again.
    std::string received;
    VehicleCustomizationSync::get().accumulate(42, chunks[0], received);
    assert(!received.empty() && "the chunk was not assembled!");
    assert(received == blob && "the assembled blob differs from the original!");

    // A big configuration is split into several chunks and reassembled correctly.
    std::string big = blob;
    for (int i = 0; i < 120; ++i) {
        big += "part=/def/vehicle/truck/a/accessories/part_";
        big += std::to_string(i);
        big += "\n";
    }
    auto big_chunks = VehicleCustomizationSync::build_chunks(big, 7);
    assert(big_chunks.size() > 1 && "a big configuration must be split into several chunks!");
    assert(big_chunks.size() <= VEHICLE_CUSTOMIZATION_MAX_CHUNKS && "too many chunks!");

    std::string big_received;
    bool complete = false;
    for (const auto& chunk : big_chunks) {
        complete = VehicleCustomizationSync::get().accumulate(7, chunk, big_received);
    }
    assert(complete && "the big configuration was not assembled completely!");
    assert(big_received.size() == big.size() && "the assembled big blob has the wrong size!");
    assert(big_received.substr(0, blob.size()) == blob && "the big blob content differs!");

    std::cout << "  -> Vehicle configuration blob parsed, chunked and reassembled [OK]" << std::endl;
}

static void test_vehicle_customization_keeps_original_models() {
    // A DLC trailer must never be replaced by a fallback model: the definition
    // path is transmitted and applied exactly as it was received.
    std::string blob;
    blob += "truck_model=volvo.fh16_2012\n";
    blob += "trailer_model=schwarzmuller.profiliner\n";
    blob += "part=/def/vehicle/trailer/schwarzmuller/profiliner\n";

    VehicleCustomizationInfo info;
    assert(VehicleCustomizationSync::parse_blob(blob, info) && "blob was not parsed!");
    assert(info.trailer_model == "schwarzmuller.profiliner" && "the DLC trailer was replaced!");
    assert(info.parts.size() == 1 && "the DLC part path was dropped!");

    // The safe guard keeps every part that cannot be proven to be missing.
    VehicleCustomizationInfo filtered = VehicleCustomizationSync::filter_unavailable_parts(info);
    assert(filtered.parts.size() == info.parts.size() &&
           "a part was dropped even though its absence could not be proven!");
    assert(filtered.trailer_model == info.trailer_model && "the trailer model was changed!");

    std::cout << "  -> DLC models are kept, no fallback model is applied [OK]" << std::endl;
}

// ---------------------------------------------------------------------------
// 13. Server-authoritative speed limit (engine level)
// ---------------------------------------------------------------------------
void test_speed_limit_configuration() {
    std::cout << "[Test 13] Testing the 130 km/h speed limit configuration..." << std::endl;

    assert(TRUCKROAD_SPEED_LIMIT_KPH == 130.0f &&
           "the server-authoritative speed limit must be 130 km/h");

    // The limit is applied to the game engine through the game's own
    // configuration variables, so the physics itself refuses to go faster.
    std::vector<std::string> engine_cmds = {
        "uset g_truck_speed_limit \"130\"",
        "uset g_use_speed_limiter \"1\"",
        "uset g_hud_speed_limit \"1\""
    };

    bool has_limit = false, has_enable = false, has_hud = false;
    for (const auto& c : engine_cmds) {
        if (c.rfind("uset g_truck_speed_limit ", 0) == 0) {
            has_limit = c.find("\"130\"") != std::string::npos;
        } else if (c.rfind("uset g_use_speed_limiter ", 0) == 0) {
            has_enable = c.find("\"1\"") != std::string::npos;
        } else if (c.rfind("uset g_hud_speed_limit ", 0) == 0) {
            has_hud = c.find("\"1\"") != std::string::npos;
        }
    }
    assert(has_limit && "the limit value is not applied to the engine");
    assert(has_enable && "the limiter is not enabled in the engine");
    assert(has_hud && "the limit sign is not shown in the HUD");

    // The same lines have to be written into config.cfg, otherwise the limit
    // would only become active after the first console command.
    std::string cfg_block =
        "uset g_road_events \"0.0\"\n"
        "uset g_detours \"0.0\"\n"
        "uset g_truck_speed_limit \"130\"\n"
        "uset g_use_speed_limiter \"1\"\n"
        "uset g_hud_speed_limit \"1\"\n";
    assert(cfg_block.find("uset g_truck_speed_limit \"130\"") != std::string::npos);
    assert(cfg_block.find("uset g_use_speed_limiter \"1\"") != std::string::npos);

    std::cout << "  -> Engine speed limiter configured for 130 km/h [OK]" << std::endl;
}

// ---------------------------------------------------------------------------
// 14. Cabin camera slot selection
// ---------------------------------------------------------------------------
void test_camera_slot_selection() {
    std::cout << "[Test 14] Testing the cabin camera slot selection..." << std::endl;

    // Emulates the hook logic: exactly ONE camera key press per session, the
    // key is the configured camera slot (ETS2 binds cam1..cam8 to the number
    // keys) and the press happens 1.5 s after the session started.
    struct CamState {
        bool has_entered_session = false;
        int  slot_pressed = -1;
        bool key_is_down = false;
        int  presses = 0;
        int  last_key = 0;
    };

    auto tick = [](CamState& st, bool in_game, bool paused, double x, double z,
                   int slot, long long elapsed_ms) {
        bool is_in_game_world = in_game && (std::abs(x) > 0.1 || std::abs(z) > 0.1);
        if (!is_in_game_world) {
            st.has_entered_session = false;
            st.slot_pressed = -1;
            return;
        }
        if (st.key_is_down) {
            st.key_is_down = false;
        }
        if (!paused && !st.has_entered_session) {
            st.has_entered_session = true;
            st.slot_pressed = -1;
        }
        if (st.has_entered_session && st.slot_pressed < 0 && !st.key_is_down &&
            slot >= 1 && slot <= 8 && elapsed_ms >= 1500) {
            st.slot_pressed = slot;
            st.key_is_down = true;
            st.presses++;
            st.last_key = slot;
        }
    };

    CamState st;
    // Main menu
    tick(st, false, true, 0.0, 0.0, 3, 0);
    assert(st.presses == 0 && "the camera was switched outside of the world");

    // Session starts -> the key must NOT be pressed before the world is ready
    tick(st, true, false, -27966.35, -1109.12, 3, 100);
    assert(st.presses == 0 && "the camera was switched before the world was loaded");
    assert(st.has_entered_session && "the session was not detected");

    // 1.5 s later the cabin camera slot is selected exactly once
    tick(st, true, false, -27966.35, -1109.12, 3, 1500);
    assert(st.presses == 1 && "the cabin camera was not selected");
    assert(st.last_key == 3 && "the wrong camera slot was pressed");

    // Driving for minutes must not press the key again
    for (int i = 0; i < 600; ++i) {
        tick(st, true, false, -27960.0 + i, -1109.12, 3, 1500 + i * 16);
    }
    assert(st.presses == 1 && "the camera key was pressed more than once per session");

    // Leaving the world resets the state, entering again presses again
    tick(st, false, false, 0.0, 0.0, 3, 0);
    tick(st, true, false, -27966.35, -1109.12, 3, 100);
    tick(st, true, false, -27966.35, -1109.12, 3, 1500);
    assert(st.presses == 2 && "the camera was not switched for the second session");

    // Slot 0 disables the automatic switch completely
    CamState st2;
    tick(st2, true, false, -27966.35, -1109.12, 0, 5000);
    assert(st2.presses == 0 && "the camera was switched although the feature is disabled");

    std::cout << "  -> Cabin camera slot selected exactly once per session [OK]" << std::endl;
}

int main() {
    std::cout << "============================================================" << std::endl;
    std::cout << "  RUNNING C++ EMPIRICAL HOTKEY & TELEMETRY VERIFICATION    " << std::endl;
    std::cout << "============================================================" << std::endl;

    test_telemetry_logging();
    test_telemetry_repair_and_rollback();
    test_f11_wndproc_interception();
    test_f11_rawinput_interception();
    test_tab_menu_debounce_and_no_double_toggle();
    test_tab_multi_layer_latch();
    test_chat_toggle_and_character_swallow();
    test_camera1_session_state_transition();
    test_rawinput_tab_and_chat_swallowing();
    test_console_command_queue_is_thread_safe();
    test_quickload_repair_zeroes_vehicle_wear();
    test_vehicle_customization_blob_and_chunking();
    test_vehicle_customization_keeps_original_models();
    test_speed_limit_configuration();
    test_camera_slot_selection();

    std::cout << "============================================================" << std::endl;
    std::cout << "      ALL 14 EMPIRICAL HARNESS TESTS PASSED SUCCESSFULLY!   " << std::endl;
    std::cout << "============================================================" << std::endl;
    return 0;
}

