#pragma once

#include <windows.h>
#include <cstdint>
#include <string>

struct HotkeyConfig {
    uint32_t modifiers = 0; // MOD_ALT | MOD_CONTROL | MOD_SHIFT | MOD_WIN
    uint32_t vkCode = 0;    // Virtual key code, including VK_XBUTTON1 / VK_XBUTTON2

    bool operator==(const HotkeyConfig& other) const {
        return modifiers == other.modifiers && vkCode == other.vkCode;
    }
    bool operator!=(const HotkeyConfig& other) const {
        return !(*this == other);
    }
};

struct AppConfig {
    std::wstring saveFolder;
    HotkeyConfig regionHotkey;
    HotkeyConfig fullscreenHotkey;
    HotkeyConfig videoHotkey;
    bool copyToClipboard = true;
    bool showNotifications = true;
    bool runAtStartup = false;
    bool autoUpdateOnStartup = true;
    int videoFps = 30;
};

class ConfigManager {
public:
    static AppConfig Load();
    static bool Save(const AppConfig& cfg);
    static bool IsRunAtStartupEnabled();
    static bool SetRunAtStartup(bool enable);
    static std::wstring GetConfigPath();
    static std::wstring GetDefaultSaveFolder();
    static std::wstring HotkeyToString(const HotkeyConfig& hk);
    static std::wstring VkCodeToString(uint32_t vk);
};
