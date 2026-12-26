#include "CaptureEngine.h"
#include <dwmapi.h>
#include <psapi.h>
#include <filesystem>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <ctime>

namespace fs = std::filesystem;

CapturedImage CaptureEngine::CaptureRect(const RECT& rc) {
    CapturedImage img;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return img;

    HDC hScreenDC = GetDC(nullptr);
    HDC hMemDC = CreateCompatibleDC(hScreenDC);

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(hScreenDC, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (hBmp) {
        HGDIOBJ oldObj = SelectObject(hMemDC, hBmp);
        BitBlt(hMemDC, 0, 0, w, h, hScreenDC, rc.left, rc.top, SRCCOPY | CAPTUREBLT);
        SelectObject(hMemDC, oldObj);

        img.hBitmap = hBmp;
        img.x = rc.left;
        img.y = rc.top;
        img.width = w;
        img.height = h;
    }

    DeleteDC(hMemDC);
    ReleaseDC(nullptr, hScreenDC);
    return img;
}

CapturedImage CaptureEngine::CaptureVirtualScreen() {
    RECT rc;
    rc.left   = GetSystemMetrics(SM_XVIRTUALSCREEN);
    rc.top    = GetSystemMetrics(SM_YVIRTUALSCREEN);
    rc.right  = rc.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
    rc.bottom = rc.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
    return CaptureRect(rc);
}

std::wstring CaptureEngine::SanitizeFolderName(const std::wstring& name) {
    std::wstring out;
    out.reserve(name.size());
    for (wchar_t c : name) {
        if (c == L'\\' || c == L'/' || c == L':' || c == L'*' ||
            c == L'?' || c == L'"' || c == L'<' || c == L'>' || c == L'|') {
            out.push_back(L'_');
        } else if (c >= 32) {
            out.push_back(c);
        }
    }
    while (!out.empty() && (out.back() == L' ' || out.back() == L'.')) out.pop_back();
    while (!out.empty() && out.front() == L' ') out.erase(out.begin());
    if (out.empty()) out = L"Desktop";
    return out;
}

std::wstring CaptureEngine::GetProcessNameFromHwnd(HWND hwnd) {
    if (!hwnd) return L"";
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) return L"";

    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return L"";

    wchar_t pathBuf[MAX_PATH * 2] = {};
    DWORD size = MAX_PATH * 2;
    std::wstring procName;
    if (QueryFullProcessImageNameW(hProc, 0, pathBuf, &size)) {
        fs::path p(pathBuf);
        procName = p.stem().wstring();
    }
    CloseHandle(hProc);
    return procName;
}

std::wstring CaptureEngine::GetActiveAppNameForMonitor(HMONITOR hMon) {
    auto isShellWindow = [](HWND hwnd, const std::wstring& procName) -> bool {
        if (procName.empty()) return true;
        std::wstring lower = procName;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);
        if (lower == L"explorer") {
            wchar_t cls[128] = {};
            GetClassNameW(hwnd, cls, 128);
            std::wstring c(cls);
            if (c == L"Progman" || c == L"WorkerW" || c == L"Shell_TrayWnd" || c == L"Shell_SecondaryTrayWnd") {
                return true;
            }
        }
        return false;
    };

    // 1. Check foreground window first if it resides on the target monitor
    HWND fg = GetForegroundWindow();
    if (fg && IsWindowVisible(fg) && !IsIconic(fg)) {
        if (MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST) == hMon) {
            std::wstring name = GetProcessNameFromHwnd(fg);
            if (!isShellWindow(fg, name)) {
                return SanitizeFolderName(name);
            }
        }
    }

    // 2. Otherwise find the topmost visible app window on that monitor
    struct SearchCtx {
        HMONITOR targetMon;
        DWORD selfPid;
        std::wstring foundName;
    } ctx{ hMon, GetCurrentProcessId(), L"" };

    EnumWindows([](HWND hwnd, LPARAM lParam) -> BOOL {
        auto* c = reinterpret_cast<SearchCtx*>(lParam);
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == c->selfPid) return TRUE;

        BOOL cloaked = FALSE;
        DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
        if (cloaked) return TRUE;

        LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if (exStyle & WS_EX_TOOLWINDOW) return TRUE;

        RECT rc = {};
        if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) {
            GetWindowRect(hwnd, &rc);
        }
        if ((rc.right - rc.left) < 50 || (rc.bottom - rc.top) < 50) return TRUE;

        if (MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) == c->targetMon) {
            std::wstring name = GetProcessNameFromHwnd(hwnd);
            std::wstring lower = name;
            std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);
            if (lower == L"explorer") {
                wchar_t cls[128] = {};
                GetClassNameW(hwnd, cls, 128);
                std::wstring clsStr(cls);
                if (clsStr == L"Progman" || clsStr == L"WorkerW" || clsStr == L"Shell_TrayWnd" || clsStr == L"Shell_SecondaryTrayWnd") {
                    return TRUE;
                }
            }
            if (!name.empty()) {
                c->foundName = SanitizeFolderName(name);
                return FALSE; // Found topmost app on this monitor
            }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    if (!ctx.foundName.empty()) return ctx.foundName;
    return L"Desktop";
}

