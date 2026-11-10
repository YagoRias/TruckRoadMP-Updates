#include "hook.hpp"

#include <windows.h>
#include <thread>
#include <chrono>
#include <fstream>
#include <string>
#include <vector>
#include <iomanip>
#include <sstream>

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

static LONG WINAPI TruckRoadCrashHandler(EXCEPTION_POINTERS* pExceptionInfo) {
    if (!pExceptionInfo || !pExceptionInfo->ExceptionRecord) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    DWORD code = pExceptionInfo->ExceptionRecord->ExceptionCode;
    PVOID addr = pExceptionInfo->ExceptionRecord->ExceptionAddress;

    std::ostringstream ss;
    ss << "\n=======================================================\n";
    ss << "[TruckRoad Crash Guard] CRITICAL CRASH DETECTED IN PROCESS!\n";
    ss << "Exception Code: 0x" << std::hex << std::uppercase << code << "\n";
    ss << "Fault Address:  0x" << std::hex << (uintptr_t)addr << "\n";

    HMODULE hMod = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)addr, &hMod) && hMod) {
        char modPath[MAX_PATH] = { 0 };
        GetModuleFileNameA(hMod, modPath, sizeof(modPath));
        ss << "Faulting Module: " << modPath << "\n";
        ss << "Module Base:     0x" << std::hex << (uintptr_t)hMod << "\n";
        ss << "Relative Offset: 0x" << std::hex << ((uintptr_t)addr - (uintptr_t)hMod) << "\n";
    }

    if (pExceptionInfo->ContextRecord) {
#if defined(_M_X64) || defined(__x86_64__)
        ss << "Registers (x64):\n";
        ss << "  RAX: 0x" << std::hex << pExceptionInfo->ContextRecord->Rax;
        ss << "  RBX: 0x" << std::hex << pExceptionInfo->ContextRecord->Rbx << "\n";
        ss << "  RCX: 0x" << std::hex << pExceptionInfo->ContextRecord->Rcx;
        ss << "  RDX: 0x" << std::hex << pExceptionInfo->ContextRecord->Rdx << "\n";
        ss << "  RSI: 0x" << std::hex << pExceptionInfo->ContextRecord->Rsi;
        ss << "  RDI: 0x" << std::hex << pExceptionInfo->ContextRecord->Rdi << "\n";
        ss << "  RSP: 0x" << std::hex << pExceptionInfo->ContextRecord->Rsp;
        ss << "  RBP: 0x" << std::hex << pExceptionInfo->ContextRecord->Rbp << "\n";
        ss << "  RIP: 0x" << std::hex << pExceptionInfo->ContextRecord->Rip << "\n";
#endif
    }
    ss << "=======================================================\n";

    std::string report = ss.str();
    LogClient(report);

    try {
        std::ofstream cfs("trmp_crash.log", std::ios::app);
        if (cfs.is_open()) {
            cfs << report << std::endl;
        }
    } catch (...) {}

    return EXCEPTION_CONTINUE_SEARCH;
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

static HANDLE g_singleton_mutex = NULL;

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    switch (ul_reason_for_call) {
    case DLL_PROCESS_ATTACH: {
        char mutex_name[64];
        snprintf(mutex_name, sizeof(mutex_name), "TruckRoadClient_Singleton_PID_%lu", GetCurrentProcessId());
        g_singleton_mutex = CreateMutexA(NULL, TRUE, mutex_name);
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            LogClient("[Client] DllMain: Duplicate injection detected! Another instance is already running in PID " + std::to_string(GetCurrentProcessId()) + ". Aborting secondary instance.");
            if (g_singleton_mutex) {
                CloseHandle(g_singleton_mutex);
                g_singleton_mutex = NULL;
            }
            return TRUE;
        }

        g_module = hModule;
        DisableThreadLibraryCalls(hModule);
        SetUnhandledExceptionFilter(TruckRoadCrashHandler);
        LogClient("[Client] DllMain: DLL_PROCESS_ATTACH - Module loaded successfully (Crash Guard active)!");
        CreateThread(nullptr, 0, MainThread, hModule, 0, nullptr);
        break;
    }

    case DLL_PROCESS_DETACH:
        LogClient("[Client] DllMain: DLL_PROCESS_DETACH - Unloading module");
        if (g_singleton_mutex) {
            CloseHandle(g_singleton_mutex);
            g_singleton_mutex = NULL;
        }
        if (!lpReserved) {
            TruckRoad::DirectXHook::uninstall();
        }
        break;
    }
    return TRUE;
}
