#pragma once

#include <winsock2.h>
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

namespace TruckRoad {

class DirectXHook {
public:
    /// Captures and pins the launcher's shared-memory session immediately upon DLL attach
    /// (before the game's DX11 pipeline takes 10-20 seconds to reach its first Present).
    static void capture_initial_session();

    static bool install();

    /// Full teardown: stops the network client (joins its worker thread), shuts the voice
    /// engine down, restores the original window procedure and destroys the ImGui context.
    /// MUST NOT be called from DllMain - joining a thread while the loader lock is held
    /// can deadlock the process. Call it before FreeLibrary().
    static void uninstall();

    /// Loader-lock safe minimum that has to run before the module is unmapped:
    /// the original window procedure is restored and the MinHook hooks are disabled.
    /// It neither joins threads nor frees any DLL (FreeLibrary is forbidden in DllMain).
    static void detach_for_unload();

    static HWND get_game_hwnd();
    static bool is_ready();
};

// Client lifecycle helpers - implemented in client/src/main.cpp.
void ClientRequestShutdown();
bool ClientIsShuttingDown();
void ClientJoinInjectorThread();

} // namespace TruckRoad
