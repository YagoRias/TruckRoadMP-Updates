#include "hook.hpp"
#include "gui.hpp"
#include "net_client.hpp"
#include "protocol.hpp"
#include "telemetry.hpp"
#include "session_shared.hpp"
#include "vehicle_manager.hpp"
#include "voice_chat.hpp"
#include "dynamic_scanner.hpp"
#include "console_command.hpp"
#include "cheat_command.hpp"
#include "engine_probe.hpp"
#include "vehicle_customization.hpp"
#include "native_actor_runtime.hpp"
#include "ncz_zones.hpp"
#include "sii_injector.hpp"
#include "world_events.hpp"

#include "MinHook.h"
#include "imgui.h"
#include "backends/imgui_impl_win32.h"
#include "backends/imgui_impl_dx11.h"

#include <windowsx.h>

#include <atomic>
#include <chrono>
#include <iostream>
#include <fstream>
#include <mutex>
#include <string>
#include <cmath>

#include <vector>

static std::vector<std::string> GetHookLogPaths() {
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

static std::vector<std::string> GetNczZoneCandidatePaths() {
    std::vector<std::string> paths;
    HMODULE self_mod = nullptr;
    if (GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(&GetNczZoneCandidatePaths), &self_mod) && self_mod) {
        char dll_path[MAX_PATH] = { 0 };
        if (GetModuleFileNameA(self_mod, dll_path, MAX_PATH) > 0) {
            std::string full(dll_path);
            const size_t slash = full.find_last_of("\\/");
            if (slash != std::string::npos) {
                const std::string dir = full.substr(0, slash);
                paths.push_back(dir + "\\ncz_zones.txt");
                paths.push_back(dir + "\\..\\ncz_zones.txt");
            }
        }
    }
    paths.push_back("ncz_zones.txt");
    paths.push_back("bin\\ncz_zones.txt");
    char appData[MAX_PATH] = { 0 };
    if (GetEnvironmentVariableA("APPDATA", appData, sizeof(appData)) > 0) {
        paths.push_back(std::string(appData) + "\\truckroad-launcher\\ncz_zones.txt");
    }
    return paths;
}

static std::mutex g_early_session_mutex;
static HANDLE g_pinned_session_map = nullptr;
struct CapturedEarlySession {
    bool valid = false;
    std::string username;
    std::string server_host;
    uint16_t server_port = 0;
    uint64_t steam_id = 0;
    std::string session_ticket;
    std::string language;
};
static CapturedEarlySession g_early_session;

static void ReleasePinnedSessionHandle() {
    std::lock_guard<std::mutex> lock(g_early_session_mutex);
    if (g_pinned_session_map) {
        CloseHandle(g_pinned_session_map);
        g_pinned_session_map = nullptr;
    }
}

static bool ReadSharedSessionView(HANDLE hMap, bool markClientRead, CapturedEarlySession& out) {
    if (!hMap) return false;
    bool writable = markClientRead;
    auto* pSession = static_cast<TruckRoad::TruckRoadSharedSession*>(
        MapViewOfFile(hMap, writable ? FILE_MAP_ALL_ACCESS : FILE_MAP_READ, 0, 0, sizeof(TruckRoad::TruckRoadSharedSession)));
    if (!pSession && writable) {
        writable = false;
        pSession = static_cast<TruckRoad::TruckRoadSharedSession*>(
            MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, sizeof(TruckRoad::TruckRoadSharedSession)));
    }
    if (!pSession) return false;

    bool ok = false;
    if (pSession->magic == TruckRoad::TRMP_MAGIC) {
        if (pSession->username[0] != '\0') {
            out.username.assign(pSession->username, strnlen(pSession->username, sizeof(pSession->username)));
        }
        if (pSession->server_host[0] != '\0') {
            out.server_host.assign(pSession->server_host, strnlen(pSession->server_host, sizeof(pSession->server_host)));
        }
        if (pSession->server_port > 0) {
            out.server_port = pSession->server_port;
        }
        if (pSession->steam_id != 0) {
            out.steam_id = pSession->steam_id;
        }
        if (pSession->session_ticket[0] != '\0') {
            out.session_ticket.assign(pSession->session_ticket, strnlen(pSession->session_ticket, sizeof(pSession->session_ticket)));
        }
        if (pSession->language[0] != '\0') {
            out.language.assign(pSession->language, strnlen(pSession->language, sizeof(pSession->language)));
        }
        out.valid = true;
        ok = true;
        if (writable) {
            pSession->flags |= TruckRoad::TRMP_FLAG_CLIENT_READ;
        }
    }
    UnmapViewOfFile(pSession);
    return ok;
}

static void HookLog(const std::string& msg) {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    char timeBuf[32] = { 0 };
    // std::localtime returns a pointer to a SHARED static buffer -> it is not thread safe
    // and the timestamps of two threads interleave. localtime_s writes into a caller
    // owned buffer and is therefore safe to use from the Present / WndProc / network
    // threads at the same time.
    struct tm localTime = {};
    if (localtime_s(&localTime, &tt) == 0) {
        std::strftime(timeBuf, sizeof(timeBuf), "%Y-%m-%d %H:%M:%S", &localTime);
    }

    std::string formatted = "[" + std::string(timeBuf) + "] [Hook] " + msg;

    for (const auto& p : GetHookLogPaths()) {
        try {
            std::ofstream ofs(p, std::ios::app);
            if (ofs.is_open()) {
                ofs << formatted << std::endl;
            }
        } catch (...) {}
    }
}

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace TruckRoad {

typedef HRESULT(__stdcall* Present_t)(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags);
typedef HRESULT(__stdcall* ResizeBuffers_t)(IDXGISwapChain* pSwapChain, UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT NewFormat, UINT SwapChainFlags);
typedef UINT(WINAPI* GetRawInputData_t)(HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData, PUINT pcbSize, UINT cbSizeHeader);
typedef UINT(WINAPI* GetRawInputBuffer_t)(PRAWINPUT pData, PUINT pcbSize, UINT cbSizeHeader);
typedef BOOL(WINAPI* SetCursorPos_t)(int X, int Y);
typedef BOOL(WINAPI* ClipCursor_t)(const RECT* lpRect);
typedef int(WINAPI* ShowCursor_t)(BOOL bShow);

static Present_t oPresent = nullptr;
static ResizeBuffers_t oResizeBuffers = nullptr;
static GetRawInputData_t oGetRawInputData = nullptr;
static GetRawInputBuffer_t oGetRawInputBuffer = nullptr;
static SetCursorPos_t oSetCursorPos = nullptr;
static ClipCursor_t oClipCursor = nullptr;
static ShowCursor_t oShowCursor = nullptr;

// The window procedure that was installed by the GAME. It is captured exactly once -
// only when the current procedure is NOT our own hook. The re-initialisation path
// (device removal -> g_initialized = false -> HookedPresent runs again) would
// otherwise capture HookedWndProc as the "original" procedure, which turns every
// window message into an infinite recursion (0xC00000FD stack overflow).
static WNDPROC g_original_wndproc = nullptr;

static HWND g_hwnd = nullptr;
static ID3D11Device* g_d3d_device = nullptr;
static ID3D11DeviceContext* g_d3d_context = nullptr;
static ID3D11RenderTargetView* g_main_render_target = nullptr;

// Read from the Present thread, the WndProc thread and the network thread and
// written from the Present thread and the uninstall path -> atomic to avoid the
// data race (and to avoid the render path observing a half torn down context).
static std::atomic<bool> g_initialized = false;
// The ImGui context and its backends are created ONCE. On a device recovery only the
// device objects are re-created - a second ImGui::CreateContext() would leak the
// first context and re-run the backend initialisation on top of it.
static std::atomic<bool> g_imgui_context_created = false;
static GuiOverlay g_gui;
static NetworkClient g_net_client;
static TelemetryReader g_telemetry_reader;
static VehicleTelemetryData g_telemetry_data;

static std::chrono::steady_clock::time_point g_last_sync_time = std::chrono::steady_clock::now();
static auto s_swallow_chat_char_until = std::chrono::steady_clock::time_point{};

// Static cursor coordinates for liberating mouse in ETS2 RawInput (RIDEV_NOLEGACY)
static float s_cursor_x = 960.0f;
static float s_cursor_y = 540.0f;

/// True while the mod's own UI owns the mouse.
///
/// - While the fullscreen Welcome / ServerSelect lobby is visible in the main
///   menu (!in_game), ImGui MUST own 100% of mouse events so clicks never leak
///   to ETS 2 behind it.
/// - The instant the lobby transitions to Dismissed, mouse ownership immediately
///   returns to ETS 2's main menu (unless the connection panel is open).
/// - While driving (in_game), the lobby is always dismissed and cursor_mode
///   drives mouse ownership (TAB RMB / Chat / Modals / Connection panel).
static bool UiOwnsMouse() {
    lobby::MouseOwnershipInput in{};
    in.in_game = g_telemetry_data.in_game;
    in.lobby_open = g_gui.is_lobby_open(g_telemetry_data.in_game);
    in.connection_panel_open = g_gui.is_connection_panel_open();
    in.cursor_mode = g_gui.is_cursor_mode();
    return lobby::ComputeUiOwnsMouse(in);
}

static bool UiOwnsKeyboard() {
    lobby::MouseOwnershipInput in{};
    in.in_game = g_telemetry_data.in_game;
    in.lobby_open = g_gui.is_lobby_open(g_telemetry_data.in_game);
    in.connection_panel_open = g_gui.is_connection_panel_open();
    in.cursor_mode = g_gui.is_cursor_mode();
    in.chat_open = g_gui.is_chat_open();
    in.want_text_input = ImGui::GetCurrentContext() ? ImGui::GetIO().WantTextInput : false;
    return lobby::ComputeUiOwnsKeyboard(in);
}

// Puts the ImGui cursor exactly on the system cursor.
//
// The game registers the mouse as RAW INPUT (RIDEV_NOLEGACY), so the legacy
// WM_MOUSEMOVE messages never arrive and the cursor position can only be
// accumulated from the raw deltas. That accumulation has to START at the real
// cursor position - otherwise the whole UI is offset by a constant amount and
// its buttons cannot be clicked (the cursor appears "under" the buttons).
//
// While the cursor mode is active the game may not move the system cursor
// any more (SetCursorPos / ClipCursor are hooked), so reading the real
// position every frame is safe and always correct.
static void SyncCursorToSystem() {
    POINT pt;
    if (!::GetCursorPos(&pt)) return;
    if (g_hwnd) {
        ::ScreenToClient(g_hwnd, &pt);
    }
    ImGuiIO& io = ImGui::GetIO();
    const float max_w = (io.DisplaySize.x > 100.0f) ? io.DisplaySize.x : 1920.0f;
    const float max_h = (io.DisplaySize.y > 100.0f) ? io.DisplaySize.y : 1080.0f;
    s_cursor_x = std::clamp(static_cast<float>(pt.x), 0.0f, max_w);
    s_cursor_y = std::clamp(static_cast<float>(pt.y), 0.0f, max_h);
}

// Timestamp of the last TAB right-click that toggled the mouse mode. The click itself is
// never reported to ImGui, so it cannot open a context menu by accident.
static uint64_t s_last_mouse_toggle_tick = 0;

// Unified hotkey debounce timestamps (shared across RawInput, HookedWndProc, and HookedPresent)
static auto s_last_tab_toggle_time = std::chrono::steady_clock::time_point{};
static auto s_last_chat_toggle_time = std::chrono::steady_clock::time_point{};
static auto s_last_esc_toggle_time = std::chrono::steady_clock::time_point{};
static auto s_last_f12_toggle_time = std::chrono::steady_clock::time_point{};
static auto s_last_f10_toggle_time = std::chrono::steady_clock::time_point{};
static auto s_last_f3_toggle_time = std::chrono::steady_clock::time_point{};
static auto s_last_f9_toggle_time = std::chrono::steady_clock::time_point{};

// Key-release latch shared by EVERY input layer (WndProc, RawInput and hardware polling).
//
// Windows reports one physical key press through several channels at once: WM_KEYDOWN, the
// WM_INPUT/RawInput stream and the global async key state. On top of that, holding a key down
// delivers the key-down event repeatedly (autorepeat). Each channel therefore used to fire the
// same action on its own, and because the channels can be a few hundred milliseconds apart the
// TAB menu was opened by the first channel and closed again by the next one - which is exactly
// why the menu looked like it "never opened" while driving.
//
// The latch makes a physical press trigger the action exactly ONCE: the first channel to report
// the press wins, every other channel is ignored until the matching key-up arrives.
enum HotkeySlot {
    HK_TAB        = VK_TAB,   // 0x09
    HK_CHAT_LOCAL = 'T',      // 0x54
    HK_CHAT_GLOBAL= 'Y',      // 0x59
    HK_ESCAPE     = VK_ESCAPE,
    HK_F3         = VK_F3,
    HK_F9         = VK_F9,
    HK_F10        = VK_F10,
    HK_F12        = VK_F12,
    HK_SLOT_COUNT = 256
};

static std::atomic<bool> s_hotkey_down[HK_SLOT_COUNT];

// Maps a raw/Win32 key event onto a canonical hotkey slot. RawInput may report a key by scan
// code only (VKey == 0) while the Win32 message path reports the virtual-key code, so both are
// folded onto the same slot - otherwise the two channels would each fire their own action.
static int ResolveHotkeySlot(USHORT vkey, USHORT scan) {
    if (vkey == VK_TAB || scan == 0x0F) return HK_TAB;
    if (vkey == 'T'  || vkey == 't'  || scan == 0x14) return HK_CHAT_LOCAL;
    if (vkey == 'Y'  || vkey == 'y'  || scan == 0x15) return HK_CHAT_GLOBAL;
    if (vkey == VK_ESCAPE || scan == 0x01) return HK_ESCAPE;
    if (vkey == VK_F3)  return HK_F3;
    if (vkey == VK_F9 || scan == 0x43) return HK_F9;
    if (vkey == VK_F10) return HK_F10;
    if (vkey == VK_F12) return HK_F12;
    return -1;
}

// Returns true only on the FIRST press of the hotkey (autorepeat presses return false).
static bool PressHotkey(int slot) {
    if (slot < 0 || slot >= HK_SLOT_COUNT) return true;
    bool expected = false;
    return s_hotkey_down[slot].compare_exchange_strong(expected, true, std::memory_order_relaxed);
}

static void ReleaseHotkey(int slot) {
    if (slot < 0 || slot >= HK_SLOT_COUNT) return;
    s_hotkey_down[slot].store(false, std::memory_order_relaxed);
}

static void TriggerTabToggle() {
    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - s_last_tab_toggle_time).count() < 250) {
        return; // Debounce to prevent cancellation across multiple input layers
    }
    s_last_tab_toggle_time = now;

    if (g_gui.is_chat_open() || g_gui.is_lobby_open(g_telemetry_data.in_game)) {
        return;
    }

    if (g_gui.is_tab_open()) {
        g_gui.set_tab_open(false);
        g_gui.close_all_modals();
        g_gui.set_cursor_mode(false);
        g_gui.set_mouse_input_active(false);
        ImGui::GetIO().MouseDrawCursor = false;
        ImGui::GetIO().WantCaptureMouse = false;
        ClipCursor(nullptr);
        while (ShowCursor(FALSE) >= 0);
        HookLog("[Input] TriggerTabToggle: TAB menu closed.");
    } else {
        // The TAB overlay belongs to a running game session. It must not open on the
        // loading screen or in the main menu, but it HAS to work in the garage / while
        // the game is paused - otherwise the menu is unreachable exactly when the
        // player wants to configure the mod before starting a job.
        if (!g_telemetry_data.in_game) {
            HookLog("[Input] TriggerTabToggle: ignored, the game session is not loaded yet.");
            return;
        }
        g_gui.set_tab_open(true);
        HookLog("[Input] TriggerTabToggle: TAB menu opened.");
    }
}

