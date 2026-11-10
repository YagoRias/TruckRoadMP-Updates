#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <shlwapi.h>
#include <iostream>
#include <fstream>
#include <string>
#include <vector>
#include <sstream>
#include <iomanip>
#include <chrono>

#include "../client/include/session_shared.hpp"

using namespace TruckRoad;

#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "psapi.lib")

struct LaunchConfig {
    std::wstring gameExe;
    std::wstring gameArgs;
    std::wstring dllPath;
    std::wstring mode = L"auto"; // auto, suspend, attach
    std::wstring username = L"Trucker_01";
    uint64_t steamId = 76561198000000000ULL;
    std::wstring sessionTicket = L"TRMP_DEV_TICKET";
    std::wstring serverHost = L"olivia.hidencloud.com";
    uint16_t serverPort = 24699;
    bool enableVacBypassWarn = false;
};

// Global log paths
static std::vector<std::wstring> GetHelperLogPaths() {
    std::vector<std::wstring> paths;
    paths.push_back(L"truckroad_gamehelper.log");

    wchar_t modPath[MAX_PATH];
    if (GetModuleFileNameW(NULL, modPath, MAX_PATH) > 0) {
        PathRemoveFileSpecW(modPath);
        paths.push_back(std::wstring(modPath) + L"\\truckroad_gamehelper.log");
        paths.push_back(std::wstring(modPath) + L"\\..\\truckroad_gamehelper.log");
    }

    wchar_t userProfile[MAX_PATH] = { 0 };
    if (GetEnvironmentVariableW(L"USERPROFILE", userProfile, MAX_PATH) > 0) {
        paths.push_back(std::wstring(userProfile) + L"\\Desktop\\truckroad_gamehelper.log");
    }

    wchar_t appData[MAX_PATH] = { 0 };
    if (GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH) > 0) {
        paths.push_back(std::wstring(appData) + L"\\truckroad-launcher\\gamehelper.log");
    }

    return paths;
}

void HelperLog(const std::wstring& msg) {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    char timeBuf[32] = { 0 };
    std::strftime(timeBuf, sizeof(timeBuf), "%Y-%m-%d %H:%M:%S", std::localtime(&tt));

    std::wstringstream wss;
    wss << L"[" << timeBuf << L"] " << msg;
    std::wstring line = wss.str();

    std::wcout << line << std::endl;

    for (const auto& p : GetHelperLogPaths()) {
        try {
            std::wofstream ofs(p.c_str(), std::ios::app);
            if (ofs.is_open()) {
                ofs << line << std::endl;
            }
        } catch (...) {}
    }
}

// Enable debug privileges for current process
bool EnableDebugPrivilege() {
    HANDLE hToken = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken)) {
        HelperLog(L"[Privilege] OpenProcessToken failed. Error: " + std::to_wstring(GetLastError()));
        return false;
    }

    LUID luid;
    if (!LookupPrivilegeValueW(NULL, SE_DEBUG_NAME, &luid)) {
        CloseHandle(hToken);
        HelperLog(L"[Privilege] LookupPrivilegeValueW failed. Error: " + std::to_wstring(GetLastError()));
        return false;
    }

    TOKEN_PRIVILEGES tp;
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;

    BOOL ok = AdjustTokenPrivileges(hToken, FALSE, &tp, sizeof(tp), NULL, NULL);
    DWORD err = GetLastError();
    CloseHandle(hToken);

    if (ok && err != ERROR_NOT_ALL_ASSIGNED) {
        HelperLog(L"[Privilege] SeDebugPrivilege enabled successfully.");
        return true;
    } else {
        HelperLog(L"[Privilege] AdjustTokenPrivileges warning. Error: " + std::to_wstring(err));
        return false;
    }
}

// Find process ID by executable name
DWORD FindProcessIdByName(const std::wstring& processName) {
    DWORD pid = 0;
    HANDLE hSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnapshot == INVALID_HANDLE_VALUE) return 0;

    PROCESSENTRY32W pe32;
    pe32.dwSize = sizeof(PROCESSENTRY32W);

    if (Process32FirstW(hSnapshot, &pe32)) {
        do {
            if (_wcsicmp(pe32.szExeFile, processName.c_str()) == 0) {
                pid = pe32.th32ProcessID;
                break;
            }
        } while (Process32NextW(hSnapshot, &pe32));
    }

    CloseHandle(hSnapshot);
    return pid;
}

