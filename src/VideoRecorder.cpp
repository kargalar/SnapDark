#include "VideoRecorder.h"
#include "CaptureEngine.h"
#include "InputHook.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <gdiplus.h>
#include <windowsx.h>
#include <filesystem>
#include <iomanip>
#include <sstream>

namespace fs = std::filesystem;

static const wchar_t* HUD_CLASS_NAME    = L"SnapDark_RecHudClass";
static const wchar_t* BORDER_CLASS_NAME = L"SnapDark_RecBorderClass";
static constexpr UINT_PTR HUD_TIMER_ID  = 1;

VideoRecorder::VideoRecorder() = default;

VideoRecorder::~VideoRecorder() {
    Stop();
}

bool VideoRecorder::Start(HINSTANCE hInst, HWND notifyHwnd, const RECT& screenRect, const std::wstring& saveFolder, int fps) {
    if (m_recording.load()) return false;

    m_notifyHwnd = notifyHwnd;
    m_rect = screenRect;
    m_width  = (m_rect.right - m_rect.left) & ~1;  // H.264 requires even dimensions
    m_height = (m_rect.bottom - m_rect.top) & ~1;
    if (m_width < 16 || m_height < 16) return false;
    m_rect.right  = m_rect.left + m_width;
    m_rect.bottom = m_rect.top + m_height;

    m_fps = (fps >= 10 && fps <= 60) ? fps : 30;

    std::error_code ec;
    fs::create_directories(saveFolder, ec);
    std::wstring appName = CaptureEngine::GetAppNameForRect(m_rect);
    m_outputPath = (fs::path(saveFolder) / CaptureEngine::BuildTimestampedFilename(appName, L"mp4")).wstring();

    m_startTime = std::chrono::steady_clock::now();
    m_recording.store(true);

    CreateHudAndBorder(hInst);

    m_worker = std::thread(&VideoRecorder::RecordLoop, this);
    return true;
}

void VideoRecorder::Stop() {
    if (!m_recording.exchange(false)) {
        DestroyHudAndBorder();
        return;
    }

    if (m_worker.joinable()) {
        m_worker.join();
    }

    DestroyHudAndBorder();

    if (m_notifyHwnd) {
        PostMessageW(m_notifyHwnd, WM_APP_RECORDING_STOPPED, 0, 0);
    }
}

