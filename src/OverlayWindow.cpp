#include "OverlayWindow.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <filesystem>

namespace fs = std::filesystem;

static const wchar_t* OVERLAY_CLASS_NAME = L"SnapDark_OverlayClass";

OverlayWindow::OverlayWindow() {
    m_palette = {
        Gdiplus::Color(255, 255, 77, 106),  // Coral Red
        Gdiplus::Color(255, 79, 140, 255),  // Electric Blue
        Gdiplus::Color(255, 255, 209, 102), // Amber Yellow
        Gdiplus::Color(255, 44, 229, 155),  // Mint Green
        Gdiplus::Color(255, 255, 255, 255)  // Pure White
    };
}

OverlayWindow::~OverlayWindow() {
    Close();
}

bool OverlayWindow::Show(HINSTANCE hInst,
                         Mode mode,
                         const std::wstring& saveFolder,
                         bool copyToClipboard,
                         ScreenshotDoneCallback onScreenshotDone,
                         VideoRegionCallback onVideoRegionSelected) {
    if (m_hwnd) {
        Close();
    }

    m_mode = mode;
    m_tool = Tool::Select;
    m_saveFolder = saveFolder;
    m_copyToClipboard = copyToClipboard;
    m_onScreenshotDone = std::move(onScreenshotDone);
    m_onVideoRegionSelected = std::move(onVideoRegionSelected);

    m_strokes.clear();
    m_texts.clear();
    m_undoIsStroke.clear();
    m_isDragging = false;
    m_hasCustomDrag = false;
    m_selectionLocked = false;
    m_isDrawingStroke = false;
    m_isTypingText = false;
    m_hoverRect = {};
    m_selectionRect = {};
    m_hoveredBtnId = 0;

    // 1. Collect window/control regions BEFORE showing overlay
    m_regions = CaptureEngine::CollectScreenRegions(GetCurrentProcessId());

    // 2. Capture full virtual screen BEFORE showing overlay
    m_captured = CaptureEngine::CaptureVirtualScreen();
    if (!m_captured.hBitmap) {
        return false;
    }

    // Pre-build native GDI bright + dimmed surfaces ONCE for 144Hz+ BitBlt speed
    HDC hScreenDC = GetDC(nullptr);
    int w = m_captured.width;
    int h = m_captured.height;

    m_brightDC = CreateCompatibleDC(hScreenDC);
    m_brightBmp = CreateCompatibleBitmap(hScreenDC, w, h);
    m_oldBrightBmp = SelectObject(m_brightDC, m_brightBmp);
    {
        HDC tmpDC = CreateCompatibleDC(hScreenDC);
        HGDIOBJ tmpOld = SelectObject(tmpDC, m_captured.hBitmap);
        BitBlt(m_brightDC, 0, 0, w, h, tmpDC, 0, 0, SRCCOPY);
        SelectObject(tmpDC, tmpOld);
        DeleteDC(tmpDC);
    }

    // Build pre-dimmed DIB and blit into native DDB
    m_dimDC = CreateCompatibleDC(hScreenDC);
    m_dimBmp = CreateCompatibleBitmap(hScreenDC, w, h);
    m_oldDimBmp = SelectObject(m_dimDC, m_dimBmp);
    {
        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* dimBits = nullptr;
        HBITMAP hDimDib = CreateDIBSection(hScreenDC, &bmi, DIB_RGB_COLORS, &dimBits, nullptr, 0);
        if (hDimDib && dimBits) {
            GetDIBits(hScreenDC, m_captured.hBitmap, 0, h, dimBits, &bmi, DIB_RGB_COLORS);
            // Fast integer darken (~55% brightness, neutral gray)
            BYTE* p = static_cast<BYTE*>(dimBits);
            const size_t pixelCount = static_cast<size_t>(w) * static_cast<size_t>(h);
            for (size_t i = 0; i < pixelCount; ++i) {
                p[0] = static_cast<BYTE>((p[0] * 140) >> 8); // B
                p[1] = static_cast<BYTE>((p[1] * 140) >> 8); // G
                p[2] = static_cast<BYTE>((p[2] * 140) >> 8); // R
                p += 4;
            }
            HDC tmpDC = CreateCompatibleDC(hScreenDC);
            HGDIOBJ tmpOld = SelectObject(tmpDC, hDimDib);
            BitBlt(m_dimDC, 0, 0, w, h, tmpDC, 0, 0, SRCCOPY);
            SelectObject(tmpDC, tmpOld);
            DeleteDC(tmpDC);
            DeleteObject(hDimDib);
        }
    }

    // Create backbuffer
    m_backDC = CreateCompatibleDC(hScreenDC);
    m_backBmp = CreateCompatibleBitmap(hScreenDC, w, h);
    m_oldBackBmp = SelectObject(m_backDC, m_backBmp);
    ReleaseDC(nullptr, hScreenDC);

    // Determine which monitor the mouse is currently on (for placing the bottom-center toolbar)
    POINT curPt = {};
    GetCursorPos(&curPt);
    HMONITOR hMon = MonitorFromPoint(curPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(hMon, &mi)) {
        m_toolbarMonitorClientRect = ScreenToClientRect(mi.rcMonitor);
    } else {
        m_toolbarMonitorClientRect = { 0, 0, m_captured.width, m_captured.height };
    }

    // Initial auto-detected hover region under current cursor
    RECT initScreenHover = CaptureEngine::HitTestRegion(m_regions, curPt);
    m_hoverRect = ScreenToClientRect(initScreenHover);

    BuildToolbarLayout();

    // Register window class once
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    wc.lpszClassName = OVERLAY_CLASS_NAME;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        OVERLAY_CLASS_NAME,
        L"SnapDark Overlay",
        WS_POPUP,
        m_captured.x,
        m_captured.y,
        m_captured.width,
        m_captured.height,
        nullptr,
        nullptr,
        hInst,
        this
    );

    if (!m_hwnd) {
        Close();
        return false;
    }

    ShowWindow(m_hwnd, SW_SHOW);
    SetForegroundWindow(m_hwnd);
    SetFocus(m_hwnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
    return true;
}

