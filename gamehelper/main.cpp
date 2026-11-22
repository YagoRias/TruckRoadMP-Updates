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
#include <cwctype>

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
    // GÜVENLİK: Ticket artık komut satırından GELMİYOR. Normal yol, launcher'ın
    // paylaşılan belleğe (`Local\TruckRoadMP_Session_SharedMem`) yazdığı ticket'dır.
    // Bu alan yalnızca ESKİ launcher sürümleriyle geriye dönük uyumluluk için
    // kullanılır ve varsayılan olarak BOŞTUR - hazır bir geliştirme ticket'ı
    // üretmek kimlik doğrulamayı sessizce atlamaya yol açabilirdi.
    std::wstring sessionTicket;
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

// GÜVENLİK: Log satırlarından kimlik bilgileri temizlenir.
// Session ticket bir taşıyıcı (bearer) kimlik bilgisidir; log dosyaları
// (AppData, Desktop, kurulum dizini) kullanıcı tarafından okunabilir ve
// hata raporlarıyla birlikte paylaşılabilir. Redaksiyon TEK bir noktada
// (HelperLog) uygulanır, böylece hiçbir çağrı yeri bunu atlayamaz.
std::wstring RedactSecrets(const std::wstring& text) {
    static const wchar_t* kPatterns[] = {
        L"TRMP_TICKET_",
        L"TRMP-V3-RUST-",
        L"TRMP-V4-ED25519-",
    };

    std::wstring out = text;
    for (const wchar_t* pattern : kPatterns) {
        size_t pos = 0;
        while ((pos = out.find(pattern, pos)) != std::wstring::npos) {
            size_t end = pos;
            while (end < out.size() &&
                   (iswalnum(out[end]) || out[end] == L'_' || out[end] == L'-')) {
                ++end;
            }
            out.replace(pos, end - pos, L"[REDACTED_TICKET]");
            pos += 16;
        }
    }

    // "-ticket <deger>" komut satırı argümanı
    size_t pos = 0;
    while ((pos = out.find(L"-ticket", pos)) != std::wstring::npos) {
        size_t valueStart = pos + 7;
        while (valueStart < out.size() && (out[valueStart] == L' ' || out[valueStart] == L'\t')) {
            ++valueStart;
        }
        size_t valueEnd = valueStart;
        while (valueEnd < out.size() && out[valueEnd] != L' ' && out[valueEnd] != L'\t' &&
               out[valueEnd] != L'"' && out[valueEnd] != L'\r' && out[valueEnd] != L'\n') {
            ++valueEnd;
        }
        if (valueEnd > valueStart) {
            out.replace(valueStart, valueEnd - valueStart, L"[REDACTED_TICKET]");
        }
        pos = valueStart + 16;
    }

    // TRMP_AUTH_TICKET=<deger> ortam değişkeni biçimi
    pos = 0;
    while ((pos = out.find(L"TRMP_AUTH_TICKET", pos)) != std::wstring::npos) {
        size_t valueStart = pos + 15;
        while (valueStart < out.size() &&
               (out[valueStart] == L' ' || out[valueStart] == L'\t' || out[valueStart] == L'=' ||
                out[valueStart] == L':' || out[valueStart] == L'"' || out[valueStart] == L'\'')) {
            ++valueStart;
        }
        size_t valueEnd = valueStart;
        while (valueEnd < out.size() && out[valueEnd] != L' ' && out[valueEnd] != L'\t' &&
               out[valueEnd] != L'"' && out[valueEnd] != L'\'' && out[valueEnd] != L',' &&
               out[valueEnd] != L'\r' && out[valueEnd] != L'\n') {
            ++valueEnd;
        }
        if (valueEnd > valueStart) {
            out.replace(valueStart, valueEnd - valueStart, L"[REDACTED_TICKET]");
        }
        pos = valueStart + 16;
    }

    return out;
}