void VideoRecorder::RecordLoop() {
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    IMFSinkWriter* pSinkWriter = nullptr;
    IMFMediaType* pMediaTypeOut = nullptr;
    IMFMediaType* pMediaTypeIn = nullptr;
    DWORD streamIndex = 0;

    auto cleanupMF = [&]() {
        if (pMediaTypeIn)  pMediaTypeIn->Release();
        if (pMediaTypeOut) pMediaTypeOut->Release();
        if (pSinkWriter)   pSinkWriter->Release();
        if (SUCCEEDED(hrCom)) CoUninitialize();
    };

    IMFAttributes* pAttr = nullptr;
    MFCreateAttributes(&pAttr, 1);
    if (pAttr) {
        pAttr->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    }

    HRESULT hr = MFCreateSinkWriterFromURL(m_outputPath.c_str(), nullptr, pAttr, &pSinkWriter);
    if (pAttr) pAttr->Release();
    if (FAILED(hr)) {
        m_recording.store(false);
        cleanupMF();
        return;
    }

    // Output type: H.264 MP4
    hr = MFCreateMediaType(&pMediaTypeOut);
    if (SUCCEEDED(hr)) hr = pMediaTypeOut->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr)) hr = pMediaTypeOut->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    if (SUCCEEDED(hr)) hr = pMediaTypeOut->SetUINT32(MF_MT_AVG_BITRATE, 6000000);
    if (SUCCEEDED(hr)) hr = pMediaTypeOut->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (SUCCEEDED(hr)) hr = MFSetAttributeSize(pMediaTypeOut, MF_MT_FRAME_SIZE, m_width, m_height);
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(pMediaTypeOut, MF_MT_FRAME_RATE, m_fps, 1);
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(pMediaTypeOut, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (SUCCEEDED(hr)) hr = pSinkWriter->AddStream(pMediaTypeOut, &streamIndex);

    // Input type: RGB32 top-down
    if (SUCCEEDED(hr)) hr = MFCreateMediaType(&pMediaTypeIn);
    if (SUCCEEDED(hr)) hr = pMediaTypeIn->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr)) hr = pMediaTypeIn->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (SUCCEEDED(hr)) hr = pMediaTypeIn->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (SUCCEEDED(hr)) hr = pMediaTypeIn->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(m_width * 4));
    if (SUCCEEDED(hr)) hr = MFSetAttributeSize(pMediaTypeIn, MF_MT_FRAME_SIZE, m_width, m_height);
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(pMediaTypeIn, MF_MT_FRAME_RATE, m_fps, 1);
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(pMediaTypeIn, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (SUCCEEDED(hr)) hr = pSinkWriter->SetInputMediaType(streamIndex, pMediaTypeIn, nullptr);

    if (SUCCEEDED(hr)) hr = pSinkWriter->BeginWriting();
    if (FAILED(hr)) {
        m_recording.store(false);
        cleanupMF();
        return;
    }

    // Prepare persistent GDI DIB section for fast screen capture
    HDC hScreenDC = GetDC(nullptr);
    HDC hMemDC = CreateCompatibleDC(hScreenDC);

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = m_width;
    bmi.bmiHeader.biHeight = -m_height; // top-down matching positive MF_MT_DEFAULT_STRIDE
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* dibBits = nullptr;
    HBITMAP hDib = CreateDIBSection(hScreenDC, &bmi, DIB_RGB_COLORS, &dibBits, nullptr, 0);
    HGDIOBJ oldObj = hDib ? SelectObject(hMemDC, hDib) : nullptr;

    const DWORD frameBytes = static_cast<DWORD>(m_width) * static_cast<DWORD>(m_height) * 4;
    const LONGLONG frameDuration = 10000000LL / m_fps; // 100-ns units
    const auto frameInterval = std::chrono::microseconds(1000000 / m_fps);

    auto t0 = std::chrono::steady_clock::now();
    LONGLONG lastTimestamp = -1;

    while (m_recording.load() && hDib && dibBits) {
        auto frameStart = std::chrono::steady_clock::now();

        // Capture region
        BitBlt(hMemDC, 0, 0, m_width, m_height, hScreenDC, m_rect.left, m_rect.top, SRCCOPY | CAPTUREBLT);

        // Draw cursor if inside recorded rect
        CURSORINFO ci = {};
        ci.cbSize = sizeof(ci);
        if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING)) {
            ICONINFO ii = {};
            if (GetIconInfo(ci.hCursor, &ii)) {
                int cx = ci.ptScreenPos.x - m_rect.left - static_cast<int>(ii.xHotspot);
                int cy = ci.ptScreenPos.y - m_rect.top  - static_cast<int>(ii.yHotspot);
                DrawIconEx(hMemDC, cx, cy, ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
                if (ii.hbmMask) DeleteObject(ii.hbmMask);
                if (ii.hbmColor) DeleteObject(ii.hbmColor);
            }
        }

        // Compute monotonic timestamp in 100-ns units
        auto elapsedNs = std::chrono::duration_cast<std::chrono::nanoseconds>(frameStart - t0).count();
        LONGLONG rtStart = elapsedNs / 100;
        if (rtStart <= lastTimestamp) rtStart = lastTimestamp + 1;
        lastTimestamp = rtStart;

        IMFMediaBuffer* pBuffer = nullptr;
        IMFSample* pSample = nullptr;

        if (SUCCEEDED(MFCreateMemoryBuffer(frameBytes, &pBuffer))) {
            BYTE* pData = nullptr;
            if (SUCCEEDED(pBuffer->Lock(&pData, nullptr, nullptr))) {
                memcpy(pData, dibBits, frameBytes);
                pBuffer->Unlock();
                pBuffer->SetCurrentLength(frameBytes);

                if (SUCCEEDED(MFCreateSample(&pSample))) {
                    pSample->AddBuffer(pBuffer);
                    pSample->SetSampleTime(rtStart);
                    pSample->SetSampleDuration(frameDuration);
                    pSinkWriter->WriteSample(streamIndex, pSample);
                    pSample->Release();
                }
            }
            pBuffer->Release();
        }

        auto nextTick = frameStart + frameInterval;
        auto now = std::chrono::steady_clock::now();
        if (nextTick > now) {
            std::this_thread::sleep_for(nextTick - now);
        }
    }

    if (oldObj) SelectObject(hMemDC, oldObj);
    if (hDib) DeleteObject(hDib);
    DeleteDC(hMemDC);
    ReleaseDC(nullptr, hScreenDC);

    pSinkWriter->Finalize();
    cleanupMF();
}

