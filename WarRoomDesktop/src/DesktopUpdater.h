#pragma once
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include <future>
#include <thread>
#include <utility>
#include <chrono>
#include <cstdint>
#include <cwchar>
#include <optional>
#include "DesktopUpdatePolicy.h"
#include "SingleInstance.h"

#pragma comment(lib,"winhttp.lib")
#pragma comment(lib,"bcrypt.lib")

namespace desktop_update {
struct Http {
    HINTERNET h=nullptr;
    explicit Http(HINTERNET p):h(p){}
    ~Http(){if(h)WinHttpCloseHandle(h);}
    Http(const Http&)=delete;
    explicit operator bool()const{return h!=nullptr;}
};
struct File {
    HANDLE h=INVALID_HANDLE_VALUE;
    explicit File(HANDLE p):h(p){}
    ~File(){if(h&&h!=INVALID_HANDLE_VALUE)CloseHandle(h);}
    File(const File&)=delete;
    explicit operator bool()const{return h&&h!=INVALID_HANDLE_VALUE;}
};
inline std::wstring Wide(std::string_view s){return std::wstring(s.begin(),s.end());}
inline std::wstring Self(){
    std::wstring path(32768,L'\0');const DWORD n=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
    if(!n||n>=path.size())return {};
    path.resize(n);return path;
}
inline std::wstring Directory(const std::wstring& path){
    const auto at=path.find_last_of(L"\\/");return at==std::wstring::npos?L"":path.substr(0,at+1);
}
inline bool SamePath(const std::wstring& a,const std::wstring& b){return _wcsicmp(a.c_str(),b.c_str())==0;}
inline std::wstring Candidate(const std::wstring& dir,DWORD pid){return dir+L"WarRoomDesktop.update."+std::to_wstring(pid)+L".exe";}
inline std::wstring Helper(const std::wstring& dir,DWORD pid){return dir+L"WarRoomDesktop.update-helper."+std::to_wstring(pid)+L".exe";}
inline std::wstring Backup(const std::wstring& dir,DWORD pid){return dir+L"WarRoomDesktop.backup."+std::to_wstring(pid)+L".exe";}

// All paths are constructed from fixed repository and validated numeric version.
// No credential, arbitrary URL, shell command or backend is accepted.
inline std::optional<std::vector<unsigned char>> Download(const std::wstring& path,unsigned max,bool manifest){
    Http session(WinHttpOpen(L"WarRoomDesktop/1",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0));
    if(!session)return {};
    if(!WinHttpSetTimeouts(session.h,manifest?1200:4000,manifest?1500:5000,manifest?1500:5000,manifest?2000:10000))return {};
    Http connection(WinHttpConnect(session.h,L"github.com",INTERNET_DEFAULT_HTTPS_PORT,0));
    if(!connection)return {};
    Http request(WinHttpOpenRequest(connection.h,L"GET",path.c_str(),nullptr,WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE));
    if(!request)return {};
    DWORD policy=WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    if(!WinHttpSetOption(request.h,WINHTTP_OPTION_REDIRECT_POLICY,&policy,sizeof(policy)))return {};
    DWORD redirects=5;
    if(!WinHttpSetOption(request.h,WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS,&redirects,sizeof(redirects)))return {};
    if(!WinHttpSendRequest(request.h,WINHTTP_NO_ADDITIONAL_HEADERS,0,WINHTTP_NO_REQUEST_DATA,0,0,0)||
       !WinHttpReceiveResponse(request.h,nullptr))return {};
    DWORD code=0,n=sizeof(code);
    if(!WinHttpQueryHeaders(request.h,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,&code,&n,WINHTTP_NO_HEADER_INDEX)||code!=200)return {};
    std::vector<unsigned char> bytes;
    unsigned char chunk[16384];DWORD count=0;const auto deadline=GetTickCount64()+(manifest?5000ull:120000ull);
    do{
        if(GetTickCount64()>deadline||!WinHttpReadData(request.h,chunk,sizeof(chunk),&count)||bytes.size()+count>max)return {};
        bytes.insert(bytes.end(),chunk,chunk+count);
    }while(count);
    return bytes;
}
inline bool Verify(const std::vector<unsigned char>& bytes,const Release& release){
    if(bytes.size()!=release.bytes||!HexDigest(release.digest)||bytes.size()<1024)return false;
    // Require a normal x64 PE image in addition to the release receipt.
    if(bytes[0]!='M'||bytes[1]!='Z')return false;
    const std::uint32_t off=std::uint32_t(bytes[60])|(std::uint32_t(bytes[61])<<8)|
        (std::uint32_t(bytes[62])<<16)|(std::uint32_t(bytes[63])<<24);
    if(off>bytes.size()-6||bytes[off]!='P'||bytes[off+1]!='E'||bytes[off+2]||bytes[off+3]||
        bytes[off+4]!=0x64||bytes[off+5]!=0x86)return false;
    BCRYPT_ALG_HANDLE alg=nullptr;BCRYPT_HASH_HANDLE hash=nullptr;DWORD length=0,got=0;unsigned char digest[32]{};
    if(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return false;
    bool ok=BCryptGetProperty(alg,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&length),sizeof(length),&got,0)>=0&&length>0&&length<65536;
    std::vector<unsigned char> object(ok?length:0);
    if(ok)ok=BCryptCreateHash(alg,&hash,object.data(),length,nullptr,0,0)>=0;
    if(ok)ok=BCryptHashData(hash,const_cast<PUCHAR>(bytes.data()),static_cast<ULONG>(bytes.size()),0)>=0;
    if(ok)ok=BCryptFinishHash(hash,digest,sizeof(digest),0)>=0;
    if(hash)BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg,0);
    if(!ok)return false;
    static constexpr char hex[]="0123456789abcdef";std::string actual;
    for(auto c:digest){actual+=hex[c>>4];actual+=hex[c&15];}
    return actual==release.digest;
}
inline std::optional<std::vector<unsigned char>> ReadFileBounded(const std::wstring& path,unsigned size){
    File f(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!f)return {};
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(f.h,&info)||(info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))||
        info.nFileSizeHigh||info.nFileSizeLow!=size)return {};
    std::vector<unsigned char> bytes(size);DWORD n=0;
    if(!ReadFile(f.h,bytes.data(),size,&n,nullptr)||n!=size)return {};
    return bytes;
}
inline bool WriteNew(const std::wstring& path,const std::vector<unsigned char>& bytes){
    bool ok=false;
    {
        File file(CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
        if(!file)return false;
        DWORD n=0;ok=WriteFile(file.h,bytes.data(),static_cast<DWORD>(bytes.size()),&n,nullptr)&&
            n==bytes.size()&&FlushFileBuffers(file.h);
    }
    if(!ok)DeleteFileW(path.c_str());
    return ok;
}
inline bool Launch(const std::wstring& exe,const std::wstring& dir,const std::wstring& args={}){
    std::wstring cmd=L"\""+exe+L"\""+args;STARTUPINFOW si{sizeof(si)};PROCESS_INFORMATION pi{};
    if(!CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,FALSE,0,nullptr,dir.c_str(),&si,&pi))return false;
    CloseHandle(pi.hThread);CloseHandle(pi.hProcess);return true;
}
inline void HelperError(const wchar_t* msg){MessageBoxW(nullptr,msg,L"WarRoom Desktop update",MB_OK|MB_ICONERROR);}

