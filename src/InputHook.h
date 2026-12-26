#pragma once

#include <windows.h>
#include <atomic>
#include <mutex>
#include <thread>
#include "Config.h"

constexpr UINT WM_APP_HOTKEY_REGION     = WM_APP + 101;
constexpr UINT WM_APP_HOTKEY_FULLSCREEN = WM_APP + 102;
constexpr UINT WM_APP_HOTKEY_VIDEO      = WM_APP + 103;
constexpr UINT WM_APP_HOTKEY_RECORDED   = WM_APP + 104; // wParam = modifiers, lParam = vkCode
constexpr UINT WM_APP_TRAY_ICON         = WM_APP + 110;
constexpr UINT WM_APP_RECORDING_STOPPED = WM_APP + 111;

class InputHook {
public:
    static bool Install(HWND targetHwnd);
    static void Uninstall();
    static void UpdateHotkeys(const HotkeyConfig& region, const HotkeyConfig& fullscreen, const HotkeyConfig& video);
    static void SetRecordingMode(bool enabled);
    static bool IsRecordingMode();

private:
    static void HookThreadProc(HANDLE readyEvent, bool* outSuccess);
    static LRESULT CALLBACK RawInputWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static void HandleRawInput(HRAWINPUT hRawInput);
    static bool DispatchHotkey(uint32_t vk, uint32_t mods, bool fromRawInput);
    static uint32_t GetCurrentModifiers();
    static bool IsModifierKey(uint32_t vk);
    static LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam);

    static HHOOK s_kbdHook;
    static HHOOK s_mouseHook;
    static HWND s_rawHwnd;
    static HWND s_targetHwnd;
    static std::thread s_hookThread;
    static std::atomic<DWORD> s_hookThreadId;
    static std::mutex s_configMutex;
    static HotkeyConfig s_region;
    static HotkeyConfig s_fullscreen;
    static HotkeyConfig s_video;
    static std::atomic<bool> s_recordingMode;
    static uint32_t s_lastTriggerVk;
    static ULONGLONG s_lastTriggerTick;
    static bool s_rawKeyDown[256];
};
