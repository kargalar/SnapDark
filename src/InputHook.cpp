#include "InputHook.h"
#include <vector>

HHOOK InputHook::s_kbdHook = nullptr;
HHOOK InputHook::s_mouseHook = nullptr;
HWND InputHook::s_rawHwnd = nullptr;
HWND InputHook::s_targetHwnd = nullptr;
std::thread InputHook::s_hookThread;
std::atomic<DWORD> InputHook::s_hookThreadId{ 0 };
std::mutex InputHook::s_configMutex;
HotkeyConfig InputHook::s_region = { MOD_ALT, VK_XBUTTON1 };
HotkeyConfig InputHook::s_fullscreen = { 0, VK_SNAPSHOT };
HotkeyConfig InputHook::s_video = { MOD_SHIFT | MOD_ALT, VK_XBUTTON1 };
std::atomic<bool> InputHook::s_recordingMode{ false };
uint32_t InputHook::s_lastTriggerVk = 0;
ULONGLONG InputHook::s_lastTriggerTick = 0;
bool InputHook::s_rawKeyDown[256] = {};

static const wchar_t* RAW_INPUT_CLASS_NAME = L"SnapDark_RawInputSinkClass";

bool InputHook::Install(HWND targetHwnd) {
    Uninstall();
    s_targetHwnd = targetHwnd;
    s_lastTriggerVk = 0;
    s_lastTriggerTick = 0;
    for (bool& k : s_rawKeyDown) k = false;

    HANDLE readyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!readyEvent) return false;

    bool success = false;
    s_hookThread = std::thread(HookThreadProc, readyEvent, &success);
    WaitForSingleObject(readyEvent, 5000);
    CloseHandle(readyEvent);

    if (!success) {
        Uninstall();
    }
    return success;
}

void InputHook::Uninstall() {
    DWORD tid = s_hookThreadId.load();
    if (tid != 0) {
        PostThreadMessageW(tid, WM_QUIT, 0, 0);
    }
    if (s_hookThread.joinable()) {
        s_hookThread.join();
    }
    s_hookThreadId.store(0);
    s_kbdHook = nullptr;
    s_mouseHook = nullptr;
    s_rawHwnd = nullptr;
    s_targetHwnd = nullptr;
}

void InputHook::UpdateHotkeys(const HotkeyConfig& region, const HotkeyConfig& fullscreen, const HotkeyConfig& video) {
    std::lock_guard<std::mutex> lock(s_configMutex);
    s_region = region;
    s_fullscreen = fullscreen;
    s_video = video;
}

void InputHook::SetRecordingMode(bool enabled) {
    s_recordingMode.store(enabled);
}

bool InputHook::IsRecordingMode() {
    return s_recordingMode.load();
}

uint32_t InputHook::GetCurrentModifiers() {
    uint32_t mods = 0;
    if (GetAsyncKeyState(VK_MENU) & 0x8000)    mods |= MOD_ALT;
    if (GetAsyncKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
    if (GetAsyncKeyState(VK_SHIFT) & 0x8000)   mods |= MOD_SHIFT;
    if ((GetAsyncKeyState(VK_LWIN) & 0x8000) || (GetAsyncKeyState(VK_RWIN) & 0x8000)) mods |= MOD_WIN;
    return mods;
}

bool InputHook::IsModifierKey(uint32_t vk) {
    return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
           vk == VK_LWIN || vk == VK_RWIN;
}

bool InputHook::DispatchHotkey(uint32_t vk, uint32_t mods, bool fromRawInput) {
    if (vk == 0 || IsModifierKey(vk) || !s_targetHwnd) {
        return false;
    }

    ULONGLONG now = GetTickCount64();
    if (fromRawInput && vk == s_lastTriggerVk && (now - s_lastTriggerTick) < 150) {
        return false;
    }

    if (s_recordingMode.load()) {
        if (vk == VK_ESCAPE) {
            s_recordingMode.store(false);
            s_lastTriggerVk = vk;
            s_lastTriggerTick = now;
            PostMessageW(s_targetHwnd, WM_APP_HOTKEY_RECORDED, 0, 0);
            return true;
        }
        s_recordingMode.store(false);
        s_lastTriggerVk = vk;
        s_lastTriggerTick = now;
        PostMessageW(s_targetHwnd, WM_APP_HOTKEY_RECORDED, static_cast<WPARAM>(mods), static_cast<LPARAM>(vk));
        return true;
    }

    HotkeyConfig region, fullscreen, video;
    {
        std::lock_guard<std::mutex> lock(s_configMutex);
        region = s_region;
        fullscreen = s_fullscreen;
        video = s_video;
    }

    HotkeyConfig pressed{ mods, vk };
    // Check video (more specific modifiers like Shift+Alt+XButton1) before region (Alt+XButton1)
    if (video.vkCode != 0 && pressed == video) {
        s_lastTriggerVk = vk;
        s_lastTriggerTick = now;
        PostMessageW(s_targetHwnd, WM_APP_HOTKEY_VIDEO, 0, 0);
        return true;
    }
    if (region.vkCode != 0 && pressed == region) {
        s_lastTriggerVk = vk;
        s_lastTriggerTick = now;
        PostMessageW(s_targetHwnd, WM_APP_HOTKEY_REGION, 0, 0);
        return true;
    }
    if (fullscreen.vkCode != 0 && pressed == fullscreen) {
        s_lastTriggerVk = vk;
        s_lastTriggerTick = now;
        PostMessageW(s_targetHwnd, WM_APP_HOTKEY_FULLSCREEN, 0, 0);
        return true;
    }

    return false;
}

void InputHook::HookThreadProc(HANDLE readyEvent, bool* outSuccess) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    // Ensure message queue is created before signalling ready
    MSG msg = {};
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    s_hookThreadId.store(GetCurrentThreadId());

    HINSTANCE hInst = GetModuleHandleW(nullptr);

    // 1. Primary: Low-level hooks on a dedicated non-blocking thread
    s_kbdHook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, hInst, 0);
    s_mouseHook = SetWindowsHookExW(WH_MOUSE_LL, LowLevelMouseProc, hInst, 0);

    // 2. Fallback: Raw Input (RIDEV_INPUTSINK) for apps/games that bypass or swallow normal input
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = RawInputWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = RAW_INPUT_CLASS_NAME;
    RegisterClassExW(&wc);

    s_rawHwnd = CreateWindowExW(
        0,
        RAW_INPUT_CLASS_NAME,
        L"",
        0,
        0, 0, 0, 0,
        HWND_MESSAGE,
        nullptr,
        hInst,
        nullptr
    );

    if (s_rawHwnd) {
        RAWINPUTDEVICE rids[2] = {};
        // Keyboard
        rids[0].usUsagePage = 0x01;
        rids[0].usUsage = 0x06;
        rids[0].dwFlags = RIDEV_INPUTSINK;
        rids[0].hwndTarget = s_rawHwnd;
        // Mouse
        rids[1].usUsagePage = 0x01;
        rids[1].usUsage = 0x02;
        rids[1].dwFlags = RIDEV_INPUTSINK;
        rids[1].hwndTarget = s_rawHwnd;
        RegisterRawInputDevices(rids, 2, sizeof(RAWINPUTDEVICE));
    }

    *outSuccess = (s_kbdHook != nullptr && s_mouseHook != nullptr) || (s_rawHwnd != nullptr);
    SetEvent(readyEvent);

    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (s_rawHwnd) {
        DestroyWindow(s_rawHwnd);
        s_rawHwnd = nullptr;
    }
    if (s_kbdHook) {
        UnhookWindowsHookEx(s_kbdHook);
        s_kbdHook = nullptr;
    }
    if (s_mouseHook) {
        UnhookWindowsHookEx(s_mouseHook);
        s_mouseHook = nullptr;
    }
}

