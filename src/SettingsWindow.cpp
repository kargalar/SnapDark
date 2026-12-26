#include "SettingsWindow.h"
#include "CaptureEngine.h"
#include "InputHook.h"
#include "resource.h"

#include <dwmapi.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <windowsx.h>
#include <filesystem>

namespace fs = std::filesystem;

static const wchar_t* SETTINGS_CLASS_NAME = L"SnapDark_SettingsClass";
static constexpr UINT WM_APP_UPDATE_CHECK_DONE = WM_APP + 220;

#ifndef DWMWA_USE_IMMUTABLE_DARK_MODE
#define DWMWA_USE_IMMUTABLE_DARK_MODE 20
#endif

SettingsWindow::~SettingsWindow() {
    if (m_updateThread.joinable()) {
        m_updateThread.join();
    }
    m_previewToast.Close();
    m_recorder.Stop();
    m_overlay.Close();
    InputHook::Uninstall();
    m_tray.Destroy();
}

bool SettingsWindow::Create(HINSTANCE hInst, const AppConfig& initialConfig, bool startInBackground) {
    m_hInst = hInst;
    m_config = initialConfig;

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                             GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    wc.hIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    if (!wc.hIcon) wc.hIcon = TrayIcon::CreateAppIcon(32);
    if (!wc.hIconSm) wc.hIconSm = TrayIcon::CreateAppIcon(16);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = SETTINGS_CLASS_NAME;
    RegisterClassExW(&wc);

    const int winW = 560;
    const int winH = 576;
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);
    int posX = (screenW - winW) / 2;
    int posY = (screenH - winH) / 2;

    DWORD style = WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU;
    RECT rc = { 0, 0, winW, winH };

    m_hwnd = CreateWindowExW(
        0,
        SETTINGS_CLASS_NAME,
        L"SnapDark",
        style,
        posX, posY,
        rc.right - rc.left,
        rc.bottom - rc.top,
        nullptr, nullptr, hInst, this
    );

    if (!m_hwnd) return false;

    // Enable Windows 10/11 dark titlebar
    BOOL darkMode = TRUE;
    DwmSetWindowAttribute(m_hwnd, DWMWA_USE_IMMUTABLE_DARK_MODE, &darkMode, sizeof(darkMode));

    {
        int corner = 2; // DWMWCP_ROUND
        DwmSetWindowAttribute(m_hwnd, 33, &corner, sizeof(corner));
    }

    // Create system tray icon
    m_tray.Create(m_hwnd, WM_APP_TRAY_ICON);

    // Install global keyboard & mouse hooks
    InputHook::UpdateHotkeys(m_config.regionHotkey, m_config.fullscreenHotkey, m_config.videoHotkey);
    InputHook::Install(m_hwnd);

    BuildLayout(winW, winH);
    if (!startInBackground) {
        ShowAndActivate();
    }
    return true;
}

