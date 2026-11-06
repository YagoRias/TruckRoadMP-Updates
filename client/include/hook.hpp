#pragma once

#include <winsock2.h>
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

namespace TruckRoad {

class DirectXHook {
public:
    static bool install();
    static void uninstall();

    static HWND get_game_hwnd();
    static bool is_ready();
};

} // namespace TruckRoad