void OverlayWindow::Close() {
    if (m_hwnd) {
        HWND h = m_hwnd;
        m_hwnd = nullptr;
        DestroyWindow(h);
    }
    if (m_brightDC) {
        if (m_oldBrightBmp) SelectObject(m_brightDC, m_oldBrightBmp);
        if (m_brightBmp) DeleteObject(m_brightBmp);
        DeleteDC(m_brightDC);
        m_brightDC = nullptr;
        m_brightBmp = nullptr;
        m_oldBrightBmp = nullptr;
    }
    if (m_dimDC) {
        if (m_oldDimBmp) SelectObject(m_dimDC, m_oldDimBmp);
        if (m_dimBmp) DeleteObject(m_dimBmp);
        DeleteDC(m_dimDC);
        m_dimDC = nullptr;
        m_dimBmp = nullptr;
        m_oldDimBmp = nullptr;
    }
    if (m_backDC) {
        if (m_oldBackBmp) SelectObject(m_backDC, m_oldBackBmp);
        if (m_backBmp) DeleteObject(m_backBmp);
        DeleteDC(m_backDC);
        m_backDC = nullptr;
        m_backBmp = nullptr;
        m_oldBackBmp = nullptr;
    }
    m_captured.Release();
    m_regions.clear();
}

POINT OverlayWindow::ClientToScreenPt(POINT clientPt) const {
    return { clientPt.x + m_captured.x, clientPt.y + m_captured.y };
}

RECT OverlayWindow::ScreenToClientRect(const RECT& screenRc) const {
    return {
        screenRc.left - m_captured.x,
        screenRc.top - m_captured.y,
        screenRc.right - m_captured.x,
        screenRc.bottom - m_captured.y
    };
}

RECT OverlayWindow::ClientToScreenRect(const RECT& clientRc) const {
    return {
        clientRc.left + m_captured.x,
        clientRc.top + m_captured.y,
        clientRc.right + m_captured.x,
        clientRc.bottom + m_captured.y
    };
}