void VideoRecorder::CreateHudAndBorder(HINSTANCE hInst) {
    // 1. Register border class
    WNDCLASSEXW bwc = {};
    bwc.cbSize = sizeof(bwc);
    bwc.lpfnWndProc = BorderWndProc;
    bwc.hInstance = hInst;
    bwc.lpszClassName = BORDER_CLASS_NAME;
    RegisterClassExW(&bwc);

    const int pad = 3;
    int bw = m_width + pad * 2;
    int bh = m_height + pad * 2;
    m_borderHwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT,
        BORDER_CLASS_NAME,
        L"",
        WS_POPUP,
        m_rect.left - pad,
        m_rect.top - pad,
        bw,
        bh,
        nullptr,
        nullptr,
        hInst,
        this
    );
    if (m_borderHwnd) {
        SetLayeredWindowAttributes(m_borderHwnd, RGB(0, 0, 0), 230, LWA_COLORKEY | LWA_ALPHA);
        SetWindowDisplayAffinity(m_borderHwnd, WDA_EXCLUDEFROMCAPTURE);
        ShowWindow(m_borderHwnd, SW_SHOWNOACTIVATE);
    }

    // 2. Register HUD class
    WNDCLASSEXW hwc = {};
    hwc.cbSize = sizeof(hwc);
    hwc.lpfnWndProc = HudWndProc;
    hwc.hInstance = hInst;
    hwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    hwc.lpszClassName = HUD_CLASS_NAME;
    RegisterClassExW(&hwc);

    const int hudW = 196;
    const int hudH = 40;
    int hudX = (m_rect.left + m_rect.right - hudW) / 2;
    int hudY = m_rect.bottom + 12;

    // Keep HUD inside monitor bounds
    HMONITOR hMon = MonitorFromRect(&m_rect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(hMon, &mi)) {
        if (hudY + hudH > mi.rcWork.bottom - 8) {
            hudY = m_rect.top - hudH - 12;
        }
        if (hudY < mi.rcWork.top + 8) {
            hudY = mi.rcWork.bottom - hudH - 16;
        }
        if (hudX < mi.rcWork.left + 8) hudX = mi.rcWork.left + 8;
        if (hudX + hudW > mi.rcWork.right - 8) hudX = mi.rcWork.right - hudW - 8;
    }

    m_stopBtnRect = { hudW - 82, 6, hudW - 8, hudH - 6 };

    m_hudHwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        HUD_CLASS_NAME,
        L"SnapDark REC",
        WS_POPUP,
        hudX, hudY, hudW, hudH,
        nullptr, nullptr, hInst, this
    );
    if (m_hudHwnd) {
        HRGN rgn = CreateRoundRectRgn(0, 0, hudW + 1, hudH + 1, 16, 16);
        SetWindowRgn(m_hudHwnd, rgn, TRUE);
        SetWindowDisplayAffinity(m_hudHwnd, WDA_EXCLUDEFROMCAPTURE);
        ShowWindow(m_hudHwnd, SW_SHOWNOACTIVATE);
        SetTimer(m_hudHwnd, HUD_TIMER_ID, 250, nullptr);
    }
}