// Right-click inside the TAB menu releases the mouse to the UI (TruckersMP style).
// While the flag is active the Windows cursor is free, the game camera stays locked and the
// right mouse button is forwarded to the UI so players can be clicked and profiled.
static void ToggleTabMouseInput(ImGuiIO& io) {
    // One physical click must toggle exactly once, no matter how many input channels
    // (RawInput + Win32 message) report it.
    static auto s_last_toggle = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - s_last_toggle).count() < 250) {
        return;
    }
    s_last_toggle = now;

    g_gui.toggle_mouse_input_active();
    s_last_mouse_toggle_tick = GetTickCount64();

    if (g_gui.is_mouse_input_active()) {
        ReleaseCapture();
        ClipCursor(nullptr);
        while (ShowCursor(TRUE) < 0);
        io.MouseDrawCursor = true;
        io.WantCaptureMouse = true;
        SyncCursorToSystem();
    } else {
        io.WantCaptureMouse = false;
        while (ShowCursor(FALSE) >= 0);
        io.MouseDrawCursor = false;
        ClipCursor(nullptr);
    }

    HookLog(std::string("[Input] TAB right click: mouse ") +
            (g_gui.is_mouse_input_active() ? "RELEASED to the UI" : "returned to the game"));
}

static void TriggerChatOpen(int channel) {
    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - s_last_chat_toggle_time).count() < 250) {
        return; // Debounce
    }
    s_last_chat_toggle_time = now;

    if (g_gui.is_chat_open() || g_gui.is_tab_open() || g_gui.is_modal_open() ||
        g_gui.is_lobby_open(g_telemetry_data.in_game)) return;

    g_gui.set_chat_channel(channel);
    g_gui.set_chat_open(true);
    g_gui.set_cursor_mode(true);
    ClipCursor(nullptr);
    while (ShowCursor(TRUE) < 0);
    ImGui::GetIO().MouseDrawCursor = true;
    ReleaseCapture();
    s_swallow_chat_char_until = now + std::chrono::milliseconds(200);
    HookLog("[Input] TriggerChatOpen: Chat opened on channel " + std::to_string(channel));
}

static void TriggerEscapeClose() {
    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - s_last_esc_toggle_time).count() < 250) {
        return;
    }
    s_last_esc_toggle_time = now;

    if (g_gui.is_lobby_open(g_telemetry_data.in_game)) {
        g_gui.handle_lobby_escape(g_telemetry_data.in_game);
        return;
    }

    if (g_gui.is_tab_open() || g_gui.is_modal_open() || g_gui.is_chat_open() || g_gui.is_settings_open()) {
        g_gui.set_tab_open(false);
        g_gui.set_chat_open(false);
        g_gui.close_all_modals();
        g_gui.set_cursor_mode(false);
        ImGui::GetIO().MouseDrawCursor = false;
        ClipCursor(nullptr);
        while (ShowCursor(FALSE) >= 0);
    }
}

static void TriggerLobbyReopen() {
    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - s_last_f9_toggle_time).count() < 300) {
        return;
    }
    s_last_f9_toggle_time = now;

    if (!g_telemetry_data.in_game && !g_gui.is_lobby_open(false)) {
        g_gui.reopen_lobby(false, lobby::LobbyState::ServerSelect);
        HookLog("[UI] Main menu lobby reopened to ServerSelect via F9 / button.");
    }
}

static bool TryReopenLobbyFromCursorClick() {
    if (g_telemetry_data.in_game || g_gui.is_lobby_open(false) || !g_hwnd) {
        return false;
    }
    POINT pt{};
    if (!GetCursorPos(&pt)) return false;
    ScreenToClient(g_hwnd, &pt);
    if (g_gui.hit_test_lobby_reopen_pill(static_cast<float>(pt.x), static_cast<float>(pt.y))) {
        TriggerLobbyReopen();
        return true;
    }
    return false;
}

static void TriggerStreamerToggle() {
    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - s_last_f12_toggle_time).count() < 300) {
        return;
    }
    s_last_f12_toggle_time = now;

    if (g_telemetry_data.in_game && !g_telemetry_data.game_paused) {
        g_gui.toggle_streamer_mode();
    }
}

static void TriggerCinemaToggle() {
    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - s_last_f10_toggle_time).count() < 300) {
        return;
    }
    s_last_f10_toggle_time = now;

    if (g_telemetry_data.in_game && !g_telemetry_data.game_paused) {
        g_gui.toggle_cinema_mode();
        bool active = g_gui.is_cinema_mode();
        g_net_client.add_local_system_chat(active ?
            "[TruckRoad] Sinematik / Temiz Ekran Modu: AKTIF (HUD ve 3D isimlikler gizlendi. Geri almak icin F10'a basin)." :
            "[TruckRoad] Sinematik / Temiz Ekran Modu: DEVRE DISI (HUD ve 3D isimlikler gosteriliyor).");
    }
}

static void TriggerF3Cycle() {
    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - s_last_f3_toggle_time).count() < 300) {
        return;
    }
    s_last_f3_toggle_time = now;

    if (g_telemetry_data.in_game && !g_telemetry_data.game_paused) {
        g_gui.cycle_f3_state();
    }
}

// Hook SetCursorPos: Prevent ETS2 from centering/locking cursor while user is interacting with UI
static BOOL WINAPI HookedSetCursorPos(int X, int Y) {
    if (g_initialized && UiOwnsMouse()) {
        return TRUE;
    }
    return oSetCursorPos ? oSetCursorPos(X, Y) : TRUE;
}

// Hook ClipCursor: Prevent ETS2 from trapping cursor in a bounding box while UI is active
static BOOL WINAPI HookedClipCursor(const RECT* lpRect) {
    if (g_initialized && UiOwnsMouse()) {
        if (oClipCursor) oClipCursor(nullptr);
        return TRUE;
    }
    return oClipCursor ? oClipCursor(lpRect) : TRUE;
}

// Hook ShowCursor: Ensure cursor stays visible when UI is active
static int WINAPI HookedShowCursor(BOOL bShow) {
    if (g_initialized && UiOwnsMouse()) {
        if (!bShow) {
            return 0;
        }
    }
    return oShowCursor ? oShowCursor(bShow) : (bShow ? 1 : -1);
}