// Auto-detect ETS2 executable from Steam Registry and libraryfolders.vdf
std::wstring AutoDetectEts2Path() {
    HelperLog(L"[Discovery] Auto-detecting Euro Truck Simulator 2 path...");

    // 1. Check known default locations
    std::vector<std::wstring> candidates = {
        L"D:\\Steam\\steamapps\\common\\Euro Truck Simulator 2\\bin\\win_x64\\eurotrucks2.exe",
        L"E:\\SteamLibrary\\steamapps\\common\\Euro Truck Simulator 2\\bin\\win_x64\\eurotrucks2.exe",
        L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Euro Truck Simulator 2\\bin\\win_x64\\eurotrucks2.exe",
        L"C:\\SteamLibrary\\steamapps\\common\\Euro Truck Simulator 2\\bin\\win_x64\\eurotrucks2.exe"
    };

    for (const auto& path : candidates) {
        if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
            HelperLog(L"[Discovery] Found ETS2 at standard location: " + path);
            return path;
        }
    }

    // 2. Query Steam registry path
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        wchar_t steamPath[MAX_PATH];
        DWORD bufSize = sizeof(steamPath);
        if (RegQueryValueExW(hKey, L"SteamPath", NULL, NULL, (LPBYTE)steamPath, &bufSize) == ERROR_SUCCESS) {
            std::wstring mainGame = std::wstring(steamPath) + L"\\steamapps\\common\\Euro Truck Simulator 2\\bin\\win_x64\\eurotrucks2.exe";
            if (GetFileAttributesW(mainGame.c_str()) != INVALID_FILE_ATTRIBUTES) {
                RegCloseKey(hKey);
                HelperLog(L"[Discovery] Found ETS2 via SteamPath registry: " + mainGame);
                return mainGame;
            }
        }
        RegCloseKey(hKey);
    }

    HelperLog(L"[Discovery Warning] Could not auto-detect ETS2 in default Steam libraries.");
    return L"";
}

// Auto-detect logged in Steam User Profile from Registry
void AutoDetectSteamProfile(std::wstring& outName, uint64_t& outSteamId) {
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        wchar_t lastUser[128] = { 0 };
        DWORD bufSize = sizeof(lastUser);
        if (RegQueryValueExW(hKey, L"LastGameNameUsed", NULL, NULL, (LPBYTE)lastUser, &bufSize) == ERROR_SUCCESS && lastUser[0] != L'\0') {
            outName = lastUser;
            HelperLog(L"[Steam Discovery] Detected Steam Persona Name: " + outName);
        }
        RegCloseKey(hKey);
    }

    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD activeUser = 0;
        DWORD bufSize = sizeof(activeUser);
        if (RegQueryValueExW(hKey, L"ActiveUser", NULL, NULL, (LPBYTE)&activeUser, &bufSize) == ERROR_SUCCESS && activeUser > 0) {
            outSteamId = 76561197960265728ULL + (uint64_t)activeUser;
            HelperLog(L"[Steam Discovery] Detected SteamID64: " + std::to_wstring(outSteamId));
        }
        RegCloseKey(hKey);
    }
}

// Find TruckRoadClient.dll path
std::wstring FindClientDllPath() {
    wchar_t exeDir[MAX_PATH];
    GetModuleFileNameW(NULL, exeDir, MAX_PATH);
    PathRemoveFileSpecW(exeDir);

    std::vector<std::wstring> dllCandidates = {
        std::wstring(exeDir) + L"\\TruckRoadClient.dll",
        std::wstring(exeDir) + L"\\bin\\TruckRoadClient.dll",
        std::wstring(exeDir) + L"\\..\\bin\\TruckRoadClient.dll",
        std::wstring(exeDir) + L"\\..\\client\\build\\bin\\TruckRoadClient.dll",
        L"D:\\TruckRoadMP\\bin\\TruckRoadClient.dll"
    };

    for (const auto& path : dllCandidates) {
        if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
            wchar_t fullPath[MAX_PATH];
            if (GetFullPathNameW(path.c_str(), MAX_PATH, fullPath, NULL) > 0) {
                HelperLog(L"[Discovery] Found TruckRoadClient.dll at: " + std::wstring(fullPath));
                return std::wstring(fullPath);
            }
        }
    }

    HelperLog(L"[Discovery Error] TruckRoadClient.dll not found in candidate paths!");
    return L"";
}

