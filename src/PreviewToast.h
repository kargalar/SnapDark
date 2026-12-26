#pragma once

#include <windows.h>
#include <gdiplus.h>
#include <memory>
#include <string>

class PreviewToast {
public:
    PreviewToast() = default;
    ~PreviewToast();

    void Show(HINSTANCE hInst, const std::wstring& imagePath, bool copiedToClipboard);
    void Close();

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);
    void Render(HDC hdc);
    void DrawRoundedRect(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& r, float radius) const;

    HWND m_hwnd = nullptr;
    std::wstring m_imagePath;
    std::wstring m_fileName;
    bool m_copied = false;
    std::unique_ptr<Gdiplus::Bitmap> m_thumb;

    int m_width = 320;
    int m_height = 224;
    int m_elapsedMs = 0;
    int m_durationMs = 4500;
    bool m_mouseInside = false;
    bool m_closeHovered = false;
    RECT m_closeBtnRect = {};
};
