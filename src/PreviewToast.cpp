#include "PreviewToast.h"
#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>
#include <filesystem>

namespace fs = std::filesystem;

static const wchar_t* TOAST_CLASS_NAME = L"SnapDark_PreviewToastClass";
static constexpr UINT_PTR TOAST_TIMER_ID = 10;
static constexpr UINT TOAST_TICK_MS = 40;

PreviewToast::~PreviewToast() {
    Close();
}

void PreviewToast::Show(HINSTANCE hInst, const std::wstring& imagePath, bool copiedToClipboard) {
    Close();

    m_imagePath = imagePath;
    m_fileName = fs::path(imagePath).filename().wstring();
    m_copied = copiedToClipboard;
    m_elapsedMs = 0;
    m_mouseInside = false;
    m_closeHovered = false;

    // Load saved image and pre-scale a crisp thumbnail so rendering is instant
    std::unique_ptr<Gdiplus::Bitmap> src(Gdiplus::Bitmap::FromFile(imagePath.c_str()));
    if (!src || src->GetLastStatus() != Gdiplus::Ok) {
        return;
    }

    const int maxThumbW = 304;
    const int maxThumbH = 176;
    UINT sw = src->GetWidth();
    UINT sh = src->GetHeight();
    if (sw == 0 || sh == 0) return;

    double scale = std::min(static_cast<double>(maxThumbW) / sw, static_cast<double>(maxThumbH) / sh);
    if (scale > 1.0) scale = 1.0;
    int tw = std::max(1, static_cast<int>(sw * scale));
    int th = std::max(1, static_cast<int>(sh * scale));

    m_thumb = std::make_unique<Gdiplus::Bitmap>(tw, th, PixelFormat32bppARGB);
    {
        Gdiplus::Graphics tg(m_thumb.get());
        tg.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        tg.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        tg.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        tg.DrawImage(src.get(), 0, 0, tw, th);
    }

    // Dynamic height fitting the thumbnail cleanly (minimum nice width)
    m_width = std::max(280, tw + 16);
    int previewBoxH = std::max(110, th + 8);
    m_height = 8 + previewBoxH + 40; // top pad + preview + bottom footer
    m_closeBtnRect = { m_width - 30, 8, m_width - 8, 30 };

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    wc.lpszClassName = TOAST_CLASS_NAME;
    RegisterClassExW(&wc);

    RECT workArea = {};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    int x = workArea.right - m_width - 16;
    int y = workArea.bottom - m_height - 16;

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        TOAST_CLASS_NAME,
        L"SnapDark Preview",
        WS_POPUP,
        x, y, m_width, m_height,
        nullptr, nullptr, hInst, this
    );

    if (!m_hwnd) {
        m_thumb.reset();
        return;
    }

    HRGN rgn = CreateRoundRectRgn(0, 0, m_width + 1, m_height + 1, 18, 18);
    SetWindowRgn(m_hwnd, rgn, TRUE);

    ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    SetTimer(m_hwnd, TOAST_TIMER_ID, TOAST_TICK_MS, nullptr);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void PreviewToast::Close() {
    if (m_hwnd) {
        KillTimer(m_hwnd, TOAST_TIMER_ID);
        HWND h = m_hwnd;
        m_hwnd = nullptr;
        DestroyWindow(h);
    }
    m_thumb.reset();
}

