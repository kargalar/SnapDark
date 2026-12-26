#pragma once

#include <windows.h>
#include <shellapi.h>
#include <string>

enum TrayMenuId : UINT {
    ID_TRAY_REGION     = 2001,
    ID_TRAY_FULLSCREEN = 2002,
    ID_TRAY_VIDEO      = 2003,
    ID_TRAY_OPENFOLDER = 2004,
    ID_TRAY_SETTINGS   = 2005,
    ID_TRAY_EXIT       = 2006,
    ID_TRAY_UPDATE     = 2007
};

class TrayIcon {
public:
    TrayIcon() = default;
    ~TrayIcon();

    bool Create(HWND hwnd, UINT callbackMsg);
    void Destroy();
    void ShowContextMenu(HWND hwnd, bool isRecording);
    void ShowNotification(const std::wstring& title, const std::wstring& message);
    HICON GetIcon() const { return m_hIcon; }

    static HICON CreateAppIcon(int size = 32);

private:
    NOTIFYICONDATAW m_nid = {};
    HICON m_hIcon = nullptr;
    bool m_created = false;
};
