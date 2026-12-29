# WarRoom Desktop

A small native Windows C++ host for the existing WarRoom web interface.

The host renders the configured WarRoom page with Microsoft Edge WebView2 and provides a real, separate WebView2 browsing surface inside that same Windows application. It does not recreate the frontend, run a second backend, or start llama.cpp independently.

## Project layout

```text
WarRoom-Desktop/
├─ .github/
│  └─ workflows/
│     └─ windows-build.yml
├─ .vsconfig
├─ NuGet.Config
├─ WarRoomDesktop.sln
├─ README.md
└─ WarRoomDesktop/
   ├─ WarRoomDesktop.vcxproj
   ├─ WarRoomDesktop.vcxproj.filters
   ├─ WarRoomDesktop.ini
   ├─ packages.config
   └─ src/
      ├─ main.cpp
      └─ app.manifest
```

## Requirements

- Visual Studio 2022
- **Desktop development with C++** workload
- MSVC **v143** x64/x86 build tools
- Windows 11 SDK (10.0.26100) or a compatible Windows 10/11 SDK
- Microsoft Edge WebView2 Runtime (Evergreen)

The WebView2 runtime is separate from the SDK used to compile the application. The runtime must be installed on the machine that runs the executable. If WebView2 cannot initialize, the application displays an error instead of attempting to download or update a runtime itself.

The included `.vsconfig` requests the C++ desktop workload, v143 build tools, and Windows 11 SDK. In Visual Studio Installer, use **Import configuration** to apply it to an existing installation if needed.

## Open and build

1. Open `WarRoomDesktop.sln` in Visual Studio 2022.
2. Select **x64** and **Debug**.
3. Right-click the solution and select **Restore NuGet Packages**.
4. Build and run with **F5**.

The project pins `Microsoft.Web.WebView2` to `1.0.4370.26` in `packages.config`. It does not use floating package versions and does not update dependencies during application startup. To update WebView2 later, deliberately change the pinned version and restore packages in Visual Studio.

A GitHub Actions workflow also builds the Release x64 configuration on a Windows runner after pushes and pull requests.

## Configure the WarRoom address

Edit `WarRoomDesktop/WarRoomDesktop.ini`:

```ini
[WarRoom]
StartUrl=http://127.0.0.1:7860
StartMaximized=1
```

`StartUrl` is the URL loaded inside the embedded browser. Change it if the WarRoom backend listens on another address or port. `StartMaximized=0` starts in a normal resizable window.

The URL is configurable because this standalone project does not inspect or modify the WarRoom repository. The initial value is a convenient local default and should be checked against the actual WarRoom server configuration.

### Startup and reconnection

For loopback URLs the desktop checks WarRoom's existing `/api/health` endpoint
in a background worker. Ready or degraded startup opens the actual configured
WarRoom WebUI directly. The initial offline screen uses a host-owned in-memory
HTML page mirroring the WebUI's disconnected card. Once a health check reports
healthy startup, the existing native spinner remains visible until the actual
WebUI is ready; no intermediate HTML loading page is navigated. After any
healthy check, two consecutive failed health probes are required to show the
disconnected card again. A successful health result resets that count.
Checks retry automatically, normally 1.5 seconds after each completed check.
No manual retry button is necessary. The offline document has no external
resources and cannot use the privileged native browser bridge. It cannot
launch or install the backend.

Once the WebUI is loaded, its presence-event grace period remains authoritative.
New Desktop hosts negotiate a fixed disconnect handoff and independently probe
local health before returning to the native startup/offline page. Short transport
loss and healthy HTTP with SSE-only problems stay in the WebUI; stale requests
are canceled on reconnect/navigation. Existing web and older Desktop retain the
original reconnect overlay. If initial navigation or a top-level local reload fails,
the native spinner resumes health checks. Repeated page-load failures while
health is ready show a distinct page-load error card and retry after 6 seconds,
then at most every 12 seconds. Genuine offline health responses still use the
disconnected card. A successful WebUI load resets the retry policy. For non-loopback
URLs the app retains ordinary WebView2 navigation without the native bridge or
loopback startup probe.

The portable startup policy regression test is independent of WebView2 and
Bootstrap. Compile and run it from the repository root with a C++17 compiler:

```text
c++ -std=c++17 tests/startup_reconnect_policy_test.cpp -o startup_policy_test
./startup_policy_test
```

The six policy scenarios also run as compile-time assertions.

## Current scope

