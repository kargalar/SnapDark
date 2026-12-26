#pragma once

#include <windows.h>
#include <gdiplus.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "CaptureEngine.h"

class OverlayWindow {
public:
    enum class Mode {
        Screenshot,
        VideoSelect
    };

    enum class Tool {
        Select,
        Pen,
        Text
    };

    using ScreenshotDoneCallback = std::function<void(const std::wstring& savedPath)>;
    using VideoRegionCallback    = std::function<void(const RECT& screenRect)>;

    OverlayWindow();
    ~OverlayWindow();

    bool Show(HINSTANCE hInst,
              Mode mode,
              const std::wstring& saveFolder,
              bool copyToClipboard,
              ScreenshotDoneCallback onScreenshotDone,
              VideoRegionCallback onVideoRegionSelected);

    void Close();
    bool IsActive() const { return m_hwnd != nullptr; }

private:
    struct Stroke {
        std::vector<Gdiplus::PointF> points;
        Gdiplus::Color color;
        float width = 3.0f;
    };

    struct TextAnnotation {
        Gdiplus::PointF pos;
        std::wstring text;
        Gdiplus::Color color;
        float fontSize = 20.0f;
    };

    struct ToolbarButton {
        int id = 0;
        Gdiplus::RectF rect;
        std::wstring label;
    };

    enum BtnId {
        BTN_PEN = 1,
        BTN_TEXT = 2,
        BTN_COLOR = 3,
        BTN_UNDO = 4,
        BTN_SAVE = 5,
        BTN_CANCEL = 6
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void BuildToolbarLayout();
    int HitTestToolbar(POINT clientPt) const;
    void HandleToolbarClick(int btnId);

    void Render(HDC hdc);
    void DrawAnnotations(Gdiplus::Graphics& g, float offsetX, float offsetY) const;
    void DrawToolbar(Gdiplus::Graphics& g) const;
    void DrawRoundedRectPath(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& r, float radius) const;

    void CommitActiveText();
    void FinalizeScreenshot(const RECT& clientSelRect);
    void FinalizeVideoRegion(const RECT& clientSelRect);

    POINT ClientToScreenPt(POINT clientPt) const;
    RECT ScreenToClientRect(const RECT& screenRc) const;
    RECT ClientToScreenRect(const RECT& clientRc) const;

    HWND m_hwnd = nullptr;
    Mode m_mode = Mode::Screenshot;
    Tool m_tool = Tool::Select;

    std::wstring m_saveFolder;
    bool m_copyToClipboard = true;
    ScreenshotDoneCallback m_onScreenshotDone;
    VideoRegionCallback m_onVideoRegionSelected;

    CapturedImage m_captured;
    std::vector<DetectedRegion> m_regions;

    // Pre-computed native GDI surfaces for sub-millisecond BitBlt rendering
    HDC m_brightDC = nullptr;
    HBITMAP m_brightBmp = nullptr;
    HGDIOBJ m_oldBrightBmp = nullptr;

    HDC m_dimDC = nullptr;
    HBITMAP m_dimBmp = nullptr;
    HGDIOBJ m_oldDimBmp = nullptr;

    // Backbuffer for flicker-free drawing
    HDC m_backDC = nullptr;
    HBITMAP m_backBmp = nullptr;
    HGDIOBJ m_oldBackBmp = nullptr;

    // Selection state (in overlay client coordinates)
    RECT m_hoverRect = {};
    RECT m_selectionRect = {};
    bool m_isDragging = false;
    bool m_hasCustomDrag = false;
    bool m_selectionLocked = false;
    POINT m_dragStart = {};

    // Annotations (in overlay client coordinates)
    std::vector<Stroke> m_strokes;
    std::vector<TextAnnotation> m_texts;
    std::vector<bool> m_undoIsStroke; // true = stroke, false = text
    bool m_isDrawingStroke = false;
    Stroke m_currentStroke;

    bool m_isTypingText = false;
    TextAnnotation m_activeText;

    int m_colorIndex = 0;
    std::vector<Gdiplus::Color> m_palette;

    // Toolbar
    Gdiplus::RectF m_toolbarBg;
    std::vector<ToolbarButton> m_buttons;
    int m_hoveredBtnId = 0;
    RECT m_toolbarMonitorClientRect = {};
};