// Raw Input hook:
// 1) Blocks Ctrl+F9 / F9 teleport
// 2) Toggles cursor mode via RMB while TAB is open (supports RIDEV_NOLEGACY)
// 3) Accumulates mouse movement into s_cursor_x/s_cursor_y when cursor mode is active so mouse moves smoothly
// 4) Forwards mouse buttons to ImGui
// 5) Zeros mouse movement deltas so ETS2 camera NEVER spins while cursor mode is active
// 6) Accumulates mouse look deltas when driving for 3D world projections
static UINT WINAPI HookedGetRawInputData(HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData, PUINT pcbSize, UINT cbSizeHeader) {
    UINT res = oGetRawInputData ? oGetRawInputData(hRawInput, uiCommand, pData, pcbSize, cbSizeHeader) : 0;
    if (res != (UINT)-1 && pData != nullptr && uiCommand == RID_INPUT) {
        RAWINPUT* raw = reinterpret_cast<RAWINPUT*>(pData);
        if (raw->header.dwType == RIM_TYPEKEYBOARD) {
            USHORT vkey = raw->data.keyboard.VKey;
            USHORT scan = raw->data.keyboard.MakeCode;
            bool is_key_down = !(raw->data.keyboard.Flags & RI_KEY_BREAK);

            if (g_initialized && UiOwnsKeyboard()) {
                // Lobby, chat, or ImGui text input owns ALL keyboard events:
                // never fire in-game hotkeys (TAB/T/Y/F3/F9/F10/F12) and swallow
                // raw packets so typing/pasting never leaks to ETS 2 menus.
                if (!is_key_down) {
                    ReleaseHotkey(ResolveHotkeySlot(vkey, scan));
                } else if (vkey == VK_ESCAPE || scan == 0x01) {
                    const bool want_text = ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput;
                    if (!want_text && PressHotkey(HK_ESCAPE)) {
                        TriggerEscapeClose();
                    }
                }
                raw->data.keyboard.VKey = 0;
                raw->data.keyboard.MakeCode = 0;
                raw->data.keyboard.Flags |= RI_KEY_BREAK;
            } else if (vkey == VK_F9 || scan == 0x43) {
                // F9 = VK_F9 (0x78) veya DIK_F9 ScanCode (0x43)
                const bool ctrl_held =
                    (GetAsyncKeyState(VK_CONTROL) & 0x8000) ||
                    (GetAsyncKeyState(VK_LCONTROL) & 0x8000) ||
                    (GetAsyncKeyState(VK_RCONTROL) & 0x8000);
                if (ctrl_held) {
                    raw->data.keyboard.VKey = 0;
                    raw->data.keyboard.MakeCode = 0;
                    raw->data.keyboard.Flags |= RI_KEY_BREAK;
                } else if (!g_telemetry_data.in_game) {
                    if (is_key_down) {
                        if (PressHotkey(HK_F9)) {
                            TriggerLobbyReopen();
                        }
                    } else {
                        ReleaseHotkey(HK_F9);
                    }
                    raw->data.keyboard.VKey = 0;
                    raw->data.keyboard.MakeCode = 0;
                    raw->data.keyboard.Flags |= RI_KEY_BREAK;
                }
            } else if (vkey == VK_F11 || scan == 0x57) {
                // Requirement R2: Swallow F11 in RawInput so no bug report / window triggers
                raw->data.keyboard.VKey = 0;
                raw->data.keyboard.MakeCode = 0;
                raw->data.keyboard.Flags |= RI_KEY_BREAK;
            } else if (vkey == VK_TAB || scan == 0x0F) {
                // Instantly toggle TAB menu on key-down and swallow from ETS2.
                // The shared latch guarantees the action fires only ONCE per physical press,
                // even though the same press also reaches the WndProc and polling channels.
                if (is_key_down) {
                    if (PressHotkey(HK_TAB)) {
                        TriggerTabToggle();
                    }
                } else {
                    ReleaseHotkey(HK_TAB);
                }
                raw->data.keyboard.VKey = 0;
                raw->data.keyboard.MakeCode = 0;
                raw->data.keyboard.Flags |= RI_KEY_BREAK;
            } else if (vkey == 'T' || scan == 0x14 || vkey == 'Y' || scan == 0x15) {
                // Instantly open Chat on key-down and swallow from ETS2 so trailer does not detach!
                int chat_slot = (vkey == 'Y' || scan == 0x15) ? HK_CHAT_GLOBAL : HK_CHAT_LOCAL;
                if (is_key_down) {
                    if (!g_gui.is_chat_open() && !g_gui.is_tab_open() && !g_gui.is_modal_open()) {
                        if (PressHotkey(chat_slot)) {
                            TriggerChatOpen(chat_slot == HK_CHAT_GLOBAL ? 1 : 0);
                        }
                    }
                } else {
                    ReleaseHotkey(chat_slot);
                }
                raw->data.keyboard.VKey = 0;
                raw->data.keyboard.MakeCode = 0;
                raw->data.keyboard.Flags |= RI_KEY_BREAK;
            } else if (vkey == VK_ESCAPE || scan == 0x01) {
                // Close TAB, Chat, or navigate Lobby back on Escape
                if (is_key_down) {
                    if (PressHotkey(HK_ESCAPE) && (g_gui.is_lobby_open(g_telemetry_data.in_game) || g_gui.is_tab_open() || g_gui.is_chat_open() || g_gui.is_modal_open() || g_gui.is_settings_open())) {
                        TriggerEscapeClose();
                        raw->data.keyboard.VKey = 0;
                        raw->data.keyboard.MakeCode = 0;
                        raw->data.keyboard.Flags |= RI_KEY_BREAK;
                    }
                } else {
                    ReleaseHotkey(HK_ESCAPE);
                }
            }
        } else if (raw->header.dwType == RIM_TYPEMOUSE) {
            bool rmb_used_for_toggle = false;

            // RMB toggle when TAB is open (handles RIDEV_NOLEGACY where WM_RBUTTONDOWN is not generated)
            if ((raw->data.mouse.usButtonFlags & 0x0004 /*RI_MOUSE_RIGHT_BUTTON_DOWN*/) && g_gui.is_tab_open()) {
                static auto s_last_rmb_raw = std::chrono::steady_clock::now();
                auto now_rmb = std::chrono::steady_clock::now();
                if (std::chrono::duration_cast<std::chrono::milliseconds>(now_rmb - s_last_rmb_raw).count() >= 250) {
                    s_last_rmb_raw = now_rmb;
                    ImGuiIO& io = ImGui::GetIO();
                    ToggleTabMouseInput(io);
                    rmb_used_for_toggle = true;
                }
            }

            if (g_initialized && UiOwnsMouse()) {
                // UI / Cursor mode: Read deltas, update ImGui cursor, and zero out deltas to ETS2
                LONG dx = raw->data.mouse.lLastX;
                LONG dy = raw->data.mouse.lLastY;
                ImGuiIO& io = ImGui::GetIO();
                float max_w = (io.DisplaySize.x > 100.0f) ? io.DisplaySize.x : 1920.0f;
                float max_h = (io.DisplaySize.y > 100.0f) ? io.DisplaySize.y : 1080.0f;
                s_cursor_x = std::clamp(s_cursor_x + static_cast<float>(dx), 0.0f, max_w);
                s_cursor_y = std::clamp(s_cursor_y + static_cast<float>(dy), 0.0f, max_h);
                io.AddMousePosEvent(s_cursor_x, s_cursor_y);

                // Forward mouse buttons and wheel to ImGui
                if (raw->data.mouse.usButtonFlags & 0x0001 /*RI_MOUSE_LEFT_BUTTON_DOWN*/) io.AddMouseButtonEvent(0, true);
                if (raw->data.mouse.usButtonFlags & 0x0002 /*RI_MOUSE_LEFT_BUTTON_UP*/) io.AddMouseButtonEvent(0, false);
                if (raw->data.mouse.usButtonFlags & 0x0010 /*RI_MOUSE_MIDDLE_BUTTON_DOWN*/) io.AddMouseButtonEvent(2, true);
                if (raw->data.mouse.usButtonFlags & 0x0020 /*RI_MOUSE_MIDDLE_BUTTON_UP*/) io.AddMouseButtonEvent(2, false);
                // Right mouse button reaches the UI while the mouse is released to the TAB
                // menu, so the player can right-click a driver (the click that toggled the
                // mode is swallowed so it does not open a context menu by accident).
                if (!rmb_used_for_toggle) {
                    if (raw->data.mouse.usButtonFlags & 0x0004 /*RI_MOUSE_RIGHT_BUTTON_DOWN*/) io.AddMouseButtonEvent(1, true);
                    if (raw->data.mouse.usButtonFlags & 0x0008 /*RI_MOUSE_RIGHT_BUTTON_UP*/) io.AddMouseButtonEvent(1, false);
                }
                if (raw->data.mouse.usButtonFlags & 0x0400 /*RI_MOUSE_WHEEL*/) {
                    short wheel_delta = static_cast<short>(raw->data.mouse.usButtonData);
                    io.AddMouseWheelEvent(0.0f, static_cast<float>(wheel_delta) / 120.0f);
                }

                raw->data.mouse.lLastX = 0;
                raw->data.mouse.lLastY = 0;
                raw->data.mouse.usButtonFlags = 0;
                raw->data.mouse.usButtonData = 0;
            } else if (g_initialized && !g_telemetry_data.in_game && !g_gui.is_lobby_open(false) &&
                       (raw->data.mouse.usButtonFlags & 0x0001 /*RI_MOUSE_LEFT_BUTTON_DOWN*/) &&
                       TryReopenLobbyFromCursorClick()) {
                // Swallow ONLY the click inside the compact top-left reopen pill
                raw->data.mouse.usButtonFlags &= ~0x0001;
            } else if (g_gui.is_tab_open()) {
                // The TAB menu owns the mouse: swallow the right click so the game does not
                // recenter the camera while the player is working in the menu.
                raw->data.mouse.usButtonFlags &= ~0x0004; // RMB down
                raw->data.mouse.usButtonFlags &= ~0x0008; // RMB up
            } else if (g_initialized && !g_telemetry_data.game_paused) {
                // Driving mode: Track mouse horizontal movement for 3D world projections
                g_gui.accumulate_mouse_look(raw->data.mouse.lLastX, raw->data.mouse.lLastY);
            }
        }
    }
    return res;
}

#ifndef QWORD
typedef unsigned __int64 QWORD;
#endif

// Hook GetRawInputBuffer in case ETS2 drains raw input in batch
static UINT WINAPI HookedGetRawInputBuffer(PRAWINPUT pData, PUINT pcbSize, UINT cbSizeHeader) {
    UINT res = oGetRawInputBuffer ? oGetRawInputBuffer(pData, pcbSize, cbSizeHeader) : 0;
    if (res != (UINT)-1 && res > 0 && pData != nullptr) {
        PRAWINPUT pri = pData;
        ImGuiIO& io = ImGui::GetIO();
        float max_w = (io.DisplaySize.x > 100.0f) ? io.DisplaySize.x : 1920.0f;
        float max_h = (io.DisplaySize.y > 100.0f) ? io.DisplaySize.y : 1080.0f;
        for (UINT i = 0; i < res; ++i) {
            if (pri->header.dwType == RIM_TYPEMOUSE) {
                bool rmb_used_for_toggle = false;

                if ((pri->data.mouse.usButtonFlags & 0x0004) && g_gui.is_tab_open()) {
                    static auto s_last_rmb_raw2 = std::chrono::steady_clock::now();
                    auto now_rmb = std::chrono::steady_clock::now();
                    if (std::chrono::duration_cast<std::chrono::milliseconds>(now_rmb - s_last_rmb_raw2).count() >= 250) {
                        s_last_rmb_raw2 = now_rmb;
                        ToggleTabMouseInput(io);
                        rmb_used_for_toggle = true;
                    }
                }

                if (g_initialized && UiOwnsMouse()) {
                    LONG dx = pri->data.mouse.lLastX;
                    LONG dy = pri->data.mouse.lLastY;
                    s_cursor_x = std::clamp(s_cursor_x + static_cast<float>(dx), 0.0f, max_w);
                    s_cursor_y = std::clamp(s_cursor_y + static_cast<float>(dy), 0.0f, max_h);
                    io.AddMousePosEvent(s_cursor_x, s_cursor_y);

                    if (pri->data.mouse.usButtonFlags & 0x0001) io.AddMouseButtonEvent(0, true);
                    if (pri->data.mouse.usButtonFlags & 0x0002) io.AddMouseButtonEvent(0, false);
                    if (pri->data.mouse.usButtonFlags & 0x0010) io.AddMouseButtonEvent(2, true);
                    if (pri->data.mouse.usButtonFlags & 0x0020) io.AddMouseButtonEvent(2, false);
                    // Right mouse button reaches the UI while the mouse is released to the
                    // TAB menu (the toggle click itself is swallowed).
                    if (!rmb_used_for_toggle) {
                        if (pri->data.mouse.usButtonFlags & 0x0004) io.AddMouseButtonEvent(1, true);
                        if (pri->data.mouse.usButtonFlags & 0x0008) io.AddMouseButtonEvent(1, false);
                    }
                    if (pri->data.mouse.usButtonFlags & 0x0400) {
                        short wheel_delta = static_cast<short>(pri->data.mouse.usButtonData);
                        io.AddMouseWheelEvent(0.0f, static_cast<float>(wheel_delta) / 120.0f);
                    }

                    pri->data.mouse.lLastX = 0;
                    pri->data.mouse.lLastY = 0;
                    pri->data.mouse.usButtonFlags = 0;
                    pri->data.mouse.usButtonData = 0;
                } else if (g_initialized && !g_telemetry_data.in_game && !g_gui.is_lobby_open(false) &&
                           (pri->data.mouse.usButtonFlags & 0x0001 /*RI_MOUSE_LEFT_BUTTON_DOWN*/) &&
                           TryReopenLobbyFromCursorClick()) {
                    // Swallow ONLY the click inside the compact top-left reopen pill
                    pri->data.mouse.usButtonFlags &= ~0x0001;
                } else if (g_gui.is_tab_open()) {
                    // The TAB menu owns the mouse: swallow the right click so the game does
                    // not recenter the camera while the player is working in the menu.
                    pri->data.mouse.usButtonFlags &= ~0x0004; // RMB down
                    pri->data.mouse.usButtonFlags &= ~0x0008; // RMB up
                }
            } else if (pri->header.dwType == RIM_TYPEKEYBOARD) {
                USHORT vkey = pri->data.keyboard.VKey;
                USHORT scan = pri->data.keyboard.MakeCode;
                bool is_key_down = !(pri->data.keyboard.Flags & RI_KEY_BREAK);

                if (g_initialized && UiOwnsKeyboard()) {
                    if (!is_key_down) {
                        ReleaseHotkey(ResolveHotkeySlot(vkey, scan));
                    } else if (vkey == VK_ESCAPE || scan == 0x01) {
                        if (!io.WantTextInput && PressHotkey(HK_ESCAPE)) {
                            TriggerEscapeClose();
                        }
                    }
                    pri->data.keyboard.VKey = 0;
                    pri->data.keyboard.MakeCode = 0;
                    pri->data.keyboard.Flags |= RI_KEY_BREAK;
                } else if (vkey == VK_TAB || scan == 0x0F) {
                    if (is_key_down) {
                        if (PressHotkey(HK_TAB)) {
                            TriggerTabToggle();
                        }
                    } else {
                        ReleaseHotkey(HK_TAB);
                    }
                    pri->data.keyboard.VKey = 0;
                    pri->data.keyboard.MakeCode = 0;
                    pri->data.keyboard.Flags |= RI_KEY_BREAK;
                } else if (vkey == 'T' || scan == 0x14 || vkey == 'Y' || scan == 0x15) {
                    int chat_slot = (vkey == 'Y' || scan == 0x15) ? HK_CHAT_GLOBAL : HK_CHAT_LOCAL;
                    if (is_key_down) {
                        if (PressHotkey(chat_slot) && !g_gui.is_chat_open() && !g_gui.is_tab_open() && !g_gui.is_modal_open()) {
                            TriggerChatOpen(chat_slot == HK_CHAT_GLOBAL ? 1 : 0);
                        }
                    } else {
                        ReleaseHotkey(chat_slot);
                    }
                    pri->data.keyboard.VKey = 0;
                    pri->data.keyboard.MakeCode = 0;
                    pri->data.keyboard.Flags |= RI_KEY_BREAK;
                } else if (vkey == VK_ESCAPE || scan == 0x01) {
                    if (is_key_down) {
                        if (PressHotkey(HK_ESCAPE) && (g_gui.is_lobby_open(g_telemetry_data.in_game) || g_gui.is_tab_open() || g_gui.is_chat_open() || g_gui.is_modal_open() || g_gui.is_settings_open())) {
                            TriggerEscapeClose();
                            pri->data.keyboard.VKey = 0;
                            pri->data.keyboard.MakeCode = 0;
                            pri->data.keyboard.Flags |= RI_KEY_BREAK;
                        }
                    } else {
                        ReleaseHotkey(HK_ESCAPE);
                    }
                }
            }
            pri = NEXTRAWINPUTBLOCK(pri);
        }
    }
    return res;
}