void HelperLog(const std::wstring& msg) {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    char timeBuf[32] = { 0 };
    // std::localtime returns a pointer to a SHARED static buffer -> it is not thread
    // safe. localtime_s writes into a caller owned buffer.
    struct tm localTime = {};
    if (localtime_s(&localTime, &tt) == 0) {
        std::strftime(timeBuf, sizeof(timeBuf), "%Y-%m-%d %H:%M:%S", &localTime);
    }

    std::wstringstream wss;
    wss << L"[" << timeBuf << L"] " << RedactSecrets(msg);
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

// Find truckroad.dll path
std::wstring FindClientDllPath() {
    wchar_t exeDir[MAX_PATH];
    GetModuleFileNameW(NULL, exeDir, MAX_PATH);
    PathRemoveFileSpecW(exeDir);

    std::vector<std::wstring> dllCandidates = {
        std::wstring(exeDir) + L"\\truckroad.dll",
        std::wstring(exeDir) + L"\\bin\\truckroad.dll",
        std::wstring(exeDir) + L"\\..\\bin\\truckroad.dll",
        std::wstring(exeDir) + L"\\..\\client\\build\\bin\\truckroad.dll",
        L"D:\\TruckRoadMP\\bin\\truckroad.dll"
    };

    for (const auto& path : dllCandidates) {
        if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
            wchar_t fullPath[MAX_PATH];
            if (GetFullPathNameW(path.c_str(), MAX_PATH, fullPath, NULL) > 0) {
                HelperLog(L"[Discovery] Found truckroad.dll at: " + std::wstring(fullPath));
                return std::wstring(fullPath);
            }
        }
    }

    HelperLog(L"[Discovery Error] truckroad.dll not found in candidate paths!");
    return L"";
}

// Reads the session ticket from STDIN.
//
// GÜVENLİK: Ticket'ın komut satırında veya ortam değişkeninde taşınması
// güvenli değildir (her ikisi de diğer süreçler tarafından okunabilir). Launcher,
// ticket'ı bu boruya yazar ve boruyu kapatır - boru yalnızca launcher ile
// gamehelper arasında paylaşılır.
//
// Boru 5 saniye içinde veri gelmezse vazgeçilir (bloklanmadan kaçın), böylece
// gamehelper asla sonsuza kadar beklemez.
std::wstring ReadTicketFromStdin(DWORD timeoutMs) {
    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
    if (!hIn || hIn == INVALID_HANDLE_VALUE) {
        return L"";
    }

    std::string out;
    DWORD deadline = GetTickCount() + timeoutMs;

    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(hIn, NULL, 0, NULL, &avail, NULL)) {
            // Boru değil (konsol / dosya) ya da yazan taraf kapattı (EOF).
            DWORD err = GetLastError();
            if (err == ERROR_BROKEN_PIPE) {
                break;
            }
            // Konsol girdisi: tek seferlik okuma dene.
            char chunk[512];
            DWORD read = 0;
            if (!ReadFile(hIn, chunk, sizeof(chunk), &read, NULL) || read == 0) {
                break;
            }
            out.append(chunk, read);
            break;
        }

        if (avail > 0) {
            char chunk[512];
            DWORD toRead = (avail < sizeof(chunk)) ? avail : (DWORD)sizeof(chunk);
            DWORD read = 0;
            if (!ReadFile(hIn, chunk, toRead, &read, NULL) || read == 0) {
                break;
            }
            out.append(chunk, read);
            if (out.size() > 4096) {
                break;
            }
            continue;
        }

        if (GetTickCount() >= deadline) {
            HelperLog(L"[Ticket] STDIN borusundan zaman aşımı - ticket alınamadı.");
            break;
        }
        Sleep(10);
    }

    // Sondaki bosluk / satir sonu karakterlerini kirp.
    while (!out.empty() && (out.back() == '\r' || out.back() == '\n' || out.back() == ' ' || out.back() == '\t')) {
        out.pop_back();
    }
    size_t start = 0;
    while (start < out.size() && (out[start] == ' ' || out[start] == '\t')) {
        start += 1;
    }

    if (out.size() <= start) {
        return L"";
    }
    return std::wstring(out.begin() + start, out.end());
}

// Setup Shared Memory for session ticket transmission.
//
// GÜVENLİK: Ticket artık komut satırından GELMİYOR. Launcher, ticket'ı doğrudan
// `Local\TruckRoadMP_Session_SharedMem` eşlemesine yazar (bkz.
// launcher-rust/src/game.rs -> publish_session_shared_mem) ve burada sadece
// okunur. Bu yüzden:
//   * eşleme ÖNCE açılır (CreateFileMappingW değil OpenFileMappingW) - eşleme
//     zaten launcher tarafından oluşturulmuştur,
//   * `ZeroMemory` ÇAĞRILMAZ: bu, launcher'ın yazdığı ticket'ı silerdi.
//
// Launcher paylaşılan belleği yazamazsa (ör. eski launcher sürümü), gamehelper
// komut satırındaki `-ticket` değerine DÜŞER - bu, geriye dönük uyumluluk
// içindir ve eski sürümlerde de çalışmayı sağlar.
struct SharedSessionHandles {
    HANDLE primary = NULL;
    HANDLE backup = NULL;
};

