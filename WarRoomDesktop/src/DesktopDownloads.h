#pragma once
#include <windows.h>
#include <shlobj.h>
#include <wrl.h>
#include <WebView2.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <vector>
#include "NativeBrowserPane.h"
#include "DesktopDownloadPanelScript.h"

namespace desktop_downloads
{
    using Microsoft::WRL::Callback;
    using Microsoft::WRL::ComPtr;
    inline constexpr wchar_t kPrefix[]=L"WR_DESKTOP_DOWNLOAD/1";

    class Panel
    {
    public:
        void Install(ICoreWebView2* view,std::function<bool()> trusted)
        {
            view_=view;trusted_=std::move(trusted);
            if(!view_)return;
            view_.As(&dialog_);
            if(dialog_)dialog_->put_DefaultDownloadDialogCornerAlignment(
                COREWEBVIEW2_DEFAULT_DOWNLOAD_DIALOG_CORNER_ALIGNMENT_TOP_RIGHT);
            ComPtr<ICoreWebView2_4> events;
            if(SUCCEEDED(view_.As(&events))&&events)
            {
                EventRegistrationToken token{};
                events->add_DownloadStarting(Callback<ICoreWebView2DownloadStartingEventHandler>(
                    [this](ICoreWebView2*,ICoreWebView2DownloadStartingEventArgs* args)->HRESULT
                    {
                        // Keep the actual WebView2 transfer and default destination.
                        // Suppress its flyout only once the trusted themed panel is ready.
                        if(!Ready()||!dialog_||!args)return S_OK;
                        ComPtr<ICoreWebView2DownloadOperation> operation;
                        if(FAILED(args->get_DownloadOperation(&operation))||!operation)return S_OK;
                        if(items_.size()>=20)
                        {
                            const auto old=std::find_if(items_.begin(),items_.end(),[](const Item& item){
                                COREWEBVIEW2_DOWNLOAD_STATE state{};
                                return SUCCEEDED(item.operation->get_State(&state))&&state!=COREWEBVIEW2_DOWNLOAD_STATE_IN_PROGRESS;
                            });
                            if(old==items_.end())return S_OK; // native fallback, never lose an active transfer
                            items_.erase(old);
                        }
                        if(FAILED(args->put_Handled(TRUE)))return S_OK;
                        items_.push_back({std::to_wstring(++nextId_),operation});
                        Tick(true);
                        return S_OK;
                    }).Get(),&token);
            }
        }

        // Set before applying controller bounds (WebView2 computes the dialog
        // position together with the WebView layout).
        void Layout(UINT dpi,double zoom,bool htmlCaption,bool fullscreen)
        {
            if(!dialog_)return;
            const auto scale=static_cast<double>(dpi?dpi:96)/96.0;
            const double factor=std::isfinite(zoom)?std::clamp(zoom,1.0,5.0):1.0;
            const LONG gap=static_cast<LONG>(std::ceil(8*scale));
            const LONG caption=htmlCaption&&!fullscreen?static_cast<LONG>(std::ceil(40*scale*factor)):0;
            const POINT margin{gap,gap+caption};
            if(margin.x!=margin_.x||margin.y!=margin_.y)
                if(SUCCEEDED(dialog_->put_DefaultDownloadDialogMargin(margin)))margin_=margin;
        }

        void ResetPage(){ready_=false;last_.clear();}
        void Inject(const std::wstring& origin)
        {
            if(!view_||!trusted_||!trusted_())return;
            const auto script=std::wstring(kScriptPrefix)+native_browser::Quote(origin)+kScript;
            view_->ExecuteScript(script.c_str(),Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
                [](HRESULT,LPCWSTR)->HRESULT{return S_OK;}).Get());
        }