void SettingsWindow::ShowAndActivate() {
    if (!m_hwnd) return;
    ShowWindow(m_hwnd, SW_SHOW);
    ShowWindow(m_hwnd, SW_RESTORE);
    SetForegroundWindow(m_hwnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void SettingsWindow::HideToTray() {
    if (!m_hwnd) return;
    if (m_recordingHotkeyCtl != CTL_NONE) {
        m_recordingHotkeyCtl = CTL_NONE;
        InputHook::SetRecordingMode(false);
    }
    ShowWindow(m_hwnd, SW_HIDE);
}

void SettingsWindow::BuildLayout(int width, int height) {
    (void)height;
    m_hitAreas.clear();

    const float pad = 22.0f;
    const float cardW = static_cast<float>(width) - pad * 2.0f;

    // Custom title bar buttons
    m_hitAreas.push_back({ CTL_BTN_CLOSE, Gdiplus::RectF(static_cast<float>(width) - 44.0f, 6.0f, 36.0f, 28.0f) });
    m_hitAreas.push_back({ CTL_BTN_MIN,   Gdiplus::RectF(static_cast<float>(width) - 82.0f, 6.0f, 36.0f, 28.0f) });

    // Quick Action Buttons (Row at y = 78)
    float actY = 78.0f;
    float actH = 38.0f;
    float actGap = 10.0f;
    float actW = (cardW - actGap * 2.0f) / 3.0f;
    m_hitAreas.push_back({ CTL_ACT_REGION,     Gdiplus::RectF(pad, actY, actW, actH) });
    m_hitAreas.push_back({ CTL_ACT_FULLSCREEN, Gdiplus::RectF(pad + actW + actGap, actY, actW, actH) });
    m_hitAreas.push_back({ CTL_ACT_VIDEO,      Gdiplus::RectF(pad + (actW + actGap) * 2.0f, actY, actW, actH) });

    // Card 1: Save Folder (y = 134, h = 104)
    float folderRowY = 172.0f;
    float btnOpenW = 54.0f;
    float btnBrowseW = 74.0f;
    float rightEdge = pad + cardW - 16.0f;
    m_hitAreas.push_back({ CTL_BTN_OPENFOLDER, Gdiplus::RectF(rightEdge - btnOpenW, folderRowY, btnOpenW, 32.0f) });
    m_hitAreas.push_back({ CTL_BTN_BROWSE,     Gdiplus::RectF(rightEdge - btnOpenW - 8.0f - btnBrowseW, folderRowY, btnBrowseW, 32.0f) });

    // Card 2: Hotkeys (y = 254, h = 152)
    float hkPillW = 196.0f;
    float hkPillH = 30.0f;
    float hkX = pad + cardW - 16.0f - hkPillW;
    m_hitAreas.push_back({ CTL_HK_REGION,     Gdiplus::RectF(hkX, 294.0f, hkPillW, hkPillH) });
    m_hitAreas.push_back({ CTL_HK_FULLSCREEN, Gdiplus::RectF(hkX, 332.0f, hkPillW, hkPillH) });
    m_hitAreas.push_back({ CTL_HK_VIDEO,      Gdiplus::RectF(hkX, 370.0f, hkPillW, hkPillH) });

    // Card 3: Preferences (y = 422, h = 132)
    float swW = 42.0f;
    float swH = 22.0f;
    float swX = pad + cardW - 16.0f - swW;
    m_hitAreas.push_back({ CTL_TOGGLE_CLIPBOARD, Gdiplus::RectF(swX, 444.0f, swW, swH) });
    m_hitAreas.push_back({ CTL_TOGGLE_NOTIFY,    Gdiplus::RectF(swX, 480.0f, swW, swH) });
    m_hitAreas.push_back({ CTL_TOGGLE_STARTUP,   Gdiplus::RectF(swX, 516.0f, swW, swH) });
}

SettingsWindow::ControlId SettingsWindow::HitTest(POINT pt) const {
    Gdiplus::PointF p(static_cast<float>(pt.x), static_cast<float>(pt.y));
    for (const auto& h : m_hitAreas) {
        if (h.rect.Contains(p)) return h.id;
    }
    return CTL_NONE;
}

void SettingsWindow::BrowseSaveFolder() {
    IFileOpenDialog* pDlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pDlg)))) {
        DWORD opts = 0;
        pDlg->GetOptions(&opts);
        pDlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        pDlg->SetTitle(L"Select Save Folder");

        if (SUCCEEDED(pDlg->Show(m_hwnd))) {
            IShellItem* pItem = nullptr;
            if (SUCCEEDED(pDlg->GetResult(&pItem))) {
                PWSTR path = nullptr;
                if (SUCCEEDED(pItem->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                    m_config.saveFolder = path;
                    ConfigManager::Save(m_config);
                    CoTaskMemFree(path);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
                pItem->Release();
            }
        }
        pDlg->Release();
    }
}

void SettingsWindow::OnControlClick(ControlId id) {
    if (m_recordingHotkeyCtl != CTL_NONE && id != m_recordingHotkeyCtl) {
        m_recordingHotkeyCtl = CTL_NONE;
        InputHook::SetRecordingMode(false);
    }

    switch (id) {
        case CTL_BTN_CLOSE:
            HideToTray();
            break;
        case CTL_BTN_MIN:
            ShowWindow(m_hwnd, SW_MINIMIZE);
            break;
        case CTL_ACT_REGION:
            TriggerRegionCapture();
            break;
        case CTL_ACT_FULLSCREEN:
            TriggerFullscreenCapture();
            break;
        case CTL_ACT_VIDEO:
            TriggerVideoCapture();
            break;
        case CTL_BTN_BROWSE:
            BrowseSaveFolder();
            break;
        case CTL_BTN_OPENFOLDER: {
            std::error_code ec;
            fs::create_directories(m_config.saveFolder, ec);
            ShellExecuteW(nullptr, L"open", m_config.saveFolder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        }
        case CTL_HK_REGION:
        case CTL_HK_FULLSCREEN:
        case CTL_HK_VIDEO:
            if (m_recordingHotkeyCtl == id) {
                m_recordingHotkeyCtl = CTL_NONE;
                InputHook::SetRecordingMode(false);
            } else {
                m_recordingHotkeyCtl = id;
                InputHook::SetRecordingMode(true);
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            break;
        case CTL_TOGGLE_CLIPBOARD:
            m_config.copyToClipboard = !m_config.copyToClipboard;
            ConfigManager::Save(m_config);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            break;
        case CTL_TOGGLE_NOTIFY:
            m_config.showNotifications = !m_config.showNotifications;
            ConfigManager::Save(m_config);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            break;
        case CTL_TOGGLE_STARTUP: {
            bool next = !m_config.runAtStartup;
            if (ConfigManager::SetRunAtStartup(next)) {
                m_config.runAtStartup = next;
                ConfigManager::Save(m_config);
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            break;
        }
        default:
            break;
    }
}

void SettingsWindow::TriggerRegionCapture() {
    if (m_overlay.IsActive()) return;
    bool wasVisible = IsWindowVisible(m_hwnd) != FALSE;
    if (wasVisible) {
        ShowWindow(m_hwnd, SW_HIDE);
        Sleep(120); // Let DWM finish hiding window before snapshot
    }

    m_overlay.Show(
        m_hInst,
        OverlayWindow::Mode::Screenshot,
        m_config.saveFolder,
        m_config.copyToClipboard,
        [this](const std::wstring& savedPath) {
            m_statusMessage = L"Saved: " + fs::path(savedPath).filename().wstring();
            if (m_config.showNotifications) {
                m_previewToast.Show(m_hInst, savedPath, m_config.copyToClipboard);
            }
        },
        nullptr
    );
}

void SettingsWindow::TriggerFullscreenCapture() {
    if (m_overlay.IsActive()) return;
    std::wstring appName;
    std::wstring saved = CaptureEngine::CaptureMonitorUnderMouseAndSave(
        m_config.saveFolder, m_config.copyToClipboard, &appName);

    if (!saved.empty()) {
        m_statusMessage = L"Fullscreen (" + appName + L") saved.";
        if (m_config.showNotifications) {
            m_previewToast.Show(m_hInst, saved, m_config.copyToClipboard);
        }
        if (IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void SettingsWindow::TriggerVideoCapture() {
    if (m_recorder.IsRecording()) {
        m_recorder.Stop();
        return;
    }
    if (m_overlay.IsActive()) return;

    if (IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
        Sleep(120);
    }

    m_overlay.Show(
        m_hInst,
        OverlayWindow::Mode::VideoSelect,
        m_config.saveFolder,
        false,
        nullptr,
        [this](const RECT& screenRect) {
            m_recorder.Start(m_hInst, m_hwnd, screenRect, m_config.saveFolder, m_config.videoFps);
        }
    );
}

void SettingsWindow::CheckForUpdatesManual() {
    if (m_checkingUpdate.exchange(true)) return;
    if (m_updateThread.joinable()) m_updateThread.join();

    m_updateThread = std::thread([this]() {
        Updater::UpdateInfo info;
        Updater::CheckStatus status = Updater::CheckForUpdate(info, 5000);
        m_lastUpdateStatus = status;
        m_lastUpdateInfo = std::move(info);
        if (m_hwnd) {
            PostMessageW(m_hwnd, WM_APP_UPDATE_CHECK_DONE, 0, 0);
        } else {
            m_checkingUpdate.store(false);
        }
    });
}

void SettingsWindow::DrawRoundedRect(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& r, float radius) const {
    float d = radius * 2.0f;
    path.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

void SettingsWindow::Render(HDC hdc) {
    RECT rc;
    GetClientRect(m_hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;

    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ old = SelectObject(memDC, bmp);

    {
        Gdiplus::Graphics g(memDC);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

        // Background (flat neutral black)
        Gdiplus::SolidBrush bgBrush(Gdiplus::Color(255, 15, 15, 15));
        g.FillRectangle(&bgBrush, 0, 0, w, h);

        Gdiplus::FontFamily ff(L"Segoe UI");
        Gdiplus::Font titleFont(&ff, 22.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font subFont(&ff, 12.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font secFont(&ff, 12.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font bodyFont(&ff, 13.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font btnFont(&ff, 13.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font smallBtnFont(&ff, 12.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);

        Gdiplus::SolidBrush txtPrimary(Gdiplus::Color(255, 245, 245, 245));
        Gdiplus::SolidBrush txtMuted(Gdiplus::Color(255, 150, 150, 150));
        Gdiplus::SolidBrush txtDark(Gdiplus::Color(255, 15, 15, 15));

        const float pad = 22.0f;
        const float cardW = static_cast<float>(w) - pad * 2.0f;

        // Header
        g.DrawString(L"SnapDark", -1, &titleFont, Gdiplus::PointF(pad, 18.0f), &txtPrimary);
        std::wstring verLabel = L"v" + Updater::GetCurrentVersion();
        g.DrawString(verLabel.c_str(), -1, &subFont, Gdiplus::PointF(pad + 114.0f, 27.0f), &txtMuted);
        g.DrawString(L"Continues running in the system tray when closed", -1, &subFont, Gdiplus::PointF(pad, 48.0f), &txtMuted);

        // Live status pill (top right)
        Gdiplus::RectF statusRc(w - 82.0f - 14.0f - 116.0f, 22.0f, 116.0f, 26.0f);
        Gdiplus::GraphicsPath sp;
        DrawRoundedRect(sp, statusRc, 13.0f);
        Gdiplus::SolidBrush statusBg(Gdiplus::Color(255, 26, 26, 26));
        Gdiplus::Pen statusBorder(Gdiplus::Color(255, 44, 44, 44), 1.0f);
        g.FillPath(&statusBg, &sp);
        g.DrawPath(&statusBorder, &sp);
        Gdiplus::SolidBrush dotBr(m_recorder.IsRecording() ? Gdiplus::Color(255, 255, 77, 106) : Gdiplus::Color(255, 230, 230, 230));
        g.FillEllipse(&dotBr, statusRc.X + 12.0f, statusRc.Y + 9.0f, 8.0f, 8.0f);
        Gdiplus::StringFormat sfCenter;
        sfCenter.SetAlignment(Gdiplus::StringAlignmentCenter);
        sfCenter.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        Gdiplus::RectF stTxtRc(statusRc.X + 16.0f, statusRc.Y, statusRc.Width - 16.0f, statusRc.Height);
        g.DrawString(m_recorder.IsRecording() ? L"Recording" : L"Ready", -1, &subFont, stTxtRc, &sfCenter, &dotBr);

        auto findRect = [&](ControlId id) -> Gdiplus::RectF {
            for (const auto& ha : m_hitAreas) {
                if (ha.id == id) return ha.rect;
            }
            return Gdiplus::RectF();
        };

        // Window border
        {
            Gdiplus::Pen winBorder(Gdiplus::Color(255, 52, 52, 52), 1.0f);
            g.SetSmoothingMode(Gdiplus::SmoothingModeNone);
            g.DrawRectangle(&winBorder, 0, 0, w - 1, h - 1);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        }

        // Title bar buttons
        {
            Gdiplus::RectF cr = findRect(CTL_BTN_CLOSE);
            Gdiplus::RectF mr = findRect(CTL_BTN_MIN);
            auto hoverBg = [&](const Gdiplus::RectF& r, Gdiplus::Color c) {
                Gdiplus::GraphicsPath p;
                DrawRoundedRect(p, r, 7.0f);
                Gdiplus::SolidBrush b(c);
                g.FillPath(&b, &p);
            };
            if (m_hoveredCtl == CTL_BTN_CLOSE) hoverBg(cr, Gdiplus::Color(255, 220, 58, 86));
            if (m_hoveredCtl == CTL_BTN_MIN) hoverBg(mr, Gdiplus::Color(255, 44, 44, 44));
            Gdiplus::Pen ic(Gdiplus::Color(255, 220, 220, 220), 1.4f);
            float cx = cr.X + cr.Width / 2, cy = cr.Y + cr.Height / 2;
            g.DrawLine(&ic, cx - 5, cy - 5, cx + 5, cy + 5);
            g.DrawLine(&ic, cx - 5, cy + 5, cx + 5, cy - 5);
            float mx = mr.X + mr.Width / 2, my = mr.Y + mr.Height / 2;
            g.DrawLine(&ic, mx - 5, my + 1, mx + 5, my + 1);
        }

        // Quick Action Buttons (white buttons with dark text)
        auto drawActionBtn = [&](ControlId id, const wchar_t* text, bool danger) {
            Gdiplus::RectF r = findRect(id);
            Gdiplus::GraphicsPath p;
            DrawRoundedRect(p, r, 10.0f);
            bool hov = (m_hoveredCtl == id);
            Gdiplus::Color fillCol;
            if (danger) {
                fillCol = hov ? Gdiplus::Color(255, 245, 85, 112) : Gdiplus::Color(255, 220, 58, 86);
            } else {
                fillCol = hov ? Gdiplus::Color(255, 224, 224, 224) : Gdiplus::Color(255, 255, 255, 255);
            }
            Gdiplus::SolidBrush fill(fillCol);
            g.FillPath(&fill, &p);
            g.DrawString(text, -1, &btnFont, r, &sfCenter, danger ? &txtPrimary : &txtDark);
        };

        drawActionBtn(CTL_ACT_REGION, L"Capture Region", false);
        drawActionBtn(CTL_ACT_FULLSCREEN, L"Fullscreen", false);
        drawActionBtn(CTL_ACT_VIDEO, m_recorder.IsRecording() ? L"Stop Recording" : L"Record Video", m_recorder.IsRecording());

        // Helper to draw flat neutral gray cards
        auto drawCard = [&](float y, float ch) {
            Gdiplus::RectF cr(pad, y, cardW, ch);
            Gdiplus::GraphicsPath cp;
            DrawRoundedRect(cp, cr, 12.0f);
            Gdiplus::SolidBrush cb(Gdiplus::Color(255, 24, 24, 24));
            Gdiplus::Pen cpen(Gdiplus::Color(255, 42, 42, 42), 1.0f);
            g.FillPath(&cb, &cp);
            g.DrawPath(&cpen, &cp);
        };

        // Card 1: Save Folder
        drawCard(134.0f, 104.0f);
        g.DrawString(L"SAVE LOCATION", -1, &secFont, Gdiplus::PointF(pad + 16.0f, 146.0f), &txtMuted);

        Gdiplus::RectF browseRc = findRect(CTL_BTN_BROWSE);
        Gdiplus::RectF openRc = findRect(CTL_BTN_OPENFOLDER);
        Gdiplus::RectF pathBox(pad + 16.0f, 172.0f, browseRc.X - (pad + 16.0f) - 8.0f, 32.0f);
        {
            Gdiplus::GraphicsPath pp;
            DrawRoundedRect(pp, pathBox, 8.0f);
            Gdiplus::SolidBrush pb(Gdiplus::Color(255, 14, 14, 14));
            Gdiplus::Pen ppen(Gdiplus::Color(255, 46, 46, 46), 1.0f);
            g.FillPath(&pb, &pp);
            g.DrawPath(&ppen, &pp);

            Gdiplus::StringFormat sfLeft;
            sfLeft.SetAlignment(Gdiplus::StringAlignmentNear);
            sfLeft.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            sfLeft.SetTrimming(Gdiplus::StringTrimmingEllipsisPath);
            sfLeft.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
            Gdiplus::RectF inner = pathBox;
            inner.X += 10.0f;
            inner.Width -= 16.0f;
            g.DrawString(m_config.saveFolder.c_str(), -1, &subFont, inner, &sfLeft, &txtPrimary);
        }

        auto drawSmallBtn = [&](ControlId id, const wchar_t* label) {
            Gdiplus::RectF r = findRect(id);
            Gdiplus::GraphicsPath p;
            DrawRoundedRect(p, r, 8.0f);
            Gdiplus::SolidBrush fill(m_hoveredCtl == id ? Gdiplus::Color(255, 224, 224, 224) : Gdiplus::Color(255, 255, 255, 255));
            g.FillPath(&fill, &p);
            g.DrawString(label, -1, &smallBtnFont, r, &sfCenter, &txtDark);
        };
        drawSmallBtn(CTL_BTN_BROWSE, L"Browse...");
        drawSmallBtn(CTL_BTN_OPENFOLDER, L"Open");

        g.DrawString(L"Fullscreen captures are saved in <Location>\\<AppName>\\.", -1, &subFont,
                     Gdiplus::PointF(pad + 16.0f, 212.0f), &txtMuted);

        // Card 2: Hotkeys
        drawCard(254.0f, 154.0f);
        g.DrawString(L"HOTKEYS  (Click to change)", -1, &secFont, Gdiplus::PointF(pad + 16.0f, 266.0f), &txtMuted);

        auto drawHotkeyRow = [&](float y, const wchar_t* label, ControlId id, const HotkeyConfig& hk) {
            g.DrawString(label, -1, &bodyFont, Gdiplus::PointF(pad + 16.0f, y + 5.0f), &txtPrimary);
            Gdiplus::RectF r = findRect(id);
            Gdiplus::GraphicsPath p;
            DrawRoundedRect(p, r, 8.0f);

            bool rec = (m_recordingHotkeyCtl == id);
            bool hov = (m_hoveredCtl == id);
            Gdiplus::SolidBrush fill(rec ? Gdiplus::Color(255, 42, 42, 42)
                                         : (hov ? Gdiplus::Color(255, 36, 36, 36) : Gdiplus::Color(255, 14, 14, 14)));
            Gdiplus::Pen border(rec ? Gdiplus::Color(255, 255, 255, 255) : Gdiplus::Color(255, 52, 52, 52), rec ? 1.5f : 1.0f);
            g.FillPath(&fill, &p);
            g.DrawPath(&border, &p);

            std::wstring txt = rec ? L"Press key / mouse..." : ConfigManager::HotkeyToString(hk);
            Gdiplus::SolidBrush tb(rec ? Gdiplus::Color(255, 255, 255, 255) : Gdiplus::Color(255, 232, 232, 232));
            g.DrawString(txt.c_str(), -1, &subFont, r, &sfCenter, &tb);
        };

        drawHotkeyRow(294.0f, L"Region Screenshot", CTL_HK_REGION, m_config.regionHotkey);
        drawHotkeyRow(332.0f, L"Fullscreen (Active Monitor)", CTL_HK_FULLSCREEN, m_config.fullscreenHotkey);
        drawHotkeyRow(370.0f, L"Video Recording (Region)", CTL_HK_VIDEO, m_config.videoHotkey);

        // Card 3: Preferences
        drawCard(422.0f, 132.0f);
        auto drawToggleRow = [&](float y, const wchar_t* label, ControlId id, bool checked) {
            g.DrawString(label, -1, &bodyFont, Gdiplus::PointF(pad + 16.0f, y + 1.0f), &txtPrimary);
            Gdiplus::RectF r = findRect(id);
            Gdiplus::GraphicsPath p;
            DrawRoundedRect(p, r, r.Height * 0.5f);
            Gdiplus::SolidBrush track(checked ? Gdiplus::Color(255, 255, 255, 255) : Gdiplus::Color(255, 56, 56, 56));
            g.FillPath(&track, &p);

            float knobSize = r.Height - 6.0f;
            float knobX = checked ? (r.X + r.Width - knobSize - 3.0f) : (r.X + 3.0f);
            Gdiplus::SolidBrush knob(checked ? Gdiplus::Color(255, 15, 15, 15) : Gdiplus::Color(255, 235, 235, 235));
            g.FillEllipse(&knob, knobX, r.Y + 3.0f, knobSize, knobSize);
        };

        drawToggleRow(444.0f, L"Automatically copy screenshots to clipboard", CTL_TOGGLE_CLIPBOARD, m_config.copyToClipboard);
        drawToggleRow(480.0f, L"Show notification after capture", CTL_TOGGLE_NOTIFY, m_config.showNotifications);
        drawToggleRow(516.0f, L"Start minimized on Windows startup", CTL_TOGGLE_STARTUP, m_config.runAtStartup);
    }

    BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, old);
    DeleteObject(bmp);
    DeleteDC(memDC);
}

LRESULT CALLBACK SettingsWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SettingsWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(m_hwnd, &ps);
            Render(hdc);
            EndPaint(m_hwnd, &ps);
            return 0;
        }

        case WM_NCHITTEST: {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ScreenToClient(m_hwnd, &pt);
            if (pt.y >= 0 && pt.y < 70 && HitTest(pt) == CTL_NONE) return HTCAPTION;
            return HTCLIENT;
        }

        case WM_SETCURSOR: {
            if (LOWORD(lParam) == HTCLIENT) {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(m_hwnd, &pt);
                SetCursor(LoadCursorW(nullptr, HitTest(pt) != CTL_NONE ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;
        }

        case WM_MOUSEMOVE: {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ControlId hov = HitTest(pt);
            if (hov != m_hoveredCtl) {
                m_hoveredCtl = hov;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONDOWN: {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            OnControlClick(HitTest(pt));
            return 0;
        }

        // Minimize to system tray when user clicks Close (X)
        case WM_CLOSE:
            HideToTray();
            return 0;

        case WM_APP_TRAY_ICON: {
            if (lParam == WM_LBUTTONDBLCLK) {
                ShowAndActivate();
            } else if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                m_tray.ShowContextMenu(m_hwnd, m_recorder.IsRecording());
            }
            return 0;
        }

        case WM_COMMAND: {
            switch (LOWORD(wParam)) {
                case ID_TRAY_REGION:     TriggerRegionCapture(); break;
                case ID_TRAY_FULLSCREEN: TriggerFullscreenCapture(); break;
                case ID_TRAY_VIDEO:      TriggerVideoCapture(); break;
                case ID_TRAY_OPENFOLDER: OnControlClick(CTL_BTN_OPENFOLDER); break;
                case ID_TRAY_SETTINGS:   ShowAndActivate(); break;
                case ID_TRAY_UPDATE:     CheckForUpdatesManual(); break;
                case ID_TRAY_EXIT:
                    m_recorder.Stop();
                    m_overlay.Close();
                    m_tray.Destroy();
                    DestroyWindow(m_hwnd);
                    PostQuitMessage(0);
                    break;
            }
            return 0;
        }

        case WM_APP_HOTKEY_REGION:
            TriggerRegionCapture();
            return 0;

        case WM_APP_HOTKEY_FULLSCREEN:
            TriggerFullscreenCapture();
            return 0;

        case WM_APP_HOTKEY_VIDEO:
            TriggerVideoCapture();
            return 0;

        case WM_APP_HOTKEY_RECORDED: {
            uint32_t mods = static_cast<uint32_t>(wParam);
            uint32_t vk   = static_cast<uint32_t>(lParam);
            if (vk != 0 && m_recordingHotkeyCtl != CTL_NONE) {
                HotkeyConfig newHk{ mods, vk };
                if (m_recordingHotkeyCtl == CTL_HK_REGION) m_config.regionHotkey = newHk;
                else if (m_recordingHotkeyCtl == CTL_HK_FULLSCREEN) m_config.fullscreenHotkey = newHk;
                else if (m_recordingHotkeyCtl == CTL_HK_VIDEO) m_config.videoHotkey = newHk;

                ConfigManager::Save(m_config);
                InputHook::UpdateHotkeys(m_config.regionHotkey, m_config.fullscreenHotkey, m_config.videoHotkey);
            }
            m_recordingHotkeyCtl = CTL_NONE;
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_APP_RECORDING_STOPPED: {
            std::wstring vidPath = m_recorder.GetLastOutputPath();
            if (!vidPath.empty() && m_config.showNotifications) {
                m_tray.ShowNotification(L"Video Recording Completed", vidPath);
            }
            if (IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_APP_UPDATE_CHECK_DONE: {
            m_checkingUpdate.store(false);
            if (m_lastUpdateStatus == Updater::CheckStatus::UpdateAvailable && m_lastUpdateInfo.available) {
                std::wstring err;
                if (Updater::DownloadAndStageUpdate(m_lastUpdateInfo, true, &err)) {
                    m_relaunchAfterUpdate = true;
                    m_recorder.Stop();
                    m_overlay.Close();
                    m_tray.Destroy();
                    DestroyWindow(m_hwnd);
                    PostQuitMessage(0);
                } else {
                    m_tray.ShowNotification(L"SnapDark Update Failed", err.empty() ? L"Could not install update." : err);
                }
            } else if (m_lastUpdateStatus == Updater::CheckStatus::UpToDate) {
                m_tray.ShowNotification(L"SnapDark", L"You are up to date (v" + Updater::GetCurrentVersion() + L").");
            } else {
                m_tray.ShowNotification(L"SnapDark", m_lastUpdateInfo.errorMessage.empty() ? L"Update check failed." : m_lastUpdateInfo.errorMessage);
            }
            return 0;
        }

        default:
            break;
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