LRESULT CALLBACK HookedWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (g_initialized) {
        if (uMsg == WM_MOUSEMOVE) {
            s_cursor_x = static_cast<float>(GET_X_LPARAM(lParam));
            s_cursor_y = static_cast<float>(GET_Y_LPARAM(lParam));
        }
        if (uMsg == WM_LBUTTONDOWN && !UiOwnsMouse() && !g_telemetry_data.in_game && !g_gui.is_lobby_open(false)) {
            const float cx = static_cast<float>(GET_X_LPARAM(lParam));
            const float cy = static_cast<float>(GET_Y_LPARAM(lParam));
            if (g_gui.hit_test_lobby_reopen_pill(cx, cy)) {
                TriggerLobbyReopen();
                return true;
            }
        }

        // Alt-Tab / Focus loss handling: Ensure cursor is unclipped when game loses focus
        if (uMsg == WM_ACTIVATE || uMsg == WM_ACTIVATEAPP || uMsg == WM_KILLFOCUS) {
            bool losing_focus = (uMsg == WM_KILLFOCUS) ||
                                (uMsg == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE) ||
                                (uMsg == WM_ACTIVATEAPP && wParam == FALSE);
            if (losing_focus) {
                ClipCursor(nullptr);
                ImGui::GetIO().MouseDrawCursor = false;
            }
        }

        ImGuiIO& io = ImGui::GetIO();
        const bool ui_owns_kb = UiOwnsKeyboard();

        if (ui_owns_kb) {
            // Lobby, chat, or ImGui text input owns ALL keyboard events!
            // NEVER intercept T, Y, M, TAB, F3, F9, F10, F11, F12 before ImGui so typing,
            // Ctrl+V paste, Ctrl+A, Ctrl+C, Backspace, Delete, arrows, and Enter work 100%.
            if (uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP) {
                ReleaseHotkey(ResolveHotkeySlot((USHORT)wParam, 0));
            } else if (uMsg == WM_KEYDOWN && wParam == VK_ESCAPE && !io.WantTextInput) {
                if (PressHotkey(HK_ESCAPE)) {
                    TriggerEscapeClose();
                }
                return 0;
            } else if (uMsg == WM_CHAR && g_gui.is_chat_open()) {
                auto now = std::chrono::steady_clock::now();
                if (now < s_swallow_chat_char_until) {
                    s_swallow_chat_char_until = std::chrono::steady_clock::time_point{};
                    if (wParam == 't' || wParam == 'T' || wParam == 'y' || wParam == 'Y') {
                        return 0;
                    }
                }
            } else if (uMsg == WM_UNICHAR) {
                if (wParam == UNICODE_NOCHAR) {
                    return TRUE;
                }
                if (wParam > 0) {
                    io.AddInputCharacter(static_cast<unsigned int>(wParam));
                }
                return 0;
            }
        } else {
            // Serbest kamera ışınlanması (Ctrl+F9 / Sağ Ctrl+F9): tuş oyuna ulaşmadan yutulur.
            if (uMsg == WM_INPUT) {
                if ((GetAsyncKeyState(VK_F9) & 0x8000) &&
                    ((GetAsyncKeyState(VK_CONTROL) & 0x8000) ||
                     (GetAsyncKeyState(VK_LCONTROL) & 0x8000) ||
                     (GetAsyncKeyState(VK_RCONTROL) & 0x8000))) {
                    return DefWindowProc(hWnd, uMsg, wParam, lParam);
                }
            }
            if ((uMsg == WM_KEYDOWN || uMsg == WM_KEYUP || uMsg == WM_SYSKEYDOWN || uMsg == WM_SYSKEYUP) &&
                wParam == VK_F9 && (GetKeyState(VK_CONTROL) & 0x8000)) {
                return 0;
            }

            // Requirement R2: F11 must open NO window, widget, or dialog under any condition;
            // all settings and controls are strictly accessible via the TAB menu.
            if (wParam == VK_F11 && (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN || uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP)) {
                return true;
            }

            // Right-Click (RMB): When TAB is open, toggle cursor mode (TruckersMP style)
            if (uMsg == WM_RBUTTONDOWN) {
                if (g_gui.is_tab_open()) {
                    static auto s_last_rmb_wnd = std::chrono::steady_clock::now();
                    auto now_rmb = std::chrono::steady_clock::now();
                    if (std::chrono::duration_cast<std::chrono::milliseconds>(now_rmb - s_last_rmb_wnd).count() >= 250) {
                        s_last_rmb_wnd = now_rmb;
                        g_gui.toggle_cursor_mode();
                        if (UiOwnsMouse()) {
                            ReleaseCapture();
                            ClipCursor(nullptr);
                            while (ShowCursor(TRUE) < 0);
                            io.MouseDrawCursor = true;
                            SyncCursorToSystem();
                        } else {
                            while (ShowCursor(FALSE) >= 0);
                            io.MouseDrawCursor = false;
                            ClipCursor(nullptr);
                        }
                    }
                    return true;
                }
            } else if (uMsg == WM_RBUTTONUP) {
                if (g_gui.is_tab_open() || g_gui.is_modal_open() || g_gui.is_chat_open() || g_gui.is_settings_open()) {
                    return true;
                }
            }

            // Middle Mouse Button: resets camera look offset
            if (uMsg == WM_MBUTTONDOWN) {
                g_gui.reset_mouse_look();
            }

            // Right mouse button inside the TAB menu toggles the mouse release to the UI
            // (TruckersMP style). The click is swallowed so the game does not recenter the
            // camera while the player is working in the menu.
            if (uMsg == WM_RBUTTONDOWN && g_gui.is_tab_open() && !g_gui.is_mouse_input_active()) {
                ToggleTabMouseInput(io);
                return true;
            }

            if (uMsg == WM_KEYDOWN) {
                // Only the FIRST press of a hotkey may trigger an action. Windows delivers WM_KEYDOWN
                // repeatedly while a key is held (autorepeat), and the same physical press also
                // arrives through the RawInput channel - the shared latch filters both out.
                int slot = ResolveHotkeySlot((USHORT)wParam, 0);
                bool first_press = (slot >= 0) && PressHotkey(slot);
                if (wParam == VK_TAB) {
                    if (first_press) {
                        TriggerTabToggle();
                    }
                    return true;
                } else if (wParam == 'T' || wParam == 't') {
                    if (!g_gui.is_chat_open() && !g_gui.is_tab_open() && !g_gui.is_modal_open()) {
                        if (first_press) {
                            TriggerChatOpen(0);
                        }
                    }
                    return true;
                } else if (wParam == 'Y' || wParam == 'y') {
                    if (!g_gui.is_chat_open() && !g_gui.is_tab_open() && !g_gui.is_modal_open()) {
                        if (first_press) {
                            TriggerChatOpen(1);
                        }
                    }
                    return true;
                } else if (wParam == VK_ESCAPE) {
                    // ESC closes the in-game world map as well - the remote blips must
                    // disappear together with the map.
                    g_gui.set_world_map_open(false);
                    if (first_press && (g_gui.is_lobby_open(g_telemetry_data.in_game) || g_gui.is_tab_open() || g_gui.is_modal_open() || g_gui.is_chat_open() || g_gui.is_settings_open())) {
                        TriggerEscapeClose();
                        return true;
                    }
                } else if (wParam == VK_F9 && !(GetKeyState(VK_CONTROL) & 0x8000) && !g_telemetry_data.in_game) {
                    if (first_press) {
                        TriggerLobbyReopen();
                    }
                    return true;
                } else if (wParam == VK_F12) {
                    if (first_press) {
                        TriggerStreamerToggle();
                        return true;
                    }
                } else if (wParam == VK_F10) {
                    if (first_press) {
                        TriggerCinemaToggle();
                        return true;
                    }
                } else if (wParam == VK_F3) {
                    if (first_press) {
                        TriggerF3Cycle();
                        return true;
                    }
                } else if (wParam == 'M' || wParam == 'm') {
                    // The full screen world map (M) is opened by the game itself - the key is
                    // NOT swallowed. The mod only tracks the state so the remote player blips
                    // can be drawn on the map.
                    if (first_press) {
                        g_gui.set_world_map_open(true);
                    }
                } else if (wParam == VK_F11) {
                    // Requirement R2: F11 must open NO window/widget under any condition;
                    // all settings and controls are strictly accessible via the TAB menu.
                    return true;
                }
            } else if (uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP) {
                ReleaseHotkey(ResolveHotkeySlot((USHORT)wParam, 0));
                if (wParam == VK_F11) {
                    return true;
                }
                if (wParam == VK_TAB) {
                    return true;
                }
            } else if (uMsg == WM_CHAR) {
                auto now = std::chrono::steady_clock::now();
                if (now < s_swallow_chat_char_until) {
                    s_swallow_chat_char_until = std::chrono::steady_clock::time_point{};
                    if (wParam == 't' || wParam == 'T' || wParam == 'y' || wParam == 'Y') {
                        return true;
                    }
                }
            }
        }

        // Pass message to Dear ImGui handler (receives WM_CHAR, WM_KEYDOWN, WM_KEYUP,
        // WM_SYSKEYDOWN, WM_SYSKEYUP, WM_IME_*, and all mouse messages directly!)
        if (ImGui_ImplWin32_WndProcHandler(hWnd, uMsg, wParam, lParam)) {
            return true;
        }

        bool in_cursor_mode = UiOwnsMouse();
        bool block_keyboard_to_game = ui_owns_kb || UiOwnsKeyboard();

        if (in_cursor_mode) {
            // Free Windows cursor from any game-window constraint
            ClipCursor(nullptr);
            io.MouseDrawCursor = true;

            // Ensure arrow cursor is displayed
            if (uMsg == WM_SETCURSOR) {
                SetCursor(LoadCursor(NULL, IDC_ARROW));
                return true;
            }

            // Block all mouse events from reaching ETS2 while interacting with ImGui
            if (uMsg == WM_MOUSEMOVE || uMsg == WM_LBUTTONDOWN || uMsg == WM_LBUTTONUP ||
                uMsg == WM_LBUTTONDBLCLK || uMsg == WM_RBUTTONDOWN || uMsg == WM_RBUTTONUP ||
                uMsg == WM_RBUTTONDBLCLK || uMsg == WM_MBUTTONDOWN || uMsg == WM_MBUTTONUP ||
                uMsg == WM_MBUTTONDBLCLK || uMsg == WM_MOUSEWHEEL || uMsg == WM_MOUSEHWHEEL) {
                return true;
            }
        } else {
            io.MouseDrawCursor = false;
        }

        // While Lobby, Chat, or any ImGui text input owns keyboard focus, swallow ALL
        // keyboard/IME messages from reaching ETS 2 so typing/pasting never leaks to the game!
        if (block_keyboard_to_game) {
            if (uMsg == WM_KEYDOWN || uMsg == WM_KEYUP || uMsg == WM_CHAR ||
                uMsg == WM_UNICHAR || uMsg == WM_DEADCHAR ||
                uMsg == WM_SYSKEYDOWN || uMsg == WM_SYSKEYUP || uMsg == WM_IME_CHAR) {
                return 0;
            }
            if (uMsg == WM_IME_STARTCOMPOSITION || uMsg == WM_IME_COMPOSITION ||
                uMsg == WM_IME_ENDCOMPOSITION || uMsg == WM_IME_NOTIFY ||
                uMsg == WM_IME_SETCONTEXT) {
                return DefWindowProc(hWnd, uMsg, wParam, lParam);
            }
        }
    }

    return g_original_wndproc ? CallWindowProc(g_original_wndproc, hWnd, uMsg, wParam, lParam) : DefWindowProc(hWnd, uMsg, wParam, lParam);
}

static void CreateRenderTarget(IDXGISwapChain* pSwapChain) {
    if (!pSwapChain || !g_d3d_device) {
        HookLog("CreateRenderTarget skipped: swapchain or g_d3d_device is null");
        return;
    }
    ID3D11Texture2D* pBackBuffer = nullptr;
    HRESULT hr = pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer));
    if (SUCCEEDED(hr) && pBackBuffer) {
        hr = g_d3d_device->CreateRenderTargetView(pBackBuffer, nullptr, &g_main_render_target);
        pBackBuffer->Release();
        if (FAILED(hr)) {
            HookLog("CreateRenderTargetView failed! hr: " + std::to_string(hr));
        } else {
            HookLog("CreateRenderTargetView succeeded.");
        }
    } else {
        HookLog("pSwapChain->GetBuffer(0) failed! hr: " + std::to_string(hr));
    }
}

static void CleanupRenderTarget() {
    if (g_d3d_context) {
        ID3D11RenderTargetView* nullViews[] = { nullptr };
        g_d3d_context->OMSetRenderTargets(1, nullViews, nullptr);
    }
    if (g_main_render_target) {
        g_main_render_target->Release();
        g_main_render_target = nullptr;
        HookLog("CleanupRenderTarget released g_main_render_target.");
    }
}

HRESULT __stdcall HookedResizeBuffers(IDXGISwapChain* pSwapChain, UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT NewFormat, UINT SwapChainFlags) {
    HookLog("HookedResizeBuffers called: " + std::to_string(Width) + "x" + std::to_string(Height));
    CleanupRenderTarget();
    HRESULT hr = oResizeBuffers ? oResizeBuffers(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags) : E_FAIL;
    if (SUCCEEDED(hr)) {
        CreateRenderTarget(pSwapChain);
    }
    return hr;
}

static double g_session_distance_km = 0.0;
static auto g_last_calc_time = std::chrono::steady_clock::now();
static auto g_last_save_time = std::chrono::steady_clock::now();
static double g_prev_pos_x = 0.0;
static double g_prev_pos_z = 0.0;
static bool g_has_prev_pos = false;

