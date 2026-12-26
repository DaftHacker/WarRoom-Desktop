#include <windows.h>
#include <shlobj.h>
#include <KnownFolders.h>
#include <wrl.h>
#include <WebView2.h>

#include "resource.h"
#include "NativeBrowserPane.h"
#include "StartupConnection.h"
#include "NativeTitleBar.h"
#include "NativeResizeZones.h"
#include "DesktopUpdater.h"
#include "DesktopDownloads.h"
#include "SingleInstance.h"
#include <windowsx.h>
#include <dwmapi.h>
#pragma comment(lib,"dwmapi.lib")
#pragma comment(lib,"advapi32.lib")

#include <algorithm>
#include <iterator>
#include <future>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace
{
    constexpr auto& kWindowClassName=single_instance::kWindowClassName;
    constexpr wchar_t kWindowTitle[] = L"WarRoom";
    constexpr wchar_t kDefaultStartUrl[] = L"http://127.0.0.1:7860";
    constexpr int kInitialWidth = 1280;
    constexpr int kInitialHeight = 800;
    constexpr UINT kRefreshDwmFrame=WM_APP+0x517;

    // Screen coordinates are saved, not WINDOWPLACEMENT's workspace
    // coordinates (which vary with the taskbar location). Keep the restore
    // rectangle independently of max/min/fullscreen state.
    struct SavedPlacement
    {
        DWORD version=1;
        RECT normal{};
        DWORD dpi=96;
        DWORD maximized=0;
    };
    constexpr wchar_t kPlacementKey[]=L"Software\\WarRoomDesktop";
    constexpr wchar_t kPlacementValue[]=L"WindowPlacement";
    bool ValidPlacement(const SavedPlacement& value)
    {
        const auto& r=value.normal;
        return value.version==1&&value.dpi>=48&&value.dpi<=960&&value.maximized<=1&&
            r.left>=-1000000&&r.top>=-1000000&&r.right<=1000000&&r.bottom<=1000000&&
            r.right>r.left&&r.bottom>r.top&&r.right-r.left<=100000&&r.bottom-r.top<=100000;
    }
    bool LoadPlacement(SavedPlacement& value)
    {
        DWORD size=sizeof(value);
        return RegGetValueW(HKEY_CURRENT_USER,kPlacementKey,kPlacementValue,RRF_RT_REG_BINARY,
            nullptr,&value,&size)==ERROR_SUCCESS&&size==sizeof(value)&&ValidPlacement(value);
    }
    bool StorePlacement(const SavedPlacement& value)
    {
        return ValidPlacement(value)&&RegSetKeyValueW(HKEY_CURRENT_USER,kPlacementKey,kPlacementValue,
            REG_BINARY,&value,sizeof(value))==ERROR_SUCCESS;
    }
    RECT ConstrainPlacement(const SavedPlacement& value,UINT targetDpi)
    {
        const RECT& r=value.normal;
        MONITORINFO info{sizeof(MONITORINFO)};
        if(!GetMonitorInfoW(MonitorFromRect(&r,MONITOR_DEFAULTTONEAREST),&info))return r;
        const RECT work=info.rcWork;
        const LONG maxWidth=work.right-work.left,maxHeight=work.bottom-work.top;
        if(maxWidth<=0||maxHeight<=0)return r;
        const int dpi=targetDpi?static_cast<int>(targetDpi):static_cast<int>(value.dpi);
        const LONG minWidth=std::min(maxWidth,static_cast<LONG>(MulDiv(420,dpi,96)));
        const LONG minHeight=std::min(maxHeight,static_cast<LONG>(MulDiv(260,dpi,96)));
        const LONG width=std::clamp(static_cast<LONG>(MulDiv(r.right-r.left,dpi,value.dpi)),minWidth,maxWidth);
        const LONG height=std::clamp(static_cast<LONG>(MulDiv(r.bottom-r.top,dpi,value.dpi)),minHeight,maxHeight);
        const LONG left=std::clamp(r.left,work.left,work.right-width);
        const LONG top=std::clamp(r.top,work.top,work.bottom-height);
        return RECT{left,top,left+width,top+height};
    }

    std::wstring GetExecutableDirectory()
    {
        wchar_t path[MAX_PATH]{};
        const DWORD length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
        if (length == 0 || length >= std::size(path))
        {
            return L".";
        }

        std::wstring result(path, length);
        const auto separator = result.find_last_of(L"\\/");
        if (separator != std::wstring::npos)
        {
            result.resize(separator);
        }
        return result;
    }

    std::wstring JoinPath(const std::wstring& left, const wchar_t* right)
    {
        if (left.empty())
        {
            return right;
        }
        return left + L"\\" + right;
    }

    std::wstring GetStartUrl(const std::wstring& executableDirectory)
    {
        const std::wstring iniPath = JoinPath(executableDirectory, L"WarRoomDesktop.ini");
        wchar_t value[2048]{};
        GetPrivateProfileStringW(
            L"WarRoom",
            L"StartUrl",
            kDefaultStartUrl,
            value,
            static_cast<DWORD>(std::size(value)),
            iniPath.c_str());

        std::wstring url(value);
        const auto first = url.find_first_not_of(L" \t\r\n");
        const auto last = url.find_last_not_of(L" \t\r\n");
        if (first == std::wstring::npos)
        {
            return kDefaultStartUrl;
        }
        return url.substr(first, last - first + 1);
    }

    bool ShouldStartMaximized(const std::wstring& executableDirectory)
    {
        const std::wstring iniPath = JoinPath(executableDirectory, L"WarRoomDesktop.ini");
        return GetPrivateProfileIntW(L"WarRoom", L"StartMaximized", 1, iniPath.c_str()) != 0;
    }

    std::wstring GetWebViewUserDataDirectory(const wchar_t* profile = L"WebView2")
    {
        PWSTR localAppData = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &localAppData)) && localAppData)
        {
            std::wstring directory(localAppData);
            CoTaskMemFree(localAppData);
            directory = JoinPath(directory, L"WarRoomDesktop");
            directory = JoinPath(directory, profile);
            SHCreateDirectoryExW(nullptr, directory.c_str(), nullptr);
            return directory;
        }

        if (localAppData)
        {
            CoTaskMemFree(localAppData);
        }
        return JoinPath(GetExecutableDirectory(), profile);
    }

    void ShowError(HWND owner, const wchar_t* message, const wchar_t* title = L"WarRoom Desktop")
    {
        MessageBoxW(owner, message, title, MB_OK | MB_ICONERROR);
    }

    std::wstring FormatHResult(HRESULT result)
    {
        wchar_t* buffer = nullptr;
        const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
        const DWORD length = FormatMessageW(
            flags,
            nullptr,
            static_cast<DWORD>(result),
            MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
            reinterpret_cast<LPWSTR>(&buffer),
            0,
            nullptr);

        std::wstring description = length && buffer ? std::wstring(buffer, length) : L"Unknown error";
        if (buffer)
        {
            LocalFree(buffer);
        }
        while (!description.empty() && (description.back() == L'\r' || description.back() == L'\n' || description.back() == L' '))
        {
            description.pop_back();
        }
        return description;
    }
}

class WarRoomDesktopApp final
{
public:
    int Run(HINSTANCE instance, int showCommand)
    {
        instance_ = instance;
        executableDirectory_ = GetExecutableDirectory();
        startUrl_ = GetStartUrl(executableDirectory_);
        startMaximized_ = ShouldStartMaximized(executableDirectory_);
        SavedPlacement stored{};
        const bool hasPlacement=LoadPlacement(stored);
        if(hasPlacement)startMaximized_=stored.maximized!=0;
        const RECT initial=hasPlacement?ConstrainPlacement(stored,stored.dpi):RECT{CW_USEDEFAULT,CW_USEDEFAULT,0,0};

        const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(comResult))
        {
            ShowError(nullptr, L"Windows COM initialization failed. WarRoom Desktop cannot start.");
            return 1;
        }
        comInitialized_ = true;

        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        windowClass.lpfnWndProc = &WarRoomDesktopApp::WindowProcedure;
        windowClass.hInstance = instance_;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(IDI_WARROOM));
        if (!windowClass.hIcon)
        {
            windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        }
        windowClass.hIconSm = reinterpret_cast<HICON>(LoadImageW(
            instance_, MAKEINTRESOURCEW(IDI_WARROOM), IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
        if (!windowClass.hIconSm)
        {
            windowClass.hIconSm = windowClass.hIcon;
        }
        windowClass.lpszClassName = kWindowClassName;

        if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        {
            ShowError(nullptr, L"Could not register the WarRoom Desktop window class.");
            CoUninitialize();
            comInitialized_ = false;
            return 1;
        }

        titleBar_.LoadTheme();
        // The client owns all caption chrome; retaining WS_CAPTION lets DWM
        // redraw stock buttons even after our nonclient calculations.
        hwnd_ = CreateWindowExW(
            WS_EX_APPWINDOW,
            kWindowClassName,
            kWindowTitle,
            (WS_OVERLAPPEDWINDOW&~WS_CAPTION)|WS_CLIPCHILDREN,
            initial.left,
            initial.top,
            hasPlacement?initial.right-initial.left:kInitialWidth,
            hasPlacement?initial.bottom-initial.top:kInitialHeight,
            nullptr,
            nullptr,
            instance_,
            this);

        if (!hwnd_)
        {
            ShowError(nullptr, L"Could not create the WarRoom Desktop window.");
            CoUninitialize();
            comInitialized_ = false;
            return 1;
        }

        if(hasPlacement)
        {
            // The hidden window is already on the nearest available monitor;
            // its actual DPI gives the correct logical-size restore rectangle.
            const RECT bounds=ConstrainPlacement(stored,GetDpiForWindow(hwnd_));
            SetWindowPos(hwnd_,nullptr,bounds.left,bounds.top,bounds.right-bounds.left,bounds.bottom-bounds.top,
                SWP_NOZORDER|SWP_NOACTIVATE);
        }
        GetWindowRect(hwnd_,&placement_.normal);
        placement_.dpi=GetDpiForWindow(hwnd_);
        if(!placement_.dpi)placement_.dpi=96;
        placement_.maximized=startMaximized_?1:0;
        placementTracking_=true;
        titleBar_.Install(hwnd_);
        resizeZones_.Install(hwnd_);
        ResizeWebView();
        SyncDwmColors();SyncDwmCorners();
        SetWindowPos(hwnd_,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED);
        ShowWindow(hwnd_, startMaximized_ ? SW_SHOWMAXIMIZED : (hasPlacement?SW_SHOWNORMAL:showCommand));
        UpdateWindow(hwnd_);
        InitializeWebView();
        updater_.Check(); // Small asynchronous manifest only; backend-independent.
        SetTimer(hwnd_, 1, 250, nullptr);
        SetTimer(hwnd_, 2, 16, nullptr);

        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }

        browserPane_.Shutdown();
        webView_.Reset();
        webViewController_.Reset();
        webViewEnvironment_.Reset();

        if (comInitialized_)
        {
            CoUninitialize();
        }
        return static_cast<int>(message.wParam);
    }