std::wstring CaptureEngine::BuildTimestampedFilename(const std::wstring& prefix, const std::wstring& ext) {
    std::time_t now = std::time(nullptr);
    std::tm tmNow = {};
    localtime_s(&tmNow, &now);

    std::wstring cleanPrefix = SanitizeFolderName(prefix);
    std::wstringstream ss;
    ss << cleanPrefix << L"_"
       << std::put_time(&tmNow, L"%Y-%m-%d_%H-%M-%S")
       << L"." << ext;
    return ss.str();
}

std::wstring CaptureEngine::CaptureMonitorUnderMouseAndSave(const std::wstring& baseSaveFolder, bool copyToClipboard, std::wstring* outAppName) {
    POINT pt = {};
    GetCursorPos(&pt);

    HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMon, &mi)) {
        return L"";
    }

    std::wstring appName = GetActiveAppNameForMonitor(hMon);
    if (outAppName) *outAppName = appName;

    CapturedImage img = CaptureRect(mi.rcMonitor);
    if (!img.hBitmap) return L"";

    fs::path targetDir = fs::path(baseSaveFolder) / appName;
    std::error_code ec;
    fs::create_directories(targetDir, ec);

    std::wstring filePath = (targetDir / BuildTimestampedFilename(appName, L"png")).wstring();
    bool saved = SaveHBitmapAsPng(img.hBitmap, filePath);

    if (copyToClipboard) {
        CopyHBitmapToClipboard(img.hBitmap);
    }

    img.Release();
    return saved ? filePath : L"";
}