void PreviewToast::DrawRoundedRect(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& r, float radius) const {
    float d = radius * 2.0f;
    path.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

void PreviewToast::Render(HDC hdc) {
    if (!m_hwnd) return;

    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, m_width, m_height);
    HGDIOBJ old = SelectObject(memDC, bmp);

    {
        Gdiplus::Graphics g(memDC);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

        // Card background (flat neutral dark gray)
        Gdiplus::SolidBrush bg(Gdiplus::Color(255, 20, 20, 20));
        g.FillRectangle(&bg, 0, 0, m_width, m_height);

        // Preview well
        int previewBoxH = m_height - 48;
        Gdiplus::RectF wellRc(8.0f, 8.0f, static_cast<float>(m_width - 16), static_cast<float>(previewBoxH));
        Gdiplus::GraphicsPath wellPath;
        DrawRoundedRect(wellPath, wellRc, 8.0f);
        Gdiplus::SolidBrush wellBg(Gdiplus::Color(255, 12, 12, 12));
        g.FillPath(&wellBg, &wellPath);

        if (m_thumb) {
            int tw = static_cast<int>(m_thumb->GetWidth());
            int th = static_cast<int>(m_thumb->GetHeight());
            float tx = wellRc.X + (wellRc.Width - tw) * 0.5f;
            float ty = wellRc.Y + (wellRc.Height - th) * 0.5f;

            g.SetClip(&wellPath);
            g.DrawImage(m_thumb.get(), tx, ty, static_cast<float>(tw), static_cast<float>(th));
            g.ResetClip();
        }

        Gdiplus::Pen wellBorder(Gdiplus::Color(255, 42, 42, 42), 1.0f);
        g.DrawPath(&wellBorder, &wellPath);

        // Close button (top-right white circle)
        Gdiplus::RectF cRc(
            static_cast<float>(m_closeBtnRect.left),
            static_cast<float>(m_closeBtnRect.top),
            static_cast<float>(m_closeBtnRect.right - m_closeBtnRect.left),
            static_cast<float>(m_closeBtnRect.bottom - m_closeBtnRect.top)
        );
        Gdiplus::SolidBrush cBg(m_closeHovered ? Gdiplus::Color(255, 224, 224, 224) : Gdiplus::Color(240, 255, 255, 255));
        g.FillEllipse(&cBg, cRc);
        Gdiplus::FontFamily ff(L"Segoe UI");
        Gdiplus::Font closeFont(&ff, 12.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::StringFormat sfCenter;
        sfCenter.SetAlignment(Gdiplus::StringAlignmentCenter);
        sfCenter.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        Gdiplus::SolidBrush darkIcon(Gdiplus::Color(255, 15, 15, 15));
        Gdiplus::SolidBrush white(Gdiplus::Color(255, 245, 245, 245));
        g.DrawString(L"×", -1, &closeFont, cRc, &sfCenter, &darkIcon);

        // Footer text: filename + subtle status
        float footerY = static_cast<float>(m_height - 36);
        Gdiplus::Font nameFont(&ff, 11.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font subFont(&ff, 10.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush txtMuted(Gdiplus::Color(255, 150, 150, 150));

        Gdiplus::StringFormat sfLeft;
        sfLeft.SetAlignment(Gdiplus::StringAlignmentNear);
        sfLeft.SetLineAlignment(Gdiplus::StringAlignmentNear);
        sfLeft.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        sfLeft.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

        Gdiplus::RectF nameRc(12.0f, footerY, static_cast<float>(m_width - 24), 16.0f);
        g.DrawString(m_fileName.c_str(), -1, &nameFont, nameRc, &sfLeft, &white);

        std::wstring sub = m_copied ? L"Copied to clipboard  •  Click to open" : L"Saved  •  Click to open";
        Gdiplus::RectF subRc(12.0f, footerY + 15.0f, static_cast<float>(m_width - 24), 15.0f);
        g.DrawString(sub.c_str(), -1, &subFont, subRc, &sfLeft, &txtMuted);

        // Subtle outer border
        Gdiplus::RectF outerRc(0.5f, 0.5f, static_cast<float>(m_width - 1), static_cast<float>(m_height - 1));
        Gdiplus::GraphicsPath outerPath;
        DrawRoundedRect(outerPath, outerRc, 9.0f);
        Gdiplus::Pen outerPen(Gdiplus::Color(255, 52, 52, 52), 1.2f);
        g.DrawPath(&outerPen, &outerPath);

        // Thin progress bar at bottom edge
        float ratio = 1.0f - std::clamp(static_cast<float>(m_elapsedMs) / static_cast<float>(m_durationMs), 0.0f, 1.0f);
        Gdiplus::SolidBrush progBrush(Gdiplus::Color(255, 255, 255, 255));
        g.FillRectangle(&progBrush, 0.0f, static_cast<float>(m_height - 3), static_cast<float>(m_width) * ratio, 3.0f);
    }

    BitBlt(hdc, 0, 0, m_width, m_height, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, old);
    DeleteObject(bmp);
    DeleteDC(memDC);
}

LRESULT CALLBACK PreviewToast::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PreviewToast* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<PreviewToast*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<PreviewToast*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT PreviewToast::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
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

        case WM_TIMER:
            if (wParam == TOAST_TIMER_ID) {
                if (!m_mouseInside) {
                    m_elapsedMs += TOAST_TICK_MS;
                    if (m_elapsedMs >= m_durationMs) {
                        Close();
                        return 0;
                    }
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }
            return 0;

        case WM_MOUSEMOVE: {
            if (!m_mouseInside) {
                m_mouseInside = true;
                TRACKMOUSEEVENT tme = {};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = m_hwnd;
                TrackMouseEvent(&tme);
            }
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            bool hov = PtInRect(&m_closeBtnRect, pt) != FALSE;
            if (hov != m_closeHovered) {
                m_closeHovered = hov;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            m_mouseInside = false;
            m_closeHovered = false;
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;

        case WM_LBUTTONDOWN: {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            if (PtInRect(&m_closeBtnRect, pt)) {
                Close();
            } else {
                std::wstring path = m_imagePath;
                Close();
                if (!path.empty()) {
                    ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                }
            }
            return 0;
        }

        case WM_RBUTTONDOWN: {
            std::wstring path = m_imagePath;
            Close();
            if (!path.empty()) {
                std::wstring args = L"/select,\"" + path + L"\"";
                ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
            }
            return 0;
        }

        default:
            break;
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}