static void UpdateSessionDistance(const VehicleTelemetryData& tel) {
    auto now = std::chrono::steady_clock::now();
    double dt = std::chrono::duration<double>(now - g_last_calc_time).count();
    g_last_calc_time = now;

    bool is_moving = false;

    if (tel.connected && !tel.game_paused && tel.in_game) {
        float abs_speed = std::abs(tel.speed_kph);
        if (abs_speed > 1.0f && dt > 0.0 && dt < 1.0) {
            double delta_km = (abs_speed / 3600.0) * dt;
            if (delta_km > 0.0 && delta_km < 0.1) {
                g_session_distance_km += delta_km;
                is_moving = true;
            }
        }

        // Secondary distance accumulation via spatial position delta
        if (g_has_prev_pos) {
            double dx = tel.pos_x - g_prev_pos_x;
            double dz = tel.pos_z - g_prev_pos_z;
            double dist_m = std::sqrt(dx * dx + dz * dz);
            // Ignore camera teleports or respawns (>150m in a single frame)
            if (dist_m > 0.1 && dist_m < 150.0) {
                if (!is_moving && dist_m > 0.5) {
                    g_session_distance_km += (dist_m / 1000.0);
                    is_moving = true;
                }
            }
        }
        g_prev_pos_x = tel.pos_x;
        g_prev_pos_z = tel.pos_z;
        g_has_prev_pos = true;
    }

    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - g_last_save_time).count() >= 1000) {
        g_last_save_time = now;
        char appData[MAX_PATH] = { 0 };
        std::vector<std::string> session_paths;
        if (GetEnvironmentVariableA("APPDATA", appData, sizeof(appData)) > 0) {
            std::string dir1 = std::string(appData) + "\\truckroad-launcher";
            CreateDirectoryA(dir1.c_str(), NULL);
            session_paths.push_back(dir1 + "\\live_session.json");

            std::string dir2 = std::string(appData) + "\\truckroadmp-launcher";
            CreateDirectoryA(dir2.c_str(), NULL);
            session_paths.push_back(dir2 + "\\live_session.json");
        }
        session_paths.push_back("live_session.json");

        for (const auto& sp : session_paths) {
            std::ofstream ofs(sp, std::ios::trunc);
            if (ofs.is_open()) {
                ofs << "{\n"
                    << "  \"sessionDistanceKm\": " << g_session_distance_km << ",\n"
                    << "  \"speedKph\": " << tel.speed_kph << ",\n"
                    << "  \"isMoving\": " << (is_moving ? "true" : "false") << ",\n"
                    << "  \"connected\": " << (tel.connected ? "true" : "false") << "\n"
                    << "}\n";
            }
        }
    }
}