void OverlayWindow::BuildToolbarLayout() {
    m_buttons.clear();
    if (m_mode != Mode::Screenshot) return;

    const float padX = 6.0f;
    const float padY = 5.0f;
    const float gap = 4.0f;
    const float btnH = 26.0f;

    struct ItemDef { int id; float w; const wchar_t* label; };
    ItemDef defs[] = {
        { BTN_PEN,    56.0f, L"Pen"    },
        { BTN_TEXT,   56.0f, L"Text"   },
        { BTN_COLOR,  26.0f, L""       },
        { BTN_UNDO,   26.0f, L"↩"      },
        { BTN_SAVE,   54.0f, L"Save"   },
        { BTN_CANCEL, 26.0f, L"×"      }
    };

    float totalW = padX * 2.0f;
    for (int i = 0; i < 6; ++i) {
        totalW += defs[i].w;
        if (i < 5) totalW += gap;
    }
    float totalH = btnH + padY * 2.0f;

    float monCenterX = (m_toolbarMonitorClientRect.left + m_toolbarMonitorClientRect.right) * 0.5f;
    float monTop     = static_cast<float>(m_toolbarMonitorClientRect.top);

    float bgX = monCenterX - totalW * 0.5f;
    float bgY = monTop + 16.0f;
    m_toolbarBg = Gdiplus::RectF(bgX, bgY, totalW, totalH);

    float curX = bgX + padX;
    float curY = bgY + padY;
    for (int i = 0; i < 6; ++i) {
        ToolbarButton tb;
        tb.id = defs[i].id;
        tb.rect = Gdiplus::RectF(curX, curY, defs[i].w, btnH);
        tb.label = defs[i].label;
        m_buttons.push_back(tb);
        curX += defs[i].w + gap;
    }
}

int OverlayWindow::HitTestToolbar(POINT clientPt) const {
    if (m_mode != Mode::Screenshot) return 0;
    Gdiplus::PointF pt(static_cast<float>(clientPt.x), static_cast<float>(clientPt.y));
    for (const auto& b : m_buttons) {
        if (b.rect.Contains(pt)) return b.id;
    }
    return 0;
}

void OverlayWindow::HandleToolbarClick(int btnId) {
    if (m_isTypingText) CommitActiveText();

    switch (btnId) {
        case BTN_PEN:
            m_tool = (m_tool == Tool::Pen) ? Tool::Select : Tool::Pen;
            break;
        case BTN_TEXT:
            m_tool = (m_tool == Tool::Text) ? Tool::Select : Tool::Text;
            break;
        case BTN_COLOR:
            m_colorIndex = (m_colorIndex + 1) % static_cast<int>(m_palette.size());
            break;
        case BTN_UNDO:
            if (!m_undoIsStroke.empty()) {
                bool isStroke = m_undoIsStroke.back();
                m_undoIsStroke.pop_back();
                if (isStroke && !m_strokes.empty()) m_strokes.pop_back();
                else if (!isStroke && !m_texts.empty()) m_texts.pop_back();
            }
            break;
        case BTN_SAVE: {
            RECT target = m_selectionLocked ? m_selectionRect : m_toolbarMonitorClientRect;
            if ((target.right - target.left) > 2 && (target.bottom - target.top) > 2) {
                FinalizeScreenshot(target);
            }
            return;
        }
        case BTN_CANCEL:
            Close();
            return;
        default:
            break;
    }
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void OverlayWindow::CommitActiveText() {
    if (m_isTypingText) {
        if (!m_activeText.text.empty()) {
            m_texts.push_back(m_activeText);
            m_undoIsStroke.push_back(false);
        }
        m_isTypingText = false;
        m_activeText.text.clear();
    }
}

void OverlayWindow::FinalizeScreenshot(const RECT& clientSelRect) {
    if (m_isTypingText) CommitActiveText();

    RECT rc = clientSelRect;
    if (rc.left > rc.right) std::swap(rc.left, rc.right);
    if (rc.top > rc.bottom) std::swap(rc.top, rc.bottom);

    rc.left   = std::clamp<LONG>(rc.left, 0, m_captured.width);
    rc.top    = std::clamp<LONG>(rc.top, 0, m_captured.height);
    rc.right  = std::clamp<LONG>(rc.right, 0, m_captured.width);
    rc.bottom = std::clamp<LONG>(rc.bottom, 0, m_captured.height);

    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 1 || h <= 1 || !m_captured.hBitmap) {
        Close();
        return;
    }

    // Create final composited bitmap with annotations (only once on save)
    Gdiplus::Bitmap srcBmp(m_captured.hBitmap, nullptr);
    Gdiplus::Bitmap outBmp(w, h, PixelFormat32bppARGB);
    {
        Gdiplus::Graphics g(&outBmp);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

        g.DrawImage(&srcBmp,
                    Gdiplus::Rect(0, 0, w, h),
                    rc.left, rc.top, w, h,
                    Gdiplus::UnitPixel);

        DrawAnnotations(g, static_cast<float>(-rc.left), static_cast<float>(-rc.top));
    }

    std::error_code ec;
    fs::create_directories(m_saveFolder, ec);
    RECT screenSel = ClientToScreenRect(rc);
    std::wstring appName = CaptureEngine::HitTestAppName(m_regions, screenSel);
    std::wstring filePath = (fs::path(m_saveFolder) / CaptureEngine::BuildTimestampedFilename(appName, L"png")).wstring();

    bool saved = CaptureEngine::SaveGdiplusBitmapAsPng(&outBmp, filePath);

    if (m_copyToClipboard) {
        HBITMAP hOutBmp = nullptr;
        if (outBmp.GetHBITMAP(Gdiplus::Color(255, 0, 0, 0), &hOutBmp) == Gdiplus::Ok && hOutBmp) {
            CaptureEngine::CopyHBitmapToClipboard(hOutBmp);
            DeleteObject(hOutBmp);
        }
    }

    auto cb = m_onScreenshotDone;
    Close();
    if (cb && saved) {
        cb(filePath);
    }
}

