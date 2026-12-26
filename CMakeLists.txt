cmake_minimum_required(VERSION 3.20)
set(SNAPDARK_VERSION "1.0.0" CACHE STRING "Application semantic version (major.minor.patch)")
project(SnapDark VERSION ${SNAPDARK_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(SnapDark WIN32
    src/main.cpp
    src/Config.cpp
    src/InputHook.cpp
    src/CaptureEngine.cpp
    src/OverlayWindow.cpp
    src/VideoRecorder.cpp
    src/TrayIcon.cpp
    src/PreviewToast.cpp
    src/SettingsWindow.cpp
    src/Updater.cpp
    resources/app.rc
)

target_compile_definitions(SnapDark PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    APP_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    APP_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    APP_VERSION_PATCH=${PROJECT_VERSION_PATCH}
    APP_VERSION_STR="${PROJECT_VERSION}"
    APP_VERSION_WSTR=L"${PROJECT_VERSION}"
)

if(MSVC)
    target_compile_options(SnapDark PRIVATE /utf-8 /W4 /O2)
    target_link_options(SnapDark PRIVATE /MANIFEST:NO)
endif()

target_link_libraries(SnapDark PRIVATE
    user32 gdi32 shell32 ole32 advapi32 dwmapi gdiplus
    d2d1 dwrite winhttp bcrypt
    mfplat mfreadwrite mfuuid psapi shlwapi
)
