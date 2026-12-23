#include <windows.h>
#include <shlobj.h>
#include <KnownFolders.h>
#include <wrl.h>
#include <WebView2.h>

#include "resource.h"
#include "NativeBrowserPane.h"

#include <iterator>
#include <string>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace
{
    constexpr wchar_t kWindowClassName[] = L"WarRoomDesktopWindow";
    constexpr wchar_t kWindowTitle[] = L"WarRoom";
    constexpr wchar_t kDefaultStartUrl[] = L"http://127.0.0.1:7860";
    constexpr int kInitialWidth = 1280;
    constexpr int kInitialHeight = 800;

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

        const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(comResult))
        {
            ShowError(nullptr, L"Windows COM initialization failed. WarRoom Desktop cannot start.");
            return 1;
        }
        comInitialized_ = true;

        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.style = CS_HREDRAW | CS_VREDRAW;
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

        hwnd_ = CreateWindowExW(
            0,
            kWindowClassName,
            kWindowTitle,
            WS_OVERLAPPEDWINDOW,
            CW_USEDEFAULT,
            CW_USEDEFAULT,
            kInitialWidth,
            kInitialHeight,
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

        ShowWindow(hwnd_, startMaximized_ ? SW_SHOWMAXIMIZED : showCommand);
        UpdateWindow(hwnd_);
        InitializeWebView();
        SetTimer(hwnd_, 1, 1000, nullptr);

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
        case WM_TIMER:
            if(wParam==1){ browserPane_.Tick();return 0; }
            break;

        case WM_SIZE:
            ResizeWebView();
            return 0;

        case WM_DPICHANGED:
        {
            const auto* suggestedBounds = reinterpret_cast<const RECT*>(lParam);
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
            DestroyWindow(hwnd_);
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd_,1);
            browserPane_.Shutdown();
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
                                const HRESULT webViewResult = webViewController_->get_CoreWebView2(&webView_);
                                if (FAILED(webViewResult) || !webView_)
                                {
                                    HandleWebViewStartupError(FAILED(webViewResult) ? webViewResult : E_FAIL);
                                    return S_OK;
                                }

                                ConfigureWebView();
                                browserPane_.Install(hwnd_, webView_.Get(), startUrl_, GetWebViewUserDataDirectory(L"ManagedBrowser"));
                                ResizeWebView();
                                const HRESULT navigationResult = webView_->Navigate(startUrl_.c_str());
                                if (FAILED(navigationResult))
                                {
                                    HandleWebViewStartupError(navigationResult);
                                }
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

    void ConfigureWebView()
    {
        if (!webView_)
        {
            return;
        }

        ComPtr<ICoreWebView2Settings> settings;
        if (SUCCEEDED(webView_->get_Settings(&settings)) && settings)
        {
            // A clean app window: no browser tabs, address bar, or browser status bar.
            settings->put_IsStatusBarEnabled(FALSE);
            settings->put_IsZoomControlEnabled(TRUE);
            settings->put_AreDefaultContextMenusEnabled(TRUE);
            settings->put_AreDefaultScriptDialogsEnabled(TRUE);
        }

        if (webViewController_)
        {
            webViewController_->put_IsVisible(TRUE);
        }
    }

    void ResizeWebView()
    {
        if (!hwnd_ || !webViewController_)
        {
            return;
        }

        RECT bounds{};
        if (GetClientRect(hwnd_, &bounds))
        {
            webViewController_->put_Bounds(bounds);
        }
        browserPane_.Resize();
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
    std::wstring executableDirectory_;
    std::wstring startUrl_;
    native_browser::Pane browserPane_;
    ComPtr<ICoreWebView2Environment> webViewEnvironment_;
    ComPtr<ICoreWebView2Controller> webViewController_;
    ComPtr<ICoreWebView2> webView_;
};

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    WarRoomDesktopApp app;
    return app.Run(instance, showCommand);
}