void OverlayWindow::FinalizeVideoRegion(const RECT& clientSelRect) {
    RECT rc = clientSelRect;
    if (rc.left > rc.right) std::swap(rc.left, rc.right);
    if (rc.top > rc.bottom) std::swap(rc.top, rc.bottom);

    RECT screenRc = ClientToScreenRect(rc);
    int w = screenRc.right - screenRc.left;
    int h = screenRc.bottom - screenRc.top;

    auto cb = m_onVideoRegionSelected;
    Close();
    if (cb && w >= 16 && h >= 16) {
        cb(screenRc);
    }
}

void OverlayWindow::DrawRoundedRectPath(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& r, float radius) const {
    float d = radius * 2.0f;
    path.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

void OverlayWindow::DrawAnnotations(Gdiplus::Graphics& g, float offsetX, float offsetY) const {
    // Draw completed strokes
    auto drawStroke = [&](const Stroke& st) {
        if (st.points.size() < 2) return;
        Gdiplus::Pen pen(st.color, st.width);
        pen.SetStartCap(Gdiplus::LineCapRound);
        pen.SetEndCap(Gdiplus::LineCapRound);
        pen.SetLineJoin(Gdiplus::LineJoinRound);

        std::vector<Gdiplus::PointF> pts;
        pts.reserve(st.points.size());
        for (const auto& p : st.points) {
            pts.emplace_back(p.X + offsetX, p.Y + offsetY);
        }
        g.DrawLines(&pen, pts.data(), static_cast<INT>(pts.size()));
    };

    for (const auto& st : m_strokes) {
        drawStroke(st);
    }
    if (m_isDrawingStroke) {
        drawStroke(m_currentStroke);
    }

    // Draw text annotations
    Gdiplus::FontFamily ff(L"Segoe UI");
    auto drawTextItem = [&](const TextAnnotation& ta, bool isActive) {
        Gdiplus::Font font(&ff, ta.fontSize, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        std::wstring display = ta.text + (isActive ? L"|" : L"");
        if (display.empty()) return;

        Gdiplus::PointF pt(ta.pos.X + offsetX, ta.pos.Y + offsetY);

        if (isActive) {
            Gdiplus::RectF box;
            g.MeasureString(display.c_str(), -1, &font, pt, &box);
            box.Inflate(6.0f, 3.0f);
            Gdiplus::GraphicsPath bp;
            DrawRoundedRectPath(bp, box, 6.0f);
            Gdiplus::SolidBrush bg(Gdiplus::Color(190, 18, 18, 18));
            Gdiplus::Pen border(Gdiplus::Color(220, 255, 255, 255), 1.2f);
            g.FillPath(&bg, &bp);
            g.DrawPath(&border, &bp);
        }

        // Subtle shadow for legibility
        Gdiplus::SolidBrush shadowBrush(Gdiplus::Color(180, 0, 0, 0));
        g.DrawString(display.c_str(), -1, &font, Gdiplus::PointF(pt.X + 1.5f, pt.Y + 1.5f), &shadowBrush);

        Gdiplus::SolidBrush textBrush(ta.color);
        g.DrawString(display.c_str(), -1, &font, pt, &textBrush);
    };

    for (const auto& ta : m_texts) {
        drawTextItem(ta, false);
    }
    if (m_isTypingText) {
        drawTextItem(m_activeText, true);
    }
}

void OverlayWindow::DrawToolbar(Gdiplus::Graphics& g) const {
    if (m_mode != Mode::Screenshot || m_buttons.empty()) return;

    // Shadow
    Gdiplus::RectF shadowRc = m_toolbarBg;
    shadowRc.Y += 4.0f;
    shadowRc.Inflate(2.0f, 2.0f);
    Gdiplus::GraphicsPath shadowPath;
    DrawRoundedRectPath(shadowPath, shadowRc, 14.0f);
    Gdiplus::SolidBrush shadowBrush(Gdiplus::Color(110, 0, 0, 0));
    g.FillPath(&shadowBrush, &shadowPath);

    // Pill background (flat black/gray)
    Gdiplus::GraphicsPath bgPath;
    DrawRoundedRectPath(bgPath, m_toolbarBg, 10.0f);
    Gdiplus::SolidBrush bgBrush(Gdiplus::Color(245, 18, 18, 18));
    Gdiplus::Pen bgBorder(Gdiplus::Color(255, 48, 48, 48), 1.2f);
    g.FillPath(&bgBrush, &bgPath);
    g.DrawPath(&bgBorder, &bgPath);

    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font font(&ff, 12.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font iconFont(&ff, 13.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::StringFormat sf;
    sf.SetAlignment(Gdiplus::StringAlignmentCenter);
    sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);

    Gdiplus::SolidBrush darkText(Gdiplus::Color(255, 15, 15, 15));

    for (const auto& b : m_buttons) {
        bool isActive = (b.id == BTN_PEN && m_tool == Tool::Pen) ||
                        (b.id == BTN_TEXT && m_tool == Tool::Text);
        bool isHover = (b.id == m_hoveredBtnId);

        Gdiplus::GraphicsPath bp;
        DrawRoundedRectPath(bp, b.rect, 6.0f);

        Gdiplus::Color btnCol = Gdiplus::Color(255, 255, 255, 255);
        if (isActive) {
            btnCol = Gdiplus::Color(255, 204, 204, 204);
        } else if (isHover) {
            btnCol = Gdiplus::Color(255, 226, 226, 226);
        }
        Gdiplus::SolidBrush fill(btnCol);
        g.FillPath(&fill, &bp);

        if (b.id == BTN_COLOR) {
            // Color dot
            float cx = b.rect.X + b.rect.Width * 0.5f;
            float cy = b.rect.Y + b.rect.Height * 0.5f;
            float r = 6.0f;
            Gdiplus::SolidBrush dotBrush(m_palette[m_colorIndex]);
            Gdiplus::Pen ringPen(Gdiplus::Color(220, 30, 30, 30), 1.5f);
            g.FillEllipse(&dotBrush, cx - r, cy - r, r * 2.0f, r * 2.0f);
            g.DrawEllipse(&ringPen, cx - r, cy - r, r * 2.0f, r * 2.0f);
        } else if (b.id == BTN_PEN) {
            // Small pen icon + label
            Gdiplus::Pen iconPen(Gdiplus::Color(255, 15, 15, 15), 1.6f);
            float ix = b.rect.X + 9.0f;
            float iy = b.rect.Y + 7.0f;
            g.DrawLine(&iconPen, ix, iy + 10.0f, ix + 9.0f, iy + 1.0f);
            g.DrawLine(&iconPen, ix, iy + 10.0f, ix + 3.0f, iy + 10.0f);

            Gdiplus::RectF txtRc(b.rect.X + 16.0f, b.rect.Y, b.rect.Width - 18.0f, b.rect.Height);
            g.DrawString(b.label.c_str(), -1, &font, txtRc, &sf, &darkText);
        } else if (b.id == BTN_TEXT) {
            Gdiplus::RectF tIcon(b.rect.X + 6.0f, b.rect.Y, 14.0f, b.rect.Height);
            g.DrawString(L"T", -1, &iconFont, tIcon, &sf, &darkText);

            Gdiplus::RectF txtRc(b.rect.X + 16.0f, b.rect.Y, b.rect.Width - 18.0f, b.rect.Height);
            g.DrawString(b.label.c_str(), -1, &font, txtRc, &sf, &darkText);
        } else {
            g.DrawString(b.label.c_str(), -1, (b.id == BTN_SAVE ? &font : &iconFont), b.rect, &sf, &darkText);
        }
    }
}

void OverlayWindow::Render(HDC hdc) {
    if (!m_dimDC || !m_brightDC || !m_backDC) return;

    // 1. Hardware BitBlt pre-dimmed desktop into backbuffer (< 0.3ms!)
    BitBlt(m_backDC, 0, 0, m_captured.width, m_captured.height, m_dimDC, 0, 0, SRCCOPY);

    // Determine active highlight rect
    RECT activeRc = {};
    bool hasActive = false;
    if (m_isDragging && m_hasCustomDrag) {
        activeRc = m_selectionRect;
        hasActive = true;
    } else if (m_selectionLocked) {
        activeRc = m_selectionRect;
        hasActive = true;
    } else if (m_tool == Tool::Select && (m_hoverRect.right - m_hoverRect.left) > 0 && (m_hoverRect.bottom - m_hoverRect.top) > 0) {
        activeRc = m_hoverRect;
        hasActive = true;
    }

    int rw = 0, rh = 0;
    if (hasActive) {
        if (activeRc.left > activeRc.right) std::swap(activeRc.left, activeRc.right);
        if (activeRc.top > activeRc.bottom) std::swap(activeRc.top, activeRc.bottom);

        rw = activeRc.right - activeRc.left;
        rh = activeRc.bottom - activeRc.top;

        if (rw > 0 && rh > 0) {
            // 2. Hardware BitBlt bright un-dimmed region (< 0.1ms!)
            BitBlt(m_backDC, activeRc.left, activeRc.top, rw, rh, m_brightDC, activeRc.left, activeRc.top, SRCCOPY);
        }
    }

    // 3. Draw lightweight vector UI (border, handles, badge, annotations, toolbar)
    {
        Gdiplus::Graphics g(m_backDC);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

        if (hasActive && rw > 0 && rh > 0) {
            Gdiplus::Color accent = (m_mode == Mode::VideoSelect)
                ? Gdiplus::Color(255, 255, 77, 106)
                : Gdiplus::Color(255, 255, 255, 255);

            Gdiplus::Pen borderPen(accent, 2.0f);
            g.DrawRectangle(&borderPen, activeRc.left, activeRc.top, rw, rh);

            if (m_selectionLocked || m_hasCustomDrag) {
                Gdiplus::SolidBrush handleBrush(Gdiplus::Color(255, 255, 255, 255));
                Gdiplus::Pen handlePen(m_mode == Mode::VideoSelect ? accent : Gdiplus::Color(255, 24, 24, 24), 1.5f);
                float hs = 4.0f;
                POINT corners[4] = {
                    { activeRc.left, activeRc.top },
                    { activeRc.right, activeRc.top },
                    { activeRc.left, activeRc.bottom },
                    { activeRc.right, activeRc.bottom }
                };
                for (auto& c : corners) {
                    g.FillEllipse(&handleBrush, c.x - hs, c.y - hs, hs * 2, hs * 2);
                    g.DrawEllipse(&handlePen, c.x - hs, c.y - hs, hs * 2, hs * 2);
                }
            }

            // Compact dark dimension badge
            std::wstring dimText = std::to_wstring(rw) + L" × " + std::to_wstring(rh);
            if (m_mode == Mode::VideoSelect) {
                dimText = L"● REC  " + dimText;
            }
            Gdiplus::FontFamily ff(L"Segoe UI");
            Gdiplus::Font badgeFont(&ff, 12.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
            Gdiplus::RectF measured;
            g.MeasureString(dimText.c_str(), -1, &badgeFont, Gdiplus::PointF(0, 0), &measured);

            float bw = measured.Width + 14.0f;
            float bh = 24.0f;
            float bx = static_cast<float>(activeRc.left);
            float by = static_cast<float>(activeRc.top) - bh - 6.0f;
            if (by < 6.0f) by = static_cast<float>(activeRc.top) + 8.0f;
            if (bx + bw > m_captured.width - 6.0f) bx = m_captured.width - bw - 6.0f;

            Gdiplus::RectF badgeRc(bx, by, bw, bh);
            Gdiplus::GraphicsPath bp;
            DrawRoundedRectPath(bp, badgeRc, 6.0f);
            Gdiplus::SolidBrush badgeBg(Gdiplus::Color(235, 18, 18, 18));
            g.FillPath(&badgeBg, &bp);

            Gdiplus::StringFormat sf;
            sf.SetAlignment(Gdiplus::StringAlignmentCenter);
            sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            Gdiplus::SolidBrush badgeTxt(m_mode == Mode::VideoSelect ? accent : Gdiplus::Color(255, 245, 245, 245));
            g.DrawString(dimText.c_str(), -1, &badgeFont, badgeRc, &sf, &badgeTxt);
        }

        // Draw pen & text annotations on top
        DrawAnnotations(g, 0.0f, 0.0f);

        // Draw minimal bottom-center toolbar (Screenshot mode)
        DrawToolbar(g);
    }

    // 4. Present backbuffer to screen
    BitBlt(hdc, 0, 0, m_captured.width, m_captured.height, m_backDC, 0, 0, SRCCOPY);
}

LRESULT CALLBACK OverlayWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    OverlayWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<OverlayWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<OverlayWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT OverlayWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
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

        case WM_SETCURSOR: {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(m_hwnd, &pt);
            if (HitTestToolbar(pt) != 0) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
            } else if (m_tool == Tool::Text) {
                SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
            } else {
                SetCursor(LoadCursorW(nullptr, IDC_CROSS));
            }
            return TRUE;
        }

        case WM_MOUSEMOVE: {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };

            int newHoverBtn = HitTestToolbar(pt);
            if (newHoverBtn != m_hoveredBtnId) {
                m_hoveredBtnId = newHoverBtn;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }

            if (m_tool == Tool::Pen && m_isDrawingStroke) {
                m_currentStroke.points.emplace_back(static_cast<float>(pt.x), static_cast<float>(pt.y));
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            }

            if (m_tool == Tool::Select && m_isDragging) {
                int dx = std::abs(pt.x - m_dragStart.x);
                int dy = std::abs(pt.y - m_dragStart.y);
                if (dx >= 5 || dy >= 5) {
                    m_hasCustomDrag = true;
                    m_selectionLocked = false;
                }
                if (m_hasCustomDrag) {
                    m_selectionRect = {
                        std::min(m_dragStart.x, pt.x),
                        std::min(m_dragStart.y, pt.y),
                        std::max(m_dragStart.x, pt.x),
                        std::max(m_dragStart.y, pt.y)
                    };
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
                return 0;
            }

            if (m_tool == Tool::Select && !m_selectionLocked && newHoverBtn == 0) {
                RECT screenHover = CaptureEngine::HitTestRegion(m_regions, ClientToScreenPt(pt));
                RECT clientHover = ScreenToClientRect(screenHover);
                if (!EqualRect(&clientHover, &m_hoverRect)) {
                    m_hoverRect = clientHover;
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }
            return 0;
        }

        case WM_LBUTTONDOWN: {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };

            // Check toolbar click first
            int btnId = HitTestToolbar(pt);
            if (btnId != 0) {
                HandleToolbarClick(btnId);
                return 0;
            }

            if (m_tool == Tool::Pen) {
                if (m_isTypingText) CommitActiveText();
                m_isDrawingStroke = true;
                m_currentStroke = Stroke{};
                m_currentStroke.color = m_palette[m_colorIndex];
                m_currentStroke.width = 3.2f;
                m_currentStroke.points.emplace_back(static_cast<float>(pt.x), static_cast<float>(pt.y));
                SetCapture(m_hwnd);
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            }

            if (m_tool == Tool::Text) {
                if (m_isTypingText) CommitActiveText();
                m_isTypingText = true;
                m_activeText = TextAnnotation{};
                m_activeText.pos = Gdiplus::PointF(static_cast<float>(pt.x), static_cast<float>(pt.y) - 10.0f);
                m_activeText.color = m_palette[m_colorIndex];
                m_activeText.fontSize = 20.0f;
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            }

            // Tool::Select
            m_isDragging = true;
            m_hasCustomDrag = false;
            m_dragStart = pt;
            SetCapture(m_hwnd);
            return 0;
        }

        case WM_LBUTTONUP: {
            if (GetCapture() == m_hwnd) ReleaseCapture();

            if (m_tool == Tool::Pen && m_isDrawingStroke) {
                m_isDrawingStroke = false;
                if (m_currentStroke.points.size() >= 2) {
                    m_strokes.push_back(m_currentStroke);
                    m_undoIsStroke.push_back(true);
                }
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            }

            if (m_tool == Tool::Select && m_isDragging) {
                m_isDragging = false;
                if (m_hasCustomDrag) {
                    // User dragged a custom area -> immediately capture on release!
                    if (m_mode == Mode::VideoSelect) {
                        FinalizeVideoRegion(m_selectionRect);
                    } else {
                        FinalizeScreenshot(m_selectionRect);
                    }
                } else {
                    // Single click without dragging -> directly capture auto-detected region!
                    if (m_selectionLocked) {
                        // Clicking inside a locked selection saves it; clicking outside clears lock
                        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
                        if (PtInRect(&m_selectionRect, pt)) {
                            FinalizeScreenshot(m_selectionRect);
                        } else {
                            m_selectionLocked = false;
                            InvalidateRect(m_hwnd, nullptr, FALSE);
                        }
                    } else if ((m_hoverRect.right - m_hoverRect.left) > 2 && (m_hoverRect.bottom - m_hoverRect.top) > 2) {
                        if (m_mode == Mode::VideoSelect) {
                            FinalizeVideoRegion(m_hoverRect);
                        } else {
                            FinalizeScreenshot(m_hoverRect);
                        }
                    }
                }
                return 0;
            }
            return 0;
        }

        case WM_LBUTTONDBLCLK: {
            if (m_mode == Mode::Screenshot && m_selectionLocked) {
                POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
                if (PtInRect(&m_selectionRect, pt)) {
                    FinalizeScreenshot(m_selectionRect);
                    return 0;
                }
            }
            break;
        }

        case WM_RBUTTONDOWN: {
            if (m_isTypingText) {
                m_isTypingText = false;
                m_activeText.text.clear();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            } else if (m_tool != Tool::Select) {
                m_tool = Tool::Select;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            } else if (m_selectionLocked) {
                m_selectionLocked = false;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            } else {
                Close();
            }
            return 0;
        }

        case WM_CHAR: {
            if (m_isTypingText) {
                wchar_t ch = static_cast<wchar_t>(wParam);
                if (ch == VK_BACK) {
                    if (!m_activeText.text.empty()) m_activeText.text.pop_back();
                } else if (ch == VK_RETURN) {
                    CommitActiveText();
                } else if (ch == VK_ESCAPE) {
                    m_isTypingText = false;
                    m_activeText.text.clear();
                } else if (ch >= 32) {
                    m_activeText.text.push_back(ch);
                }
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            }
            break;
        }

        case WM_KEYDOWN: {
            if (wParam == VK_ESCAPE) {
                if (m_isTypingText) {
                    m_isTypingText = false;
                    m_activeText.text.clear();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                } else {
                    Close();
                }
                return 0;
            }
            if (wParam == VK_RETURN && !m_isTypingText) {
                if (m_mode == Mode::Screenshot) {
                    RECT target = m_selectionLocked ? m_selectionRect : m_hoverRect;
                    if ((target.right - target.left) > 2 && (target.bottom - target.top) > 2) {
                        FinalizeScreenshot(target);
                    }
                }
                return 0;
            }
            if (wParam == 'Z' && (GetKeyState(VK_CONTROL) & 0x8000)) {
                HandleToolbarClick(BTN_UNDO);
                return 0;
            }
            break;
        }

        default:
            break;
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}