Included:
- Native Win32 application window with the embedded WarRoom emblem (executable, window, and taskbar icon)
- Embedded WebView2 chat control, plus a second native browsing controller positioned inside the WarRoom browser pane
- Configurable local start URL
- Maximized startup by default
- Persistent WebView profile under `%LOCALAPPDATA%\\WarRoomDesktop\\WebView2`
- High-DPI manifest and per-monitor DPI resize handling
- Pinned NuGet dependency
- Windows CI build

Not included yet:
- Starting or stopping WarRoom's Python bootstrap
- Tray icon, global hotkey, or quick-chat window
- Custom navigation policy or external-link handling
- Full Windows installer (the updater distributes the standalone portable executable)

Those can be added after the basic embedded viewer is built and tested on the target Windows machine.

## Runtime and dependency notes

WebView2 uses the installed Microsoft Edge WebView2 Runtime to render pages. The NuGet SDK provides the native headers and loader library needed to compile the host; it is not the browser runtime itself.

- [Microsoft: WebView2 Win32 getting started](https://learn.microsoft.com/en-us/microsoft-edge/webview2/get-started/win32)
- [Microsoft: WebView2 runtime distribution](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/evergreen-vs-fixed-version)
- [Pinned NuGet package](https://www.nuget.org/packages/Microsoft.Web.WebView2/1.0.4370.26)
- [Microsoft: Visual C++ platform toolsets](https://learn.microsoft.com/en-us/cpp/build/how-to-modify-the-target-framework-and-platform-toolset)


## Native desktop frame and HTML title bar

The Windows C++ host owns window placement, resize hit testing, taskbar identity,
four-corner DWM rounding, and native caption actions. For a trusted loopback
WarRoom WebUI, it enables WebView2 Settings9 nonclient-region support before
navigation, allowing the actual 40 CSS-pixel WebUI header to use
`app-region: drag` and the controls to use `app-region: no-drag`.
The initial disconnected screen mirrors the current Classic WebUI background,
connection overlay and spinner, with the same transparent HTML header and
caption glyphs. The last valid appearance palette (background, text, accent, line, panel,
panel2, muted, and Classic/themed mode) from
the trusted primary WebUI is saved per Windows user in `ThemePalette` under
`HKCU\\Software\\WarRoomDesktop`, only when changed. It restores before the
native window is created; the startup spinner, caption, DWM outline and
disconnected card colors follow it, including exact WebUI panel gradient.
Older four-color caches are migrated with derived fallback colors until the
first full appearance message arrives. First run or invalid
cache uses Classic. The semantic disconnected warning remains red.
A native spinner paints immediately on the continuous saved background
while the first WebView initializes and navigates. Its antialiased ring
uses continuous angular and radial sampling to match the WebUI's 84% conic
gradient trail with a small gap, cyan/violet color, and soft glow. A single
opaque offscreen blit per frame avoids intermediate background erases and
overlapping stroke segments. The visible native window controls remain
usable throughout. Startup retains the native spinner and controls until
the trusted HTML header reports valid layout; ordinary navigation completion
does not release the placeholder. Older pages without the handshake retain
functional native caption controls after a two-second post-load fallback.
The full-bleed caption geometry remains the same across that transition. A healthy backend that is still starting
keeps a spinner-only screen; an unavailable backend displays the reconnect
card. The offline overlay scrim covers the entire window behind the
transparent controls (padding keeps the card below the title strip).
Both the HTML and fallback native header are a continuous background, with
no visible app name, logo or divider, and just the three caption controls.
The system window title and icon remain available to the taskbar.
The immediate native loading controls use the same 40px title strip, three
42px buttons, centered 12px SVG-equivalent glyphs, square-cap strokes and
hover palette as the HTML controls. Fractional-DPI rounding uses shared
button boundaries; the glyphs are antialiased into an opaque bitmap.
The startup caption uses the same full-bleed resize zones where available.
Older WebUIs or runtimes without this capability retain the native owner-drawn
caption so users always have minimize, maximize/restore and close controls.

The fixed protocol is separate from browser tools:
`WR_DESKTOP_CHROME/1\tprobe` receives `...\tavailable` for an enabled,
trusted document only. After rendering the HTML header it sends
`...\tready`; the host hides the native caption, expands the WebUI into its
content rectangle, and sends `...\tstate\tmaximized` or `...\tstate\tnormal`
on state changes. Only the negotiated current document can send
`minimize`, `toggle_maximize` or `close`. The host-owned offline
`https://warroom-startup.invalid/<unique-id>` page is intercepted and served
from memory by the primary WebView only. It uses the same restricted protocol
while waiting for the backend; no network service, DNS lookup or external
resources are needed. The exact current URL and successful in-memory response
are required. Repeated probes survive delayed startup navigation callbacks.
If local interception fails, the old in-memory page uses native fallback
window controls. Site WebViews cannot use this protocol. A top-level navigation clears negotiation
and restores the native fallback until a new trusted header is ready.

When HTML chrome is negotiated, no system-sized resize padding appears around
the WebUI. A restored window keeps only the one-physical-pixel DWM corner
hint. Nearly transparent native child hit zones occupy a narrow 5-DIP perimeter
band, including L-shaped 10-DIP corner reach, and hand mouse-down to the
standard Win32 sizing loop. Their nonzero alpha preserves input hit testing,
not a visual stripe. They are hidden while maximized or fullscreen and stay
above both WebViews without acting as popups. If the layered-window API fails,
the native reserved-margin resize fallback remains available.

The streamed/natively rendered browser pane uses the same WebView content
rectangle as its coordinate origin. A negotiated HTML caption occupies WebUI
layout itself, so no native caption offset is added a second time. Fullscreen
still covers the whole monitor using the native browser child and keeps chat
logically visible behind it.

The loopback WebUI can still send
`WR_NATIVE_BROWSER/1\ttheme\t#RRGGBB\t#RRGGBB\t#RRGGBB` (background,
text, accent), optionally followed by the divider color. The native fallback,
resize margins and border follow the actual theme. The restored window uses
its existing one-pixel nonclient outline in the exact theme accent color and
keeps DWM's standard rounding. Maximized and fullscreen modes suppress the
outline to preserve edge-to-edge content.

## Remembered window placement

Desktop stores only its last restored screen rectangle, DPI and maximized
state in the current user's registry (`HKCU\\Software\\WarRoomDesktop`,
`WindowPlacement`). It saves after a move/resize or maximize/restore, and
on close, independently of the WarRoom backend. Launch clamps the restored
size and position to the nearest current monitor work area, preserves
negative multi-monitor coordinates where possible, and adjusts logical
size for a DPI change. Minimizing and browser fullscreen do not overwrite
the saved restored rectangle, and a saved window never opens minimized.
The INI's `StartMaximized` setting remains the first-launch default when
no valid saved placement exists.

## Native browser fullscreen and mute

Fullscreen from the WebUI uses the trusted native host protocol
`WR_NATIVE_BROWSER/1\tfullscreen\tenter` or `...\tfullscreen\texit`.
The host expands the current desktop window to the entire current monitor,
hides the custom title bar, and fills the client rectangle with the selected
native browser tab. It checks the resulting monitor-sized client before
reporting `...\tfullscreen\ttrue`; exit reports false. Escape works from
the browser controller as well as the host and chat controller. Hiding the
pane, disconnecting, changing the chat's document, closing its active tab,
or closing the desktop exits fullscreen. The normal window placement, title
bar and pane bounds are restored; tabs and audio remain in the same runtime.

The existing tab command protocol also supports `mute` for an existing tab:
the URL argument must be exactly `1` (mute) or `0` (unmute), with no origins.
The native WebView2 media API verifies the effect before returning
`{"muted":true}` or false; status and list include that property when
supported. No tab selection or navigation is required.

## Native embedded browser

Pull the matching WarRoom main update and run its local backend. Start this
desktop app, then use the Browser sidebar toggle in the WarRoom chat UI. The
browser appears inside the app as a real native WebView2 viewport; it does not
render screenshots and it does not open a separate visible Chromium window.
WarRoom owns the themed tab/address/navigation controls and positions the
native controller exactly inside the right half of the chat area.

Native mode is negotiated through `WR_NATIVE_BROWSER/1` at runtime; the host
returns `ready\tnative_webview2` to a same-origin ping. The browser is hidden on
chat navigation or if the negotiated heartbeat stops for eight seconds. Older
relay clients can still use the original ping/bounds/hide protocol. The native
status reply includes `loading` for navigation. The read-only `list` command
returns the actual live native tab IDs, titles, URLs, loading flags and selected
tab (or null), even after a chat UI reconnect. The relay supplies a syntactically
valid 24-hex dummy tab token; it does not open, close, select or navigate a tab.
Reconnecting viewers can reattach to those tab IDs instead of creating a new tab.
The host retains tabs when it hides the pane, and a renewed bounds message
restores its visibility. The native browser controllers live inside a
dedicated clipped child HWND, while the chat controller remains in its original
host. Native viewport bounds are local to the child; the child is raised only
within the desktop window (never topmost across the desktop, never activated by
the geometry update). This avoids relying on WebView2 sibling controller
z-order. The read-only registry also returns a bounded `pane` diagnostic object
with requested/visible state, child bounds, controller visibility, HRESULTs and
heartbeat age. No navigation or tab mutation is performed by this observation. Fixed semantic observations are
rejected while loading, for a mismatched expected URL or approved origin, or if
the page navigates during the observation.

The standalone WarRoom WebUI remains browser-independent and uses the existing
streamed managed Chromium path when no native host is available. Both modes
use WarRoom’s browser tool interface, but they do not yet share one physical
browser process, live tab, or cookie store. The native tab belongs to WebView2;
the streamed tab belongs to the independently launched Chromium runtime. No
profile copying or browser-host installation is performed by this app.

The desktop host uses a separate persistent `ManagedBrowser` WebView2 user
data folder for browser tabs, distinct from the chat UI. The local WarRoom
frontend relays fixed server commands via WebView2 messages, only from the
configured loopback origin. Site pages have host objects and WebMessage access
disabled. The host runs fixed semantic observers for Browser Use and public
research, verifies navigation within approved origins, and suppresses
separate pop-up windows. Ordinary browser user clicks, scrolling and text
entry are handled by WebView2 directly. Target-blank user links currently
reuse the active tab; manual new tabs work from the browser tab strip.

**Validation:** build both projects using the existing Release x64 configuration.
The Python portable tests verify the relay and tool adapter with a simulated
desktop host; the actual Windows compositor, navigation, tabs, and WebView2 UI
still require a desktop run. Do not import or enter real account credentials
until the separate profile/account permission workflow is verified.


## Desktop updates (independent of WarRoom)

Desktop starts a background version check against the fixed
`DaftHacker/WarRoom-Desktop` GitHub Releases channel immediately after opening
its window. The small manifest check never gates WebView2 startup or backend
health. No executable is downloaded without clicking Update. When the backend
is disconnected, the bundled, theme-aware HTML replaces only the disconnected
card with the update choice; Not now restores the existing card and automatic
reconnect. The connected WebUI uses the same native state in App Settings →
Application & dependency updates, and the matching update dialog. Ordinary
browser sessions and guest websites do not get this protocol. The host does
not accept arbitrary update URLs, executable paths, or commands from HTML.

Each successful main Windows workflow stamps the source version
(`0.1.0` locally) with the workflow run number, packages the x64 executable and
a bounded manifest containing version, byte length and SHA-256, and publishes
a new `vMAJOR.MINOR.BUILD` GitHub release. Pull requests never publish releases.
Only the separate Desktop executable is replaced; the user's INI, profile,
theme, placement, backend and other files are untouched. An existing release
is never overwritten. The official GitHub HTTPS origin and release digest
establish integrity; these are not independent Authenticode signatures.

The native downloader checks the exact recorded size, x64 PE header and
SHA-256 before staging the file adjacent to the running executable. It
starts a copy of the current updater code with an inherited process handle,
then closes Desktop normally. The helper waits for that exact process to
exit, verifies the staged executable again, replaces the original with a
backup, and restarts the new build. Failed replacement or immediate launch
failure reports an error and attempts to retain or restore the old version.
A backup remains beside the executable for manual recovery. No privilege
elevation, installer scripts, source compilation or dependency updates are
performed by the running app.

**First release:** the repository needs to be public for anonymous release
downloads, and the Windows runner must actually compile and publish a
successful release. Existing builds predating this feature require one last
manual build or download of the new executable. The version check safely
reports unavailable when a private repository or no stable release is
accessible. The source and portable fixtures do not by themselves establish
live Windows updater acceptance.

**Validation:** `c++ -std=c++17 tests/desktop_update_policy_test.cpp -o /tmp/update-policy && /tmp/update-policy`
checks numeric versions and malformed manifests. `node tests/desktop_update_offline_test.js`
checks offline prompt, decline and install messaging. Test the actual Windows
upgrade from one published version to a newer one with backend both running
and stopped, checking that the app restarts and the original INI and profiles
are preserved. Also verify a failed download, declined update and unwritable
installation path leave the original executable intact.

### Themed regular downloads

The primary local WarRoom WebView tracks normal downloads with WebView2's existing transfer engine and default file destination. A host-injected, origin-checked panel uses the WarRoom theme, shows recent download progress and completion, supports cancel and reveals completed files in Explorer. It opens from **Notifications → Downloads**, including when the list is empty; no separate sidebar download button is injected. This is distinct from the Manage Models GGUF download history. All downloads opens WebView2's native history and any recovery controls. The native flyout stays enabled if the local panel is unavailable or the transfer list is full; its top-right margin reserves the HTML caption area (including DPI and zoom). Browser-pane agent download restrictions are unchanged. Native build and actual Windows download verification are separate from JS contract tests.
