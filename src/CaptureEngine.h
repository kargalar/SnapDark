#pragma once

#include <windows.h>
#include <gdiplus.h>
#include <string>
#include <vector>

struct CapturedImage {
    HBITMAP hBitmap = nullptr;
    int x = 0;      // Virtual screen origin X
    int y = 0;      // Virtual screen origin Y
    int width = 0;
    int height = 0;

    void Release() {
        if (hBitmap) {
            DeleteObject(hBitmap);
            hBitmap = nullptr;
        }
        width = 0;
        height = 0;
    }
};

struct DetectedRegion {
    RECT rect = {};
    int zOrder = 0;        // Lower is closer to front
    bool isChild = false;
    bool isMonitor = false;
    std::wstring label;
};

class CaptureEngine {
public:
    static CapturedImage CaptureRect(const RECT& rc);
    static CapturedImage CaptureVirtualScreen();
    static std::wstring CaptureMonitorUnderMouseAndSave(const std::wstring& baseSaveFolder, bool copyToClipboard, std::wstring* outAppName = nullptr);

    static std::vector<DetectedRegion> CollectScreenRegions(DWORD excludeProcessId);
    static RECT HitTestRegion(const std::vector<DetectedRegion>& regions, POINT screenPt);
    static std::wstring HitTestAppName(const std::vector<DetectedRegion>& regions, const RECT& screenRect);

    static bool SaveGdiplusBitmapAsPng(Gdiplus::Bitmap* bmp, const std::wstring& filePath);
    static bool SaveHBitmapAsPng(HBITMAP hBitmap, const std::wstring& filePath);
    static bool CopyHBitmapToClipboard(HBITMAP hBitmap);

    static std::wstring BuildTimestampedFilename(const std::wstring& prefix, const std::wstring& ext);
    static std::wstring GetActiveAppNameForMonitor(HMONITOR hMon);
    static std::wstring GetAppNameForRect(const RECT& screenRect);
    static std::wstring SanitizeFolderName(const std::wstring& name);

private:
    static bool GetEncoderClsid(const WCHAR* format, CLSID* pClsid);
    static std::wstring GetProcessNameFromHwnd(HWND hwnd);
};
