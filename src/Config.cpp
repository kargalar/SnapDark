#include "Config.h"
#include <shlobj.h>
#include <filesystem>
#include <sstream>

namespace fs = std::filesystem;

std::wstring ConfigManager::GetDefaultSaveFolder() {
    PWSTR picturesPath = nullptr;
    std::wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &picturesPath))) {
        result = std::wstring(picturesPath) + L"\\SnapDark";
        CoTaskMemFree(picturesPath);
    } else {
        result = L"C:\\SnapDark";
    }
    return result;
}

std::wstring ConfigManager::GetConfigPath() {
    PWSTR appDataPath = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appDataPath))) {
        dir = std::wstring(appDataPath) + L"\\SnapDark";
        CoTaskMemFree(appDataPath);
    } else {
        wchar_t exePath[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        dir = fs::path(exePath).parent_path().wstring();
    }
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir + L"\\config.ini";
}

AppConfig ConfigManager::Load() {
    AppConfig cfg;
    cfg.saveFolder = GetDefaultSaveFolder();
    cfg.regionHotkey = { MOD_ALT, VK_XBUTTON1 };
    cfg.fullscreenHotkey = { 0, VK_SNAPSHOT };
    cfg.videoHotkey = { MOD_SHIFT | MOD_ALT, VK_XBUTTON1 };
    cfg.copyToClipboard = true;
    cfg.showNotifications = true;
    cfg.runAtStartup = IsRunAtStartupEnabled();
    cfg.autoUpdateOnStartup = true;
    cfg.videoFps = 30;

    std::wstring path = GetConfigPath();
    if (!fs::exists(path)) {
        Save(cfg);
        return cfg;
    }

    wchar_t buf[1024] = {};
    if (GetPrivateProfileStringW(L"General", L"SaveFolder", cfg.saveFolder.c_str(), buf, 1024, path.c_str()) > 0) {
        cfg.saveFolder = buf;
    }
    cfg.copyToClipboard = GetPrivateProfileIntW(L"General", L"CopyToClipboard", 1, path.c_str()) != 0;
    cfg.showNotifications = GetPrivateProfileIntW(L"General", L"ShowNotifications", 1, path.c_str()) != 0;
    cfg.runAtStartup = IsRunAtStartupEnabled();
    cfg.autoUpdateOnStartup = GetPrivateProfileIntW(L"General", L"AutoUpdateOnStartup", 1, path.c_str()) != 0;
    cfg.videoFps = GetPrivateProfileIntW(L"General", L"VideoFps", 30, path.c_str());
    if (cfg.videoFps < 10 || cfg.videoFps > 60) cfg.videoFps = 30;

    cfg.regionHotkey.modifiers = GetPrivateProfileIntW(L"Hotkeys", L"RegionMod", cfg.regionHotkey.modifiers, path.c_str());
    cfg.regionHotkey.vkCode = GetPrivateProfileIntW(L"Hotkeys", L"RegionVk", cfg.regionHotkey.vkCode, path.c_str());

    cfg.fullscreenHotkey.modifiers = GetPrivateProfileIntW(L"Hotkeys", L"FullscreenMod", cfg.fullscreenHotkey.modifiers, path.c_str());
    cfg.fullscreenHotkey.vkCode = GetPrivateProfileIntW(L"Hotkeys", L"FullscreenVk", cfg.fullscreenHotkey.vkCode, path.c_str());

    cfg.videoHotkey.modifiers = GetPrivateProfileIntW(L"Hotkeys", L"VideoMod", cfg.videoHotkey.modifiers, path.c_str());
    cfg.videoHotkey.vkCode = GetPrivateProfileIntW(L"Hotkeys", L"VideoVk", cfg.videoHotkey.vkCode, path.c_str());

    return cfg;
}