HRESULT __stdcall HookedPresent(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags) {
    // 0. DXGI_PRESENT_TEST (0x00000001): query test only.
    // DXGI specification mandates SyncInterval == 0, and no frame should be presented or modified.
    if (Flags & 0x00000001 /* DXGI_PRESENT_TEST */) {
        return oPresent ? oPresent(pSwapChain, 0, Flags) : S_OK;
    }

    if (!g_initialized) {
        if (SUCCEEDED(pSwapChain->GetDevice(IID_PPV_ARGS(&g_d3d_device)))) {
            g_d3d_device->GetImmediateContext(&g_d3d_context);

            // The swap chain description MUST be value initialised and the HRESULT has to be
            // checked: an uninitialised `sd` would give us a garbage OutputWindow and the
            // following SetWindowLongPtr / PostMessage calls would silently target a random
            // window handle.
            DXGI_SWAP_CHAIN_DESC sd{};
            HRESULT descHr = pSwapChain->GetDesc(&sd);
            if (FAILED(descHr) || sd.OutputWindow == nullptr) {
                HookLog("DirectXHook: GetDesc failed (HRESULT 0x" + std::to_string(descHr) +
                        ") or no output window - aborting initialisation.");
                if (g_d3d_context) { g_d3d_context->Release(); g_d3d_context = nullptr; }
                if (g_d3d_device) { g_d3d_device->Release(); g_d3d_device = nullptr; }
                return oPresent ? oPresent(pSwapChain, SyncInterval, Flags) : E_FAIL;
            }

            HWND prevHwnd = g_hwnd;
            g_hwnd = sd.OutputWindow;

            // If the game re-created its window we have to detach the hook from the OLD
            // window first, otherwise that window would keep calling into this DLL.
            if (prevHwnd && prevHwnd != g_hwnd && g_original_wndproc) {
                SetWindowLongPtr(prevHwnd, GWLP_WNDPROC, (LONG_PTR)g_original_wndproc);
            }

            CreateRenderTarget(pSwapChain);

            if (!g_imgui_context_created) {
                // ONE TIME: the ImGui context, the Win32/DX11 backends and the overlay
                // (fonts, theme) are created exactly once for the lifetime of the DLL.
                ImGui::CreateContext();
                g_imgui_context_created = true;
                g_gui.initialize();
                RemoteVehicleManager::get().initialize();

                ImGui_ImplWin32_Init(g_hwnd);
                ImGui_ImplDX11_Init(g_d3d_device, g_d3d_context);
                g_gui.on_dx11_device_init(g_d3d_device);
            } else {
                // DEVICE RECOVERY: the ImGui context and the overlay (fonts, theme) stay
                // alive - only the renderer backend has to be re-bound to the NEW device.
                // ImGui_ImplDX11_CreateDeviceObjects() takes no arguments and always works
                // on the device that was passed to ImGui_ImplDX11_Init(), so the backend
                // itself has to be re-initialised; it re-creates its device objects and the
                // font texture internally.
                ImGui_ImplDX11_Shutdown();
                if (!ImGui_ImplDX11_Init(g_d3d_device, g_d3d_context)) {
                    HookLog("DirectXHook: ImGui_ImplDX11_Init failed after device recovery.");
                } else {
                    g_gui.on_dx11_device_init(g_d3d_device);
                }
            }

            // Capture the game's window procedure ONLY when it is not our own hook.
            // After a device removal the window already points to HookedWndProc - storing
            // that as the "original" procedure would create an infinite recursion.
            WNDPROC currentProc = (WNDPROC)GetWindowLongPtr(g_hwnd, GWLP_WNDPROC);
            if (currentProc != HookedWndProc) {
                g_original_wndproc = currentProc;
                if (SetWindowLongPtr(g_hwnd, GWLP_WNDPROC, (LONG_PTR)HookedWndProc) == 0) {
                    HookLog("DirectXHook: SetWindowLongPtr(GWLP_WNDPROC) failed, error " +
                            std::to_string(GetLastError()));
                }
            }

            // Read authenticated session data from launcher shared memory, or explicit
            // environment variable override (manual CLI / bot testing).
            std::string serverHost = "olivia.hidencloud.com";
            uint16_t serverPort = 24699;
            std::string playerName = "Trucker_01";
            uint64_t steamId = 76561198000000000ULL;
            std::string sessionTicket = "";
            std::string sharedLang = "";

            // If TRMP_AUTH_TICKET is explicitly present in the game's environment
            // (normal launcher launches NEVER set it for security), honor the explicit
            // environment override so CLI/bot tests are not overwritten by a background
            // launcher's shared memory belonging to another account.
            char envTicketBuf[256] = { 0 };
            const bool hasExplicitEnvTicket =
                (GetEnvironmentVariableA("TRMP_AUTH_TICKET", envTicketBuf, sizeof(envTicketBuf)) > 0 &&
                 envTicketBuf[0] != '\0');

            if (hasExplicitEnvTicket) {
                char buf[256];
                if (GetEnvironmentVariableA("TRMP_AUTH_USER", buf, sizeof(buf)) > 0) playerName = buf;
                if (GetEnvironmentVariableA("TRMP_SERVER_HOST", buf, sizeof(buf)) > 0) serverHost = buf;
                if (GetEnvironmentVariableA("TRMP_SERVER_PORT", buf, sizeof(buf)) > 0) serverPort = static_cast<uint16_t>(std::atoi(buf));
                if (GetEnvironmentVariableA("TRMP_STEAM_ID", buf, sizeof(buf)) > 0) steamId = std::strtoull(buf, nullptr, 10);
                sessionTicket = envTicketBuf;
            } else {
                // First try live shared memory (picks up any ticket refreshed while DX11 initialized).
                CapturedEarlySession live{};
                HANDLE hMap = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, TRMP_SHARED_MEM_NAME);
                if (!hMap) hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, TRMP_SHARED_MEM_NAME);
                if (!hMap) hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, TRMP_LAUNCH_CONFIG_MEM_NAME);
                if (hMap) {
                    ReadSharedSessionView(hMap, true, live);
                    CloseHandle(hMap);
                }

                // Merge with the early snapshot pinned at DllMain/MainThread attach time (t=0ms)
                // so a closed launcher or helper exit before the first DX11 Present can never lose the ticket.
                CapturedEarlySession early{};
                {
                    std::lock_guard<std::mutex> lock(g_early_session_mutex);
                    early = g_early_session;
                }

                auto apply_session = [&](const CapturedEarlySession& src) {
                    if (!src.valid) return;
                    if (!src.username.empty()) playerName = src.username;
                    if (!src.server_host.empty()) serverHost = src.server_host;
                    if (src.server_port > 0) serverPort = src.server_port;
                    if (src.steam_id != 0) steamId = src.steam_id;
                    if (!src.session_ticket.empty()) sessionTicket = src.session_ticket;
                    if (!src.language.empty()) sharedLang = src.language;
                };

                // Apply early snapshot first, then overlay live values so fresher tickets win.
                apply_session(early);
                apply_session(live);

                if (!live.valid && !early.valid) {
                    char buf[256];
                    if (GetEnvironmentVariableA("TRMP_AUTH_USER", buf, sizeof(buf)) > 0) playerName = buf;
                    if (GetEnvironmentVariableA("TRMP_SERVER_HOST", buf, sizeof(buf)) > 0) serverHost = buf;
                    if (GetEnvironmentVariableA("TRMP_SERVER_PORT", buf, sizeof(buf)) > 0) serverPort = static_cast<uint16_t>(std::atoi(buf));
                    if (GetEnvironmentVariableA("TRMP_STEAM_ID", buf, sizeof(buf)) > 0) steamId = std::strtoull(buf, nullptr, 10);
                }
            }

            // Read language preference from environment, SharedMem v3, or launcher config
            std::string lang = "tr";
            char langBuf[32] = { 0 };
            if (GetEnvironmentVariableA("TRMP_LANG", langBuf, sizeof(langBuf)) > 0 && langBuf[0] != '\0') {
                lang = langBuf;
            } else if (!sharedLang.empty()) {
                lang = sharedLang;
            } else {
                char appData[MAX_PATH] = { 0 };
                if (GetEnvironmentVariableA("APPDATA", appData, sizeof(appData)) > 0) {
                    std::string cfgPath = std::string(appData) + "\\truckroad-launcher\\truckroad_config.json";
                    std::ifstream ifs(cfgPath);
                    if (ifs.is_open()) {
                        std::string line;
                        while (std::getline(ifs, line)) {
                            if (line.find("\"language\"") != std::string::npos) {
                                if (line.find("\"en\"") != std::string::npos) {
                                    lang = "en";
                                } else if (line.find("\"tr\"") != std::string::npos) {
                                    lang = "tr";
                                }
                                break;
                            }
                        }
                    }
                }
            }
            g_gui.set_language(lang);

            HookLog("Session info (Lobby-First v3): PlayerName=" + playerName + ", SteamID=" + std::to_string(steamId) + ", InitialTarget=" + serverHost + ":" + std::to_string(serverPort) + ", Language=" + lang);
            g_gui.set_driver_name(playerName);
            g_gui.set_player_identity(playerName, steamId);
            g_gui.set_server_target(serverHost, serverPort);
            g_gui.set_telemetry_reader(&g_telemetry_reader);

            // Configure identity without blind auto-connecting on startup;
            // the player selects their server inside the fullscreen TruckRoadMP Lobby.
            g_net_client.set_player_identity(playerName, steamId);
            VoiceEngine::get().initialize(&g_net_client);
            HookLog("Lobby-first startup complete: waiting for user server selection in TruckRoadMP Lobby.");

            // Resolve the engine level entry points that the real 3D vehicle layer
            // needs. The probe only locates them (and reports them into the client
            // log) - it never calls them, so a game update can never crash the mod.
            EngineProbe::get().scan();
            HookLog(std::string("Engine probe: ") +
                    std::to_string(EngineProbe::get().bindings().found_count) + "/" +
                    std::to_string(EngineProbe::get().bindings().total_count) +
                    " entry points resolved");

            NativeActorRuntime::get().initialize();
            HookLog(std::string("Native 3D runtime: ") +
                    NativeActorRuntime::get().get_status_summary());

            ncz::LocalGhostNczHub::get().ensure_initialized(GetNczZoneCandidatePaths());
            HookLog(std::string("NCZ registry initialized: ") +
                    std::to_string(ncz::LocalGhostNczHub::get().zone_count()) + " zones (" +
                    (ncz::LocalGhostNczHub::get().is_using_fallback() ? "built-in EU fallback" : "ncz_zones.txt") + ")");

            g_initialized = true;
            HookLog("DirectXHook HookedPresent initialized successfully for: " + playerName);
        } else {
            return oPresent ? oPresent(pSwapChain, SyncInterval, Flags) : E_FAIL;
        }
    }

    if (!g_main_render_target) {
        CreateRenderTarget(pSwapChain);
    }

    // 0. Execute the console commands that were queued by the network thread.
    //    The game's console engine is NOT thread safe, so every console command has to be
    //    issued from the game's main/render thread - the Present hook runs on that thread.
    //
    //    Road events and detours are disabled once at startup: they are random
    //    game events and would differ between the clients, which breaks the
    //    "identical world" synchronisation.
    //
    //    The server-authoritative speed limit is applied to the ENGINE itself
    //    through the game's own configuration variables:
    //      g_truck_speed_limit  -> the limit value in km/h
    //      g_use_speed_limiter -> 1 = the limiter is active
    //      g_hud_speed_limit   -> the limit sign is shown in the HUD
    //    With those the physics refuses to go faster than the limit, so the
    //    limit is a real restriction and not only a network side rule.
    {
        static bool s_world_cvars_applied = false;
        if (!s_world_cvars_applied) {
            s_world_cvars_applied = true;
            ConsoleCommand::get().initialize();
            ConsoleCommand::get().enqueue("uset g_time_zones \"0\"");
            ConsoleCommand::get().enqueue("uset g_bad_weather_factor \"0.0\"");
            ConsoleCommand::get().enqueue("uset g_road_events \"0.0\"");
            ConsoleCommand::get().enqueue("uset g_detours \"0.0\"");

            char limit_buf[64];
            snprintf(limit_buf, sizeof(limit_buf), "uset g_truck_speed_limit \"%.0f\"",
                     TRUCKROAD_SPEED_LIMIT_KPH);
            ConsoleCommand::get().enqueue(limit_buf);
            ConsoleCommand::get().enqueue("uset g_use_speed_limiter \"1\"");
            ConsoleCommand::get().enqueue("uset g_hud_speed_limit \"1\"");
            HookLog(std::string("World sync + speed limiter applied to the game engine: ") + limit_buf +
                    " + uset g_use_speed_limiter 1 + g_time_zones 0");
        }
    }
    // ── Hız sınırı & Dünya Kilidi: SUNUCU KARARININ MOTORA UYGULANMASI ────
    //
    // Sınır sunucudan gelir (ServerNotice/SpeedLimit). Bağlantı yoksa
    // varsayılan 130 kullanılır. Sınır ve deterministik dünya cvar'ları
    // (g_time_zones=0, g_road_events=0.0, g_detours=0.0) PERİYODİK olarak
    // yeniden uygulanır: oyun içinden ya da profil yüklemesiyle değiştirilseler
    // bile sunucu otoritesi korunur.
    {
        static auto last_speed_limit_apply = std::chrono::steady_clock::now();
        const auto limit_now = std::chrono::steady_clock::now();
        if (limit_now - last_speed_limit_apply >= std::chrono::seconds(30)) {
            last_speed_limit_apply = limit_now;
            const int limit_kph = g_net_client.is_connected()
                ? g_net_client.get_server_speed_limit_kph()
                : static_cast<int>(TRUCKROAD_SPEED_LIMIT_KPH);
            char limit_buf[64];
            snprintf(limit_buf, sizeof(limit_buf), "uset g_truck_speed_limit \"%d\"", limit_kph);
            ConsoleCommand::get().enqueue(limit_buf);
            ConsoleCommand::get().enqueue("uset g_use_speed_limiter \"1\"");
            ConsoleCommand::get().enqueue("uset g_hud_speed_limit \"1\"");
            ConsoleCommand::get().enqueue("uset g_time_zones \"0\"");
            ConsoleCommand::get().enqueue("uset g_road_events \"0.0\"");
            ConsoleCommand::get().enqueue("uset g_detours \"0.0\"");
            HookLog(std::string("Hiz siniri + dunya kilidi yeniden uygulandi: ") + limit_buf +
                    " + uset g_use_speed_limiter 1 + g_time_zones 0");
        }
    }

    ConsoleCommand::get().process_pending();
    // The cheat commands (the vehicle definition export) are executed on the
    // same thread - the game's command handlers may only be called there.
    CheatCommand::get().process_pending();

    // 1. Read game telemetry & position (and apply any authoritative server rollback)
    g_telemetry_reader.update(g_telemetry_data);

    // 1b. Vehicle customization synchronization.
    //     The active truck and trailer are exported by the game itself
    //     ("cheat export_truck" / "cheat export_trailer") and the resulting
    //     definition paths are sent to the server. They are applied on the
    //     receiving side without any DLC ownership check, so DLC trucks and
    //     trailers (Krone, Schwarzmueller, tuning packs, ...) appear in their
    //     original shape on every client.
    {
        static uint64_t last_customization_send = 0;
        static uint32_t last_customization_hash = 0;

        VehicleCustomizationSync& customization = VehicleCustomizationSync::get();
        customization.request_export();

        uint64_t now_tick = GetTickCount64();
        if (g_net_client.is_connected() && (now_tick - last_customization_send) > 5000) {
            last_customization_send = now_tick;
            std::string blob = customization.build_local_blob(g_telemetry_data);
            if (!blob.empty()) {
                uint32_t hash = VehicleCustomizationSync::hash_blob(blob);
                if (hash != last_customization_hash) {
                    last_customization_hash = hash;
                    auto chunks = VehicleCustomizationSync::build_chunks(blob, g_net_client.get_local_player_id());
                    g_net_client.send_vehicle_customization(chunks);
                }
            }
        }

        // 1c. Vehicle definition transfer.
        //     The game exports the active truck and trailer with "cheat export_truck"
        //     and "cheat export_trailer". The resulting .sii files contain EVERY
        //     selected modification and are transferred to the other clients, so the
        //     engine can recreate the remote vehicle in its original shape (DLC or
        //     not - the definition paths are used as they are).
        {
            static uint64_t last_definition_send = 0;
            static uint64_t last_periodic_rebroadcast = 0;
            static size_t last_definition_bytes = 0;

            uint64_t def_tick = GetTickCount64();
            if (g_net_client.is_connected() && (def_tick - last_definition_send) > 5000) {
                last_definition_send = def_tick;

                std::string truck_def = VehicleCustomizationSync::read_exported_definition(
                    VEHICLE_DEFINITION_STREAM_TRUCK);
                std::string trailer_def = VehicleCustomizationSync::read_exported_definition(
                    VEHICLE_DEFINITION_STREAM_TRAILER);

                size_t total = truck_def.size() + trailer_def.size();
                const bool periodic_due = (def_tick - last_periodic_rebroadcast) > 20000;
                if (total > 0 && (total != last_definition_bytes || periodic_due)) {
                    last_definition_bytes = total;
                    last_periodic_rebroadcast = def_tick;
                    if (!truck_def.empty()) {
                        auto chunks = VehicleCustomizationSync::build_definition_chunks(
                            truck_def, VEHICLE_DEFINITION_STREAM_TRUCK, g_net_client.get_local_player_id());
                        g_net_client.send_vehicle_definition(chunks);
                    }
                    if (!trailer_def.empty()) {
                        auto chunks = VehicleCustomizationSync::build_definition_chunks(
                            trailer_def, VEHICLE_DEFINITION_STREAM_TRAILER, g_net_client.get_local_player_id());
                        g_net_client.send_vehicle_definition(chunks);
                    }
                }
            }
        }
    }

    // The TAB overlay belongs to a running game session. It is closed again when the
    // game leaves the world (main menu, loading screen). A paused game (garage, ESC
    // menu) keeps the menu open - the player needs it there.
    if (g_gui.is_tab_open() && !g_telemetry_data.in_game) {
        g_gui.set_tab_open(false);
        g_gui.close_all_modals();
        g_gui.set_world_map_open(false);
        g_gui.set_cursor_mode(false);
        g_gui.set_mouse_input_active(false);
        ImGui::GetIO().MouseDrawCursor = false;
        ImGui::GetIO().WantCaptureMouse = false;
        ClipCursor(nullptr);
        while (ShowCursor(FALSE) >= 0);
        HookLog("[UI] TAB menu closed: the game session ended.");
    }

    // ------------------------------------------------------------------
    // Automatic switch to the cabin (interior) camera when the driving
    // session starts.
    //
    // ETS2 binds the individual camera views to the number keys
    // (controls.sii: "mix cam1 `keyboard.key1?0`" ... "mix cam8
    // `keyboard.key8?0`") and the camera cycle to "camcycle". The previous
    // implementation pressed the key "1" sixteen times, which only selected
    // camera slot 1 again and again - the camera therefore never changed.
    //
    // Now the configured slot (1..8) is pressed exactly once, 1.5 s after the
    // session started, so the world and the camera system are fully loaded.
    // The slot can be changed in the mod settings (TAB -> Ayarlar).
    // ------------------------------------------------------------------
    static bool s_has_entered_session = false;
    static bool s_cam_key_is_down = false;
    static int  s_cam_slot_pressed = -1;
    static auto s_cam_key_down_time = std::chrono::steady_clock::now();
    static auto s_session_start_time = std::chrono::steady_clock::now();

    bool is_in_game_world = g_telemetry_data.in_game &&
                            (std::abs(g_telemetry_data.pos_x) > 0.1 || std::abs(g_telemetry_data.pos_z) > 0.1);

    if (!is_in_game_world) {
        s_has_entered_session = false;
        s_cam_slot_pressed = -1;
        ncz::LocalGhostNczHub::get().reset();
    } else if (!g_telemetry_data.game_paused && !s_has_entered_session) {
        s_has_entered_session = true;
        s_session_start_time = std::chrono::steady_clock::now();
        s_cam_slot_pressed = -1;
        ncz::LocalGhostNczHub::get().on_enter_session(s_session_start_time);
        HookLog("Entered active drive mode: cabin camera switch scheduled (10s Spawn Ghost Mode active).");

        // The engine reads the speed limiter and profile-scoped world cvars when
        // entering the driving world; re-apply them cleanly and reset live weather/time
        // state so the next server packet applies inside the loaded world.
        {
            const int limit_kph = g_net_client.is_connected()
                ? g_net_client.get_server_speed_limit_kph()
                : static_cast<int>(TRUCKROAD_SPEED_LIMIT_KPH);
            char limit_buf[64];
            snprintf(limit_buf, sizeof(limit_buf), "uset g_truck_speed_limit \"%d\"", limit_kph);
            ConsoleCommand::get().enqueue(limit_buf);
            ConsoleCommand::get().enqueue("uset g_use_speed_limiter \"1\"");
            ConsoleCommand::get().enqueue("uset g_hud_speed_limit \"1\"");
            ConsoleCommand::get().enqueue("uset g_time_zones \"0\"");
            ConsoleCommand::get().enqueue("uset g_road_events \"0.0\"");
            ConsoleCommand::get().enqueue("uset g_detours \"0.0\"");
            SiiInjector::get().on_enter_drive_session();
            WorldEventsManager::get().on_enter_drive_session();
            HookLog(std::string("Speed limiter + world lock re-applied for the new session: ") + limit_buf);
        }
    }

    // Release the camera key after 75 ms so ETS2 DirectInput8 / RawInput
    // registers a complete key press.
    if (s_cam_key_is_down) {
        auto now_cam = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now_cam - s_cam_key_down_time).count() >= 75) {
            s_cam_key_is_down = false;
            if (s_cam_slot_pressed >= 1 && s_cam_slot_pressed <= 8) {
                const WORD vk = static_cast<WORD>('0' + s_cam_slot_pressed);
                const WORD scan = static_cast<WORD>(0x02 + (s_cam_slot_pressed - 1));
                INPUT input_up = {};
                input_up.type = INPUT_KEYBOARD;
                input_up.ki.wVk = vk;
                input_up.ki.wScan = scan;
                input_up.ki.dwFlags = KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP;
                SendInput(1, &input_up, sizeof(INPUT));

                if (g_hwnd) {
                    PostMessage(g_hwnd, WM_KEYUP, vk, 0xC0020001);
                }
            }
        }
    }

    // Select the cabin camera slot once, 1.5 s after the session started.
    if (s_has_entered_session && s_cam_slot_pressed < 0 && !s_cam_key_is_down) {
        auto now_cam = std::chrono::steady_clock::now();
        const int slot = g_gui.get_camera_slot();
        if (slot >= 1 && slot <= 8 &&
            std::chrono::duration_cast<std::chrono::milliseconds>(now_cam - s_session_start_time).count() >= 1500) {
            s_cam_slot_pressed = slot;
            s_cam_key_is_down = true;
            s_cam_key_down_time = now_cam;

            const WORD vk = static_cast<WORD>('0' + slot);
            const WORD scan = static_cast<WORD>(0x02 + (slot - 1));
            INPUT input_down = {};
            input_down.type = INPUT_KEYBOARD;
            input_down.ki.wVk = vk;
            input_down.ki.wScan = scan;
            input_down.ki.dwFlags = KEYEVENTF_SCANCODE;
            SendInput(1, &input_down, sizeof(INPUT));

            if (g_hwnd) {
                PostMessage(g_hwnd, WM_KEYDOWN, vk, 0x00020001);
            }
            HookLog("Cabin camera: camera slot " + std::to_string(slot) + " selected.");
        }
    }

    // Evaluate local NCZ (spatial + telemetry) & SAT 2D vehicle overlap in BOTH
    // ImGui 3D fallback mode and Native 3D actor mode so Ghost Mode countdown,
    // [NCZ] badge, and overlap separation warnings are always live.
    {
        const auto now_ghost = std::chrono::steady_clock::now();
        ncz::TelemetryNczInput ncz_in{};
        ncz_in.in_game = is_in_game_world;
        ncz_in.game_paused = g_telemetry_data.game_paused;
        ncz_in.pos_x = g_telemetry_data.pos_x;
        ncz_in.pos_z = g_telemetry_data.pos_z;
        ncz_in.speed_kph = g_telemetry_data.speed_kph;
        ncz_in.local_scale = g_telemetry_data.local_scale;
        ncz_in.park_brake = g_telemetry_data.park_brake;
        ncz_in.electric_enabled = g_telemetry_data.electric_enabled;
        ncz_in.engine_enabled = g_telemetry_data.engine_enabled;
        ncz_in.special_ferry = g_telemetry_data.special_ferry;
        ncz_in.special_train = g_telemetry_data.special_train;
        ncz_in.special_refuel = g_telemetry_data.special_refuel;
        const bool garage_or_service_screen =
            is_in_game_world && g_telemetry_data.game_paused &&
            std::abs(g_telemetry_data.speed_kph) < 0.5f &&
            ConsoleCommand::get().is_available() &&
            !ConsoleCommand::get().is_world_ready_for_env();
        ncz_in.in_service_or_garage = g_telemetry_data.in_service_or_garage || garage_or_service_screen;
        ncz_in.server_in_ncz = (g_telemetry_data.flags & FLAG_IN_NCZ) != 0;

        int overlap_count = 0;
        if (is_in_game_world) {
            const auto remotes = RemoteVehicleManager::get().get_active_vehicles();
            std::vector<ncz::VehicleFootprint> footprints;
            footprints.reserve(remotes.size());
            for (const auto& rv : remotes) {
                if (!rv.spawned || rv.is_ai_traffic) continue;
                ncz::VehicleFootprint fp{};
                fp.pos_x = rv.pos_x;
                fp.pos_z = rv.pos_z;
                fp.heading_deg = rv.heading;
                fp.has_trailer = ((rv.flags & FLAG_TRAILER_ATTACHED) != 0) || rv.appearance.has_trailer;
                fp.is_ai_traffic = rv.is_ai_traffic;
                footprints.push_back(fp);
            }
            const bool local_has_trailer =
                ((g_telemetry_data.flags & FLAG_TRAILER_ATTACHED) != 0) || g_telemetry_data.trailer_measured;
            overlap_count = ncz::count_overlapping_vehicles_xz(
                g_telemetry_data.pos_x, g_telemetry_data.pos_z,
                g_telemetry_data.heading, local_has_trailer, footprints, 0.75);
            const int native_overlaps = NativeActorRuntime::get().overlapping_vehicle_count();
            if (native_overlaps > overlap_count) {
                overlap_count = native_overlaps;
            }
        }

        const ncz::LocalGhostNczStatus ghost_ncz =
            ncz::LocalGhostNczHub::get().update(now_ghost, ncz_in, overlap_count);
        if (ghost_ncz.in_ncz) {
            g_telemetry_data.flags |= FLAG_IN_NCZ;
        }
        if (ghost_ncz.in_ghost_mode) {
            g_telemetry_data.flags |= FLAG_GHOST_MODE;
        }
    }

    PlayerSyncPacket rb_pkt{};
    if (g_net_client.consume_pending_rollback(rb_pkt)) {
        g_telemetry_reader.apply_server_rollback(
            rb_pkt.pos_x, rb_pkt.pos_y, rb_pkt.pos_z,
            rb_pkt.heading, rb_pkt.speed_kph, &g_telemetry_data
        );
    }
    UpdateSessionDistance(g_telemetry_data);

    // 2. Transmit sync packet at 60 Hz (dynamic based on server tick rate, 16.6ms at 60Hz)
    // Strictly transmit sync ONLY when actively in-game and driving with valid world coordinates
    auto now = std::chrono::steady_clock::now();
    uint32_t interval_us = g_net_client.get_sync_interval_us();
    if (std::chrono::duration_cast<std::chrono::microseconds>(now - g_last_sync_time).count() >= interval_us) {
        g_last_sync_time = now;
        if (g_telemetry_data.in_game && !g_telemetry_data.game_paused &&
            (std::abs(g_telemetry_data.pos_x) > 0.001 || std::abs(g_telemetry_data.pos_z) > 0.001)) {
            g_net_client.send_sync(g_telemetry_data);
        }
    }

    // 2.5 Replicate & tick remote vehicle actors in Prism3D world space
    double dt = 1.0 / static_cast<double>(g_net_client.get_tick_rate());
    RemoteVehicleManager::get().on_engine_tick(dt);
    NativeActorRuntime::get().tick(dt, g_telemetry_data, g_net_client.is_connected());
    WorldEventsManager::get().tick(g_telemetry_data);

    // 3. Render ImGui Overlay
    if (g_d3d_context && g_main_render_target) {
        // Save ETS2's original render target and depth stencil view
        ID3D11RenderTargetView* prev_rtvs[1] = { nullptr };
        ID3D11DepthStencilView* prev_dsv = nullptr;
        g_d3d_context->OMGetRenderTargets(1, prev_rtvs, &prev_dsv);

        ImGuiIO& io = ImGui::GetIO();
        static bool s_last_cursor_active = false;
        bool cursor_active = UiOwnsMouse();

        if (cursor_active != s_last_cursor_active) {
            s_last_cursor_active = cursor_active;
            if (cursor_active) {
                ReleaseCapture();
                ClipCursor(nullptr);
                while (ShowCursor(TRUE) < 0);
                io.MouseDrawCursor = true;
                SyncCursorToSystem();
            } else {
                while (ShowCursor(FALSE) >= 0);
                io.MouseDrawCursor = false;
                ClipCursor(nullptr);
            }
        }

        if (cursor_active) {
            // Feed liberated cursor coordinates. The real system cursor is the
            // source of truth (the raw deltas only keep it smooth): the game
            // uses raw input, so the legacy mouse messages never arrive and an
            // accumulated position would drift away from the real cursor.
            SyncCursorToSystem();
            io.AddMousePosEvent(s_cursor_x, s_cursor_y);

            // Direct hardware mouse button polling
            io.AddMouseButtonEvent(0, (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
            // The right click that toggles the mouse mode must not open a context menu.
            bool rmb_is_toggle_click = (GetTickCount64() - s_last_mouse_toggle_tick) < 300;
            io.AddMouseButtonEvent(1, !rmb_is_toggle_click && (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);
            io.AddMouseButtonEvent(2, (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0);
        } else {
            io.MouseDrawCursor = false;
        }

        // Direct Hardware Hotkey Polling via GetAsyncKeyState
        // Guarantees TAB, T (Chat), Y (Global Chat), and ESC always trigger in-game,
        // completely immune to DirectInput8, RawInput (RIDEV_NOLEGACY), and Win32 message suppression!
        //
        // This channel shares the SAME release latch as the WndProc and RawInput channels.
        // GetAsyncKeyState stays "down" for the whole time the key is held, so the latch is
        // released only once the physical key comes back up - which prevents the polling
        // channel from re-triggering a hotkey that the WndProc channel already handled.
        HWND fg_hwnd = GetForegroundWindow();
        DWORD fg_pid = 0;
        if (fg_hwnd) GetWindowThreadProcessId(fg_hwnd, &fg_pid);
        bool is_ets2_foreground = (!fg_hwnd || fg_hwnd == g_hwnd || fg_pid == GetCurrentProcessId());

        if (is_ets2_foreground) {
            bool tab_down = (GetAsyncKeyState(VK_TAB) & 0x8000) != 0;
            bool t_down = (GetAsyncKeyState('T') & 0x8000) != 0;
            bool y_down = (GetAsyncKeyState('Y') & 0x8000) != 0;
            bool esc_down = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
            bool f12_down = (GetAsyncKeyState(VK_F12) & 0x8000) != 0;
            bool f10_down = (GetAsyncKeyState(VK_F10) & 0x8000) != 0;
            bool f3_down = (GetAsyncKeyState(VK_F3) & 0x8000) != 0;
            const bool f9_down = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
            const bool ctrl_down = ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0) ||
                                   ((GetAsyncKeyState(VK_LCONTROL) & 0x8000) != 0) ||
                                   ((GetAsyncKeyState(VK_RCONTROL) & 0x8000) != 0);

            if (UiOwnsKeyboard()) {
                // While Lobby, Chat, or ImGui text input owns the keyboard, NEVER trigger
                // in-game hotkeys (TAB, T, Y, F3, F9, F10, F12). Only allow ESC when no
                // text box is focused so ESC can clear focus inside InputText first.
                if (!tab_down) ReleaseHotkey(HK_TAB);
                if (!t_down)   ReleaseHotkey(HK_CHAT_LOCAL);
                if (!y_down)   ReleaseHotkey(HK_CHAT_GLOBAL);
                if (!f12_down) ReleaseHotkey(HK_F12);
                if (!f10_down) ReleaseHotkey(HK_F10);
                if (!f3_down)  ReleaseHotkey(HK_F3);
                if (!f9_down)  ReleaseHotkey(HK_F9);

                if (esc_down) {
                    if (!io.WantTextInput && PressHotkey(HK_ESCAPE)) {
                        TriggerEscapeClose();
                    }
                } else {
                    ReleaseHotkey(HK_ESCAPE);
                }
            } else {
                // 1. TAB Menu Toggle: Only the first press of the key may toggle the menu.
                if (tab_down) {
                    if (PressHotkey(HK_TAB)) {
                        TriggerTabToggle();
                    }
                } else {
                    ReleaseHotkey(HK_TAB);
                }

                // 2. Chat Toggle ('T' = Local CB Radio ch 0, 'Y' = Global ch 1)
                if (t_down) {
                    if (!g_gui.is_chat_open() && !g_gui.is_tab_open() && !g_gui.is_modal_open()) {
                        if (PressHotkey(HK_CHAT_LOCAL)) {
                            TriggerChatOpen(0);
                        }
                    }
                } else {
                    ReleaseHotkey(HK_CHAT_LOCAL);
                }
                if (y_down) {
                    if (!g_gui.is_chat_open() && !g_gui.is_tab_open() && !g_gui.is_modal_open()) {
                        if (PressHotkey(HK_CHAT_GLOBAL)) {
                            TriggerChatOpen(1);
                        }
                    }
                } else {
                    ReleaseHotkey(HK_CHAT_GLOBAL);
                }

                // 3. ESC: Closes TAB or Chat or any Modal
                if (esc_down) {
                    if (PressHotkey(HK_ESCAPE)) {
                        TriggerEscapeClose();
                    }
                } else {
                    ReleaseHotkey(HK_ESCAPE);
                }

                // 4. F12 Streamer Mode
                if (f12_down) {
                    if (PressHotkey(HK_F12)) {
                        TriggerStreamerToggle();
                    }
                } else {
                    ReleaseHotkey(HK_F12);
                }

                // 5. F10 Cinema Mode
                if (f10_down) {
                    if (PressHotkey(HK_F10)) {
                        TriggerCinemaToggle();
                    }
                } else {
                    ReleaseHotkey(HK_F10);
                }

                // 6. F3 GPS Mini-map State
                if (f3_down) {
                    if (PressHotkey(HK_F3)) {
                        TriggerF3Cycle();
                    }
                } else {
                    ReleaseHotkey(HK_F3);
                }

                // 7. F9 (without Ctrl): Reopen Lobby in Main Menu
                if (f9_down && !ctrl_down && !g_telemetry_data.in_game) {
                    if (PressHotkey(HK_F9)) {
                        TriggerLobbyReopen();
                    }
                } else if (!f9_down) {
                    ReleaseHotkey(HK_F9);
                }
            }
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        // While the mod owns the mouse or keyboard (including fullscreen Lobby), ImGui
        // MUST capture them so clicks, typing, Ctrl+V paste, and Enter work reliably.
        ImGui::GetIO().WantCaptureMouse = UiOwnsMouse();
        if (UiOwnsKeyboard()) {
            ImGui::GetIO().WantCaptureKeyboard = true;
        }

        g_gui.render(g_net_client, g_telemetry_data);

        // 3D uzak araç render'ı (tır kasası, tekerlekler, dorse, ışıklar).
        //
        // Çizim ImGui'nin ARKA PLAN çizim listesine eklenir, böylece isim etiketleri
        // ve HUD ile aynı geçişte, ETS2'nin kendi çizimi ÜZERİNE çizilir.
        // Araçlar uzakdan yakına sıralanır (painter's algorithm) ve kamera
        // arkasında kalanlar atlanır.
        if (ImGui::GetCurrentContext() && g_telemetry_data.in_game && !g_telemetry_data.game_paused) {
            ImDrawList* bg = ImGui::GetBackgroundDrawList();
            RemoteVehicleManager::get().render_vehicles(
                bg, g_telemetry_data, g_gui.get_camera_yaw_offset(),
                g_gui.get_missing_dlc_neutral() ? vrm::StandInStyle::Neutral
                                                : vrm::StandInStyle::LikeTheOriginal);
            WorldEventsManager::get().render_3d_events(
                bg, g_telemetry_data, g_gui.get_camera_yaw_offset());
        }

        ImGui::Render();

        g_d3d_context->OMSetRenderTargets(1, &g_main_render_target, nullptr);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

        // Restore ETS2's original render target and depth stencil view
        g_d3d_context->OMSetRenderTargets(1, prev_rtvs, prev_dsv);
        if (prev_rtvs[0]) prev_rtvs[0]->Release();
        if (prev_dsv) prev_dsv->Release();
    }

    // Software frame pacing when uncapped (SyncInterval == 0):
    // Limits frame presentation to ~144 FPS in menus / loading screens so GPU fans never spin uncontrollably,
    // without violating DirectX swapchain rules or breaking G-Sync / FreeSync / Tearing.
    if (SyncInterval == 0) {
        static auto s_last_frame = std::chrono::steady_clock::now();
        auto now_tp = std::chrono::steady_clock::now();
        auto elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(now_tp - s_last_frame).count();
        const int64_t target_frame_us = 6940; // ~144 FPS cap (6.94ms)
        if (elapsed_us < target_frame_us) {
            auto sleep_us = target_frame_us - elapsed_us;
            if (sleep_us > 1000) {
                std::this_thread::sleep_for(std::chrono::microseconds(sleep_us - 500));
            }
        }
        s_last_frame = std::chrono::steady_clock::now();
    }

    // Call original Present with the exact SyncInterval and Flags requested by ETS2.
    // Crucial: Passing SyncInterval != 0 when Flags has DXGI_PRESENT_ALLOW_TEARING (0x200) or test flags
    // causes DXGI_ERROR_INVALID_CALL (0x887A0001) and stalls the swapchain into a permanent black screen!
    HRESULT hr = oPresent ? oPresent(pSwapChain, SyncInterval, Flags) : E_FAIL;
    if (FAILED(hr)) {
        static uint32_t s_err_count = 0;
        if (s_err_count++ < 10) {
            std::stringstream ss;
            ss << "oPresent failed! HRESULT: 0x" << std::hex << hr << " Sync: " << SyncInterval << " Flags: 0x" << Flags;
            HookLog(ss.str());
        }
    }
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        HRESULT reason = g_d3d_device ? g_d3d_device->GetDeviceRemovedReason() : hr;
        HookLog("DirectX device removed/lost: 0x" + std::to_string(reason));
        g_gui.on_dx11_device_lost();
        CleanupRenderTarget();
        if (g_initialized && ImGui::GetCurrentContext()) {
            ImGui_ImplDX11_InvalidateDeviceObjects();
        }
        g_initialized = false;
    }
    return hr;
}

bool DirectXHook::install() {
    HookLog("DirectXHook::install() started");
    MH_STATUS mh_status = MH_Initialize();
    if (mh_status != MH_OK && mh_status != MH_ERROR_ALREADY_INITIALIZED) {
        HookLog(std::string("MH_Initialize failed with code: ") + std::to_string(mh_status));
        return false;
    }
    HookLog("MinHook initialized OK");

    // Create a dummy swapchain to locate the D3D11 Present method pointer
    WNDCLASSEX wc = { sizeof(WNDCLASSEX), CS_CLASSDC, DefWindowProc, 0L, 0L, GetModuleHandle(nullptr), nullptr, nullptr, nullptr, nullptr, "TruckRoadDummy", nullptr };
    RegisterClassEx(&wc);
    HWND dummyHwnd = CreateWindow("TruckRoadDummy", "Dummy", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);

    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1 };

    DXGI_SWAP_CHAIN_DESC scd{};
    scd.BufferCount = 1;
    scd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.OutputWindow = dummyHwnd;
    scd.SampleDesc.Count = 1;
    scd.Windowed = TRUE;
    scd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    IDXGISwapChain* dummySwapChain = nullptr;
    ID3D11Device* dummyDevice = nullptr;
    ID3D11DeviceContext* dummyContext = nullptr;

    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        featureLevels, 2, D3D11_SDK_VERSION, &scd,
        &dummySwapChain, &dummyDevice, &featureLevel, &dummyContext
    );

    if (FAILED(hr)) {
        HookLog(std::string("D3D11CreateDeviceAndSwapChain failed! HRESULT: ") + std::to_string(hr));
        DestroyWindow(dummyHwnd);
        UnregisterClass("TruckRoadDummy", wc.hInstance);
        return false;
    }
    HookLog("Dummy D3D11 swapchain created OK");

    void* presentAddress = Scanner::GetVTableFunction(dummySwapChain, 8);
    void* resizeBuffersAddress = Scanner::GetVTableFunction(dummySwapChain, 13);
    HookLog("Dynamic VTable resolution complete. Present=0x" + std::to_string(reinterpret_cast<uintptr_t>(presentAddress)) + 
            ", ResizeBuffers=0x" + std::to_string(reinterpret_cast<uintptr_t>(resizeBuffersAddress)));

    dummySwapChain->Release();
    dummyDevice->Release();
    dummyContext->Release();
    DestroyWindow(dummyHwnd);
    UnregisterClass("TruckRoadDummy", wc.hInstance);

    if (MH_CreateHook(presentAddress, (void*)&HookedPresent, reinterpret_cast<void**>(&oPresent)) != MH_OK) {
        HookLog("MH_CreateHook(Present) failed!");
        return false;
    }

    if (MH_CreateHook(resizeBuffersAddress, (void*)&HookedResizeBuffers, reinterpret_cast<void**>(&oResizeBuffers)) != MH_OK) {
        HookLog("MH_CreateHook(ResizeBuffers) failed!");
        return false;
    }

    // Hook GetRawInputData, SetCursorPos, ClipCursor, ShowCursor in user32.dll for camera lock & cursor freedom
    if (HMODULE hUser32 = GetModuleHandleA("user32.dll")) {
        if (void* pGetRawInputData = reinterpret_cast<void*>(GetProcAddress(hUser32, "GetRawInputData"))) {
            if (MH_CreateHook(pGetRawInputData, (void*)&HookedGetRawInputData, reinterpret_cast<void**>(&oGetRawInputData)) == MH_OK) {
                HookLog("MH_CreateHook(GetRawInputData) installed for camera lock & anti-teleport");
            }
        }
        if (void* pGetRawInputBuffer = reinterpret_cast<void*>(GetProcAddress(hUser32, "GetRawInputBuffer"))) {
            if (MH_CreateHook(pGetRawInputBuffer, (void*)&HookedGetRawInputBuffer, reinterpret_cast<void**>(&oGetRawInputBuffer)) == MH_OK) {
                HookLog("MH_CreateHook(GetRawInputBuffer) installed for bulk camera lock");
            }
        }
        if (void* pSetCursorPos = reinterpret_cast<void*>(GetProcAddress(hUser32, "SetCursorPos"))) {
            if (MH_CreateHook(pSetCursorPos, (void*)&HookedSetCursorPos, reinterpret_cast<void**>(&oSetCursorPos)) == MH_OK) {
                HookLog("MH_CreateHook(SetCursorPos) installed for cursor liberation");
            }
        }
        if (void* pClipCursor = reinterpret_cast<void*>(GetProcAddress(hUser32, "ClipCursor"))) {
            if (MH_CreateHook(pClipCursor, (void*)&HookedClipCursor, reinterpret_cast<void**>(&oClipCursor)) == MH_OK) {
                HookLog("MH_CreateHook(ClipCursor) installed for unclipped cursor");
            }
        }
        if (void* pShowCursor = reinterpret_cast<void*>(GetProcAddress(hUser32, "ShowCursor"))) {
            if (MH_CreateHook(pShowCursor, (void*)&HookedShowCursor, reinterpret_cast<void**>(&oShowCursor)) == MH_OK) {
                HookLog("MH_CreateHook(ShowCursor) installed for cursor visibility");
            }
        }
    }

    MH_STATUS en_stat = MH_EnableHook(MH_ALL_HOOKS);
    if (en_stat != MH_OK) {
        HookLog(std::string("MH_EnableHook failed! Code: ") + std::to_string(en_stat));
        return false;
    }
    HookLog("DirectX 11 Present hook ENABLED SUCCESSFUL!");

    return true;
}