private:
    static LRESULT CALLBACK WindowProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        WarRoomDesktopApp* app = reinterpret_cast<WarRoomDesktopApp*>(GetWindowLongPtrW(window, GWLP_USERDATA));

        if (message == WM_NCCREATE)
        {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            app = static_cast<WarRoomDesktopApp*>(create->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
            app->hwnd_ = window;
        }

        if (app)
        {
            const LRESULT result = app->HandleMessage(message, wParam, lParam);
            if (message == WM_NCDESTROY)
            {
                SetWindowLongPtrW(window, GWLP_USERDATA, 0);
                app->hwnd_ = nullptr;
            }
            return result;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message)
        {
        case single_instance::kActivateMessage:
            single_instance::RestoreAndFocus(hwnd_);
            return 0;

        case WM_NCCALCSIZE:
        {
            // Fullscreen consumes the monitor. Normal windows retain a
            // uniform one-physical-pixel nonclient border so Windows 11 can
            // apply its own four-corner rounding to our custom client frame.
            if(fullscreen_)return 0;
            RECT* rect=wParam?&reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam)->rgrc[0]:
                                reinterpret_cast<RECT*>(lParam);
            if(IsZoomed(hwnd_))
            {
                MONITORINFO info{sizeof(MONITORINFO)};
                RECT work{};
                if(GetMonitorInfoW(MonitorFromRect(rect,MONITOR_DEFAULTTONEAREST),&info)&&
                   IntersectRect(&work,rect,&info.rcWork))*rect=work;
            }
            else if(rect->right-rect->left>2&&rect->bottom-rect->top>2)InflateRect(rect,-1,-1);
            return 0;
        }

        case WM_NCPAINT:
            return 0;

        case WM_NCACTIVATE:
            // Our title never delegates activation-time painting to the stock
            // caption. Reapply the themed DWM outline after activation changes.
            QueueDwmFrameRefresh();
            return TRUE;

        case WM_NCLBUTTONDBLCLK:
            if(!fullscreen_&&wParam==HTCAPTION)
            {
                SendMessageW(hwnd_,WM_SYSCOMMAND,IsZoomed(hwnd_)?SC_RESTORE:SC_MAXIMIZE,0);
                return 0;
            }
            break;

        case WM_NCHITTEST:
        {
            if(fullscreen_)return HTCLIENT;
            POINT pt{GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd_,&pt);
            RECT client{};GetClientRect(hwnd_,&client);
            if(!IsZoomed(hwnd_)&&pt.x>=client.left-1&&pt.x<client.right+1&&
               pt.y>=client.top-1&&pt.y<client.bottom+1)
            {
                // Include the uniform nonclient pixel in the resize hit zones.
                const int x=FrameX(),y=FrameY();
                const bool left=pt.x<client.left+x,right=pt.x>=client.right-x,
                           top=pt.y<client.top+y,bottom=pt.y>=client.bottom-y;
                if(top&&left)return HTTOPLEFT;
                if(top&&right)return HTTOPRIGHT;
                if(bottom&&left)return HTBOTTOMLEFT;
                if(bottom&&right)return HTBOTTOMRIGHT;
                if(left)return HTLEFT;
                if(right)return HTRIGHT;
                if(top)return HTTOP;
                if(bottom)return HTBOTTOM;
            }
            if(PtInRect(&client,pt))
            {
                if((startupPlaceholder_||!htmlChromeReady_)&&pt.y<titleBar_.Height()&&!titleBar_.IsButtonPoint(pt))return HTCAPTION;
                return HTCLIENT;
            }
            return DefWindowProcW(hwnd_,message,wParam,lParam);
        }

        case WM_PAINT:
        {
            PAINTSTRUCT paint{};
            HDC dc=BeginPaint(hwnd_,&paint);
            RECT client{};GetClientRect(hwnd_,&client);
            if(fullscreen_)desktop_title::Fill(dc,client,RGB(0,0,0));
            else if(startupPlaceholder_)PaintStartupPlaceholder(dc,client);
            else if(htmlChromeReady_)desktop_title::Fill(dc,client,titleBar_.FrameBackground());
            else titleBar_.Paint(dc,client);
            EndPaint(hwnd_,&paint);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_DRAWITEM:
            if(titleBar_.Draw(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam)))return TRUE;
            break;

        case WM_COMMAND:
            if(titleBar_.Command(wParam))return 0;
            break;

        case WM_SETTINGCHANGE:
        case WM_SYSCOLORCHANGE:
        case WM_THEMECHANGED:
            titleBar_.Redraw();SyncDwmColors();QueueDwmFrameRefresh();break;

        case kRefreshDwmFrame:
            // Read the latest cached palette and the *settled* window mode,
            // not state captured before the system's maximize/restore operation.
            dwmBackground_=dwmText_=dwmBorder_=CLR_INVALID;
            dwmCorners_=DWMWCP_DEFAULT;
            SyncDwmColors();SyncDwmCorners();
            dwmRefreshPending_=false;
            return 0;

        case desktop_resize::kFallbackMessage:
            ResizeWebView();return 0;

        case native_browser::kExitFullscreenMessage:
            if(fullscreen_)SetBrowserFullscreen(false);
            return 0;

        case WM_KEYDOWN:
            if(fullscreen_&&wParam==VK_ESCAPE){SetBrowserFullscreen(false);return 0;}
            break;

        case WM_SYSCOMMAND:
            if(fullscreen_&&(wParam&0xfff0)==SC_MINIMIZE)SetBrowserFullscreen(false);
            if((wParam&0xfff0)==SC_MAXIMIZE||(wParam&0xfff0)==SC_RESTORE||(wParam&0xfff0)==SC_MINIMIZE)
                QueueDwmFrameRefresh();
            break;

        case WM_DISPLAYCHANGE:
            if(fullscreen_&&!FitFullscreenMonitor(MonitorFromWindow(hwnd_,MONITOR_DEFAULTTONEAREST)))SetBrowserFullscreen(false);
            break;

        case WM_TIMER:
            if(wParam==1){browserPane_.Tick();EnsureResizeZonesAbove();TickConnection();TickStartupReveal();TickLiveDisconnect();TickDesktopUpdate();downloads_.Tick();
                if(placementDirty_&&GetTickCount64()>=placementSaveAt_)SavePlacement();return 0;}
            if(wParam==2){if(startupPlaceholder_&&!IsIconic(hwnd_)){RECT client{};GetClientRect(hwnd_,&client);const RECT area=StartupSpinnerArea(client);InvalidateRect(presentationCover_?presentationCover_:hwnd_,&area,FALSE);}return 0;}
            break;

        case WM_MOVE:
            if(webViewController_)webViewController_->NotifyParentWindowPositionChanged();
            browserPane_.ParentMoved();
            RememberPlacement();
            return 0;

        case WM_SIZE:
            ResizeWebView();
            ReportChromeState();
            RememberPlacement();
            NoteDwmWindowMode();
            return 0;

        case WM_WINDOWPOSCHANGED:
        {
            // Preserve DefWindowProc's WM_SIZE/WM_MOVE delivery. Some DWM
            // transitions settle only after those synchronous notifications.
            const LRESULT result=DefWindowProcW(hwnd_,message,wParam,lParam);
            NoteDwmWindowMode();
            return result;
        }

        case WM_EXITSIZEMOVE:
            RememberPlacement();SavePlacement();
            return 0;

        case WM_DPICHANGED:
        {
            const auto* suggestedBounds = reinterpret_cast<const RECT*>(lParam);
            if(fullscreen_){if(!FitFullscreenMonitor(MonitorFromRect(suggestedBounds,MONITOR_DEFAULTTONEAREST)))SetBrowserFullscreen(false);return 0;}
            SetWindowPos(
                hwnd_,
                nullptr,
                suggestedBounds->left,
                suggestedBounds->top,
                suggestedBounds->right - suggestedBounds->left,
                suggestedBounds->bottom - suggestedBounds->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
            ResizeWebView();
            return 0;
        }

        case WM_CLOSE:
            if(fullscreen_)SetBrowserFullscreen(false);
            RememberPlacement();SavePlacement();
            DestroyWindow(hwnd_);
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd_,1);KillTimer(hwnd_,2);
            RemovePresentationCover();
            browserPane_.Shutdown();
            downloads_.Shutdown();
            resizeZones_.Shutdown();
            if (webViewController_)
            {
                webViewController_->Close();
                webViewController_.Reset();
            }
            PostQuitMessage(0);
            return 0;

        default:
            return DefWindowProcW(hwnd_, message, wParam, lParam);
        }
        return DefWindowProcW(hwnd_, message, wParam, lParam);
    }

    void InitializeWebView()
    {
        const std::wstring userDataDirectory = GetWebViewUserDataDirectory();
        const HRESULT result = CreateCoreWebView2EnvironmentWithOptions(
            nullptr,
            userDataDirectory.c_str(),
            nullptr,
            Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                [this](HRESULT callbackResult, ICoreWebView2Environment* environment) -> HRESULT
                {
                    if (FAILED(callbackResult) || !environment)
                    {
                        HandleWebViewStartupError(FAILED(callbackResult) ? callbackResult : E_FAIL);
                        return S_OK;
                    }

                    webViewEnvironment_ = environment;
                    const HRESULT controllerResult = webViewEnvironment_->CreateCoreWebView2Controller(
                        hwnd_,
                        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                            [this](HRESULT createResult, ICoreWebView2Controller* controller) -> HRESULT
                            {
                                if (FAILED(createResult) || !controller)
                                {
                                    HandleWebViewStartupError(FAILED(createResult) ? createResult : E_FAIL);
                                    return S_OK;
                                }

                                webViewController_ = controller;
                                // Keep the immediate native placeholder on screen while WebView2 loads.
                                webViewController_->put_IsVisible(FALSE);
                                const HRESULT webViewResult = webViewController_->get_CoreWebView2(&webView_);
                                if (FAILED(webViewResult) || !webView_)
                                {
                                    HandleWebViewStartupError(FAILED(webViewResult) ? webViewResult : E_FAIL);
                                    return S_OK;
                                }

                                ConfigureWebView();
                                browserPane_.Install(hwnd_,webView_.Get(),startUrl_,GetWebViewUserDataDirectory(L"ManagedBrowser"),
                                    [this](bool active){SetBrowserFullscreen(active);});
                                browserPane_.SetResizeLayers([this](HWND hwnd){return resizeZones_.IsZone(hwnd);},
                                    [this](){EnsureResizeZonesAbove();});
                                ResizeWebView();
                                InstallConnectionHandlers();
                                if(localBackend_)TickConnection();
                                else OpenWebUi();
                                return S_OK;
                            }).Get());

                    if (FAILED(controllerResult))
                    {
                        HandleWebViewStartupError(controllerResult);
                    }
                    return S_OK;
                }).Get());

        if (FAILED(result))
        {
            HandleWebViewStartupError(result);
        }
    }

    std::wstring CurrentChatSource()const
    {
        LPWSTR raw=nullptr;
        if(!webView_||FAILED(webView_->get_Source(&raw))||!raw)return {};
        std::wstring source(raw);CoTaskMemFree(raw);return source;
    }

    bool SetChromeRegions(bool enabled)
    {
        ComPtr<ICoreWebView2Settings> settings;
        ComPtr<ICoreWebView2Settings9> nonClient;
        BOOL actual=FALSE;
        chromeRegionsEnabled_=false;
        if(webView_&&SUCCEEDED(webView_->get_Settings(&settings))&&settings&&
           SUCCEEDED(settings.As(&nonClient))&&nonClient&&
           SUCCEEDED(nonClient->put_IsNonClientRegionSupportEnabled(enabled?TRUE:FALSE))&&
           SUCCEEDED(nonClient->get_IsNonClientRegionSupportEnabled(&actual)))
            chromeRegionsEnabled_=actual!=FALSE;
        return chromeRegionsEnabled_==enabled;
    }

    void RememberPlacement()
    {
        if(!placementTracking_||placementSuspended_||fullscreen_||!hwnd_||IsIconic(hwnd_))return;
        SavedPlacement next=placement_;
        next.maximized=IsZoomed(hwnd_)?1:0;
        if(!next.maximized)
        {
            if(!GetWindowRect(hwnd_,&next.normal))return;
            const UINT dpi=GetDpiForWindow(hwnd_);
            if(dpi)next.dpi=dpi;
        }
        if(!ValidPlacement(next))return;
        if(next.maximized!=placement_.maximized||next.dpi!=placement_.dpi||
           !EqualRect(&next.normal,&placement_.normal))
        {
            placement_=next;
            placementDirty_=true;
            placementSaveAt_=GetTickCount64()+750;
        }
    }

    void SavePlacement()
    {
        if(!placementTracking_||placementSuspended_||fullscreen_)return;
        if(StorePlacement(placement_))placementDirty_=false;
        else placementSaveAt_=GetTickCount64()+5000;
    }

    RECT StartupSpinnerArea(const RECT& client)const
    {
        const int maxSize=desktop_title::Scale(96,GetDpiForWindow(hwnd_));
        const int available=std::max(0L,std::min(client.right-client.left,client.bottom-client.top-titleBar_.Height()));
        const int radius=std::min(maxSize/2,available/2);
        const LONG cx=(client.left+client.right)/2;
        const LONG cy=(client.top+titleBar_.Height()+client.bottom)/2;
        return RECT{cx-radius,cy-radius,cx+radius,cy+radius};
    }

    struct SpinnerSample
    {
        float angle=0,core=0,nearGlow=0,farGlow=0;
    };

    static float Smooth(float t)
    {
        t=std::clamp(t,0.0f,1.0f);
        return t*t*(3.0f-2.0f*t);
    }

    void PrepareSpinner(int width,int height,UINT dpi)
    {
        if(width==spinnerWidth_&&height==spinnerHeight_&&dpi==spinnerDpi_)return;
        spinnerWidth_=width;spinnerHeight_=height;spinnerDpi_=dpi;
        const size_t count=static_cast<size_t>(width)*height;
        spinnerSamples_.resize(count);spinnerFrame_.resize(count);
        const float scale=std::max(.5f,dpi/96.0f);
        const float radius=std::max(1.0f,(std::min(width,height)-26.0f*scale)/2.0f);
        // The angular cap is roughly one rounded stroke radius long.
        spinnerCap_=std::min(.25f,2.4f*scale/radius);
        constexpr float tau=6.2831853071795864769f;
        for(int y=0;y<height;++y)for(int x=0;x<width;++x)
        {
            const float dx=x+.5f-width/2.0f,dy=y+.5f-height/2.0f;
            const float distance=std::abs(std::sqrt(dx*dx+dy*dy)-radius);
            auto& sample=spinnerSamples_[static_cast<size_t>(y)*width+x];
            sample.angle=std::atan2(dy,dx);
            if(sample.angle<0)sample.angle+=tau;
            // Analytic coverage over about one physical pixel gives
            // antialiasing without discrete sub-arcs or stroke overdraw.
            sample.core=1.0f-Smooth((distance-(2.0f*scale-.65f))/1.3f);
            const float nearDistance=distance/(3.0f*scale),farDistance=distance/(6.0f*scale);
            sample.nearGlow=std::exp(-.5f*nearDistance*nearDistance);
            sample.farGlow=std::exp(-.5f*farDistance*farDistance);
        }
    }

    void PaintStartupPlaceholder(HDC dc,const RECT& client)
    {
        const COLORREF bg=titleBar_.FrameBackground(),accent=titleBar_.FrameAccent();
        const RECT area=StartupSpinnerArea(client);
        const int width=area.right-area.left,height=area.bottom-area.top;
        if(width<=0||height<=0){desktop_title::Fill(dc,client,bg);return;}

        // Paint only around the spinner. The spinner itself is one opaque
        // offscreen blit, not a background erase followed by a visible
        // intermediate frame. WM_PAINT clips these strips to its dirty rect.
        const RECT outside[]={
            {client.left,client.top,client.right,area.top},
            {client.left,area.bottom,client.right,client.bottom},
            {client.left,area.top,area.left,area.bottom},
            {area.right,area.top,client.right,area.bottom}
        };
        for(const RECT& rect:outside)if(rect.right>rect.left&&rect.bottom>rect.top)
            desktop_title::Fill(dc,rect,bg);
        if(!RectVisible(dc,&area))return;

        PrepareSpinner(width,height,GetDpiForWindow(hwnd_));
        BOOL animations=TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&animations,0);
        const double seconds=std::chrono::duration<double>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        constexpr float pi=3.14159265358979323846f,tau=2*pi;
        const double period=animations?.82:2.5;
        const float head=static_cast<float>(tau*std::fmod(seconds,period)/period);
        // Match WarRoom's conic-gradient ring: 16% gap and a full
        // 84% trail, dim cyan through the theme accent to accent2 violet.
        // The fixed sweep keeps total brightness steady during rotation.
        constexpr float sweep=.84f*tau;
        const COLORREF tail=desktop_title::Mix(bg,accent,35);
        const COLORREF lead=titleBar_.HasCachedTheme()?desktop_title::Mix(accent,titleBar_.FrameText(),24):RGB(165,139,255);
        const float br=GetRValue(bg),bgc=GetGValue(bg),bb=GetBValue(bg);
        const float tr=GetRValue(tail),tg=GetGValue(tail),tb=GetBValue(tail);
        const float ar=GetRValue(accent),ag=GetGValue(accent),ab=GetBValue(accent);
        const float lr=GetRValue(lead),lg=GetGValue(lead),lb=GetBValue(lead);
        const std::uint32_t background=(static_cast<std::uint32_t>(br)<<16)|(static_cast<std::uint32_t>(bgc)<<8)|static_cast<std::uint32_t>(bb);
        auto channel=[](float value){return static_cast<std::uint32_t>(std::clamp(value,0.0f,255.0f)+.5f);};
        for(size_t i=0;i<spinnerSamples_.size();++i)
        {
            const auto& sample=spinnerSamples_[i];
            float back=head-sample.angle;
            if(back<0)back+=tau;
            // Move the leading cap across the angular seam continuously.
            if(back>tau-spinnerCap_)back-=tau;
            if(back>sweep){spinnerFrame_[i]=background;continue;}
            const float headFade=Smooth((back+spinnerCap_)/spinnerCap_);
            const float t=std::clamp(1.0f-std::max(0.0f,back)/sweep,0.0f,1.0f);
            const float trail=Smooth(t)*headFade;
            const float glow=(.20f*sample.nearGlow+.12f*sample.farGlow)*trail;
            const float core=sample.core*.98f*trail;
            const float alpha=glow+(1.0f-glow)*core;
            const float mix=t<.50f?Smooth(t*2.0f):Smooth((t-.50f)*2.0f);
            const float r=t<.50f?tr+(ar-tr)*mix:ar+(lr-ar)*mix;
            const float g=t<.50f?tg+(ag-tg)*mix:ag+(lg-ag)*mix;
            const float b=t<.50f?tb+(ab-tb)*mix:ab+(lb-ab)*mix;
            spinnerFrame_[i]=(channel(br+(r-br)*alpha)<<16)|(channel(bgc+(g-bgc)*alpha)<<8)|channel(bb+(b-bb)*alpha);
        }
        BITMAPINFO bitmap{};
        bitmap.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        bitmap.bmiHeader.biWidth=width;bitmap.bmiHeader.biHeight=-height;
        bitmap.bmiHeader.biPlanes=1;bitmap.bmiHeader.biBitCount=32;
        bitmap.bmiHeader.biCompression=BI_RGB;
        // A single native blit presents the complete, already composited frame.
        SetDIBitsToDevice(dc,area.left,area.top,width,height,0,0,0,height,
            spinnerFrame_.data(),&bitmap,DIB_RGB_COLORS);
    }

    static LRESULT CALLBACK PresentationCoverProc(HWND window,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data)
    {
        auto* app=reinterpret_cast<WarRoomDesktopApp*>(data);
        if(msg==WM_ERASEBKGND)return 1;
        if(msg==WM_MOUSEACTIVATE)return MA_NOACTIVATE;
        if(msg==WM_PAINT)
        {
            PAINTSTRUCT paint{};HDC dc=BeginPaint(window,&paint);
            RECT client{};GetClientRect(window,&client);app->PaintStartupPlaceholder(dc,client);
            EndPaint(window,&paint);return 0;
        }
        if(msg==WM_NCDESTROY)RemoveWindowSubclass(window,PresentationCoverProc,id);
        return DefSubclassProc(window,msg,w,l);
    }

    void RaisePresentationCover()
    {
        if(!presentationCover_)return;
        RECT client{};GetClientRect(hwnd_,&client);
        SetWindowPos(presentationCover_,HWND_TOP,0,0,client.right,client.bottom,SWP_NOACTIVATE|SWP_SHOWWINDOW);
        titleBar_.Raise();
        EnsureResizeZonesAbove();
    }

    void RemovePresentationCover()
    {
        if(presentationCover_){DestroyWindow(presentationCover_);presentationCover_=nullptr;}
        presentationDeadline_=0;presentationSource_.clear();
    }

    bool BeginPresentation()
    {
        if(!presentationSupported_||!workspaceReady_||!htmlChromeReady_||waitingForBackend_||!webViewController_)return false;
        if(presentationCover_)return true;
        presentationCover_=CreateWindowExW(WS_EX_NOACTIVATE,L"STATIC",nullptr,
            WS_CHILD|WS_CLIPSIBLINGS|WS_CLIPCHILDREN,0,0,0,0,hwnd_,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!presentationCover_)return false;
        if(!SetWindowSubclass(presentationCover_,PresentationCoverProc,1,reinterpret_cast<DWORD_PTR>(this)))
        {RemovePresentationCover();return false;}
        ResizeWebView();
        RaisePresentationCover();
        UpdateWindow(presentationCover_);
        if(FAILED(webViewController_->put_IsVisible(TRUE))){RemovePresentationCover();return false;}
        RaisePresentationCover();
        presentationSource_=CurrentChatSource();presentationDeadline_=GetTickCount64()+1500;
        webView_->PostWebMessageAsString(L"WR_DESKTOP_CHROME/1\tpresent_wait");
        return true;
    }

    void FinishPresentation()
    {
        if(!presentationCover_)return;
        startupPlaceholder_=false;
        RemovePresentationCover();
        if(!fullscreen_)titleBar_.SetVisible(false);
        KillTimer(hwnd_,2);
        ResizeWebView();InvalidateRect(hwnd_,nullptr,FALSE);
    }

    void SetStartupPlaceholder(bool active)
    {
        startupRevealDeadline_=0;startupRevealSource_.clear();
        if(active)
        {
            if(presentationCover_)
            {
                if(webViewController_)webViewController_->put_IsVisible(FALSE);
                RemovePresentationCover();
                InvalidateRect(hwnd_,nullptr,FALSE);
            }
            workspaceHandoffOffered_=workspaceWaiting_=workspaceReady_=presentationSupported_=false;workspaceRevealDeadline_=0;
        }
        if(startupPlaceholder_==active)return;
        if(!active&&BeginPresentation())return;
        startupPlaceholder_=active;
        if(active)
        {
            SetTimer(hwnd_,2,16,nullptr);
            if(webViewController_)webViewController_->put_IsVisible(FALSE);
            if(!fullscreen_)titleBar_.SetVisible(true);
            ResizeWebView();
        }
        else
        {
            // Both native and HTML chrome already have the same full-bleed
            // geometry. Set the final content bounds while still hidden,
            // expose the loaded document, then release its native controls.
            ResizeWebView();
            if(webViewController_)webViewController_->put_IsVisible(TRUE);
            if(!fullscreen_)titleBar_.SetVisible(!htmlChromeReady_);
            KillTimer(hwnd_,2);
        }
        InvalidateRect(hwnd_,nullptr,FALSE);
        if(active)UpdateWindow(hwnd_);
    }

    void CompleteStartupDocument()
    {
        if(!startupPlaceholder_||workspaceWaiting_)return;
        const auto source=CurrentChatSource();
        if(htmlChromeReady_||!chromeRegionsEnabled_||!chromeRegionsForNavigation_||
           (OfflineSource(source)&&!offlineResourceReady_))
        {
            SetStartupPlaceholder(false);return;
        }
        // A successful navigation alone is not a caption-ready signal.
        // An old WebUI may not implement the handshake, so bound *only*
        // that compatibility fallback; normal pages reveal on ready.
        startupRevealSource_=source;
        startupRevealDeadline_=GetTickCount64()+2000;
    }

    void TickStartupReveal()
    {
        if(presentationCover_&&presentationDeadline_&&GetTickCount64()>=presentationDeadline_)FinishPresentation();
        // Only a negotiated workspace hold can extend the regular chrome
        // fallback. On timeout expose the real WebUI recovery/status instead
        // of leaving an unresponsive native spinner indefinitely.
        if(startupPlaceholder_&&workspaceWaiting_&&workspaceRevealDeadline_&&GetTickCount64()>=workspaceRevealDeadline_)
        {
            workspaceWaiting_=false;workspaceRevealDeadline_=0;
            SetStartupPlaceholder(false);
        }
        if(directOfflineHandoff_&&directOfflineDeadline_&&GetTickCount64()>=directOfflineDeadline_)
        {
            directOfflineHandoff_=false;directOfflineDeadline_=0;
            if(waitingForBackend_&&OfflineSource(CurrentChatSource()))
            {
                webView_->PostWebMessageAsString(L"WR_DESKTOP_CHROME/1\tfallback");
                SetHtmlChromeActive(false);
            }
            else if(waitingForBackend_&&waitingPageShown_)
            {
                // A genuinely stalled local navigation uses the existing
                // bounded native fallback rather than leaving the old page.
                const auto state=waitingState_;ClearWaitingDocument();ShowWaitingPage(state);
            }
        }
        if(!startupPlaceholder_||!startupRevealDeadline_||GetTickCount64()<startupRevealDeadline_)return;
        if(CurrentChatSource()!=startupRevealSource_)
        {startupRevealDeadline_=0;startupRevealSource_.clear();return;}
        SetStartupPlaceholder(false);
    }

    void SetHtmlChromeActive(bool active)
    {
        if(htmlChromeReady_==active)return;
        htmlChromeReady_=active;lastChromeMaximized_=-1;
        // Refresh the real DWM outline as the reserved native caption
        // becomes full-bleed HTML chrome, even if the color did not change.
        dwmBorder_=CLR_INVALID;dwmCorners_=DWMWCP_DEFAULT;
        if(!fullscreen_)titleBar_.SetVisible(startupPlaceholder_||!active);
        ResizeWebView();
    }

    void ReportChromeState(bool force=false)
    {
        if(!webView_||!htmlChromeReady_)return;
        const int maximized=IsZoomed(hwnd_)?1:0;
        if(!force&&lastChromeMaximized_==maximized)return;
        lastChromeMaximized_=maximized;
        webView_->PostWebMessageAsString(maximized?L"WR_DESKTOP_CHROME/1\tstate\tmaximized":
                                                  L"WR_DESKTOP_CHROME/1\tstate\tnormal");
    }

    // A unique URL served only by this primary WebView identifies the
    // host-owned offline document. Never accept arbitrary about:blank pages.
    bool OfflineSource(const std::wstring& source)const
    {
        return waitingForBackend_&&waitingPageShown_&&!offlineUrl_.empty()&&source==offlineUrl_;
    }

    bool ChromeDocumentAvailable(const std::wstring& source)const
    {
        if(!chromeRegionsEnabled_||CurrentChatSource()!=source||
           (OfflineSource(source)&&!offlineResourceReady_))return false;
        // A message from the exact in-memory document implies its content
        // is already loaded. Do not depend on NavigationCompleted ordering
        // for this page (especially the very first WebView navigation).
        if(offlineResourceReady_&&offlineResponseServed_&&OfflineSource(source))return true;
        return chromeDocumentLoaded_&&chromeRegionsForNavigation_;
    }

    void OfferHtmlChrome(const std::wstring& source)
    {
        if(!ChromeDocumentAvailable(source))return;
        chromeOfferSource_=source;
        if(startupPlaceholder_&&!waitingForBackend_&&native_browser::Origin(source)==native_browser::Origin(startUrl_))
        {
            workspaceHandoffOffered_=true;
            webView_->PostWebMessageAsString(L"WR_DESKTOP_CHROME/1\tworkspace_handoff");
        }
        webView_->PostWebMessageAsString(L"WR_DESKTOP_CHROME/1\tavailable");
    }

    bool HandleHtmlChrome(const std::wstring& source,const std::wstring& message)
    {
        // Only the primary WebView's validated current document may request
        // native chrome. The site controllers never receive this handler.
        const auto fields=native_browser::Split(message,L'\t');
        if(fields.empty()||fields[0]!=L"WR_DESKTOP_CHROME/1")return false;
        if(message.size()>64||CurrentChatSource()!=source)return true;
        if(fields.size()==3&&(fields[1]==L"disconnect"||fields[1]==L"cancel_disconnect"))
        {
            if(!waitingForBackend_&&htmlChromeReady_&&chromeOfferSource_==source&&
               ChromeDocumentAvailable(source)&&native_browser::Origin(source)==native_browser::Origin(startUrl_)&&
               !fields[2].empty()&&fields[2].size()<=12&&std::all_of(fields[2].begin(),fields[2].end(),
                   [](wchar_t c){return c>=L'0'&&c<=L'9';}))
            {
                if(fields[1]==L"cancel_disconnect")
                {if(disconnectId_==fields[2])CancelLiveDisconnect();}
                else RequestLiveDisconnect(source,fields[2]);
            }
            return true;
        }
        if(fields.size()!=2)return true;
        const auto& command=fields[1];
        if(command==L"probe")
        {
            if(ChromeDocumentAvailable(source))OfferHtmlChrome(source);
            else if(chromeRegionsForNavigation_&&chromeRegionsEnabled_)chromePendingProbe_=source;
            return true;
        }
        if(!ChromeDocumentAvailable(source)||chromeOfferSource_!=source)return true;
        if(command==L"presentation_supported"&&workspaceHandoffOffered_&&!waitingForBackend_)
        {presentationSupported_=true;return true;}
        if(command==L"presented"&&presentationCover_&&source==presentationSource_&&!waitingForBackend_)
        {FinishPresentation();return true;}
        if((command==L"workspace_pending"||command==L"workspace_ready")&&workspaceHandoffOffered_&&
           !waitingForBackend_&&native_browser::Origin(source)==native_browser::Origin(startUrl_))
        {
            if(command==L"workspace_pending"&&!workspaceReady_)
            {
                workspaceWaiting_=true;
                startupRevealDeadline_=0;startupRevealSource_.clear();
                if(!workspaceRevealDeadline_)workspaceRevealDeadline_=GetTickCount64()+90000;
            }
            else if(command==L"workspace_ready")
            {
                workspaceReady_=true;workspaceWaiting_=false;workspaceRevealDeadline_=0;
                if(startupPlaceholder_)
                {
                    if(htmlChromeReady_)SetStartupPlaceholder(false);
                    else {startupRevealSource_=source;startupRevealDeadline_=GetTickCount64()+2000;}
                }
            }
            return true;
        }
        if(command==L"ready")
        {
            SetHtmlChromeActive(true);
            directOfflineHandoff_=false;directOfflineDeadline_=0;
            // The trusted page confirms its HTML header is laid out. This,
            // not NavigationCompleted or a probe, releases native startup.
            if(startupPlaceholder_&&!workspaceWaiting_)SetStartupPlaceholder(false);
            ReportChromeState(true);
            if(!waitingForBackend_&&native_browser::Origin(source)==native_browser::Origin(startUrl_))
                webView_->PostWebMessageAsString(L"WR_DESKTOP_CHROME/1\tdisconnect_available");
            return true;
        }
        if(!htmlChromeReady_||fullscreen_)return true;
        // Queue native actions after this WebView2 callback. Unknown strings
        // cannot trigger arbitrary system commands or navigation.
        if(command==L"minimize")PostMessageW(hwnd_,WM_SYSCOMMAND,SC_MINIMIZE,0);
        else if(command==L"toggle_maximize")
            PostMessageW(hwnd_,WM_SYSCOMMAND,IsZoomed(hwnd_)?SC_RESTORE:SC_MAXIMIZE,0);
        else if(command==L"close")PostMessageW(hwnd_,WM_SYSCOMMAND,SC_CLOSE,0);
        return true;
    }

    bool InstallOfflineResource()
    {
        // This reserved name never needs DNS or a server. The WebView serves
        // the host-owned document from memory and rejects all other requests.
        const wchar_t* filter=L"https://warroom-startup.invalid/*";
        if(FAILED(webView_->AddWebResourceRequestedFilter(filter,COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL)))return false;
        EventRegistrationToken token{};
        const HRESULT hr=webView_->add_WebResourceRequested(
            Callback<ICoreWebView2WebResourceRequestedEventHandler>(
                [this](ICoreWebView2*,ICoreWebView2WebResourceRequestedEventArgs* args)->HRESULT
                {
                    ComPtr<ICoreWebView2WebResourceRequest> request;
                    LPWSTR raw=nullptr;
                    if(FAILED(args->get_Request(&request))||!request||
                       FAILED(request->get_Uri(&raw))||!raw)return S_OK;
                    const std::wstring uri(raw);CoTaskMemFree(raw);
                    if(uri.rfind(L"https://warroom-startup.invalid/",0)!=0)return S_OK;
                    ComPtr<ICoreWebView2WebResourceResponse> response;
                    ComPtr<IStream> stream;
                    bool valid=OfflineSource(uri)&&!offlineHtml_.empty();
                    if(valid)
                    {
                        const int size=WideCharToMultiByte(CP_UTF8,0,offlineHtml_.data(),
                            static_cast<int>(offlineHtml_.size()),nullptr,0,nullptr,nullptr);
                        if(size>0&&SUCCEEDED(CreateStreamOnHGlobal(nullptr,TRUE,&stream)))
                        {
                            std::string body(static_cast<size_t>(size),'\0');
                            ULONG written=0;LARGE_INTEGER zero{};
                            valid=WideCharToMultiByte(CP_UTF8,0,offlineHtml_.data(),
                                    static_cast<int>(offlineHtml_.size()),body.data(),size,nullptr,nullptr)==size&&
                                SUCCEEDED(stream->Write(body.data(),static_cast<ULONG>(body.size()),&written))&&
                                written==body.size()&&SUCCEEDED(stream->Seek(zero,STREAM_SEEK_SET,nullptr));
                        }
                        else valid=false;
                    }
                    HRESULT result=webViewEnvironment_->CreateWebResourceResponse(valid?stream.Get():nullptr,
                        valid?200:404,valid?L"OK":L"Not Found",
                        L"Content-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\n",&response);
                    if(FAILED(result)||!response||FAILED(args->put_Response(response.Get())))
                    {
                        // Do not fall through to an outbound request.
                        webView_->Stop();return S_OK;
                    }
                    if(valid)offlineResponseServed_=true;
                    return S_OK;
                }).Get(),&token);
        if(FAILED(hr)){webView_->RemoveWebResourceRequestedFilter(filter,COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);return false;}
        return true;
    }

    std::wstring NewOfflineUrl()const
    {
        GUID id{};wchar_t value[40]{};
        if(FAILED(CoCreateGuid(&id))||!StringFromGUID2(id,value,static_cast<int>(std::size(value))))return {};
        // StringFromGUID2 wraps the GUID in braces, which a browser encodes.
        std::wstring key(value);if(key.size()!=38)return {};
        return L"https://warroom-startup.invalid/"+key.substr(1,key.size()-2);
    }

    void InstallConnectionHandlers()
    {
        localBackend_=native_browser::LocalOrigin(native_browser::Origin(startUrl_));
        if(!localBackend_)
        {
            // Non-loopback configurations have no privileged host bridge.
            EventRegistrationToken token{};
            webView_->add_NavigationCompleted(
                Callback<ICoreWebView2NavigationCompletedEventHandler>(
                    [this](ICoreWebView2*,ICoreWebView2NavigationCompletedEventArgs*)->HRESULT
                    {SetStartupPlaceholder(false);return S_OK;}).Get(),&token);
            return;
        }
        offlineResourceReady_=InstallOfflineResource();
        EventRegistrationToken registration{};
        webView_->add_WebMessageReceived(
            Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                [this](ICoreWebView2*,ICoreWebView2WebMessageReceivedEventArgs* args)->HRESULT
                {
                    LPWSTR source=nullptr,value=nullptr;
                    if(FAILED(args->get_Source(&source))||!source)return S_OK;
                    const std::wstring messageOrigin(source);
                    const bool trusted=native_browser::Origin(messageOrigin)==native_browser::Origin(startUrl_);
                    const bool localPage=OfflineSource(messageOrigin)&&CurrentChatSource()==messageOrigin&&
                        (!offlineResourceReady_||offlineResponseServed_);
                    CoTaskMemFree(source);
                    if((!trusted&&!localPage)||FAILED(args->TryGetWebMessageAsString(&value))||!value)return S_OK;
                    const std::wstring message(value);CoTaskMemFree(value);
                    if(HandleDesktopUpdate(messageOrigin,message))return S_OK;
                    if(HandleDesktopMicrophonePermission(messageOrigin,message))return S_OK;
                    if(trusted&&CurrentChatSource()==messageOrigin&&downloads_.Message(message))return S_OK;
                    // Only the legacy native-caption fallback may reveal
                    // from a probe. Trusted HTML chrome waits for ready.
                    if(localPage&&!offlineResourceReady_&&message==L"WR_DESKTOP_CHROME/1\tprobe")SetStartupPlaceholder(false);
                    if(((trusted&&!waitingForBackend_)||(localPage&&offlineResourceReady_))&&message.size()<=80&&HandleHtmlChrome(messageOrigin,message))return S_OK;
                    if(trusted&&!waitingForBackend_&&message.size()<=112&&CurrentChatSource()==messageOrigin)
                    {
                        // The palette belongs to the primary page, independent
                        // of native browser availability, visibility or window mode.
                        const COLORREF oldAccent=titleBar_.FrameAccent();
                        if(titleBar_.ApplyTheme(native_browser::Split(message,L'\t')))
                        {
                            SyncDwmColors();
                            if(oldAccent!=titleBar_.FrameAccent())QueueDwmFrameRefresh();
                            webView_->PostWebMessageAsString(L"WR_NATIVE_BROWSER/1\ttheme\tsynced");
                        }
                    }
                    else if(localPage&&message==L"WR_DESKTOP_RETRY/1"){nextProbe_=0;TickConnection();}
                    return S_OK;
                }).Get(),&registration);
        webView_->add_NavigationStarting(
            Callback<ICoreWebView2NavigationStartingEventHandler>(
                [this](ICoreWebView2*,ICoreWebView2NavigationStartingEventArgs* args)->HRESULT
                {
                    LPWSTR raw=nullptr;
                    if(FAILED(args->get_Uri(&raw))||!raw)return S_OK;
                    const std::wstring uri(raw);CoTaskMemFree(raw);
                    const bool local=native_browser::Origin(uri)==native_browser::Origin(startUrl_);
                    const bool offline=OfflineSource(uri);
                    if(waitingForBackend_&&waitingPageShown_&&!offline)
                    {
                        // The startup document has no navigation affordance.
                        // The host clears waiting state before opening the backend.
                        args->put_Cancel(TRUE);return S_OK;
                    }
                    CancelLiveDisconnect();
                    if(presentationCover_)SetStartupPlaceholder(true);
                    UINT64 navigation=0;args->get_NavigationId(&navigation);
                    if(local&&!waitingForBackend_&&!startupPlaceholder_)
                    {
                        // NavigationStarting fires before outgoing HTML is
                        // replaced. Hide it FIRST, then reset native chrome;
                        // otherwise both titlebars briefly occupy the window.
                        refreshNavigation_=navigation;refreshSource_=CurrentChatSource();
                        refreshHadChrome_=htmlChromeReady_;refreshCommitted_=false;
                        SetStartupPlaceholder(true);
                    }
                    else if(refreshNavigation_&&refreshNavigation_!=navigation)
                    {
                        // A newer navigation owns the hidden surface. Only
                        // restore the old document if it never committed.
                        refreshNavigation_=navigation;
                    }
                    chromeNavigation_=navigation;
                    startupRevealDeadline_=0;startupRevealSource_.clear();
                    workspaceHandoffOffered_=workspaceWaiting_=workspaceReady_=presentationSupported_=false;workspaceRevealDeadline_=0;
                    chromeOfflineNavigation_=offline;
                    chromePendingProbe_.clear();chromeOfferSource_.clear();chromeDocumentLoaded_=false;
                    // Settings changes take effect at navigation. If an
                    // external document disabled the feature, don't promise
                    // HTML chrome for a navigation that wasn't pre-enabled.
                    chromeRegionsForNavigation_=(local||offline)&&chromeRegionsEnabled_;
                    if(!local&&!offline&&chromeRegionsEnabled_)SetChromeRegions(false);
                    else if((local||offline)&&!chromeRegionsEnabled_)SetChromeRegions(true);
                    if(!(offline&&directOfflineHandoff_&&chromeRegionsForNavigation_))SetHtmlChromeActive(false);
                    if(local)webUiNavigation_=navigation;
                    else if(webUiNavigation_==navigation)webUiNavigation_=0;
                    return S_OK;
                }).Get(),&registration);
        webView_->add_ContentLoading(
            Callback<ICoreWebView2ContentLoadingEventHandler>(
                [this](ICoreWebView2*,ICoreWebView2ContentLoadingEventArgs* args)->HRESULT
                {
                    UINT64 id=0;args->get_NavigationId(&id);
                    downloads_.ResetPage(); // actual navigation commit, not an attachment link that becomes a download
                    if(refreshNavigation_&&id==refreshNavigation_)refreshCommitted_=true;
                    return S_OK;
                }).Get(),&registration);
        webView_->add_NavigationCompleted(
            Callback<ICoreWebView2NavigationCompletedEventHandler>(
                [this](ICoreWebView2*,ICoreWebView2NavigationCompletedEventArgs* args)->HRESULT
                {
                    UINT64 id=0;args->get_NavigationId(&id);
                    BOOL success=FALSE;args->get_IsSuccess(&success);
                    COREWEBVIEW2_WEB_ERROR_STATUS navigationError{};
                    if(!success)args->get_WebErrorStatus(&navigationError);
                    if(refreshNavigation_&&id==refreshNavigation_)
                    {
                        const bool canceled=!success&&navigationError==COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED;
                        const bool restoreOld=canceled&&!refreshCommitted_&&CurrentChatSource()==refreshSource_;
                        const bool hadChrome=refreshHadChrome_;
                        refreshNavigation_=0;refreshSource_.clear();refreshCommitted_=false;refreshHadChrome_=false;
                        if(canceled&&id==chromeNavigation_)
                        {
                            chromeNavigation_=0;webUiNavigation_=0;
                            if(restoreOld)
                            {
                                SetChromeRegions(hadChrome);
                                chromeRegionsForNavigation_=hadChrome;chromeDocumentLoaded_=hadChrome;
                                chromeOfferSource_=hadChrome?CurrentChatSource():std::wstring{};
                                SetHtmlChromeActive(hadChrome);
                            }
                            SetStartupPlaceholder(false);
                            if(restoreOld&&hadChrome)ReportChromeState(true);
                            return S_OK;
                        }
                    }
                    if(chromeNavigation_&&id==chromeNavigation_)
                    {
                        chromeNavigation_=0;chromeDocumentLoaded_=success&&chromeRegionsForNavigation_;
                        if(chromeOfflineNavigation_&&!success&&offlineResourceReady_&&waitingForBackend_&&waitingPageShown_)
                        {
                            // A genuine interception/navigation failure must
                            // still leave an operable native fallback screen.
                            offlineResourceReady_=false;waitingPageShown_=false;
                            offlineUrl_.clear();offlineHtml_.clear();offlineResponseServed_=false;
                            SetHtmlChromeActive(false);
                            ShowWaitingPage(waitingState_);
                            return S_OK;
                        }
                        // A completed offline document may negotiate chrome;
                        // keep the native spinner/caption until it is ready.
                        if(success&&chromeOfflineNavigation_&&OfflineSource(CurrentChatSource()))
                        {
                            if(directOfflineHandoff_)directOfflineDeadline_=GetTickCount64()+2000;
                            else CompleteStartupDocument();
                        }
                        if(chromeDocumentLoaded_&&!chromePendingProbe_.empty())OfferHtmlChrome(chromePendingProbe_);
                        else if(offlineResourceReady_&&OfflineSource(CurrentChatSource()))
                            OfferHtmlChrome(offlineUrl_);
                        chromePendingProbe_.clear();
                        if(!chromeOfflineNavigation_&&!webUiNavigation_&&startupPlaceholder_)
                            SetStartupPlaceholder(false); // nonlocal redirect/error: native fallback
                    }
                    if(!webUiNavigation_||id!=webUiNavigation_)return S_OK;
                    webUiNavigation_=0;
                    if(success){waitingForBackend_=false;waitingPageShown_=false;reconnectPolicy_.NavigationSucceeded();CompleteStartupDocument();downloads_.Inject(native_browser::Origin(startUrl_));return S_OK;}
                    COREWEBVIEW2_WEB_ERROR_STATUS error{};
                    args->get_WebErrorStatus(&error);
                    if(error==COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED)return S_OK;
                    HandleLocalNavigationFailure();
                    return S_OK;
                }).Get(),&registration);
    }

    void CancelLiveDisconnect()
    {
        disconnectId_.clear();disconnectSource_.clear();disconnectRecheckAt_=0;disconnectChecks_=0;
    }

    void ReportDisconnect(const wchar_t* result,const std::wstring& id)
    {
        if(webView_)webView_->PostWebMessageAsString((std::wstring(L"WR_DESKTOP_CHROME/1\t")+result+L"\t"+id).c_str());
    }

    void RequestLiveDisconnect(const std::wstring& source,const std::wstring& id)
    {
        if(!disconnectId_.empty()||disconnectProbe_.valid())
        {ReportDisconnect(L"disconnect_rejected",id);return;}
        disconnectSource_=source;disconnectId_=id;disconnectChecks_=0;disconnectRecheckAt_=GetTickCount64();
    }

    void TickLiveDisconnect()
    {
        if(!disconnectId_.empty()&&(waitingForBackend_||CurrentChatSource()!=disconnectSource_||
           !htmlChromeReady_))CancelLiveDisconnect();
        if(disconnectProbe_.valid())
        {
            if(disconnectProbe_.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready)return;
            auto state=startup_connection::State::Offline;
            try{state=disconnectProbe_.get();}catch(...){}
            if(disconnectId_.empty())return;
            if(state==startup_connection::State::Ready&&++disconnectChecks_<2)
            {disconnectRecheckAt_=GetTickCount64()+1500;return;}
            const auto id=disconnectId_;CancelLiveDisconnect();
            if(state==startup_connection::State::Ready)
            {ReportDisconnect(L"disconnect_rejected",id);return;}
            // Presence already failed its grace period and the independent
            // health check confirms a stopped or restarting backend.
            ReportDisconnect(L"disconnect_accepted",id);
            if(fullscreen_)SetBrowserFullscreen(false);
            waitingForBackend_=true;webUiNavigation_=0;
            reconnectPolicy_.Observe(state);
            if(state==startup_connection::State::Offline)
            {
                // Presence loss plus failed independent health confirm outage.
                reconnectPolicy_.Observe(state);
                ShowWaitingPage(startup_connection::State::Offline,true);
            }
            else ShowNativeWaitingSpinner();
            nextProbe_=GetTickCount64()+reconnectPolicy_.DelayMs();
            return;
        }
        if(disconnectId_.empty()||GetTickCount64()<disconnectRecheckAt_)return;
        try{disconnectProbe_=std::async(std::launch::async,[url=startUrl_]{return startup_connection::Probe(url);});}
        catch(...){const auto id=disconnectId_;CancelLiveDisconnect();ReportDisconnect(L"disconnect_rejected",id);}
    }

    void ClearWaitingDocument()
    {
        directOfflineHandoff_=false;directOfflineDeadline_=0;
        waitingPageShown_=false;
        offlineUrl_.clear();offlineHtml_.clear();offlineResponseServed_=false;
        if(chromeOfflineNavigation_)
        {
            // Ignore late callbacks from a hidden, superseded offline page.
            chromeNavigation_=0;chromeOfflineNavigation_=false;
            chromePendingProbe_.clear();chromeOfferSource_.clear();
            chromeDocumentLoaded_=false;chromeRegionsForNavigation_=false;
        }
    }

    void ShowNativeWaitingSpinner()
    {
        // Do not navigate through a redundant intermediate HTML loader.
        // Hide the old offline page and keep the native spinner/caption.
        SetStartupPlaceholder(true);
        ClearWaitingDocument();
        SetHtmlChromeActive(false);
    }

    void ShowWaitingPage(startup_connection::State state,bool fromLive=false)
    {
        if(!webView_||!waitingForBackend_||(waitingPageShown_&&waitingState_==state))return;
        ClearWaitingDocument();
        waitingState_=state;waitingPageShown_=true;
        SyncDwmColors();
        SetChromeRegions(true);
        // A confirmed live outage already has a visible, negotiated WebView.
        // Navigate directly to local HTML, preserving its full-bleed geometry.
        // Only cold start or genuine interception/renderer failure uses the loader.
        directOfflineHandoff_=fromLive&&!startupPlaceholder_&&htmlChromeReady_&&offlineResourceReady_&&chromeRegionsEnabled_;
        if(!directOfflineHandoff_)SetStartupPlaceholder(true);
        else directOfflineDeadline_=GetTickCount64()+5000;
        const auto page=startup_connection::Page(state,titleBar_.HasCachedTheme()?&titleBar_.Theme():nullptr,
            directOfflineHandoff_,IsZoomed(hwnd_)!=FALSE);
        offlineResponseServed_=false;
        offlineUrl_=offlineResourceReady_?NewOfflineUrl():L"about:blank";
        offlineHtml_=page;
        // Unlike NavigateToString/about:blank, the normal HTTPS navigation
        // applies Settings9 and has a real, exact, host-owned document URL.
        // If interception cannot be installed, retain the old native fallback.
        if(offlineUrl_.empty()||FAILED(offlineResourceReady_?webView_->Navigate(offlineUrl_.c_str()):
                                      webView_->NavigateToString(page.c_str())))
        {
            const bool retryNative=directOfflineHandoff_;
            ClearWaitingDocument();
            if(retryNative)ShowWaitingPage(state);
        }
    }

    void OpenWebUi()
    {
        if(!webView_)return;
        SetStartupPlaceholder(true);
        ClearWaitingDocument();
        waitingForBackend_=false;
        if(localBackend_)SetChromeRegions(true);
        if(FAILED(webView_->Navigate(startUrl_.c_str())))
        {
            if(localBackend_)HandleLocalNavigationFailure();
            else HandleWebViewStartupError(E_FAIL);
        }
    }

    void ApplyReconnectAction(startup_connection::Action action)
    {
        using startup_connection::Action;
        switch(action)
        {
            case Action::ShowSpinner:ShowNativeWaitingSpinner();break;
            case Action::ShowOffline:ShowWaitingPage(startup_connection::State::Offline);break;
            case Action::ShowPageUnavailable:ShowWaitingPage(startup_connection::State::PageUnavailable);break;
            case Action::OpenWebUi:OpenWebUi();break;
        }
    }

    void HandleLocalNavigationFailure()
    {
        waitingForBackend_=true;
        webUiNavigation_=0;
        // The first page failure is transient; only repeated failures
        // get a distinct page-load error card, not a false server outage.
        const auto action=reconnectPolicy_.NavigationFailed();
        nextProbe_=GetTickCount64()+reconnectPolicy_.DelayMs();
        ClearWaitingDocument();
        ApplyReconnectAction(action);
    }

    void TickConnection()
    {
        if(!localBackend_||!webView_||!waitingForBackend_)return;
        // Keep an already-presented offline update choice in place instead
        // of switching documents underneath its buttons. Decline resumes
        // the same normal reconnect machinery immediately.
        if(waitingPageShown_&&updater_.Prompt()&&!desktopUpdateSource_.empty()&&
            desktopUpdateSource_==CurrentChatSource())return;
        if(probe_.valid())
        {
            if(probe_.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready)return;
            auto state=startup_connection::State::Offline;
            try{state=probe_.get();}catch(...){}
            const auto action=reconnectPolicy_.Observe(state);
            nextProbe_=GetTickCount64()+reconnectPolicy_.DelayMs();
            ApplyReconnectAction(action);
            return;
        }
        if(GetTickCount64()<nextProbe_)return;
        try{probe_=std::async(std::launch::async,[url=startUrl_]{return startup_connection::Probe(url);});}
        catch(...)
        {
            const auto action=reconnectPolicy_.Observe(startup_connection::State::Offline);
            nextProbe_=GetTickCount64()+reconnectPolicy_.DelayMs();
            ApplyReconnectAction(action);
        }
    }

    bool FitFullscreenMonitor(HMONITOR monitor)
    {
        if(fittingFullscreen_)return true;
        MONITORINFO info{sizeof(MONITORINFO)};
        if(!monitor||!GetMonitorInfoW(monitor,&info))return false;
        const auto& rect=info.rcMonitor;
        fittingFullscreen_=true;
        const bool positioned=SetWindowPos(hwnd_,HWND_TOP,rect.left,rect.top,rect.right-rect.left,rect.bottom-rect.top,
                            SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOOWNERZORDER)!=FALSE;
        fittingFullscreen_=false;
        RECT client{};POINT origin{0,0};
        return positioned&&GetClientRect(hwnd_,&client)&&ClientToScreen(hwnd_,&origin)&&
            origin.x==rect.left&&origin.y==rect.top&&client.right==rect.right-rect.left&&client.bottom==rect.bottom-rect.top;
    }

    void SetBrowserFullscreen(bool active)
    {
        if(active&&presentationCover_)FinishPresentation();
        if(active==fullscreen_){browserPane_.ReportFullscreen(fullscreen_);return;}
        if(active)
        {
            if(!hwnd_||!browserPane_.CanFullscreen())
            {browserPane_.ReportFullscreen(false);return;}
            const HMONITOR monitor=MonitorFromWindow(hwnd_,MONITOR_DEFAULTTONEAREST);
            fullscreenPlacement_.length=sizeof(WINDOWPLACEMENT);
            if(!GetWindowPlacement(hwnd_,&fullscreenPlacement_)||!GetWindowRect(hwnd_,&fullscreenWindowRect_))
            {browserPane_.ReportFullscreen(false);return;}
            fullscreenStyle_=GetWindowLongPtrW(hwnd_,GWL_STYLE);
            RememberPlacement();SavePlacement();

            fullscreen_=true;
            titleBar_.SetVisible(false);
            browserPane_.SetFullscreen(true);
            if(IsZoomed(hwnd_)||IsIconic(hwnd_))ShowWindow(hwnd_,SW_RESTORE);
            const LONG_PTR style=(fullscreenStyle_&~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW|WS_MAXIMIZE|WS_MINIMIZE))|
                                 static_cast<LONG_PTR>(WS_POPUP);
            SetLastError(0);
            const LONG_PTR previous=SetWindowLongPtrW(hwnd_,GWL_STYLE,style);
            if((!previous&&GetLastError()!=0)||!FitFullscreenMonitor(monitor))
            {SetBrowserFullscreen(false);return;}
            ResizeWebView();
            browserPane_.FocusActive();
        }
        else
        {
            // Restore frame and prior placement. If the style cannot be
            // restored, report the actual current fullscreen state.
            placementSuspended_=true;
            SetLastError(0);
            const LONG_PTR previous=SetWindowLongPtrW(hwnd_,GWL_STYLE,
                fullscreenStyle_&~static_cast<LONG_PTR>(WS_CAPTION|WS_MAXIMIZE|WS_MINIMIZE));
            if(!previous&&GetLastError()!=0){placementSuspended_=false;browserPane_.ReportFullscreen(true);return;}
            fullscreen_=false;
            browserPane_.SetFullscreen(false);
            SetWindowPos(hwnd_,nullptr,0,0,0,0,SWP_FRAMECHANGED|SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOZORDER);
            if(!SetWindowPlacement(hwnd_,&fullscreenPlacement_))
            {
                const auto& rect=fullscreenWindowRect_;
                SetWindowPos(hwnd_,nullptr,rect.left,rect.top,rect.right-rect.left,rect.bottom-rect.top,
                    SWP_NOACTIVATE|SWP_NOZORDER|SWP_FRAMECHANGED);
                if(fullscreenPlacement_.showCmd==SW_SHOWMAXIMIZED)ShowWindow(hwnd_,SW_MAXIMIZE);
            }
            titleBar_.SetVisible(!htmlChromeReady_);
            ResizeWebView();ReportChromeState(true);
            placementSuspended_=false;RememberPlacement();
        }
        NoteDwmWindowMode();QueueDwmFrameRefresh();
        browserPane_.ReportFullscreen(fullscreen_);
    }

    void ReportDesktopUpdate()
    {
        if(webView_&&!desktopUpdateSource_.empty()&&desktopUpdateSource_==CurrentChatSource())
            webView_->PostWebMessageAsString(updater_.Status().c_str());
    }

    void RestartDesktopUpdate()
    {
        if(updater_.Restart()){ReportDesktopUpdate();PostMessageW(hwnd_,WM_CLOSE,0,0);}
        else ReportDesktopUpdate();
    }

    void TickDesktopUpdate()
    {
        if(!updater_.Tick())return;
        ReportDesktopUpdate();
        // Only an explicit install command can produce a verified staged file.
        if(updater_.ReadyToRestart())RestartDesktopUpdate();
    }

    bool HandleDesktopUpdate(const std::wstring& source,const std::wstring& message)
    {
        constexpr wchar_t prefix[]=L"WR_DESKTOP_UPDATE/1\t";
        if(message.compare(0,std::size(prefix)-1,prefix)!=0)return false;
        if(CurrentChatSource()!=source||message.size()>64)return true;
        const bool offline=OfflineSource(source)&&(!offlineResourceReady_||offlineResponseServed_);
        const bool live=!waitingForBackend_&&localBackend_&&native_browser::Origin(source)==native_browser::Origin(startUrl_);
        if(!offline&&!live)return true;
        const auto action=message.substr(std::size(prefix)-1);
        if(action==L"probe"){desktopUpdateSource_=source;ReportDesktopUpdate();return true;}
        if(desktopUpdateSource_!=source)return true;
        if(action==L"check")updater_.Check();
        else if(action==L"dismiss"){updater_.Dismiss();nextProbe_=0;}
        else if(action==L"install"){
            if(updater_.ReadyToRestart())RestartDesktopUpdate();
            else updater_.Install();
        }
        ReportDesktopUpdate();return true;
    }

    // Reset only the microphone permission in the primary local chat
    // profile. The managed browser uses a different profile and is untouched.
    ComPtr<ICoreWebView2Profile4> MicrophonePermissionProfile()const
    {
        ComPtr<ICoreWebView2_13> webView13;
        ComPtr<ICoreWebView2Profile> profile;
        ComPtr<ICoreWebView2Profile4> permissions;
        if(webView_&&SUCCEEDED(webView_.As(&webView13))&&webView13&&
           SUCCEEDED(webView13->get_Profile(&profile))&&profile)
            profile.As(&permissions);
        return permissions;
    }

    bool MicrophonePermissionSource(const std::wstring& source)const
    {
        const auto origin=native_browser::Origin(startUrl_);
        return localBackend_&&!waitingForBackend_&&!OfflineSource(source)&&
            native_browser::LocalOrigin(origin)&&native_browser::Origin(source)==origin&&
            CurrentChatSource()==source;
    }

    bool HandleDesktopMicrophonePermission(const std::wstring& source,const std::wstring& message)
    {
        constexpr wchar_t prefix[]=L"WR_DESKTOP_MIC/1\t";
        if(message.compare(0,std::size(prefix)-1,prefix)!=0)return false;
        if(!MicrophonePermissionSource(source)||message.size()>32)return true;
        const auto action=message.substr(std::size(prefix)-1);
        if(action!=L"probe"&&action!=L"reset")return true;
        const auto reply=[this](const wchar_t* status){
            if(webView_)webView_->PostWebMessageAsString((std::wstring(L"WR_DESKTOP_MIC/1\t")+status).c_str());
        };
        const auto profile=MicrophonePermissionProfile();
        if(!profile){reply(L"unavailable");return true;}
        if(microphonePermissionResetPending_){reply(L"resetting");return true;}
        if(action==L"probe"){reply(L"available");return true;}

        const auto origin=native_browser::Origin(startUrl_);
        microphonePermissionResetPending_=true;
        reply(L"resetting");
        // DEFAULT removes the persisted Allow/Deny for this origin and kind;
        // it is not ALLOW. The next real capture request uses the browser's
        // permission prompt and still respects Windows privacy/policy.
        const HRESULT hr=profile->SetPermissionState(COREWEBVIEW2_PERMISSION_KIND_MICROPHONE,
            origin.c_str(),COREWEBVIEW2_PERMISSION_STATE_DEFAULT,
            Callback<ICoreWebView2SetPermissionStateCompletedHandler>(
                [this,source](HRESULT result)->HRESULT
                {
                    microphonePermissionResetPending_=false;
                    if(MicrophonePermissionSource(source)&&webView_)
                        webView_->PostWebMessageAsString(SUCCEEDED(result)?
                            L"WR_DESKTOP_MIC/1\treset":L"WR_DESKTOP_MIC/1\tfailed");
                    return S_OK;
                }).Get());
        if(FAILED(hr)){microphonePermissionResetPending_=false;reply(L"failed");}
        return true;
    }

    void ConfigureWebView()
    {
        if (!webView_)
        {
            return;
        }

        downloads_.Install(webView_.Get(),[this](){
            const auto origin=native_browser::Origin(startUrl_);
            return localBackend_&&!waitingForBackend_&&native_browser::LocalOrigin(origin)&&
                   native_browser::Origin(CurrentChatSource())==origin;
        });
        ComPtr<ICoreWebView2Settings> settings;
        if (SUCCEEDED(webView_->get_Settings(&settings)) && settings)
        {
            // A clean app window: no browser tabs, address bar, or browser status bar.
            settings->put_IsStatusBarEnabled(FALSE);
            settings->put_IsZoomControlEnabled(TRUE);
            settings->put_AreDefaultContextMenusEnabled(TRUE);
            settings->put_AreDefaultScriptDialogsEnabled(TRUE);
            // Enable real CSS drag/no-drag only in the configured loopback
            // chat WebView, before the first trusted document is loaded.
            if(native_browser::LocalOrigin(native_browser::Origin(startUrl_)))SetChromeRegions(true);
        }

        if (webViewController_)
        {
            ComPtr<ICoreWebView2Controller2> colorController;
            if(SUCCEEDED(webViewController_.As(&colorController))&&colorController)
                {const auto bg=titleBar_.FrameBackground();colorController->put_DefaultBackgroundColor(COREWEBVIEW2_COLOR{255,GetRValue(bg),GetGValue(bg),GetBValue(bg)});}
            EventRegistrationToken zoomChanged{};
            webViewController_->add_ZoomFactorChanged(Callback<ICoreWebView2ZoomFactorChangedEventHandler>(
                [this](ICoreWebView2Controller*,IUnknown*)->HRESULT {ResizeWebView();return S_OK;}).Get(),&zoomChanged);
            EventRegistrationToken accelerator{};
            webViewController_->add_AcceleratorKeyPressed(Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
                [this](ICoreWebView2Controller*,ICoreWebView2AcceleratorKeyPressedEventArgs* args)->HRESULT
                {
                    if(!fullscreen_)return S_OK;
                    COREWEBVIEW2_KEY_EVENT_KIND kind{};UINT key=0;
                    args->get_KeyEventKind(&kind);args->get_VirtualKey(&key);
                    if(key==VK_ESCAPE&&(kind==COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN))
                    {args->put_Handled(TRUE);PostMessageW(hwnd_,native_browser::kExitFullscreenMessage,0,0);}
                    return S_OK;
                }).Get(),&accelerator);
            webViewController_->put_IsVisible(startupPlaceholder_?FALSE:TRUE);
        }
    }

    void QueueDwmFrameRefresh()
    {
        if(hwnd_&&!dwmRefreshPending_)
            dwmRefreshPending_=PostMessageW(hwnd_,kRefreshDwmFrame,0,0)!=FALSE;
    }

    void NoteDwmWindowMode()
    {
        const int mode=fullscreen_?3:(IsIconic(hwnd_)?2:(IsZoomed(hwnd_)?1:0));
        if(mode!=dwmWindowMode_){dwmWindowMode_=mode;QueueDwmFrameRefresh();}
    }

    void SyncDwmColors()
    {
        const COLORREF background=titleBar_.FrameBackground(),text=titleBar_.FrameText();
        if(dwmBackground_!=background){DwmSetWindowAttribute(hwnd_,DWMWA_CAPTION_COLOR,&background,sizeof(background));dwmBackground_=background;}
        // Keep the exact theme accent on the thin restored-window outline.
        // Suppress it in edge-to-edge modes; DWM retains standard rounding.
        const COLORREF border=fullscreen_||IsZoomed(hwnd_)||IsIconic(hwnd_)?static_cast<COLORREF>(0xFFFFFFFEu):titleBar_.FrameAccent(); // DWMWA_COLOR_NONE
        if(dwmBorder_!=border&&SUCCEEDED(DwmSetWindowAttribute(hwnd_,DWMWA_BORDER_COLOR,&border,sizeof(border))))dwmBorder_=border;
        if(dwmText_!=text){DwmSetWindowAttribute(hwnd_,DWMWA_TEXT_COLOR,&text,sizeof(text));dwmText_=text;}
    }

    void SyncDwmCorners()
    {
        // Request standard Windows 11 rounding, not custom clipping. DWM
        // retains its own policy (e.g. snapped windows remain square).
        const DWM_WINDOW_CORNER_PREFERENCE desired=fullscreen_||IsZoomed(hwnd_)?DWMWCP_DONOTROUND:DWMWCP_ROUND;
        if(dwmCorners_!=desired&&SUCCEEDED(DwmSetWindowAttribute(hwnd_,DWMWA_WINDOW_CORNER_PREFERENCE,&desired,sizeof(desired))))dwmCorners_=desired;
    }

    int FrameX() const
    {
        if(fullscreen_||IsZoomed(hwnd_))return 0;
        const UINT dpi=GetDpiForWindow(hwnd_);
        if(resizeZones_.Available())return desktop_resize::Thickness(dpi);
        return GetSystemMetricsForDpi(SM_CXSIZEFRAME,dpi?dpi:96)+GetSystemMetricsForDpi(SM_CXPADDEDBORDER,dpi?dpi:96);
    }
    int FrameY() const
    {
        if(fullscreen_||IsZoomed(hwnd_))return 0;
        const UINT dpi=GetDpiForWindow(hwnd_);
        if(resizeZones_.Available())return desktop_resize::Thickness(dpi);
        return GetSystemMetricsForDpi(SM_CYSIZEFRAME,dpi?dpi:96)+GetSystemMetricsForDpi(SM_CXPADDEDBORDER,dpi?dpi:96);
    }

    void EnsureResizeZonesAbove()
    {
        if(!resizeZones_.Raise())PostMessageW(hwnd_,desktop_resize::kFallbackMessage,0,0);
    }

    void ResizeWebView()
    {
        if(!hwnd_)return;
        SyncDwmCorners();SyncDwmColors();
        RECT client{};GetClientRect(hwnd_,&client);
        resizeZones_.Layout(client,GetDpiForWindow(hwnd_),!fullscreen_&&!IsZoomed(hwnd_)&&!IsIconic(hwnd_));
        // Keep the same full-bleed caption geometry even on a legacy
        // native-caption fallback. Only a real resize-layer failure
        // requires the old reserved margins.
        const bool overlay=resizeZones_.Available();
        const int side=overlay?0:FrameX(),edge=overlay?0:FrameY();
        titleBar_.SetFrameInsets(side,edge);
        if(!fullscreen_&&(startupPlaceholder_||!htmlChromeReady_))titleBar_.Layout();
        if(!webViewController_)return;
        RECT bounds{};
        if(GetClientRect(hwnd_,&bounds))
        {
            if(!fullscreen_)
            {
                bounds.left=std::min(bounds.right,static_cast<LONG>(side));
                bounds.top=std::min(bounds.bottom,static_cast<LONG>(htmlChromeReady_?edge:titleBar_.Height()));
                bounds.right=std::max(bounds.left,bounds.right-side);
                bounds.bottom=std::max(bounds.top,bounds.bottom-edge);
            }
            double zoom=1.0;webViewController_->get_ZoomFactor(&zoom);
            downloads_.Layout(GetDpiForWindow(hwnd_),zoom,htmlChromeReady_,fullscreen_);
            webViewController_->put_Bounds(bounds);
            browserPane_.SetContentBounds(bounds);
        }
        browserPane_.Resize();
        if(presentationCover_)RaisePresentationCover();
        EnsureResizeZonesAbove();
    }

    void HandleWebViewStartupError(HRESULT result)
    {
        if (!hwnd_ || startupErrorShown_)
        {
            return;
        }
        startupErrorShown_ = true;

        std::wstring message = L"WarRoom Desktop could not initialize Microsoft Edge WebView2.\n\n";
        message += L"Make sure the Microsoft Edge WebView2 Runtime is installed, then restart the app.\n\n";
        message += L"Details: ";
        message += FormatHResult(result);
        ShowError(hwnd_, message.c_str());
        DestroyWindow(hwnd_);
    }

    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;
    bool comInitialized_ = false;
    bool startMaximized_ = true;
    bool startupErrorShown_ = false;
    bool startupPlaceholder_=true;
    HWND presentationCover_=nullptr;
    bool presentationSupported_=false;
    ULONGLONG presentationDeadline_=0;
    std::wstring presentationSource_;
    bool workspaceHandoffOffered_=false,workspaceWaiting_=false,workspaceReady_=false;
    ULONGLONG workspaceRevealDeadline_=0;
    bool directOfflineHandoff_=false;
    ULONGLONG directOfflineDeadline_=0;
    ULONGLONG startupRevealDeadline_=0;
    std::wstring startupRevealSource_;
    SavedPlacement placement_{};
    bool placementTracking_=false,placementSuspended_=false,placementDirty_=true;
    ULONGLONG placementSaveAt_=0;
    int spinnerWidth_=0,spinnerHeight_=0;
    UINT spinnerDpi_=0;
    float spinnerCap_=.08f;
    std::vector<SpinnerSample> spinnerSamples_;
    std::vector<std::uint32_t> spinnerFrame_;
    bool localBackend_=false,waitingForBackend_=true,waitingPageShown_=false;
    bool microphonePermissionResetPending_=false;
    bool offlineResourceReady_=false,offlineResponseServed_=false,chromeOfflineNavigation_=false;
    std::wstring offlineUrl_,offlineHtml_;
    bool chromeRegionsEnabled_=false,chromeRegionsForNavigation_=false,chromeDocumentLoaded_=false,htmlChromeReady_=false;
    int lastChromeMaximized_=-1;
    UINT64 chromeNavigation_=0;
    UINT64 refreshNavigation_=0;
    std::wstring refreshSource_;
    bool refreshHadChrome_=false,refreshCommitted_=false;
    std::wstring chromePendingProbe_,chromeOfferSource_;
    startup_connection::State waitingState_=startup_connection::State::Offline;
    startup_connection::ReconnectPolicy reconnectPolicy_;
    desktop_update::Updater updater_;
    std::wstring desktopUpdateSource_;
    std::future<startup_connection::State> probe_;
    std::future<startup_connection::State> disconnectProbe_;
    std::wstring disconnectId_,disconnectSource_;
    ULONGLONG disconnectRecheckAt_=0;
    unsigned disconnectChecks_=0;
    ULONGLONG nextProbe_=0;
    UINT64 webUiNavigation_=0;
    std::wstring executableDirectory_;
    std::wstring startUrl_;
    bool fullscreen_=false,fittingFullscreen_=false;
    WINDOWPLACEMENT fullscreenPlacement_{sizeof(WINDOWPLACEMENT)};
    RECT fullscreenWindowRect_{};
    LONG_PTR fullscreenStyle_=0;
    COLORREF dwmBackground_=CLR_INVALID,dwmText_=CLR_INVALID,dwmBorder_=CLR_INVALID;
    bool dwmRefreshPending_=false;
    int dwmWindowMode_=-1;
    DWM_WINDOW_CORNER_PREFERENCE dwmCorners_=DWMWCP_DEFAULT;
    desktop_resize::Zones resizeZones_;
    desktop_title::Bar titleBar_;
    native_browser::Pane browserPane_;
    desktop_downloads::Panel downloads_;
    ComPtr<ICoreWebView2Environment> webViewEnvironment_;
    ComPtr<ICoreWebView2Controller> webViewController_;
    ComPtr<ICoreWebView2> webView_;
};

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    // The verified updater helper is not an interactive Desktop instance.
    if(const auto update=desktop_update::RunHelper())return *update;
    single_instance::Guard instanceGuard;
    const auto admission=instanceGuard.Acquire();
    if(admission==single_instance::Admission::Existing||admission==single_instance::Admission::Busy)return 0;
    if(admission!=single_instance::Admission::Primary){
        ShowError(nullptr,L"Could not initialize WarRoom Desktop's single-instance guard.");
        return 1;
    }
    WarRoomDesktopApp app;
    return app.Run(instance, showCommand);
}
