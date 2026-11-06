#include "hook.hpp"

#include <windows.h>
#include <thread>
#include <chrono>
#include <fstream>
#include <string>
#include <vector>

static HMODULE g_module = nullptr;

static std::vector<std::string> GetClientLogPaths() {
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

static void LogClient(const std::string& msg) {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    char timeBuf[32] = { 0 };
    std::strftime(timeBuf, sizeof(timeBuf), "%Y-%m-%d %H:%M:%S", std::localtime(&tt));

    std::string formatted = "[" + std::string(timeBuf) + "] " + msg;

    for (const auto& p : GetClientLogPaths()) {
        try {
            std::ofstream ofs(p, std::ios::app);
            if (ofs.is_open()) {
                ofs << formatted << std::endl;
            }
        } catch (...) {}
    }
}

DWORD WINAPI MainThread(LPVOID lpParam) {
    LogClient("[Client] MainThread started in game process! PID: " + std::to_string(GetCurrentProcessId()));

    // Wait for the game's DirectX 11 pipeline to settle
    std::this_thread::sleep_for(std::chrono::milliseconds(2000));

    // Install DirectX 11 Present hook
    LogClient("[Client] Installing DirectX 11 hook...");
    bool ok = TruckRoad::DirectXHook::install();
    LogClient(std::string("[Client] DirectXHook::install result: ") + (ok ? "SUCCESS" : "FAILED"));

    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    switch (ul_reason_for_call) {
    case DLL_PROCESS_ATTACH:
        g_module = hModule;
        DisableThreadLibraryCalls(hModule);
        LogClient("[Client] DllMain: DLL_PROCESS_ATTACH - Module loaded successfully!");
        CreateThread(nullptr, 0, MainThread, hModule, 0, nullptr);
        break;

    case DLL_PROCESS_DETACH:
        LogClient("[Client] DllMain: DLL_PROCESS_DETACH - Unloading module");
        if (!lpReserved) {
            TruckRoad::DirectXHook::uninstall();
        }
        break;
    }
    return TRUE;
}
