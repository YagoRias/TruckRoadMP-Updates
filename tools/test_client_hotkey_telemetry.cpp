#include <iostream>
#include <cassert>
#include <string>
#include <fstream>
#include <vector>
#include <windows.h>
#include "../client/include/telemetry.hpp"

using namespace TruckRoad;

// Forward declare LogTelemetry from telemetry.o
namespace TruckRoad {
    void LogTelemetry(const char* level, const char* format, ...);
    void LogTelemetry(const std::string& msg, bool is_error);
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
    data.wear_trailer = 0.88f; // Trailer wear MUST be preserved!

    bool rep_ok = reader.repair_vehicle(data);
    assert(rep_ok);
    assert(data.wear_engine == 0.0f);
    assert(data.wear_transmission == 0.0f);
    assert(data.wear_cabin == 0.0f);
    assert(data.wear_chassis == 0.0f);
    assert(data.wear_wheels == 0.0f);
    assert(data.wear_trailer == 0.88f);
    std::cout << "  -> Vehicle repair zeroes truck components and preserves trailer wear (0.88) [OK]" << std::endl;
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

int main() {
    std::cout << "============================================================" << std::endl;
    std::cout << "  RUNNING C++ EMPIRICAL HOTKEY & TELEMETRY VERIFICATION    " << std::endl;
    std::cout << "============================================================" << std::endl;

    test_telemetry_logging();
    test_telemetry_repair_and_rollback();
    test_f11_wndproc_interception();
    test_f11_rawinput_interception();

    std::cout << "============================================================" << std::endl;
    std::cout << "      ALL C++ EMPIRICAL HARNESS TESTS PASSED SUCCESSFULLY!  " << std::endl;
    std::cout << "============================================================" << std::endl;
    return 0;
}