// Restores the window procedure that was installed by the game. The procedure is stored in
// g_original_wndproc and is captured ONLY when the current procedure is not our own hook.
static void RestoreOriginalWndProc() {
    if (g_hwnd && g_original_wndproc) {
        if (SetWindowLongPtr(g_hwnd, GWLP_WNDPROC, (LONG_PTR)g_original_wndproc) == 0) {
            HookLog("DirectXHook: failed to restore the original window procedure, error " +
                    std::to_string(GetLastError()));
        }
    }
    g_original_wndproc = nullptr;
}

void DirectXHook::capture_initial_session() {
    std::lock_guard<std::mutex> lock(g_early_session_mutex);

    HANDLE hMap = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, TRMP_SHARED_MEM_NAME);
    bool writable = (hMap != nullptr);
    if (!hMap) {
        hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, TRMP_SHARED_MEM_NAME);
        writable = false;
    }
    if (!hMap) {
        hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, TRMP_LAUNCH_CONFIG_MEM_NAME);
        writable = false;
    }
    if (!hMap) {
        HookLog("Early SharedMem capture: mapping not found (err=" + std::to_string(GetLastError()) + ")");
        return;
    }

    CapturedEarlySession snap{};
    if (ReadSharedSessionView(hMap, writable, snap)) {
        g_early_session = snap;
        if (g_pinned_session_map) {
            CloseHandle(g_pinned_session_map);
        }
        // Keep the mapping handle open inside the game process so the kernel
        // preserves Local\TruckRoadMP_Session_SharedMem across launcher/helper exit.
        g_pinned_session_map = hMap;
        HookLog("Early SharedMem captured & pinned: PlayerName=" + snap.username +
                ", SteamID=" + std::to_string(snap.steam_id) +
                ", Target=" + snap.server_host + ":" + std::to_string(snap.server_port) +
                ", Ticket=" + (snap.session_ticket.empty() ? "NONE" : "RUST_SIGNED_TICKET"));
    } else {
        CloseHandle(hMap);
        HookLog("Early SharedMem capture: invalid magic or MapViewOfFile failed");
    }
}