SharedSessionHandles SetupSharedSession(const LaunchConfig& cfg) {
    SharedSessionHandles handles{};
    bool writable = true;
    HANDLE hMap = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, TRMP_SHARED_MEM_NAME);
    if (!hMap && GetLastError() == ERROR_ACCESS_DENIED) {
        hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, TRMP_SHARED_MEM_NAME);
        writable = false;
    }
    bool launcherProvided = (hMap != NULL);

    if (!hMap) {
        // Geriye dönük uyumluluk: launcher paylaşılan belleği yazmadıysa
        // (eski launcher sürümü) eşlemeyi kendimiz oluştururuz.
        hMap = CreateFileMappingW(
            INVALID_HANDLE_VALUE,
            NULL,
            PAGE_READWRITE,
            0,
            sizeof(TruckRoadSharedSession),
            TRMP_SHARED_MEM_NAME
        );
        if (!hMap) {
            HelperLog(L"[SharedMem Error] CreateFileMappingW failed. Error: " + std::to_wstring(GetLastError()));
            return handles;
        }
        writable = true;
    }
    handles.primary = hMap;

    const DWORD viewAccess = writable ? FILE_MAP_ALL_ACCESS : FILE_MAP_READ;
    auto* pData = (TruckRoadSharedSession*)MapViewOfFile(hMap, viewAccess, 0, 0, sizeof(TruckRoadSharedSession));
    if (pData) {
        // "launcherProvided" sadece eşlemenin VAR olduğunu anlatır. İçinde gerçek
        // bir ticket olup olmadığı ayrıca kontrol edilir: aksi halde eski bir
        // eşleme (launcher olmadan çalışan oyun gibi) sessizce boş ticket ile
        // doldurulur ve kimlik doğrulama sunucuda başarısız olur.
        bool hasTicket = (pData->magic == TRMP_MAGIC && pData->session_ticket[0] != '\0');

        if (launcherProvided) {
            if (writable) {
                // Launcher alanları doldurdu - SADECE eksik alanları tamamla, mevcut
                // ticket'a ve v3 broker alanlarına (requested_host, requested_port,
                // request_seq, response_seq, ticket_status, status_detail) DOKUNMA.
                if (pData->magic != TRMP_MAGIC) {
                    pData->magic = TRMP_MAGIC;
                    pData->version = TRMP_SESSION_VERSION;
                } else if (pData->version < TRMP_SESSION_VERSION) {
                    pData->version = TRMP_SESSION_VERSION;
                }
                if (pData->username[0] == '\0') {
                    WideCharToMultiByte(CP_UTF8, 0, cfg.username.c_str(), -1, pData->username, sizeof(pData->username) - 1, NULL, NULL);
                }
                if (pData->server_host[0] == '\0') {
                    WideCharToMultiByte(CP_UTF8, 0, cfg.serverHost.c_str(), -1, pData->server_host, sizeof(pData->server_host) - 1, NULL, NULL);
                }
                if (pData->steam_id == 0) {
                    pData->steam_id = cfg.steamId;
                }
                if (pData->server_port == 0) {
                    pData->server_port = cfg.serverPort;
                }
                if (pData->language[0] == '\0') {
                    wchar_t envLang[16] = { 0 };
                    if (GetEnvironmentVariableW(L"TRMP_LANG", envLang, 16) > 0 && _wcsicmp(envLang, L"en") == 0) {
                        strcpy_s(pData->language, sizeof(pData->language), "en");
                    } else {
                        strcpy_s(pData->language, sizeof(pData->language), "tr");
                    }
                }
                // Clear stale CLIENT_READ bit from a previous game session while keeping active|verified
                pData->flags = (pData->flags & ~TRMP_FLAG_CLIENT_READ) | TRMP_FLAG_ACTIVE | TRMP_FLAG_RUST_VERIFIED;
            }
            if (hasTicket) {
                HelperLog(L"[SharedMem] Session data provided by launcher (shared memory v3).");
            } else {
                // Eşleme var ama başlangıçta ticket boş: SharedMem v3 dinamik lobi broker
                // mimarisinde ticket oyun içi lobide sunucu seçildiğinde üretilir.
                if (writable && !cfg.sessionTicket.empty()) {
                    WideCharToMultiByte(CP_UTF8, 0, cfg.sessionTicket.c_str(), -1, pData->session_ticket, sizeof(pData->session_ticket) - 1, NULL, NULL);
                    HelperLog(L"[SharedMem] Ticket, eski launcher kanalindan alindi (legacy).");
                } else {
                    HelperLog(L"[SharedMem] SharedMem v3 dynamic ticket broker active (ticket will be minted on lobby server selection).");
                }
            }
        } else {
            // Geriye dönük uyumluluk yolu: launcher paylaşılan belleği yazmadı.
            ZeroMemory(pData, sizeof(TruckRoadSharedSession));
            pData->magic = TRMP_MAGIC;
            pData->version = TRMP_SESSION_VERSION;
            pData->steam_id = cfg.steamId;
            pData->server_port = cfg.serverPort;
            pData->flags = TRMP_FLAG_ACTIVE | TRMP_FLAG_RUST_VERIFIED;
            strcpy_s(pData->language, sizeof(pData->language), "tr");
            pData->ticket_status = cfg.sessionTicket.empty() ? TRMP_TICKET_STATUS_IDLE : TRMP_TICKET_STATUS_OK;

            WideCharToMultiByte(CP_UTF8, 0, cfg.username.c_str(), -1, pData->username, sizeof(pData->username) - 1, NULL, NULL);
            WideCharToMultiByte(CP_UTF8, 0, cfg.sessionTicket.c_str(), -1, pData->session_ticket, sizeof(pData->session_ticket) - 1, NULL, NULL);
            WideCharToMultiByte(CP_UTF8, 0, cfg.serverHost.c_str(), -1, pData->server_host, sizeof(pData->server_host) - 1, NULL, NULL);
            HelperLog(L"[SharedMem] Session data written by gamehelper (legacy fallback v3).");
        }

        // Also duplicate to Local\TruckRoadMP_LaunchConfig
        HANDLE hMapConfig = CreateFileMappingW(
            INVALID_HANDLE_VALUE,
            NULL,
            PAGE_READWRITE,
            0,
            sizeof(TruckRoadSharedSession),
            TRMP_LAUNCH_CONFIG_MEM_NAME
        );
        if (hMapConfig) {
            handles.backup = hMapConfig;
            auto* pData2 = (TruckRoadSharedSession*)MapViewOfFile(hMapConfig, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(TruckRoadSharedSession));
            if (pData2) {
                CopyMemory(pData2, pData, sizeof(TruckRoadSharedSession));
                UnmapViewOfFile(pData2);
            }
        }

        UnmapViewOfFile(pData);
        HelperLog(L"[SharedMem] Shared memory session initialized successfully.");
    }
    return handles;
}

