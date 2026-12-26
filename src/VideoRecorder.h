#pragma once

#include <windows.h>
#include <atomic>
#include <chrono>
#include <string>
#include <thread>

class VideoRecorder {
public:
    VideoRecorder();
    ~VideoRecorder();

    bool Start(HINSTANCE hInst, HWND notifyHwnd, const RECT& screenRect, const std::wstring& saveFolder, int fps = 30);
    void Stop();
    bool IsRecording() const { return m_recording.load(); }
    std::wstring GetLastOutputPath() const { return m_outputPath; }

private:
    void RecordLoop();
    void CreateHudAndBorder(HINSTANCE hInst);
    void DestroyHudAndBorder();

    static LRESULT CALLBACK HudWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK BorderWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void PaintHud(HDC hdc);

    HWND m_notifyHwnd = nullptr;
    HWND m_hudHwnd = nullptr;
    HWND m_borderHwnd = nullptr;
    RECT m_rect = {};
    int m_width = 0;
    int m_height = 0;
    int m_fps = 30;
    std::wstring m_outputPath;

    std::atomic<bool> m_recording{ false };
    std::thread m_worker;
    std::chrono::steady_clock::time_point m_startTime;
    bool m_stopHovered = false;
    RECT m_stopBtnRect = {};
};