void VideoRecorder::DestroyHudAndBorder() {
    if (m_hudHwnd) {
        KillTimer(m_hudHwnd, HUD_TIMER_ID);
        DestroyWindow(m_hudHwnd);
        m_hudHwnd = nullptr;
    }
    if (m_borderHwnd) {
        DestroyWindow(m_borderHwnd);
        m_borderHwnd = nullptr;
    }
}

LRESULT CALLBACK VideoRecorder::BorderWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);

        HBRUSH black = CreateSolidBrush(RGB(0, 0, 0));
        FillRect(hdc, &rc, black);
        DeleteObject(black);

        HPEN pen = CreatePen(PS_SOLID, 3, RGB(255, 77, 106));
        HGDIOBJ oldPen = SelectObject(hdc, pen);
        HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        Rectangle(hdc, 1, 1, rc.right - 1, rc.bottom - 1);
        SelectObject(hdc, oldBrush);
        SelectObject(hdc, oldPen);
        DeleteObject(pen);

        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK VideoRecorder::HudWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    VideoRecorder* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<VideoRecorder*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<VideoRecorder*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_TIMER:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            self->PaintHud(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_MOUSEMOVE: {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            bool hov = PtInRect(&self->m_stopBtnRect, pt) != FALSE;
            if (hov != self->m_stopHovered) {
                self->m_stopHovered = hov;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            if (PtInRect(&self->m_stopBtnRect, pt)) {
                self->Stop();
            } else {
                // Allow dragging the HUD pill
                ReleaseCapture();
                SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            }
            return 0;
        }
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void VideoRecorder::PaintHud(HDC hdc) {
    RECT rc;
    GetClientRect(m_hudHwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;

    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ old = SelectObject(memDC, bmp);

    {
        Gdiplus::Graphics g(memDC);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

        Gdiplus::SolidBrush bg(Gdiplus::Color(255, 18, 18, 18));
        g.FillRectangle(&bg, 0, 0, w, h);

        Gdiplus::Pen border(Gdiplus::Color(255, 52, 52, 52), 1.5f);
        g.DrawRectangle(&border, 0.5f, 0.5f, w - 1.5f, h - 1.5f);

        auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - m_startTime).count();
        int mins = static_cast<int>(elapsed / 60);
        int secs = static_cast<int>(elapsed % 60);

        // Pulsing red dot
        BYTE alpha = ((elapsed % 2) == 0) ? 255 : 140;
        Gdiplus::SolidBrush dot(Gdiplus::Color(alpha, 255, 77, 106));
        g.FillEllipse(&dot, 14.0f, (h - 10.0f) * 0.5f, 10.0f, 10.0f);

        std::wstringstream ss;
        ss << std::setw(2) << std::setfill(L'0') << mins << L":"
           << std::setw(2) << std::setfill(L'0') << secs;

        Gdiplus::FontFamily ff(L"Segoe UI");
        Gdiplus::Font timeFont(&ff, 14.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush txt(Gdiplus::Color(255, 245, 245, 245));
        g.DrawString(ss.str().c_str(), -1, &timeFont, Gdiplus::PointF(32.0f, 10.0f), &txt);

        // Stop button (white with dark text)
        Gdiplus::RectF btn(
            static_cast<float>(m_stopBtnRect.left),
            static_cast<float>(m_stopBtnRect.top),
            static_cast<float>(m_stopBtnRect.right - m_stopBtnRect.left),
            static_cast<float>(m_stopBtnRect.bottom - m_stopBtnRect.top)
        );
        Gdiplus::SolidBrush btnFill(m_stopHovered ? Gdiplus::Color(255, 224, 224, 224) : Gdiplus::Color(255, 255, 255, 255));
        g.FillRectangle(&btnFill, btn);

        Gdiplus::Font btnFont(&ff, 12.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::StringFormat sf;
        sf.SetAlignment(Gdiplus::StringAlignmentCenter);
        sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        Gdiplus::SolidBrush darkText(Gdiplus::Color(255, 15, 15, 15));
        g.DrawString(L"Stop", -1, &btnFont, btn, &sf, &darkText);
    }

    BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, old);
    DeleteObject(bmp);
    DeleteDC(memDC);
}
