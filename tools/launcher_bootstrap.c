#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <stdio.h>
#include <time.h>

#pragma comment(lib, "shlwapi.lib")

static void BootLog(const wchar_t* dir, const wchar_t* msg) {
    wchar_t timeBuf[32] = { 0 };
    time_t rawtime;
    time(&rawtime);
    struct tm* timeinfo = localtime(&rawtime);
    if (timeinfo) {
        wcsftime(timeBuf, 32, L"%Y-%m-%d %H:%M:%S", timeinfo);
    }

    wchar_t line[1024];
    wsprintfW(line, L"[%s] [Bootstrap] %s\n", timeBuf, msg);

    // 1. Log in launcher directory
    wchar_t logPath1[MAX_PATH];
    wsprintfW(logPath1, L"%s\\truckroad_launcher.log", dir);
    FILE* fp = _wfopen(logPath1, L"a, ccs=UTF-8");
    if (fp) {
        fputws(line, fp);
        fclose(fp);
    }

    // 2. Log on Desktop
    wchar_t userProfile[MAX_PATH];
    if (GetEnvironmentVariableW(L"USERPROFILE", userProfile, MAX_PATH) > 0) {
        wchar_t logPath2[MAX_PATH];
        wsprintfW(logPath2, L"%s\\Desktop\\truckroad_launcher.log", userProfile);
        FILE* fp2 = _wfopen(logPath2, L"a, ccs=UTF-8");
        if (fp2) {
            fputws(line, fp2);
            fclose(fp2);
        }
    }
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow) {
    wchar_t currentExe[MAX_PATH];
    if (GetModuleFileNameW(NULL, currentExe, MAX_PATH) == 0) return 1;

    wchar_t rootPath[MAX_PATH];
    wcscpy_s(rootPath, MAX_PATH, currentExe);
    wchar_t* lastSlash = wcsrchr(rootPath, L'\\');
    if (lastSlash) {
        *lastSlash = L'\0';
    }

    BootLog(rootPath, L"=== TruckRoadLauncher Bootstrapper Initialized ===");

    wchar_t targetExe[MAX_PATH];
    wchar_t workDir[MAX_PATH];
    BOOL found = FALSE;

    typedef struct {
        const wchar_t* relExe;
        const wchar_t* relDir;
        const wchar_t* desc;
    } Candidate;

    // GÜVENLİK: Electron GUI Launcher kalıcı olarak kaldırıldı. Artık YALNIZCA
    // native Rust launcher (wry + WebView2) ve native GameHelper kullanılır.
    // Electron yolu, gömülü imzalama anahtarı ve düz metin loglama gibi
    // güvenlik açıklarını içeriyordu.
    Candidate candidates[] = {
        { L"bin\\TruckRoadLauncher.exe",     L"bin", L"Found Native Rust Launcher (bin\\TruckRoadLauncher.exe)" },
        { L"TruckRoadLauncher.exe",           L".",   L"Found Standalone Native Rust Launcher (TruckRoadLauncher.exe)" },
        { L"bin\\truckroad-launcher.exe",     L"bin", L"Found Native Rust Launcher (bin\\truckroad-launcher.exe)" },
        { L"truckroad-launcher.exe",          L".",   L"Found Standalone Native Rust Launcher (truckroad-launcher.exe)" },
        { L"bin\\gamehelper.exe",             L"bin", L"Found Native GameHelper (bin\\gamehelper.exe)" },
        { L"gamehelper.exe",                  L".",   L"Found Native GameHelper (gamehelper.exe)" },
    };

    for (size_t i = 0; i < sizeof(candidates)/sizeof(candidates[0]); ++i) {
        wchar_t candidatePath[MAX_PATH];
        wsprintfW(candidatePath, L"%s\\%s", rootPath, candidates[i].relExe);

        // Never launch self recursively
        if (_wcsicmp(candidatePath, currentExe) == 0) {
            continue;
        }

        if (PathFileExistsW(candidatePath)) {
            wcscpy_s(targetExe, MAX_PATH, candidatePath);
            wsprintfW(workDir, L"%s\\%s", rootPath, candidates[i].relDir);
            found = TRUE;
            BootLog(rootPath, candidates[i].desc);
            break;
        }
    }

    if (!found) {
        wchar_t errMsg[1024];
        wsprintfW(errMsg,
            L"TruckRoadMP Başlatıcısı bulunamadı!\n\n"
            L"Kontrol edilen konum:\n%s\\bin\\TruckRoadLauncher.exe\n\n"
            L"Lütfen 'TruckRoadMP-Client-v0.3.6.zip' dosyasını sağ tıklayıp 'Tümünü Ayıkla' diyerek bir klasöre çıkartın.",
            rootPath
        );
        BootLog(rootPath, L"[Error] No executable found in any candidate directory.");
        MessageBoxW(NULL, errMsg, L"TruckRoadMP Başlatma Hatası", MB_ICONERROR | MB_OK);
        return 1;
    }

    wchar_t foundMsg[512];
    wsprintfW(foundMsg, L"Target found: %s", targetExe);
    BootLog(rootPath, foundMsg);

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));

    wchar_t cmdLine[MAX_PATH * 2];
    wsprintfW(cmdLine, L"\"%s\"", targetExe);

    if (CreateProcessW(targetExe, cmdLine, NULL, NULL, FALSE, 0, NULL, workDir, &si, &pi)) {
        wchar_t succMsg[256];
        wsprintfW(succMsg, L"Process created successfully! PID: %u", (unsigned int)pi.dwProcessId);
        BootLog(rootPath, succMsg);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        return 0;
    } else {
        DWORD err = GetLastError();
        wchar_t failMsg[512];
        wsprintfW(failMsg, L"CreateProcessW failed with Win32 error code: %u", (unsigned int)err);
        BootLog(rootPath, failMsg);

        wchar_t alertMsg[512];
        wsprintfW(alertMsg,
            L"TruckRoadMP başlatılamadı!\nHata Kodu: %u\n\n"
            L"Antivirüs veya Windows Defender başlatıcıyı engelliyor olabilir.\n"
            L"Detaylar: truckroad_launcher.log",
            (unsigned int)err
        );
        MessageBoxW(NULL, alertMsg, L"TruckRoadMP Başlatma Hatası", MB_ICONERROR | MB_OK);
        return 1;
    }
}