LRESULT CALLBACK InputHook::RawInputWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_INPUT) {
        HandleRawInput(reinterpret_cast<HRAWINPUT>(lParam));
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void InputHook::HandleRawInput(HRAWINPUT hRawInput) {
    UINT size = 0;
    if (GetRawInputData(hRawInput, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0 || size == 0) {
        return;
    }

    BYTE stackBuf[128];
    std::vector<BYTE> heapBuf;
    BYTE* dataPtr = stackBuf;
    if (size > sizeof(stackBuf)) {
        heapBuf.resize(size);
        dataPtr = heapBuf.data();
    }

    if (GetRawInputData(hRawInput, RID_INPUT, dataPtr, &size, sizeof(RAWINPUTHEADER)) != size) {
        return;
    }

    const auto* raw = reinterpret_cast<const RAWINPUT*>(dataPtr);
    if (raw->header.dwType == RIM_TYPEKEYBOARD) {
        const RAWKEYBOARD& rk = raw->data.keyboard;
        uint32_t vk = rk.VKey;
        if (vk == 0 || vk >= 256 || vk == 0xFF) return;

        bool isBreak = (rk.Flags & RI_KEY_BREAK) != 0;
        if (isBreak) {
            s_rawKeyDown[vk] = false;
            return;
        }

        // Ignore auto-repeat while key is held down
        if (s_rawKeyDown[vk]) return;
        s_rawKeyDown[vk] = true;

        if (!IsModifierKey(vk)) {
            DispatchHotkey(vk, GetCurrentModifiers(), true);
        }
    } else if (raw->header.dwType == RIM_TYPEMOUSE) {
        const RAWMOUSE& rm = raw->data.mouse;
        uint32_t vk = 0;
        if (rm.usButtonFlags & RI_MOUSE_BUTTON_4_DOWN)      vk = VK_XBUTTON1;
        else if (rm.usButtonFlags & RI_MOUSE_BUTTON_5_DOWN) vk = VK_XBUTTON2;
        else if (rm.usButtonFlags & RI_MOUSE_MIDDLE_BUTTON_DOWN) vk = VK_MBUTTON;

        if (vk != 0) {
            DispatchHotkey(vk, GetCurrentModifiers(), true);
        }
    }
}

LRESULT CALLBACK InputHook::LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        uint32_t vk = kb->vkCode;

        if (!IsModifierKey(vk)) {
            if (DispatchHotkey(vk, GetCurrentModifiers(), false)) {
                return 1;
            }
        }
    }
    return CallNextHookEx(s_kbdHook, nCode, wParam, lParam);
}

LRESULT CALLBACK InputHook::LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION) {
        uint32_t vk = 0;
        const auto* ms = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
        if (wParam == WM_XBUTTONDOWN) {
            WORD xbtn = HIWORD(ms->mouseData);
            if (xbtn == XBUTTON1) vk = VK_XBUTTON1;
            else if (xbtn == XBUTTON2) vk = VK_XBUTTON2;
        } else if (wParam == WM_MBUTTONDOWN) {
            vk = VK_MBUTTON;
        }

        if (vk != 0) {
            if (DispatchHotkey(vk, GetCurrentModifiers(), false)) {
                return 1;
            }
        }
    }
    return CallNextHookEx(s_mouseHook, nCode, wParam, lParam);
}
