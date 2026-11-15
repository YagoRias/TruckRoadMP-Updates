// Bir dosyayi kim kilitliyor? (Windows Restart Manager API)
//
//   g++ -std=c++17 -o find_lockers.exe tools/find_lockers.cpp
//   find_lockers.exe <dosya>
//
// Restart Manager "hangi surec bu dosyayi kullaniyor" sorusunu resmi olarak
// yanitlar - Defender, bir arka plan servisi veya baska bir program.
//
// MinGW'de rstrtmgr.h yok, bu yuzden API elle bildirilir ve DLL dinamik
// yuklenir.

#include <cstdio>
#include <string>
#include <vector>
#include <windows.h>

namespace {

constexpr DWORD CCH_RM_MAX_APP_NAME = 255;
constexpr DWORD CCH_RM_MAX_SVC_NAME = 64;

struct RM_UNIQUE_PROCESS {
    DWORD dwProcessId;
    FILETIME ProcessStartTime;
};

struct RM_PROCESS_INFO {
    RM_UNIQUE_PROCESS Process;
    WCHAR strAppName[CCH_RM_MAX_APP_NAME + 1];
    WCHAR strServiceShortName[CCH_RM_MAX_SVC_NAME + 1];
    DWORD ApplicationType;
    ULONG AppStatus;
    DWORD TSSessionId;
    BOOL bRestartable;
    FILETIME ProcessStartTime;
    UINT cModifiedFiles;
    RM_UNIQUE_PROCESS rgAffectedProcesses[64];
    WCHAR strFileName[64][CCH_RM_MAX_SVC_NAME + 1];
};

using RmStartSessionFn = DWORD(WINAPI*)(DWORD*, DWORD, LPWSTR);
using RmRegisterResourcesFn = DWORD(WINAPI*)(DWORD, UINT, LPCWSTR*, UINT, RM_UNIQUE_PROCESS*,
                                             UINT, LPCWSTR*, DWORD*, unsigned int*, RM_PROCESS_INFO*,
                                             unsigned int*);
using RmGetListFn = DWORD(WINAPI*)(DWORD, DWORD*, unsigned int*, RM_PROCESS_INFO*, DWORD*);
using RmEndSessionFn = DWORD(WINAPI*)(DWORD);

std::string Utf8(const WCHAR* text) {
    if (!text) return std::string();
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 0) return std::string();
    std::string out(static_cast<size_t>(size - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
    return out;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        printf("kullanim: find_lockers.exe <dosya>\n");
        return 2;
    }

    HMODULE dll = LoadLibraryW(L"rstrtmgr.dll");
    if (!dll) {
        printf("rstrtmgr.dll yuklenemedi\n");
        return 1;
    }
    auto start_session = reinterpret_cast<RmStartSessionFn>(GetProcAddress(dll, "RmStartSession"));
    auto register_resources = reinterpret_cast<RmRegisterResourcesFn>(GetProcAddress(dll, "RmRegisterResources"));
    auto get_list = reinterpret_cast<RmGetListFn>(GetProcAddress(dll, "RmGetList"));
    auto end_session = reinterpret_cast<RmEndSessionFn>(GetProcAddress(dll, "RmEndSession"));
    if (!start_session || !register_resources || !get_list || !end_session) {
        printf("Restart Manager API eksik\n");
        return 1;
    }

    DWORD session = 0;
    DWORD session_flags = 0;
    WCHAR session_key[33] = {0};
    if (start_session(&session, 0, session_key) != ERROR_SUCCESS) {
        printf("RmStartSession basarisiz\n");
        return 1;
    }

    const std::wstring path = argv[1];
    const wchar_t* files[] = { path.c_str() };

    DWORD reboot_reasons = 0;
    unsigned int needed_reg = 0;
    unsigned long needed = 0;
    unsigned int count = 0;
    RM_PROCESS_INFO info[32];

    const DWORD registered = register_resources(session, 1, files, 0, nullptr, 0, nullptr,
                                                &reboot_reasons, &needed_reg, nullptr, &count);
    if (registered != ERROR_SUCCESS) {
        printf("RmRegisterResources basarisiz (hata %lu)\n", registered);
        end_session(session);
        return 1;
    }

    const DWORD listed = get_list(session, &needed, &count, nullptr, &reboot_reasons);
    if (listed == ERROR_MORE_DATA) {
        std::vector<RM_PROCESS_INFO> infos(needed ? needed : 1);
        unsigned int real_count = static_cast<unsigned int>(infos.size());
        const DWORD listed2 = get_list(session, &needed, &real_count, infos.data(),
                                       &reboot_reasons);
        if (listed2 != ERROR_SUCCESS) {
            printf("dosya hicbir surec tarafindan kullanilmiyor (hata %lu)\n", listed2);
            end_session(session);
            return 0;
        }
        printf("dosyayi %u surec kullaniyor:\n", real_count);
        for (unsigned int i = 0; i < real_count && i < infos.size(); ++i) {
            printf("  PID %-6lu  %s\n", infos[i].Process.dwProcessId,
                   Utf8(infos[i].strAppName).c_str());
            for (unsigned int j = 0; j < infos[i].cModifiedFiles; ++j) {
                printf("        dosya: %s\n", Utf8(infos[i].strFileName[j]).c_str());
            }
        }
        end_session(session);
        return 0;
    }
    if (listed == ERROR_SUCCESS) {
        printf("dosyayi %u surec kullaniyor:\n", count);
        for (unsigned int i = 0; i < count && i < 32; ++i) {
            printf("  PID %-6lu  %s\n", info[i].Process.dwProcessId,
                   Utf8(info[i].strAppName).c_str());
            for (unsigned int j = 0; j < info[i].cModifiedFiles; ++j) {
                printf("        dosya: %s\n", Utf8(info[i].strFileName[j]).c_str());
            }
        }
    } else {
        printf("dosya hicbir surec tarafindan kullanilmiyor (hata %lu)\n", listed);
    }

    end_session(session);
    return 0;
}
