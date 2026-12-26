#include <windows.h>
#include <shellapi.h>
#include <gdiplus.h>
#include <mfapi.h>
#include <cwchar>
#include "Config.h"
#include "SettingsWindow.h"
#include "Updater.h"

struct StartupFlags {
    bool startInBackground = false;
    bool skipUpdate = false;
    bool cleanupOld = false;
};

static StartupFlags ParseStartupFlags() {
    StartupFlags flags;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return flags;
    for (int i = 1; i < argc; ++i) {
        if (_wcsicmp(argv[i], L"--background") == 0 ||
            _wcsicmp(argv[i], L"--minimized") == 0 ||
            _wcsicmp(argv[i], L"/background") == 0) {
            flags.startInBackground = true;
        } else if (_wcsicmp(argv[i], L"--skip-update") == 0) {
            flags.skipUpdate = true;
        } else if (_wcsicmp(argv[i], L"--cleanup-old") == 0) {
            flags.cleanupOld = true;
        }
    }
    LocalFree(argv);
    return flags;
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    StartupFlags flags = ParseStartupFlags();

    // Single-instance guard
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"SnapDark_SingleInstance_Mutex");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (!flags.startInBackground) {
            HWND existing = FindWindowW(L"SnapDark_SettingsClass", nullptr);
            if (existing) {
                ShowWindow(existing, SW_SHOW);
                ShowWindow(existing, SW_RESTORE);
                SetForegroundWindow(existing);
            }
        }
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    // Per-monitor DPI awareness v2 for sharp multi-monitor captures
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    Updater::CleanupOldBinary(flags.cleanupOld);

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    AppConfig cfg = ConfigManager::Load();

    // Startup auto-update check (before creating main UI, hooks, or tray icon)
    if (!flags.skipUpdate && cfg.autoUpdateOnStartup) {
        Updater::UpdateInfo updInfo;
        if (Updater::CheckForUpdate(updInfo, 3000) == Updater::CheckStatus::UpdateAvailable) {
            if (Updater::DownloadAndStageUpdate(updInfo, true)) {
                CoUninitialize();
                if (hMutex) {
                    ReleaseMutex(hMutex);
                    CloseHandle(hMutex);
                }
                Updater::LaunchUpdatedExecutable(flags.startInBackground ? L"--background" : L"");
                return 0;
            }
        }
    }

    MFStartup(MF_VERSION);

    Gdiplus::GdiplusStartupInput gdipInput;
    ULONG_PTR gdipToken = 0;
    Gdiplus::GdiplusStartup(&gdipToken, &gdipInput, nullptr);

    bool relaunchAfterUpdate = false;
    {
        SettingsWindow app;
        if (app.Create(hInst, cfg, flags.startInBackground)) {
            MSG msg = {};
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        relaunchAfterUpdate = app.ShouldRelaunchAfterUpdate();
    }

    Gdiplus::GdiplusShutdown(gdipToken);
    MFShutdown();
    CoUninitialize();

    if (hMutex) {
        ReleaseMutex(hMutex);
        CloseHandle(hMutex);
    }

    if (relaunchAfterUpdate) {
        Updater::LaunchUpdatedExecutable(L"");
    }
    return 0;
}
