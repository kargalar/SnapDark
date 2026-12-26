@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo Failed to initialize Visual Studio environment.
    exit /b 1
)

if not exist build mkdir build

rc /nologo /fo build\app.res resources\app.rc
if errorlevel 1 (
    echo Resource compilation failed!
    exit /b 1
)

cl /nologo /std:c++20 /utf-8 /EHsc /O2 /W4 /DUNICODE /D_UNICODE /DNOMINMAX ^
    /Fo:build\ /Fe:build\SnapDark.exe ^
    src\main.cpp ^
    src\Config.cpp ^
    src\InputHook.cpp ^
    src\CaptureEngine.cpp ^
    src\OverlayWindow.cpp ^
    src\VideoRecorder.cpp ^
    src\TrayIcon.cpp ^
    src\PreviewToast.cpp ^
    src\SettingsWindow.cpp ^
    src\Updater.cpp ^
    build\app.res ^
    /link /SUBSYSTEM:WINDOWS /MANIFEST:NO ^
    user32.lib gdi32.lib shell32.lib ole32.lib advapi32.lib dwmapi.lib gdiplus.lib ^
    d2d1.lib dwrite.lib winhttp.lib bcrypt.lib ^
    mfplat.lib mfreadwrite.lib mfuuid.lib psapi.lib shlwapi.lib

if errorlevel 1 (
    echo Build failed!
    exit /b 1
)

echo Build succeeded: build\SnapDark.exe
endlocal