// Setup Shared Memory for session ticket transmission
HANDLE SetupSharedSession(const LaunchConfig& cfg) {
    HANDLE hMap = CreateFileMappingW(
        INVALID_HANDLE_VALUE,
        NULL,
        PAGE_READWRITE,
        0,
        sizeof(TruckRoadSharedSession),
        TRMP_SHARED_MEM_NAME
    );

    if (!hMap) {
        HelperLog(L"[SharedMem Error] CreateFileMappingW failed. Error: " + std::to_wstring(GetLastError()));
        return NULL;
    }

    auto* pData = (TruckRoadSharedSession*)MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(TruckRoadSharedSession));
    if (pData) {
        ZeroMemory(pData, sizeof(TruckRoadSharedSession));
        pData->magic = TRMP_MAGIC;
        pData->version = 2;
        pData->steam_id = cfg.steamId;
        pData->server_port = cfg.serverPort;
        pData->flags = 5; // active | rust_verified

        WideCharToMultiByte(CP_UTF8, 0, cfg.username.c_str(), -1, pData->username, sizeof(pData->username) - 1, NULL, NULL);
        WideCharToMultiByte(CP_UTF8, 0, cfg.sessionTicket.c_str(), -1, pData->session_ticket, sizeof(pData->session_ticket) - 1, NULL, NULL);
        WideCharToMultiByte(CP_UTF8, 0, cfg.serverHost.c_str(), -1, pData->server_host, sizeof(pData->server_host) - 1, NULL, NULL);

        // Also duplicate to Local\TruckRoadMP_LaunchConfig
        HANDLE hMapConfig = CreateFileMappingW(
            INVALID_HANDLE_VALUE,
            NULL,
            PAGE_READWRITE,
            0,
            sizeof(TruckRoadSharedSession),
            L"Local\\TruckRoadMP_LaunchConfig"
        );
        if (hMapConfig) {
            auto* pData2 = (TruckRoadSharedSession*)MapViewOfFile(hMapConfig, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(TruckRoadSharedSession));
            if (pData2) {
                CopyMemory(pData2, pData, sizeof(TruckRoadSharedSession));
                UnmapViewOfFile(pData2);
            }
        }

        UnmapViewOfFile(pData);
        HelperLog(L"[SharedMem] Shared memory session initialized successfully.");
    }
    return hMap;
}

// Inject DLL into target process handle via CreateRemoteThread(LoadLibraryW)
bool InjectDllIntoProcess(HANDLE hProcess, const std::wstring& dllPath) {
    if (!hProcess || dllPath.empty()) {
        HelperLog(L"[Injection Error] Invalid process handle or empty DLL path.");
        return false;
    }

    size_t pathBytes = (dllPath.length() + 1) * sizeof(wchar_t);
    LPVOID pRemoteMem = VirtualAllocEx(hProcess, NULL, pathBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!pRemoteMem) {
        HelperLog(L"[Injection Error] VirtualAllocEx failed. Error: " + std::to_wstring(GetLastError()));
        return false;
    }

    if (!WriteProcessMemory(hProcess, pRemoteMem, dllPath.c_str(), pathBytes, NULL)) {
        HelperLog(L"[Injection Error] WriteProcessMemory failed. Error: " + std::to_wstring(GetLastError()));
        VirtualFreeEx(hProcess, pRemoteMem, 0, MEM_RELEASE);
        return false;
    }

    HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
    LPTHREAD_START_ROUTINE pLoadLibraryW = (LPTHREAD_START_ROUTINE)GetProcAddress(hKernel32, "LoadLibraryW");
    if (!pLoadLibraryW) {
        HelperLog(L"[Injection Error] GetProcAddress(LoadLibraryW) failed.");
        VirtualFreeEx(hProcess, pRemoteMem, 0, MEM_RELEASE);
        return false;
    }

    HANDLE hThread = CreateRemoteThread(hProcess, NULL, 0, pLoadLibraryW, pRemoteMem, 0, NULL);
    if (!hThread) {
        HelperLog(L"[Injection Error] CreateRemoteThread failed. Error: " + std::to_wstring(GetLastError()));
        VirtualFreeEx(hProcess, pRemoteMem, 0, MEM_RELEASE);
        return false;
    }

    // Wait up to 8 seconds for LoadLibraryW to execute in target process
    DWORD waitRes = WaitForSingleObject(hThread, 8000);
    if (waitRes != WAIT_OBJECT_0) {
        HelperLog(L"[Injection Warning] Remote thread timed out or did not return cleanly.");
    }

    DWORD exitCode = 0;
    GetExitCodeThread(hThread, &exitCode);
    CloseHandle(hThread);
    VirtualFreeEx(hProcess, pRemoteMem, 0, MEM_RELEASE);

    if (exitCode == 0) {
        HelperLog(L"[Injection Error] LoadLibraryW returned NULL in target process! DLL rejected or missing dependencies.");
        return false;
    }

    std::wstringstream ss;
    ss << L"[Injection] LoadLibraryW succeeded in target! Remote HMODULE: 0x" << std::hex << exitCode;
    HelperLog(ss.str());
    return true;
}