void DirectXHook::uninstall() {
    // Stop the injector thread first: it must not install the hook while the teardown is
    // running. This is the FULL teardown and it joins threads - it therefore must never be
    // called from DllMain (the loader lock would be held while joining).
    TruckRoad::ClientJoinInjectorThread();
    ReleasePinnedSessionHandle();

    NativeActorRuntime::get().shutdown();
    VoiceEngine::get().shutdown();
    g_net_client.stop();

    // The window procedure MUST be restored unconditionally. It used to be guarded by
    // `g_initialized`, but that flag is cleared when the device is removed - after that
    // the game window would keep pointing into this DLL and the next mouse/keyboard
    // event would jump into freed memory once the DLL is unloaded.
    RestoreOriginalWndProc();

    g_gui.shutdown();

    if (g_imgui_context_created) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        g_imgui_context_created = false;
    }
    CleanupRenderTarget();
    g_initialized = false;

    MH_STATUS dis_stat = MH_DisableHook(MH_ALL_HOOKS);
    if (dis_stat != MH_OK && dis_stat != MH_ERROR_DISABLED) {
        HookLog(std::string("MH_DisableHook failed! Code: ") + std::to_string(dis_stat));
    }

    MH_STATUS uninit_stat = MH_Uninitialize();
    if (uninit_stat != MH_OK && uninit_stat != MH_ERROR_NOT_INITIALIZED) {
        HookLog(std::string("MH_Uninitialize failed! Code: ") + std::to_string(uninit_stat));
    }
}

void DirectXHook::detach_for_unload() {
    // This runs inside DllMain, i.e. while the LOADER LOCK is held. Only operations that
    // are safe under the loader lock are allowed here:
    //   * restoring a window procedure (a plain user32 call),
    //   * disabling/removing the MinHook hooks (they only restore the original bytes and
    //     free their own trampoline memory).
    // Joining the network thread, shutting down the voice engine or calling FreeLibrary
    // (ImGui_ImplWin32_Shutdown unloads the XInput DLL!) is NOT allowed here - it can
    // deadlock the process. That work lives in DirectXHook::uninstall().
    RestoreOriginalWndProc();

    MH_STATUS dis_stat = MH_DisableHook(MH_ALL_HOOKS);
    if (dis_stat != MH_OK && dis_stat != MH_ERROR_DISABLED) {
        HookLog(std::string("MH_DisableHook failed! Code: ") + std::to_string(dis_stat));
    }

    MH_STATUS uninit_stat = MH_Uninitialize();
    if (uninit_stat != MH_OK && uninit_stat != MH_ERROR_NOT_INITIALIZED) {
        HookLog(std::string("MH_Uninitialize failed! Code: ") + std::to_string(uninit_stat));
    }
}

HWND DirectXHook::get_game_hwnd() {
    return g_hwnd;
}

bool DirectXHook::is_ready() {
    return g_initialized.load();
}

} // namespace TruckRoad