        bool Message(const std::wstring& message)
        {
            if(message.rfind(std::wstring(kPrefix)+L"\t",0)!=0)return false;
            if(!trusted_||!trusted_()||message.size()>128)return true;
            const auto fields=native_browser::Split(message,L'\t');
            if(fields.size()==2&&fields[1]==L"ready")
            {
                ready_=true;last_.clear();Tick(false);return true;
            }
            if(!Ready())return true;
            if(fields.size()==2&&fields[1]==L"more")
            {if(dialog_)dialog_->OpenDefaultDownloadDialog();return true;}
            if(fields.size()!=3)return true;
            auto item=std::find_if(items_.begin(),items_.end(),[&](const Item& row){return row.id==fields[2];});
            if(item==items_.end())return true;
            COREWEBVIEW2_DOWNLOAD_STATE state{};
            if(FAILED(item->operation->get_State(&state)))return true;
            if(fields[1]==L"cancel"&&state==COREWEBVIEW2_DOWNLOAD_STATE_IN_PROGRESS)item->operation->Cancel();
            else if(fields[1]==L"folder"&&state==COREWEBVIEW2_DOWNLOAD_STATE_COMPLETED)
            {
                // Only reveal the completed download identified by its host-owned ID.
                // Do not launch untrusted content or accept a path from JavaScript.
                LPWSTR raw=nullptr;
                if(SUCCEEDED(item->operation->get_ResultFilePath(&raw))&&raw)
                {
                    const DWORD attrs=GetFileAttributesW(raw);
                    PIDLIST_ABSOLUTE pidl=nullptr;
                    if(attrs!=INVALID_FILE_ATTRIBUTES&&!(attrs&FILE_ATTRIBUTE_DIRECTORY)&&
                       SUCCEEDED(SHParseDisplayName(raw,nullptr,&pidl,0,nullptr))&&pidl)
                    {SHOpenFolderAndSelectItems(pidl,0,nullptr,0);CoTaskMemFree(pidl);}
                    CoTaskMemFree(raw);
                }
            }
            Tick(false);return true;
        }

        void Tick(bool open=false)
        {
            if(!Ready())return;
            std::wstring json=L"[";
            bool first=true;
            for(auto it=items_.rbegin();it!=items_.rend();++it)
            {
                COREWEBVIEW2_DOWNLOAD_STATE state{};
                if(FAILED(it->operation->get_State(&state)))continue;
                INT64 received=0,total=-1;
                it->operation->get_BytesReceived(&received);
                it->operation->get_TotalBytesToReceive(&total);
                LPWSTR raw=nullptr;
                std::wstring name=L"Download";
                if(SUCCEEDED(it->operation->get_ResultFilePath(&raw))&&raw)
                {
                    const std::wstring path(raw);CoTaskMemFree(raw);
                    const auto slash=path.find_last_of(L"\\/");
                    name=path.substr(slash==std::wstring::npos?0:slash+1);
                    if(name.empty())name=L"Download";
                }
                if(!first)json+=L",";
                first=false;
                json+=L"{\"id\":"+native_browser::Quote(it->id)+L",\"name\":"+native_browser::Quote(native_browser::Bounded(name,200))+
                      L",\"state\":"+native_browser::Quote(state==COREWEBVIEW2_DOWNLOAD_STATE_COMPLETED?L"completed":
                         state==COREWEBVIEW2_DOWNLOAD_STATE_INTERRUPTED?L"interrupted":L"downloading")+
                      L",\"received\":"+std::to_wstring(std::max<INT64>(0,received))+L",\"total\":"+std::to_wstring(total)+L"}";
            }
            json+=L"]";
            if(!open&&json==last_)return;
            const auto message=std::wstring(kPrefix)+L"\tstate\t"+(open?L"1":L"0")+L"\t"+json;
            if(SUCCEEDED(view_->PostWebMessageAsString(message.c_str())))last_=std::move(json);
            else if(open&&dialog_)dialog_->OpenDefaultDownloadDialog();
        }

        void Shutdown()
        {
            ready_=false;items_.clear();dialog_.Reset();view_.Reset();trusted_={};
        }

    private:
        struct Item {std::wstring id;ComPtr<ICoreWebView2DownloadOperation> operation;};
        bool Ready()const{return ready_&&view_&&trusted_&&trusted_();}
        ComPtr<ICoreWebView2> view_;
        ComPtr<ICoreWebView2_9> dialog_;
        std::function<bool()> trusted_;
        bool ready_=false;
        unsigned long long nextId_=0;
        POINT margin_{-1,-1};
        std::vector<Item> items_;
        std::wstring last_;
    };
}
