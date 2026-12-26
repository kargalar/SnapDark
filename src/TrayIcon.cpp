#include "TrayIcon.h"
#include "resource.h"
#include <gdiplus.h>

TrayIcon::~TrayIcon() {
    Destroy();
}

HICON TrayIcon::CreateAppIcon(int size) {
    Gdiplus::Bitmap bmp(size, size, PixelFormat32bppARGB);
    {
        Gdiplus::Graphics g(&bmp);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        float s = static_cast<float>(size);
        float pad = s * 0.06f;
        float w = s - pad * 2.0f;
        float r = s * 0.22f;

        // Dark rounded background
        Gdiplus::GraphicsPath bgPath;
        float d = r * 2.0f;
        bgPath.AddArc(pad, pad, d, d, 180, 90);
        bgPath.AddArc(pad + w - d, pad, d, d, 270, 90);
        bgPath.AddArc(pad + w - d, pad + w - d, d, d, 0, 90);
        bgPath.AddArc(pad, pad + w - d, d, d, 90, 90);
        bgPath.CloseFigure();

        Gdiplus::SolidBrush bgBrush(Gdiplus::Color(255, 22, 26, 36));
        Gdiplus::Pen borderPen(Gdiplus::Color(255, 79, 140, 255), s * 0.06f);
        g.FillPath(&bgBrush, &bgPath);
        g.DrawPath(&borderPen, &bgPath);

        // Minimal viewfinder corners
        Gdiplus::Pen cornerPen(Gdiplus::Color(255, 235, 242, 255), s * 0.075f);
        cornerPen.SetStartCap(Gdiplus::LineCapRound);
        cornerPen.SetEndCap(Gdiplus::LineCapRound);
        float m = s * 0.27f;
        float l = s * 0.14f;
        // Top-left
        g.DrawLine(&cornerPen, m, m, m + l, m);
        g.DrawLine(&cornerPen, m, m, m, m + l);
        // Top-right
        g.DrawLine(&cornerPen, s - m, m, s - m - l, m);
        g.DrawLine(&cornerPen, s - m, m, s - m, m + l);
        // Bottom-left
        g.DrawLine(&cornerPen, m, s - m, m + l, s - m);
        g.DrawLine(&cornerPen, m, s - m, m, s - m - l);
        // Bottom-right
        g.DrawLine(&cornerPen, s - m, s - m, s - m - l, s - m);
        g.DrawLine(&cornerPen, s - m, s - m, s - m, s - m - l);

        // Center accent dot
        float dotR = s * 0.11f;
        Gdiplus::SolidBrush dotBrush(Gdiplus::Color(255, 79, 140, 255));
        g.FillEllipse(&dotBrush, s * 0.5f - dotR, s * 0.5f - dotR, dotR * 2.0f, dotR * 2.0f);
    }

    HICON hIcon = nullptr;
    bmp.GetHICON(&hIcon);
    return hIcon;
}

bool TrayIcon::Create(HWND hwnd, UINT callbackMsg) {
    if (m_created) return true;

    m_hIcon = static_cast<HICON>(LoadImageW(
        GetModuleHandleW(nullptr),
        MAKEINTRESOURCEW(IDI_APP_ICON),
        IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON),
        GetSystemMetrics(SM_CYSMICON),
        LR_DEFAULTCOLOR
    ));
    if (!m_hIcon) {
        m_hIcon = CreateAppIcon(32);
    }

    ZeroMemory(&m_nid, sizeof(m_nid));
    m_nid.cbSize = sizeof(NOTIFYICONDATAW);
    m_nid.hWnd = hwnd;
    m_nid.uID = 1;
    m_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    m_nid.uCallbackMessage = callbackMsg;
    m_nid.hIcon = m_hIcon;
    wcscpy_s(m_nid.szTip, L"SnapDark — Screen Capture");

    m_created = Shell_NotifyIconW(NIM_ADD, &m_nid) != FALSE;
    return m_created;
}

void TrayIcon::Destroy() {
    if (m_created) {
        Shell_NotifyIconW(NIM_DELETE, &m_nid);
        m_created = false;
    }
    if (m_hIcon) {
        DestroyIcon(m_hIcon);
        m_hIcon = nullptr;
    }
}

void TrayIcon::ShowContextMenu(HWND hwnd, bool isRecording) {
    HMENU hMenu = CreatePopupMenu();
    if (!hMenu) return;

    AppendMenuW(hMenu, MF_STRING, ID_TRAY_REGION, L"Region Screenshot");
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_FULLSCREEN, L"Fullscreen Screenshot");
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_VIDEO, isRecording ? L"Stop Video Recording" : L"Record Video (Region)");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_OPENFOLDER, L"Open Save Folder");
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_SETTINGS, L"Settings");
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_UPDATE, L"Check for Updates...");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_EXIT, L"Exit");

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(hMenu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(hMenu);
}

void TrayIcon::ShowNotification(const std::wstring& title, const std::wstring& message) {
    if (!m_created) return;
    m_nid.uFlags = NIF_INFO;
    m_nid.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
    wcsncpy_s(m_nid.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(m_nid.szInfo, message.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &m_nid);
}
