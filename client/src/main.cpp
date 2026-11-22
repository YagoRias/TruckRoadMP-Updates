#include "hook.hpp"

#include <windows.h>
#include <thread>
#include <chrono>
#include <fstream>
#include <string>
#include <vector>
#include <iomanip>
#include <sstream>
#include <atomic>

static HMODULE g_module = nullptr;

// Set as soon as the module starts to unload. The injector thread checks it before it
// touches any code of this module - otherwise a thread that is still inside the 2 second
// startup sleep would resume inside an unmapped module when the DLL is unloaded.
static std::atomic<bool> g_shutting_down{false};

// Handle of the injector thread. The handle is kept so the thread can be joined on a
// safe path (never from DllMain - joining under the loader lock can deadlock).
static HANDLE g_injector_thread = NULL;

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
    // std::localtime returns a pointer to a SHARED static buffer -> it is not thread safe
    // and the timestamps of two threads interleave. localtime_s writes into a caller
    // owned buffer and is therefore safe to use from several threads at once.
    struct tm localTime = {};
    if (localtime_s(&localTime, &tt) == 0) {
        std::strftime(timeBuf, sizeof(timeBuf), "%Y-%m-%d %H:%M:%S", &localTime);
    }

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
        ss << "  RCX: 0x" << std::hex << pExceptionInfo->ContextRecord->Rcx << "\n";
        ss << "  RDX: 0x" << std::hex << pExceptionInfo->ContextRecord->Rdx << "\n";
        ss << "  RSI: 0x" << std::hex << pExceptionInfo->ContextRecord->Rsi << "\n";
        ss << "  RDI: 0x" << std::hex << pExceptionInfo->ContextRecord->Rdi << "\n";
        ss << "  RSP: 0x" << std::hex << pExceptionInfo->ContextRecord->Rsp << "\n";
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

// Client lifecycle helpers (implemented here, used by hook.cpp).

void TruckRoad::ClientRequestShutdown() {
    g_shutting_down.store(true);
}

bool TruckRoad::ClientIsShuttingDown() {
    return g_shutting_down.load();
}

void TruckRoad::ClientJoinInjectorThread() {
    if (!g_injector_thread) {
        return;
    }
    // Bounded wait: the injector thread checks the shutdown flag on every step, so it
    // terminates quickly. The timeout only exists so that a stuck thread can never block
    // the teardown forever.
    DWORD waitRes = WaitForSingleObject(g_injector_thread, 5000);
    if (waitRes != WAIT_OBJECT_0) {
        LogClient("[Client] Injector thread did not finish within 5s - continuing with the teardown.");
    } else {
        LogClient("[Client] Injector thread joined.");
    }
    CloseHandle(g_injector_thread);
    g_injector_thread = NULL;
}

DWORD WINAPI MainThread(LPVOID lpParam) {
    LogClient("[Client] MainThread started in game process! PID: " + std::to_string(GetCurrentProcessId()));

    // Capture & pin launcher shared-memory session IMMEDIATELY on startup while
    // both TruckRoadLauncher.exe and gamehelper.exe still hold the mapping open
    // (DX11 first Present can occur 15+ seconds later!).
    TruckRoad::DirectXHook::capture_initial_session();

    // Wait for the game's DirectX 11 pipeline to settle. The wait is split into small
    // slices so a shutdown request is noticed immediately - the DLL must not be resumed
    // into unmapped memory after it was unloaded.
    for (int i = 0; i < 20; ++i) {
        if (TruckRoad::ClientIsShuttingDown()) {
            LogClient("[Client] MainThread: shutdown requested during startup - aborting.");
            return 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    // Install DirectX 11 Present hook
    LogClient("[Client] Installing DirectX 11 hook...");
    if (TruckRoad::ClientIsShuttingDown()) {
        LogClient("[Client] MainThread: shutdown requested before hook installation - aborting.");
        return 0;
    }
    bool ok = TruckRoad::DirectXHook::install();
    LogClient(std::string("[Client] DirectXHook::install result: ") + (ok ? "SUCCESS" : "FAILED"));

    return 0;
}

static HANDLE g_singleton_mutex = NULL;

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    switch (ul_reason_for_call) {
    case DLL_PROCESS_ATTACH: {
        char mutex_name[64];
        snprintf(mutex_name, sizeof(mutex_name), "truckroad_Singleton_PID_%lu", GetCurrentProcessId());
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
        g_injector_thread = CreateThread(nullptr, 0, MainThread, hModule, 0, nullptr);
        if (!g_injector_thread) {
            LogClient("[Client] DllMain: Failed to create the injector thread.");
        }
        break;
    }

    case DLL_PROCESS_DETACH: {
        (void)lpReserved;

        // Tell the injector thread to stop. It checks the flag before every step that
        // touches the code of this module.
        TruckRoad::ClientRequestShutdown();

        LogClient("[Client] DllMain: DLL_PROCESS_DETACH - Unloading module");
        if (g_singleton_mutex) {
            CloseHandle(g_singleton_mutex);
            g_singleton_mutex = NULL;
        }

        // DllMain runs while the LOADER LOCK is held. Joining a thread here can deadlock
        // the process (the joined thread may need the very same lock to finish its CRT or
        // Winsock cleanup) and calling FreeLibrary from here is forbidden as well.
        // Therefore only the loader-lock safe minimum is done here: the window procedure
        // is restored and the hooks are disabled. The heavy teardown (stopping the network
        // thread, joining it, shutting down the ImGui backends) lives in
        // DirectXHook::uninstall() and has to be called BEFORE FreeLibrary() - never from
        // inside DllMain.
        TruckRoad::DirectXHook::detach_for_unload();
        break;
    }
    }
    return TRUE;
}
