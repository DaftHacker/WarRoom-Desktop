# WarRoom Desktop

A small native Windows C++ host for the existing WarRoom web interface.

The first milestone is intentionally narrow: open a native Windows window and render the configured WarRoom page edge-to-edge using Microsoft Edge WebView2. It does not recreate the frontend, run a second backend, or start llama.cpp independently.

## Project layout

```text
WarRoomDesktop/
├─ WarRoomDesktop.sln
├─ README.md
└─ WarRoomDesktop/
   ├─ WarRoomDesktop.vcxproj
   ├─ packages.config
   ├─ WarRoomDesktop.ini
   └─ src/
      ├─ main.cpp
      ├─ app.manifest
      ├─ resource.h
      └─ WarRoomDesktop.rc
```

## Requirements

- Visual Studio 2022
- **Desktop development with C++** workload
- Windows 10/11 SDK
- Microsoft Edge WebView2 Runtime (Evergreen)

The WebView2 runtime is separate from the SDK used to compile the application. On supported Windows 11 installations it is commonly already present. If the application cannot initialize WebView2, it displays an error rather than trying to download or update a runtime itself.

## Open and build

1. Open `WarRoomDesktop.sln` in Visual Studio 2022.
2. Select **x64** and **Debug**.
3. Right-click the solution and select **Restore NuGet Packages**. The pinned package is restored into the solution-level `packages` folder.
4. Build and run with **F5**.

The project pins `Microsoft.Web.WebView2` to `1.0.4370.26` in `packages.config`. It does not use floating package versions and does not update dependencies during application startup. To update WebView2 later, deliberately change the pinned version and restore packages in Visual Studio.

## Configure the WarRoom address

Edit `WarRoomDesktop/WarRoomDesktop.ini`:

```ini
[WarRoom]
StartUrl=http://127.0.0.1:7860
StartMaximized=1
```

`StartUrl` is the URL loaded inside the embedded browser. Change it if the WarRoom backend listens on another address or port. `StartMaximized=0` starts in a normal resizable window.

The URL is configurable because this standalone project does not inspect or modify the WarRoom repository. The initial value is a convenient local default and should be checked against the actual WarRoom server configuration.

## Current scope

Included:
- Native Win32 application window
- Embedded WebView2 control occupying the entire client area
- Configurable local start URL
- Maximized startup by default
- Persistent WebView profile under `%LOCALAPPDATA%\\WarRoomDesktop\\WebView2`
- High-DPI manifest
- Pinned NuGet dependency

Not included yet:
- Starting or stopping WarRoom's Python bootstrap
- Detecting whether the WarRoom backend is already running
- Tray icon, global hotkey, or quick-chat window
- Custom navigation policy or external-link handling
- Installer or packaged executable

Those can be added after the basic embedded viewer is built and tested on the target Windows machine.

## Runtime and dependency notes

WebView2 uses the installed Microsoft Edge WebView2 Runtime to render pages. The NuGet SDK provides the native headers and loader library needed to compile the host; it is not the browser runtime itself.

- [Microsoft: WebView2 Win32 getting started](https://learn.microsoft.com/en-us/microsoft-edge/webview2/get-started/win32)
- [Microsoft: WebView2 runtime distribution](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/evergreen-vs-fixed-version)
- [Pinned NuGet package](https://www.nuget.org/packages/Microsoft.Web.WebView2/1.0.4370.26)