std::vector<DetectedRegion> CaptureEngine::CollectScreenRegions(DWORD excludeProcessId) {
    struct Collector {
        DWORD excludePid;
        int zCounter = 0;
        std::vector<DetectedRegion> regions;
    } col{ excludeProcessId, 0, {} };

    // 1. Enumerate visible top-level windows in Z-order
    EnumWindows([](HWND hwnd, LPARAM lParam) -> BOOL {
        auto* c = reinterpret_cast<Collector*>(lParam);
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == c->excludePid) return TRUE;

        BOOL cloaked = FALSE;
        DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
        if (cloaked) return TRUE;

        wchar_t cls[128] = {};
        GetClassNameW(hwnd, cls, 128);
        std::wstring clsStr(cls);
        if (clsStr == L"Progman" || clsStr == L"WorkerW" || clsStr == L"Windows.UI.Core.CoreWindow") {
            return TRUE;
        }

        RECT rc = {};
        if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) {
            GetWindowRect(hwnd, &rc);
        }

        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;
        if (w < 24 || h < 24) return TRUE;

        int z = c->zCounter++;
        std::wstring procName = GetProcessNameFromHwnd(hwnd);
        std::wstring cleanProc = procName.empty() ? L"Desktop" : SanitizeFolderName(procName);

        DetectedRegion winReg;
        winReg.rect = rc;
        winReg.zOrder = z;
        winReg.isChild = false;
        winReg.isMonitor = false;
        winReg.label = cleanProc;
        c->regions.push_back(winReg);

        // Also collect visible child panels/controls inside this top-level window
        struct ChildCtx {
            Collector* col;
            RECT parentRect;
            int zOrder;
            int count;
        } childCtx{ c, rc, z, 0 };

        EnumChildWindows(hwnd, [](HWND child, LPARAM lp) -> BOOL {
            auto* cc = reinterpret_cast<ChildCtx*>(lp);
            if (cc->count > 64) return FALSE; // Keep snappy
            if (!IsWindowVisible(child)) return TRUE;

            RECT crc = {};
            if (!GetWindowRect(child, &crc)) return TRUE;

            RECT clipped = {};
            if (!IntersectRect(&clipped, &crc, &cc->parentRect)) return TRUE;

            int cw = clipped.right - clipped.left;
            int ch = clipped.bottom - clipped.top;
            int pw = cc->parentRect.right - cc->parentRect.left;
            int ph = cc->parentRect.bottom - cc->parentRect.top;

            if (cw >= 32 && ch >= 32 && (cw < pw - 8 || ch < ph - 8)) {
                DetectedRegion cr;
                cr.rect = clipped;
                cr.zOrder = cc->zOrder;
                cr.isChild = true;
                cr.isMonitor = false;
                cc->col->regions.push_back(cr);
                cc->count++;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&childCtx));

        return TRUE;
    }, reinterpret_cast<LPARAM>(&col));

    // 2. Add monitors as fallback regions
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hMon, HDC, LPRECT, LPARAM lParam) -> BOOL {
        auto* c = reinterpret_cast<Collector*>(lParam);
        MONITORINFO mi = {};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(hMon, &mi)) {
            DetectedRegion mr;
            mr.rect = mi.rcMonitor;
            mr.zOrder = 100000;
            mr.isChild = false;
            mr.isMonitor = true;
            mr.label = L"Desktop";
            c->regions.push_back(mr);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&col));

    return col.regions;
}

RECT CaptureEngine::HitTestRegion(const std::vector<DetectedRegion>& regions, POINT screenPt) {
    int bestWindowZ = INT_MAX;
    RECT bestWindowRect = {};
    bool foundWindow = false;

    // First find the front-most (lowest zOrder) top-level window or monitor containing screenPt
    for (const auto& r : regions) {
        if (!r.isChild && PtInRect(&r.rect, screenPt)) {
            if (r.zOrder < bestWindowZ) {
                bestWindowZ = r.zOrder;
                bestWindowRect = r.rect;
                foundWindow = true;
            }
        }
    }

    if (!foundWindow) {
        return { 0, 0, 0, 0 };
    }

    // If that front-most window has a child control containing screenPt, pick the smallest containing child
    long long bestChildArea = LLONG_MAX;
    RECT bestChildRect = bestWindowRect;
    bool foundChild = false;

    for (const auto& r : regions) {
        if (r.isChild && r.zOrder == bestWindowZ && PtInRect(&r.rect, screenPt)) {
            long long area = static_cast<long long>(r.rect.right - r.rect.left) *
                             static_cast<long long>(r.rect.bottom - r.rect.top);
            if (area < bestChildArea) {
                bestChildArea = area;
                bestChildRect = r.rect;
                foundChild = true;
            }
        }
    }

    return foundChild ? bestChildRect : bestWindowRect;
}