bool ConfigManager::Save(const AppConfig& cfg) {
    std::wstring path = GetConfigPath();
    auto writeInt = [&](const wchar_t* sec, const wchar_t* key, uint32_t val) {
        WritePrivateProfileStringW(sec, key, std::to_wstring(val).c_str(), path.c_str());
    };

    WritePrivateProfileStringW(L"General", L"SaveFolder", cfg.saveFolder.c_str(), path.c_str());
    writeInt(L"General", L"CopyToClipboard", cfg.copyToClipboard ? 1 : 0);
    writeInt(L"General", L"ShowNotifications", cfg.showNotifications ? 1 : 0);
    writeInt(L"General", L"RunAtStartup", cfg.runAtStartup ? 1 : 0);
    writeInt(L"General", L"AutoUpdateOnStartup", cfg.autoUpdateOnStartup ? 1 : 0);
    writeInt(L"General", L"VideoFps", static_cast<uint32_t>(cfg.videoFps));

    writeInt(L"Hotkeys", L"RegionMod", cfg.regionHotkey.modifiers);
    writeInt(L"Hotkeys", L"RegionVk", cfg.regionHotkey.vkCode);

    writeInt(L"Hotkeys", L"FullscreenMod", cfg.fullscreenHotkey.modifiers);
    writeInt(L"Hotkeys", L"FullscreenVk", cfg.fullscreenHotkey.vkCode);

    writeInt(L"Hotkeys", L"VideoMod", cfg.videoHotkey.modifiers);
    writeInt(L"Hotkeys", L"VideoVk", cfg.videoHotkey.vkCode);

    return true;
}

static constexpr wchar_t STARTUP_REG_PATH[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static constexpr wchar_t STARTUP_VALUE_NAME[] = L"SnapDark";

bool ConfigManager::IsRunAtStartupEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, STARTUP_REG_PATH, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    LSTATUS st = RegQueryValueExW(hKey, STARTUP_VALUE_NAME, nullptr, &type, nullptr, &size);
    RegCloseKey(hKey);
    return (st == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && size > sizeof(wchar_t));
}

bool ConfigManager::SetRunAtStartup(bool enable) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, STARTUP_REG_PATH, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }

    LSTATUS st = ERROR_SUCCESS;
    if (enable) {
        wchar_t exePath[MAX_PATH] = {};
        DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        if (len == 0 || len >= MAX_PATH) {
            RegCloseKey(hKey);
            return false;
        }
        std::wstring cmd = L"\"";
        cmd += exePath;
        cmd += L"\" --background";
        DWORD bytes = static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t));
        st = RegSetValueExW(hKey, STARTUP_VALUE_NAME, 0, REG_SZ,
                            reinterpret_cast<const BYTE*>(cmd.c_str()), bytes);
    } else {
        st = RegDeleteValueW(hKey, STARTUP_VALUE_NAME);
        if (st == ERROR_FILE_NOT_FOUND) st = ERROR_SUCCESS;
    }

    RegCloseKey(hKey);
    return st == ERROR_SUCCESS;
}

std::wstring ConfigManager::VkCodeToString(uint32_t vk) {
    switch (vk) {
        case VK_XBUTTON1: return L"XButton1";
        case VK_XBUTTON2: return L"XButton2";
        case VK_MBUTTON:  return L"MiddleClick";
        case VK_SNAPSHOT: return L"PrintScreen";
        case VK_SPACE:    return L"Space";
        case VK_RETURN:   return L"Enter";
        case VK_ESCAPE:   return L"Esc";
        case VK_TAB:      return L"Tab";
        case VK_BACK:     return L"Backspace";
        case VK_DELETE:   return L"Delete";
        case VK_INSERT:   return L"Insert";
        case VK_HOME:     return L"Home";
        case VK_END:      return L"End";
        case VK_PRIOR:    return L"PageUp";
        case VK_NEXT:     return L"PageDown";
        case VK_UP:       return L"Up";
        case VK_DOWN:     return L"Down";
        case VK_LEFT:     return L"Left";
        case VK_RIGHT:    return L"Right";
        case VK_PAUSE:    return L"Pause";
        case VK_SCROLL:   return L"ScrollLock";
        default: break;
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        return L"F" + std::to_wstring(vk - VK_F1 + 1);
    }
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) {
        return std::wstring(1, static_cast<wchar_t>(vk));
    }
    UINT scanCode = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    wchar_t name[64] = {};
    if (scanCode != 0 && GetKeyNameTextW(static_cast<LONG>(scanCode << 16), name, 64) > 0) {
        return name;
    }
    std::wstringstream ss;
    ss << L"VK_0x" << std::hex << vk;
    return ss.str();
}

std::wstring ConfigManager::HotkeyToString(const HotkeyConfig& hk) {
    if (hk.vkCode == 0) return L"Unassigned";
    std::wstring s;
    if (hk.modifiers & MOD_CONTROL) s += L"Ctrl + ";
    if (hk.modifiers & MOD_SHIFT)   s += L"Shift + ";
    if (hk.modifiers & MOD_ALT)     s += L"Alt + ";
    if (hk.modifiers & MOD_WIN)     s += L"Win + ";
    s += VkCodeToString(hk.vkCode);
    return s;
}
