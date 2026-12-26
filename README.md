<p align="center">
  <img src="docs/banner.svg" alt="SnapDark" width="100%"/>
</p>

<p align="center">
  <a href="https://github.com/kargalar/SnapDark/releases/latest">
    <img src="https://img.shields.io/github/v/release/kargalar/SnapDark?style=flat-square&color=4F8CFF&label=Download" alt="Latest Release"/>
  </a>
  <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square" alt="C++20"/>
  <img src="https://img.shields.io/badge/Windows-10%20%2F%2011-0078D6?style=flat-square" alt="Windows 10/11"/>
  <img src="https://img.shields.io/badge/UI-Win32%20%2F%20GDI%2B%20%2F%20Direct2D-18181B?style=flat-square" alt="Win32"/>
  <img src="https://img.shields.io/badge/Video-H.264%20MP4-FF4D6A?style=flat-square" alt="H.264 MP4"/>
</p>

<p align="center">
  <b>SnapDark</b> is a lightweight, single-binary, dark-themed screenshot and region video capture utility for Windows.<br/>
  Built with pure <b>C++20, Native Win32, GDI+, Direct2D, and Media Foundation</b> — zero external runtimes.
</p>

---

## Features

| Feature | Highlights |
| :--- | :--- |
| **Smart Region Capture** | Auto-detects windows, child panels, and monitors under the cursor, or drag any custom area (`Alt+XButton1`, customizable) |
| **Fullscreen Capture** | Instant active-monitor capture organized automatically into `<SaveFolder>\<AppName>\` (`PrintScreen`, customizable) |
| **H.264 MP4 Video Recording** | Hardware-accelerated region recording with cursor capture, live border highlight, and floating HUD (`Shift+Alt+XButton1`) |
| **Inline Annotations** | Draw freehand pen strokes and place crisp text labels with a 5-color palette and `Ctrl+Z` undo before saving |
| **Raw Input &amp; Low-Level Hooks** | Dedicated high-priority input thread so global hotkeys work reliably even over fullscreen apps and games |
| **Preview Toast** | Non-intrusive thumbnail notification in the corner — left-click to open the image, right-click to reveal in Explorer |
| **System Tray &amp; Startup** | Runs quietly in the system tray when closed, with optional Windows startup (`--background`) |
| **Automatic Updates** | Checks GitHub Releases on startup (or via tray menu) with SHA-256 verification and seamless self-update |

---

## Download

Grab the latest portable build from [**Releases**](https://github.com/kargalar/SnapDark/releases/latest) — no installation required, just run `SnapDark.exe`.

```powershell
.\SnapDark.exe              # Launch with settings window
.\SnapDark.exe --background # Start silently in the system tray
```

---

## Build from Source

Requires **Visual Studio (MSVC)** with **CMake** and **Ninja** (or run `build.bat`):

```powershell
cmd /c build.bat
```

Or using CMake + Ninja:

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```
