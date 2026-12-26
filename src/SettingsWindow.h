#pragma once

#include <windows.h>
#include <gdiplus.h>
#include <atomic>
#include <string>
#include <thread>
#include <vector>
#include "Config.h"
#include "OverlayWindow.h"
#include "VideoRecorder.h"
#include "TrayIcon.h"
#include "PreviewToast.h"
#include "Updater.h"

class SettingsWindow {
public:
    SettingsWindow() = default;
    ~SettingsWindow();

    bool Create(HINSTANCE hInst, const AppConfig& initialConfig, bool startInBackground = false);
    void ShowAndActivate();
    void HideToTray();
    HWND GetHwnd() const { return m_hwnd; }
    bool ShouldRelaunchAfterUpdate() const { return m_relaunchAfterUpdate; }

private:
    enum ControlId {
        CTL_NONE = 0,
        CTL_ACT_REGION = 1,
        CTL_ACT_FULLSCREEN = 2,
        CTL_ACT_VIDEO = 3,
        CTL_BTN_BROWSE = 4,
        CTL_BTN_OPENFOLDER = 5,
        CTL_HK_REGION = 6,
        CTL_HK_FULLSCREEN = 7,
        CTL_HK_VIDEO = 8,
        CTL_TOGGLE_CLIPBOARD = 9,
        CTL_TOGGLE_NOTIFY = 10,
        CTL_BTN_CLOSE = 11,
        CTL_BTN_MIN = 12,
        CTL_TOGGLE_STARTUP = 13
    };

    struct HitArea {
        ControlId id;
        Gdiplus::RectF rect;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void BuildLayout(int width, int height);
    ControlId HitTest(POINT pt) const;
    void OnControlClick(ControlId id);
    void BrowseSaveFolder();

    void TriggerRegionCapture();
    void TriggerFullscreenCapture();
    void TriggerVideoCapture();
    void CheckForUpdatesManual();

    void Render(HDC hdc);
    void DrawRoundedRect(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& r, float radius) const;

    HINSTANCE m_hInst = nullptr;
    HWND m_hwnd = nullptr;
    AppConfig m_config;

    TrayIcon m_tray;
    OverlayWindow m_overlay;
    VideoRecorder m_recorder;
    PreviewToast m_previewToast;

    std::vector<HitArea> m_hitAreas;
    ControlId m_hoveredCtl = CTL_NONE;
    ControlId m_recordingHotkeyCtl = CTL_NONE;

    std::wstring m_statusMessage;
    std::atomic<bool> m_checkingUpdate{ false };
    std::thread m_updateThread;
    Updater::CheckStatus m_lastUpdateStatus = Updater::CheckStatus::UpToDate;
    Updater::UpdateInfo m_lastUpdateInfo;
    bool m_relaunchAfterUpdate = false;
};