void EnsureSteamAppId(const wchar_t* gameDir, uint32_t appId) {
    std::wstring txtPath = std::wstring(gameDir) + L"\\steam_appid.txt";
    if (GetFileAttributesW(txtPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        HANDLE hFile = CreateFileW(txtPath.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hFile != INVALID_HANDLE_VALUE) {
            std::string idStr = std::to_string(appId);
            DWORD written = 0;
            WriteFile(hFile, idStr.c_str(), (DWORD)idStr.length(), &written, NULL);
            CloseHandle(hFile);
            HelperLog(L"[AppID] Created steam_appid.txt: " + txtPath);
        }
    }
}

void DeployTelemetryPlugins(const wchar_t* gameDir) {
    std::wstring pluginsDir = std::wstring(gameDir) + L"\\plugins";
    if (!PathFileExistsW(pluginsDir.c_str())) {
        CreateDirectoryW(pluginsDir.c_str(), NULL);
    }

    wchar_t helperDir[MAX_PATH];
    if (GetModuleFileNameW(NULL, helperDir, MAX_PATH) > 0) {
        PathRemoveFileSpecW(helperDir);
    } else {
        wcscpy_s(helperDir, L".");
    }

    std::vector<std::wstring> candidates = {
        std::wstring(helperDir) + L"\\scs-telemetry.dll",
        std::wstring(helperDir) + L"\\..\\assets\\scs-telemetry.dll",
        std::wstring(helperDir) + L"\\assets\\scs-telemetry.dll",
        std::wstring(helperDir) + L"\\bin\\scs-telemetry.dll",
        L"assets\\scs-telemetry.dll",
        L"bin\\scs-telemetry.dll"
    };

    std::wstring srcDll;
    for (const auto& c : candidates) {
        if (PathFileExistsW(c.c_str())) {
            srcDll = c;
            break;
        }
    }

    if (!srcDll.empty()) {
        std::wstring dest1 = pluginsDir + L"\\scs-telemetry.dll";
        std::wstring dest2 = pluginsDir + L"\\ETSSharedMemoryMapPlugin64v3.dll";

        // Remove duplicate legacy plugin to prevent SCS Telemetry SDK collision
        if (PathFileExistsW(dest2.c_str())) {
            DeleteFileW(dest2.c_str());
            HelperLog(L"[Telemetry Deploy] Cleaned up duplicate plugin: " + dest2);
        }

        bool needsCopy = true;
        if (PathFileExistsW(dest1.c_str())) {
            WIN32_FILE_ATTRIBUTE_DATA srcInfo{}, destInfo{};
            if (GetFileAttributesExW(srcDll.c_str(), GetFileExInfoStandard, &srcInfo) &&
                GetFileAttributesExW(dest1.c_str(), GetFileExInfoStandard, &destInfo)) {
                if (srcInfo.nFileSizeLow == destInfo.nFileSizeLow && srcInfo.nFileSizeLow > 0) {
                    needsCopy = false;
                }
            }
        }

        if (needsCopy) {
            if (CopyFileW(srcDll.c_str(), dest1.c_str(), FALSE)) {
                HelperLog(L"[Telemetry Deploy] Installed scs-telemetry.dll to: " + dest1);
            } else {
                HelperLog(L"[Telemetry Deploy Warning] Failed copying scs-telemetry.dll, error: " + std::to_wstring(GetLastError()));
            }
        }
    } else {
        HelperLog(L"[Telemetry Deploy Warning] scs-telemetry.dll source not found in candidate paths.");
    }
}

// Launch game suspended, inject DLL, and resume
bool LaunchSuspendedAndInject(const LaunchConfig& cfg) {
    HelperLog(L"[Launcher] Preparing suspended launch for: " + cfg.gameExe);

    wchar_t gameDir[MAX_PATH];
    wcscpy_s(gameDir, cfg.gameExe.c_str());
    PathRemoveFileSpecW(gameDir);

    EnsureSteamAppId(gameDir, 227300);
    DeployTelemetryPlugins(gameDir);

    std::wstring cmdLine = L"\"" + cfg.gameExe + L"\" " + cfg.gameArgs;
    std::vector<wchar_t> cmdLineBuf(cmdLine.begin(), cmdLine.end());
    cmdLineBuf.push_back(L'\0');

    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);

    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));

    BOOL success = CreateProcessW(
        cfg.gameExe.c_str(),
        cmdLineBuf.data(),
        NULL,
        NULL,
        FALSE,
        CREATE_SUSPENDED,
        NULL,
        gameDir,
        &si,
        &pi
    );

    if (!success) {
        HelperLog(L"[Launcher Error] CreateProcessW failed. Error: " + std::to_wstring(GetLastError()));
        return false;
    }

    HelperLog(L"[Launcher] Game process created (SUSPENDED). PID: " + std::to_wstring(pi.dwProcessId));

    bool injected = InjectDllIntoProcess(pi.hProcess, cfg.dllPath);
    if (!injected) {
        HelperLog(L"[Launcher Error] DLL injection failed! Terminating suspended process.");
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return false;
    }

    HelperLog(L"[Launcher] DLL injection succeeded! Resuming game main thread...");
    ResumeThread(pi.hThread);

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    HelperLog(L"[Launcher] Game resumed! TruckRoadClient.dll is now active.");
    return true;
}