static bool HasClientCapturedSharedSession(HANDLE hMap) {
    if (!hMap) return false;
    auto* pData = (const TruckRoadSharedSession*)MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, sizeof(TruckRoadSharedSession));
    if (!pData) return false;
    bool captured = (pData->magic == TRMP_MAGIC && (pData->flags & TRMP_FLAG_CLIENT_READ) != 0);
    UnmapViewOfFile(pData);
    return captured;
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
    HelperLog(L"[Launcher] Game resumed! truckroad.dll is now active.");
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

    // Check if truckroad.dll is already loaded in target process to prevent duplicate injection
    HMODULE hMods[1024];
    DWORD cbNeeded = 0;
    if (EnumProcessModules(hProcess, hMods, sizeof(hMods), &cbNeeded)) {
        for (unsigned int i = 0; i < (cbNeeded / sizeof(HMODULE)); i++) {
            wchar_t modName[MAX_PATH];
            if (GetModuleBaseNameW(hProcess, hMods[i], modName, sizeof(modName) / sizeof(wchar_t))) {
                if (_wcsicmp(modName, L"truckroad.dll") == 0) {
                    HelperLog(L"[Launcher] truckroad.dll is ALREADY loaded in target process (PID: " + std::to_wstring(pid) + L"). Skipping duplicate injection.");
                    CloseHandle(hProcess);
                    return true;
                }
            }
        }
    }

    bool ok = InjectDllIntoProcess(hProcess, cfg.dllPath);
    CloseHandle(hProcess);

    if (ok) {
        HelperLog(L"[Launcher] Successfully attached and injected truckroad.dll!");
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
    bool readTicketFromStdin = false;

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
            // LEGACY: eski launcher sürümleri ticket'ı komut satırından geçiyordu.
            // Komut satırı herhangi bir yerel süreç tarafından okunabildiği için
            // bu yol artık ÖNERİLMEZ - yeni launcher'lar ticket'ı paylaşılan
            // belleğe yazar. Buradaki destek sadece geriye dönük uyumluluktur.
            cfg.sessionTicket = argv[++i];
            HelperLog(L"[Legacy] -ticket komut satiri argumani kullanildi (geriye donuk uyumluluk).");
        } else if (arg == L"-ticket-stdin") {
            // Ticket, STDIN borusu üzerinden okunacak (güvenli kanal).
            readTicketFromStdin = true;
        } else if (arg == L"-server" && i + 1 < argc) {
            cfg.serverHost = argv[++i];
        } else if (arg == L"-port" && i + 1 < argc) {
            cfg.serverPort = static_cast<uint16_t>(_wtoi(argv[++i]));
        }
    }

    // LEGACY: eski launcher sürümleri ticket'ı `TRMP_AUTH_TICKET` ortam değişkeni
    // ile de geçiriyordu. Alt süreçlerin ortam blokları `NtQueryInformationProcess`
    // ile okunabildiği için bu kanal de kapatıldı; yeni launcher'lar bu değişkeni
    // HİÇ ayarlamaz. Yalnızca eski launcher ikilileriyle uyumluluk için okunur.
    if (cfg.sessionTicket.empty()) {
        wchar_t envTicket[256] = { 0 };
        DWORD envLen = GetEnvironmentVariableW(L"TRMP_AUTH_TICKET", envTicket, 256);
        if (envLen > 0 && envLen < 256) {
            cfg.sessionTicket = envTicket;
            HelperLog(L"[Legacy] TRMP_AUTH_TICKET ortam degiskeni kullanildi (geriye donuk uyumluluk).");
        }
    }

    // Ticket, launcher tarafından STDIN borusu üzerinden gönderiliyorsa burada al.
    // Boru yalnızca launcher ile gamehelper arasında paylaşılır - komut satırı
    // ve ortam değişkeni gibi diğer süreçlerin okuyabildiği kanallar değildir.
    if (readTicketFromStdin && cfg.sessionTicket.empty()) {
        std::wstring fromStdin = ReadTicketFromStdin(5000);
        if (!fromStdin.empty()) {
            cfg.sessionTicket = fromStdin;
            HelperLog(L"[Ticket] Ticket STDIN borusundan alindi.");
        } else {
            HelperLog(L"[Ticket] STDIN borusundan ticket alinamadi.");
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
            HelperLog(L"[Error] truckroad.dll could not be found.");
            return 1;
        }
    }

    HelperLog(L"[Config] Final Game Exe: " + cfg.gameExe);
    HelperLog(L"[Config] Final DLL Path: " + cfg.dllPath);

    // Setup Shared Memory for session ticket transmission
    SharedSessionHandles sharedHandles = SetupSharedSession(cfg);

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

    if (success && sharedHandles.primary) {
        // Keep shared memory mappings alive until truckroad.dll confirms capture via
        // TRMP_FLAG_CLIENT_READ (usually <1s), or up to 15s on slower startups.
        DWORD waitedMs = 0;
        const DWORD maxWaitMs = 15000;
        bool confirmed = false;
        while (waitedMs < maxWaitMs) {
            if (HasClientCapturedSharedSession(sharedHandles.primary)) {
                confirmed = true;
                break;
            }
            Sleep(150);
            waitedMs += 150;
        }
        HelperLog(confirmed
            ? (L"[SharedMem] Client DLL confirmed session capture after " + std::to_wstring(waitedMs) + L" ms.")
            : L"[SharedMem] Client capture wait elapsed (15000 ms); releasing helper handles.");
    }
    if (sharedHandles.backup) CloseHandle(sharedHandles.backup);
    if (sharedHandles.primary) CloseHandle(sharedHandles.primary);

    HelperLog(L"[Status] Operation finished with result: " + std::wstring(success ? L"SUCCESS" : L"FAILED"));
    return success ? 0 : 1;
}