std::wstring CaptureEngine::HitTestAppName(const std::vector<DetectedRegion>& regions, const RECT& screenRect) {
    POINT center = {
        (screenRect.left + screenRect.right) / 2,
        (screenRect.top + screenRect.bottom) / 2
    };

    int bestZ = INT_MAX;
    std::wstring bestLabel;

    // 1. Front-most top-level window containing the center of the captured region
    for (const auto& r : regions) {
        if (!r.isChild && !r.isMonitor && !r.label.empty() && PtInRect(&r.rect, center)) {
            if (r.zOrder < bestZ) {
                bestZ = r.zOrder;
                bestLabel = r.label;
            }
        }
    }
    if (!bestLabel.empty()) return bestLabel;

    // 2. Fallback: front-most top-level window with largest intersection with screenRect
    long long bestArea = 0;
    for (const auto& r : regions) {
        if (!r.isChild && !r.isMonitor && !r.label.empty()) {
            RECT inter = {};
            if (IntersectRect(&inter, &r.rect, &screenRect)) {
                long long area = static_cast<long long>(inter.right - inter.left) *
                                 static_cast<long long>(inter.bottom - inter.top);
                if (area > bestArea) {
                    bestArea = area;
                    bestLabel = r.label;
                }
            }
        }
    }
    return bestLabel.empty() ? L"Desktop" : bestLabel;
}

std::wstring CaptureEngine::GetAppNameForRect(const RECT& screenRect) {
    auto regions = CollectScreenRegions(GetCurrentProcessId());
    return HitTestAppName(regions, screenRect);
}

bool CaptureEngine::GetEncoderClsid(const WCHAR* format, CLSID* pClsid) {
    UINT num = 0;
    UINT size = 0;
    Gdiplus::GetImageEncodersSize(&num, &size);
    if (size == 0) return false;

    std::vector<BYTE> buffer(size);
    auto* pInfo = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buffer.data());
    Gdiplus::GetImageEncoders(num, size, pInfo);

    for (UINT i = 0; i < num; ++i) {
        if (wcscmp(pInfo[i].MimeType, format) == 0) {
            *pClsid = pInfo[i].Clsid;
            return true;
        }
    }
    return false;
}

bool CaptureEngine::SaveGdiplusBitmapAsPng(Gdiplus::Bitmap* bmp, const std::wstring& filePath) {
    if (!bmp) return false;
    CLSID pngClsid;
    if (!GetEncoderClsid(L"image/png", &pngClsid)) return false;
    return bmp->Save(filePath.c_str(), &pngClsid, nullptr) == Gdiplus::Ok;
}

bool CaptureEngine::SaveHBitmapAsPng(HBITMAP hBitmap, const std::wstring& filePath) {
    if (!hBitmap) return false;
    Gdiplus::Bitmap bmp(hBitmap, nullptr);
    return SaveGdiplusBitmapAsPng(&bmp, filePath);
}

bool CaptureEngine::CopyHBitmapToClipboard(HBITMAP hBitmap) {
    if (!hBitmap) return false;

    BITMAP bm = {};
    if (!GetObjectW(hBitmap, sizeof(bm), &bm)) return false;

    BITMAPINFOHEADER bih = {};
    bih.biSize = sizeof(BITMAPINFOHEADER);
    bih.biWidth = bm.bmWidth;
    bih.biHeight = bm.bmHeight; // bottom-up DIB for maximum clipboard compatibility
    bih.biPlanes = 1;
    bih.biBitCount = 32;
    bih.biCompression = BI_RGB;

    DWORD imageSize = static_cast<DWORD>(bm.bmWidth) * static_cast<DWORD>(bm.bmHeight) * 4;
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + imageSize);
    if (!hMem) return false;

    void* ptr = GlobalLock(hMem);
    if (!ptr) {
        GlobalFree(hMem);
        return false;
    }

    memcpy(ptr, &bih, sizeof(BITMAPINFOHEADER));
    BYTE* pixels = static_cast<BYTE*>(ptr) + sizeof(BITMAPINFOHEADER);

    HDC hdc = GetDC(nullptr);
    BITMAPINFO bi = {};
    bi.bmiHeader = bih;
    GetDIBits(hdc, hBitmap, 0, bm.bmHeight, pixels, &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);

    GlobalUnlock(hMem);

    if (!OpenClipboard(nullptr)) {
        GlobalFree(hMem);
        return false;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_DIB, hMem)) {
        GlobalFree(hMem);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}
