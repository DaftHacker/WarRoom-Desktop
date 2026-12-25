#pragma once
#include <windows.h>
#include <sddl.h>
#include <string>
#include <vector>
#include <cwchar>

#pragma comment(lib,"advapi32.lib")

namespace single_instance {
inline constexpr wchar_t kWindowClassName[]=L"WarRoomDesktopWindow";
inline constexpr UINT kActivateMessage=WM_APP+0x518;
inline constexpr DWORD kStartupWaitMs=8000;

struct Handle {
    HANDLE value=nullptr;
    explicit Handle(HANDLE handle=nullptr):value(handle){}
    ~Handle(){if(value&&value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    explicit operator bool()const{return value&&value!=INVALID_HANDLE_VALUE;}
};

inline std::wstring UserSid(HANDLE process)
{
    HANDLE raw=nullptr;
    if(!OpenProcessToken(process,TOKEN_QUERY,&raw))return {};
    Handle token(raw);
    DWORD bytes=0;
    GetTokenInformation(token.value,TokenUser,nullptr,0,&bytes);
    if(!bytes)return {};
    std::vector<unsigned char> buffer(bytes);
    if(!GetTokenInformation(token.value,TokenUser,buffer.data(),bytes,&bytes))return {};
    const auto* user=reinterpret_cast<const TOKEN_USER*>(buffer.data());
    LPWSTR text=nullptr;
    if(!ConvertSidToStringSidW(user->User.Sid,&text)||!text)return {};
    std::wstring sid(text);LocalFree(text);return sid;
}

inline std::wstring UserName(const wchar_t* suffix,const std::wstring& sid)
{
    return sid.empty()?std::wstring{}:std::wstring(L"Local\\WarRoomDesktop.")+suffix+L"."+sid;
}

inline std::wstring UpdateGateName()
{
    return UserName(L"Update",UserSid(GetCurrentProcess()));
}

inline HANDLE CreateUpdateGate()
{
    const auto name=UpdateGateName();
    if(name.empty())return nullptr;
    SECURITY_ATTRIBUTES attributes{sizeof(attributes),nullptr,TRUE};
    // The helper inherits this handle. Object lifetime, not the event state,
    // spans parent exit, verified replacement and the new process launch.
    // No persistent file/registry flag remains after a crash.
    SetLastError(ERROR_SUCCESS);
    HANDLE gate=CreateEventW(&attributes,TRUE,FALSE,name.c_str());
    if(gate&&GetLastError()==ERROR_ALREADY_EXISTS){CloseHandle(gate);return nullptr;}
    return gate;
}

inline bool UpdateGateActive(const std::wstring& name)
{
    Handle gate(OpenEventW(SYNCHRONIZE,FALSE,name.c_str()));
    if(gate)return true;
    // An elevated/same-user updater may have a different integrity level.
    // Fail closed rather than opening a second app during replacement.
    return GetLastError()==ERROR_ACCESS_DENIED;
}

struct WindowSearch {const std::wstring& sid; HWND window=nullptr; DWORD pid=0;};
inline BOOL CALLBACK FindUserWindow(HWND window,LPARAM argument)
{
    auto& result=*reinterpret_cast<WindowSearch*>(argument);
    wchar_t name[128]{};
    if(!GetClassNameW(window,name,static_cast<int>(sizeof(name)/sizeof(*name)))||
       wcscmp(name,kWindowClassName)!=0||!IsWindowVisible(window))return TRUE;
    DWORD pid=0;GetWindowThreadProcessId(window,&pid);
    if(!pid||pid==GetCurrentProcessId())return TRUE;
    Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
    if(!process||UserSid(process.value)!=result.sid)return TRUE;
    result.window=window;result.pid=pid;return FALSE;
}

inline bool ActivateExisting(const std::wstring& sid)
{
    WindowSearch result{sid};
    EnumWindows(FindUserWindow,reinterpret_cast<LPARAM>(&result));
    if(!result.window||!IsWindow(result.window))return false;
    // A shell-launched second process may have foreground permission. Transfer
    // it to the verified first process instead of stealing focus with a hack.
    AllowSetForegroundWindow(result.pid);
    // Also handle an older build or different integrity level that does not
    // accept the custom message. The existing app is never duplicated.
    if(IsIconic(result.window))ShowWindowAsync(result.window,SW_RESTORE);
    SetForegroundWindow(result.window);
    PostMessageW(result.window,kActivateMessage,0,0);
    return true;
}

inline void RestoreAndFocus(HWND window)
{
    if(!window||!IsWindow(window))return;
    if(IsIconic(window))ShowWindow(window,SW_RESTORE);
    else if(!IsWindowVisible(window))ShowWindow(window,SW_SHOW);
    // Preserve fullscreen/maximize for an already-visible window.
    if(!SetForegroundWindow(window)){
        FLASHWINFO flash{sizeof(flash),window,FLASHW_TRAY|FLASHW_TIMERNOFG,3,0};
        FlashWindowEx(&flash);
    }
}

enum class Admission { Primary, Existing, Busy, Error };
class Guard {
public:
    ~Guard(){if(owned_&&mutex_)ReleaseMutex(mutex_.value);}
    Admission Acquire()
    {
        const auto sid=UserSid(GetCurrentProcess());
        const auto mutexName=UserName(L"Instance",sid),gateName=UserName(L"Update",sid);
        if(sid.empty())return Admission::Error;
        mutex_.value=CreateMutexW(nullptr,FALSE,mutexName.c_str());
        if(!mutex_){
            const DWORD error=GetLastError();
            if(ActivateExisting(sid))return Admission::Existing;
            return error==ERROR_ACCESS_DENIED?Admission::Busy:Admission::Error;
        }
        const ULONGLONG deadline=GetTickCount64()+kStartupWaitMs;
        do{
            const DWORD wait=WaitForSingleObject(mutex_.value,0);
            if(wait==WAIT_OBJECT_0||wait==WAIT_ABANDONED){
                owned_=true;
                if(!UpdateGateActive(gateName)){
                    // Also handle a pre-single-instance executable which is
                    // already running and has not acquired our new mutex.
                    if(ActivateExisting(sid))return Admission::Existing;
                    return Admission::Primary;
                }
                ReleaseMutex(mutex_.value);owned_=false;
            }else if(wait!=WAIT_TIMEOUT)return Admission::Error;
            if(ActivateExisting(sid))return Admission::Existing;
            // The first process may still be creating its HWND, exiting, or
            // being replaced by the updater. Poll without making a new window.
            Sleep(50);
        }while(GetTickCount64()<deadline);
        return Admission::Busy; // Fail closed; never open a second app.
    }
private:
    Handle mutex_;
    bool owned_=false;
};
}