// Attach to already running ETS2 process
bool AttachAndInject(const LaunchConfig& cfg, DWORD pid) {
    HelperLog(L"[Launcher] Attaching to running ETS2 process (PID: " + std::to_wstring(pid) + L")...");

    if (!cfg.gameExe.empty()) {
        wchar_t gameDir[MAX_PATH];
        wcscpy_s(gameDir, cfg.gameExe.c_str());
        PathRemoveFileSpecW(gameDir);
        EnsureSteamAppId(gameDir, 227300);
        DeployTelemetryPlugins(gameDir);
    }

    HANDLE hProcess = OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
        FALSE,
        pid
    );

    if (!hProcess) {
        HelperLog(L"[Launcher Error] OpenProcess failed. Error: " + std::to_wstring(GetLastError()));
        return false;
    }

    // If cfg.gameExe was not known beforehand, query running process path and deploy plugins there too
    if (cfg.gameExe.empty()) {
        wchar_t procPath[MAX_PATH] = { 0 };
        DWORD sz = MAX_PATH;
        if (QueryFullProcessImageNameW(hProcess, 0, procPath, &sz) && procPath[0] != L'\0') {
            PathRemoveFileSpecW(procPath);
            EnsureSteamAppId(procPath, 227300);
            DeployTelemetryPlugins(procPath);
        }
    }

    // Check if TruckRoadClient.dll is already loaded in target process to prevent duplicate injection
    HMODULE hMods[1024];
    DWORD cbNeeded = 0;
    if (EnumProcessModules(hProcess, hMods, sizeof(hMods), &cbNeeded)) {
        for (unsigned int i = 0; i < (cbNeeded / sizeof(HMODULE)); i++) {
            wchar_t modName[MAX_PATH];
            if (GetModuleBaseNameW(hProcess, hMods[i], modName, sizeof(modName) / sizeof(wchar_t))) {
                if (_wcsicmp(modName, L"TruckRoadClient.dll") == 0) {
                    HelperLog(L"[Launcher] TruckRoadClient.dll is ALREADY loaded in target process (PID: " + std::to_wstring(pid) + L"). Skipping duplicate injection.");
                    CloseHandle(hProcess);
                    return true;
                }
            }
        }
    }

    bool ok = InjectDllIntoProcess(hProcess, cfg.dllPath);
    CloseHandle(hProcess);

    if (ok) {
        HelperLog(L"[Launcher] Successfully attached and injected TruckRoadClient.dll!");
    } else {
        HelperLog(L"[Launcher Error] Injection into running process failed!");
    }
    return ok;
}