// A copy of the running application's trusted code waits on an inherited handle,
// verifies the staged asset again, replaces only the adjacent Desktop exe,
// then restarts. A failed process launch restores the old executable.
inline std::optional<int> RunHelper(){
    int argc=0;LPWSTR* argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    if(!argv)return {};
    if(argc==3&&wcscmp(argv[1],L"--desktop-update-cleanup")==0){
        std::string digits;for(const wchar_t* p=argv[2];*p;++p){if(*p<L'0'||*p>L'9'){digits.clear();break;}digits+=static_cast<char>(*p);}
        const auto pid=Number(digits,0xffffffffu);const auto self=Self(),dir=Directory(self);
        if(pid&&*pid&&!dir.empty()&&SamePath(self,dir+L"WarRoomDesktop.exe")){
            const auto path=Helper(dir,*pid);
            try{std::thread([path]{for(int i=0;i<20;++i){if(DeleteFileW(path.c_str())||GetLastError()==ERROR_FILE_NOT_FOUND)break;Sleep(500);}}).detach();}catch(...){}
        }
        LocalFree(argv);return {};
    }
    if(argc<2||wcscmp(argv[1],L"--apply-desktop-update")!=0){LocalFree(argv);return {};}
    int result=1;
    const auto run=[&]()->bool{
        if(argc!=7)return false;
        auto ascii=[](const wchar_t* value){std::string s;for(;*value;++value){if(*value>127)return std::string{};s+=static_cast<char>(*value);}return s;};
        auto pid=Number(ascii(argv[2]),0xffffffffu),size=Number(ascii(argv[5]),kMaxAsset);
        const auto digest=ascii(argv[4]);
        if(!pid||!*pid||!size||*size<1024||!HexDigest(digest))return false;
        wchar_t* end=nullptr;const auto raw=_wcstoui64(argv[3],&end,10);
        if(!raw||!end||*end)return false;
        File parent(reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(raw)));
        if(GetProcessId(parent.h)!=*pid)return false;
        wchar_t* gateEnd=nullptr;const auto gateRaw=_wcstoui64(argv[6],&gateEnd,10);
        if(!gateRaw||!gateEnd||*gateEnd)return false;
        File gate(reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(gateRaw)));
        DWORD gateFlags=0;
        if(!gate||!GetHandleInformation(gate.h,&gateFlags)||
           !single_instance::UpdateGateActive(single_instance::UpdateGateName()))return false;
        const auto self=Self(),dir=Directory(self),target=dir+L"WarRoomDesktop.exe";
        if(dir.empty()||!SamePath(self,Helper(dir,*pid)))return false;
        const auto candidate=Candidate(dir,*pid),backup=Backup(dir,*pid);
        if(GetFileAttributesW(backup.c_str())!=INVALID_FILE_ATTRIBUTES)return false;
        if(WaitForSingleObject(parent.h,60000)!=WAIT_OBJECT_0){HelperError(L"Desktop did not close in time. Nothing was installed.");return false;}
        const Release expected{"",digest,*size};
        auto bytes=ReadFileBounded(candidate,*size);
        if(!bytes||!Verify(*bytes,expected)){HelperError(L"Update verification failed. The original executable was not changed.");return false;}
        if(!ReplaceFileW(target.c_str(),candidate.c_str(),backup.c_str(),0,nullptr,nullptr)){
            // ReplaceFile may report failure after a partial rename. Restore only
            // if the original target is absent and its backup actually exists.
            if(GetFileAttributesW(target.c_str())==INVALID_FILE_ATTRIBUTES&&GetFileAttributesW(backup.c_str())!=INVALID_FILE_ATTRIBUTES)
                MoveFileExW(backup.c_str(),target.c_str(),MOVEFILE_WRITE_THROUGH);
            HelperError(L"Unable to replace Desktop. Close any other Desktop windows and try again. The backup, if created, is beside the executable.");
            Launch(target,dir);return false;
        }
        if(!Launch(target,dir,L" --desktop-update-cleanup "+std::to_wstring(*pid))){
            if(ReplaceFileW(target.c_str(),backup.c_str(),nullptr,0,nullptr,nullptr))Launch(target,dir);
            HelperError(L"The new Desktop could not start. The previous version was retained or restored where possible.");return false;
        }
        return true;
    };
    if(run())result=0;
    LocalFree(argv);return result;
}
inline bool StartHelper(const Release& release){
    const auto self=Self(),dir=Directory(self);const DWORD pid=GetCurrentProcessId();
    if(dir.empty()||!SamePath(self,dir+L"WarRoomDesktop.exe"))return false;
    // Keep the replacement window closed to normal launches, including
    // the interval after the parent process has exited.
    File gate(single_instance::CreateUpdateGate());
    if(!gate)return false;
    const auto helper=Helper(dir,pid);
    if(!CopyFileW(self.c_str(),helper.c_str(),TRUE))return false;
    File parent(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,TRUE,pid));
    if(!parent){DeleteFileW(helper.c_str());return false;}
    SIZE_T size=0;InitializeProcThreadAttributeList(nullptr,1,0,&size);
    std::vector<unsigned char> memory(size);
    auto* attributes=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(memory.data());
    if(!size||!InitializeProcThreadAttributeList(attributes,1,0,&size)){DeleteFileW(helper.c_str());return false;}
    STARTUPINFOEXW si{};si.StartupInfo.cb=sizeof(si);si.lpAttributeList=attributes;PROCESS_INFORMATION pi{};
    std::wstring cmd=L"\""+helper+L"\" --apply-desktop-update "+std::to_wstring(pid)+L" "+
        std::to_wstring(reinterpret_cast<UINT_PTR>(parent.h))+L" "+Wide(release.digest)+L" "+std::to_wstring(release.bytes)+L" "+
        std::to_wstring(reinterpret_cast<UINT_PTR>(gate.h));
    HANDLE inherited[]={parent.h,gate.h};
    const bool ok=UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,inherited,sizeof(inherited),nullptr,nullptr)&&
        CreateProcessW(helper.c_str(),cmd.data(),nullptr,nullptr,TRUE,EXTENDED_STARTUPINFO_PRESENT,nullptr,dir.c_str(),&si.StartupInfo,&pi);
    DeleteProcThreadAttributeList(attributes);
    if(ok){CloseHandle(pi.hThread);CloseHandle(pi.hProcess);}else DeleteFileW(helper.c_str());
    return ok;
}
class Updater {
public:
    void Check(){
        if(work_.valid()||state_==L"download_ready")return;
        release_.reset();offered_=false;state_=L"checking";detail_=L"Checking Desktop release...";
        StartWork([]{
            auto data=Download(L"/DaftHacker/WarRoom-Desktop/releases/latest/download/WarRoomDesktop-win-x64.manifest",512,true);
            if(!data)return Result{L"unavailable",L"Desktop release unavailable. Check again later.",{}};
            auto r=ParseManifest(std::string(data->begin(),data->end()));
            if(!r)return Result{L"unavailable",L"The Desktop release manifest is invalid.",{}};
            if(!IsNewer(*r))return Result{L"current",L"Desktop is up to date.",{}};
            return Result{L"available",L"New Desktop version available.",r};
        });
    }
    void Install(){
        if(work_.valid()||state_!=L"available"||!release_)return;
        const Release r=*release_;offered_=true;state_=L"downloading";detail_=L"Downloading and verifying Desktop update...";
        StartWork([r]{
            const auto self=Self(),dir=Directory(self);
            if(dir.empty()||!SamePath(self,dir+L"WarRoomDesktop.exe"))
                return Result{L"available",L"Run the original WarRoomDesktop.exe to install updates.",r};
            auto data=Download(L"/DaftHacker/WarRoom-Desktop/releases/download/v"+Wide(r.version)+L"/WarRoomDesktop-win-x64.exe",r.bytes,false);
            if(!data||!Verify(*data,r))return Result{L"available",L"Download or integrity check failed. Try again later.",r};
            const auto file=Candidate(dir,GetCurrentProcessId());
            if(!WriteNew(file,*data))return Result{L"available",L"Could not stage the update beside Desktop. Check folder permissions.",r};
            return Result{L"download_ready",L"Verified update ready. Restart to install.",r};
        });
    }
    bool Tick(){
        if(!work_.valid()||work_.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return false;
        try{auto r=work_.get();state_=std::move(r.state);detail_=std::move(r.detail);release_=std::move(r.release);offered_=state_==L"available"||state_==L"download_ready";}
        catch(...){state_=L"unavailable";detail_=L"Desktop update check failed.";release_.reset();offered_=false;}
        return true;
    }
    bool Restart(){
        if(state_!=L"download_ready"||!release_)return false;
        if(StartHelper(*release_)){state_=L"restarting";detail_=L"Restarting Desktop...";return true;}
        detail_=L"Could not launch the Desktop updater. The existing app was not changed.";return false;
    }
    bool ReadyToRestart()const{return state_==L"download_ready";}
    bool Prompt()const{return offered_;}
    void Dismiss(){if(state_==L"available"||state_==L"unavailable"||state_==L"download_ready")offered_=false;}
    std::wstring Status()const{
        return L"WR_DESKTOP_UPDATE/1\t"+state_+L"\t"+Wide(kVersion)+L"\t"+
            (release_?Wide(release_->version):L"")+L"\t"+detail_+L"\t"+(offered_?L"1":L"0");
    }
private:
    struct Result {std::wstring state,detail;std::optional<Release> release;};
    // A packaged-task future does not block window close. No worker captures
    // this object; it can safely finish or exit with the application.
    template<class F> void StartWork(F&& fn){
        try{std::packaged_task<Result()> task(std::forward<F>(fn));
            work_=task.get_future();std::thread(std::move(task)).detach();}
        catch(...){work_={};state_=L"unavailable";detail_=L"Unable to start Desktop update worker.";offered_=false;}
    }
    bool offered_=false;
    std::wstring state_=L"idle",detail_=L"";
    std::optional<Release> release_;
    std::future<Result> work_;
};
}