int wmain(int argc, wchar_t* argv[]) {
    HWND hConsole = GetConsoleWindow();
    if (hConsole) {
        ShowWindow(hConsole, SW_HIDE);
    }

    HelperLog(L"======================================================");
    HelperLog(L"   TruckRoadMP Native GameHelper (Phase 1 Injector)   ");
    HelperLog(L"======================================================");

    EnableDebugPrivilege();

    LaunchConfig cfg;

    // Parse CLI arguments
    for (int i = 1; i < argc; ++i) {
        std::wstring arg = argv[i];
        if (arg == L"-game" && i + 1 < argc) {
            cfg.gameExe = argv[++i];
        } else if (arg == L"-dll" && i + 1 < argc) {
            cfg.dllPath = argv[++i];
        } else if (arg == L"-args" && i + 1 < argc) {
            cfg.gameArgs = argv[++i];
        } else if (arg == L"-mode" && i + 1 < argc) {
            cfg.mode = argv[++i];
        } else if (arg == L"-user" && i + 1 < argc) {
            cfg.username = argv[++i];
        } else if (arg == L"-steamid" && i + 1 < argc) {
            cfg.steamId = _wcstoui64(argv[++i], NULL, 10);
        } else if (arg == L"-ticket" && i + 1 < argc) {
            cfg.sessionTicket = argv[++i];
        } else if (arg == L"-server" && i + 1 < argc) {
            cfg.serverHost = argv[++i];
        } else if (arg == L"-port" && i + 1 < argc) {
            cfg.serverPort = static_cast<uint16_t>(_wtoi(argv[++i]));
        }
    }

    // Auto-detect Steam profile if default values were used
    if (cfg.username == L"Trucker_01" || cfg.steamId == 76561198000000000ULL) {
        AutoDetectSteamProfile(cfg.username, cfg.steamId);
    }

    HelperLog(L"[Config] Mode: " + cfg.mode + L", User: " + cfg.username + L", SteamID: " + std::to_wstring(cfg.steamId) + L", Server: " + cfg.serverHost + L":" + std::to_wstring(cfg.serverPort));

    // Auto-detect missing values
    if (cfg.gameExe.empty()) {
        cfg.gameExe = AutoDetectEts2Path();
        if (cfg.gameExe.empty()) {
            HelperLog(L"[Error] Euro Truck Simulator 2 executable could not be found.");
            return 1;
        }
    }

    if (cfg.dllPath.empty()) {
        cfg.dllPath = FindClientDllPath();
        if (cfg.dllPath.empty()) {
            HelperLog(L"[Error] TruckRoadClient.dll could not be found.");
            return 1;
        }
    }

    HelperLog(L"[Config] Final Game Exe: " + cfg.gameExe);
    HelperLog(L"[Config] Final DLL Path: " + cfg.dllPath);

    // Setup Shared Memory for session ticket transmission
    HANDLE hSharedMem = SetupSharedSession(cfg);

    // Check if game is already running
    DWORD existingPid = FindProcessIdByName(L"eurotrucks2.exe");
    if (existingPid == 0) {
        existingPid = FindProcessIdByName(L"amtrucks.exe");
    }

    bool success = false;
    if (cfg.mode == L"attach" || (cfg.mode == L"auto" && existingPid != 0)) {
        if (existingPid != 0) {
            success = AttachAndInject(cfg, existingPid);
        } else {
            HelperLog(L"[Mode] Attach requested, but process not running. Falling back to suspend launch.");
            success = LaunchSuspendedAndInject(cfg);
        }
    } else {
        success = LaunchSuspendedAndInject(cfg);
    }

    if (success && hSharedMem) {
        // Keep shared memory mapping alive briefly while target process starts up
        Sleep(4000);
        CloseHandle(hSharedMem);
    } else if (hSharedMem) {
        CloseHandle(hSharedMem);
    }

    HelperLog(L"[Status] Operation finished with result: " + std::wstring(success ? L"SUCCESS" : L"FAILED"));
    return success ? 0 : 1;
}
