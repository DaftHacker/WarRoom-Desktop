#pragma once
#include <windows.h>
#include <wrl.h>
#include <WebView2.h>
#include <algorithm>
#include <cwchar>
#include <stdexcept>
#include <utility>
#include <cwctype>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace native_browser
{
    using Microsoft::WRL::Callback;
    using Microsoft::WRL::ComPtr;
    inline constexpr wchar_t kPrefix[] = L"WR_NATIVE_BROWSER/1";
    inline constexpr UINT kExitFullscreenMessage=WM_APP+43;

    inline std::vector<std::wstring> Split(const std::wstring& text, wchar_t separator)
    {
        std::vector<std::wstring> fields;
        size_t start = 0;
        while (true)
        {
            const auto end = text.find(separator, start);
            fields.push_back(text.substr(start, end == std::wstring::npos ? end : end - start));
            if (end == std::wstring::npos) return fields;
            start = end + 1;
        }
    }

    inline std::wstring Origin(std::wstring url)
    {
        const auto split = url.find(L"://");
        if (split == std::wstring::npos) return {};
        const auto end = url.find_first_of(L"/?#", split + 3);
        auto origin = url.substr(0, end);
        std::transform(origin.begin(), origin.end(), origin.begin(),
            [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
        if (origin.find(L'@') != std::wstring::npos || origin.find_first_of(L" \t\r\n\\") != std::wstring::npos ||
            (origin.rfind(L"https://", 0) != 0 && origin.rfind(L"http://", 0) != 0)) return {};
        const std::wstring port = origin.rfind(L"https://", 0) == 0 ? L":443" : L":80";
        if (origin.size() > port.size() && origin.compare(origin.size()-port.size(), port.size(), port) == 0)
            origin.resize(origin.size()-port.size());
        return origin.size() > split + 3 ? origin : std::wstring{};
    }

    inline bool LocalOrigin(const std::wstring& origin)
    {
        const auto split = origin.find(L"://");
        if (split == std::wstring::npos) return false;
        const auto host = origin.substr(split+3);
        for (const auto* name : {L"127.0.0.1", L"localhost", L"[::1]"})
        {
            const std::wstring value(name);
            if (host == value || (host.rfind(value + L":", 0) == 0 &&
                host.size() > value.size()+1 && std::all_of(host.begin()+value.size()+1, host.end(),
                    [](wchar_t c) { return c >= L'0' && c <= L'9'; }))) return true;
        }
        return false;
    }

    inline bool IsHex(const std::wstring& value, size_t length)
    {
        return value.size() == length && std::all_of(value.begin(),value.end(),
            [](wchar_t c) { return (c>=L'0'&&c<=L'9')||(c>=L'a'&&c<=L'f'); });
    }

    inline std::wstring Bounded(std::wstring text,size_t maximum)
    {
        if(text.size()<=maximum)return text;
        text.resize(maximum);
        // Avoid breaking UTF-16 surrogate pairs when truncating page metadata.
        if(!text.empty()&&text.back()>=0xd800&&text.back()<=0xdbff)text.pop_back();
        return text;
    }

    inline std::wstring Quote(const std::wstring& text)
    {
        std::wstring result=L"\"";
        for (const wchar_t c : text)
        {
            switch(c)
            {
            case L'"': result += L"\\\""; break;
            case L'\\': result += L"\\\\"; break;
            case L'\n': result += L"\\n"; break;
            case L'\r': result += L"\\r"; break;
            case L'\t': result += L"\\t"; break;
            default: result += c >= 32 ? c : L' '; break;
            }
        }
        return result + L"\"";
    }

    inline constexpr wchar_t kObserve[] = LR"WRJS((() => {
  const safe = s => String(s || '').replace(/\s+/g, ' ').trim();
  if (document.querySelector("input[type='password'],[data-sitekey],iframe[src*='recaptcha'],iframe[src*='hcaptcha']") ||
      /\/(?:login|signin|sign-in|oauth|sorry)(?:\/|$)/i.test(location.pathname))
    return {challenge:true};
  const visible = node => node.getClientRects().length && getComputedStyle(node).visibility === 'visible';
  const root = document.querySelector('main,article,[role="main"]') || document.body;
  const links = [], seen = new Set();
  for (const a of document.querySelectorAll('a[href]')) {
    if (links.length >= 30) break;
    if (!visible(a)) continue;
    const label = safe(a.innerText).slice(0,180);
    if (!label || !a.href || seen.has(a.href) || a.href.length > 2048 || a.download) continue;
    seen.add(a.href);
    links.push({label, url:a.href});
  }
  return {url:location.href,title:safe(document.title).slice(0,180),
          text:String(root?.innerText || '').slice(0,6000),links};
})())WRJS";
    inline constexpr wchar_t kSearch[] = LR"WRJS((() => {
  if (location.pathname.startsWith('/sorry') ||
      document.querySelector("form[action*='/sorry'],[data-sitekey],iframe[src*='recaptcha'],input[type='password']"))
    return {status:'challenge', results:[]};
  const seen=new Set(), results=[];
  for(const h of document.querySelectorAll('a[href] h3')){
    if(results.length>=5)break;
    if(!h.getClientRects().length)continue;
    const a=h.closest('a[href]');
    let u;
    try {
      u=new URL(a.href);
      if(u.origin==='https://www.google.com'&&u.pathname==='/url')
        u=new URL(u.searchParams.get('q')||u.searchParams.get('url')||'');
    } catch {continue;}
    if(u.protocol!=='https:'||u.username||u.password||u.hostname==='google.com'||u.hostname.endsWith('.google.com'))continue;
    u.search='';u.hash='';
    const title=String(h.innerText||'').trim().slice(0,180);
    if(!title||seen.has(u.href)||u.href.length>1200)continue;
    const container=a.closest('div.g,div[data-snhf],div[data-hveid]');
    const snippet=String(container?.querySelector('.VwiC3b,.yXK7lf,[data-sncf]')?.innerText||'').replace(/\s+/g,' ').trim().slice(0,500);
    seen.add(u.href);results.push({url:u.href,title,snippet});
  }
  return {status:results.length?'ok':'empty',results};
})())WRJS";
    inline constexpr wchar_t kRead[] = LR"WRJS((() => {
  if (document.querySelector("input[type='password'],[data-sitekey],iframe[src*='recaptcha']"))
    return {status:'challenge'};
  const main=document.querySelector('article,main,[role="main"]');
  if(!main)return {status:'empty'};
  const lines=String(main.innerText||'').split(/\n+/).map(s=>s.trim()).filter(Boolean);
  return {status:lines.length?'ok':'empty',title:String(document.title||'').slice(0,180),text:lines.join('\n').slice(0,6000)};
})())WRJS";

    class Pane
    {
        struct Tab
        {
            ComPtr<ICoreWebView2Controller> controller;
            ComPtr<ICoreWebView2> view;
            std::wstring pending;
            std::vector<std::wstring> allowed;
            bool blocked=false;
            bool navigating=false,loading=false;
            UINT64 navigationId=0,loadingId=0;
            RECT appliedBounds{};
            bool hasBounds=false,visible=false;
        };

    public:
        void Install(HWND owner, ICoreWebView2* chat, const std::wstring& startUrl,
                     const std::wstring& profile,std::function<void(bool)> fullscreenRequest)
        {
            owner_=owner; chat_=chat; startOrigin_=Origin(startUrl); profile_=profile;
            fullscreenRequest_=std::move(fullscreenRequest);
            if (!LocalOrigin(startOrigin_) || !chat_) return;
            // Chat and browser controllers must not share the same HWND.
            // A clipped native child is the browser's visual/input container;
            // it sits only over the requested viewport and never becomes a popup.
            host_=CreateWindowExW(0,L"STATIC",nullptr,
                WS_CHILD|WS_CLIPSIBLINGS|WS_CLIPCHILDREN|SS_BLACKRECT,
                0,0,0,0,owner_,nullptr,GetModuleHandleW(nullptr),nullptr);
            if(!host_)return;
            const HRESULT messageResult=chat_->add_WebMessageReceived(
                Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                [this](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args)->HRESULT
                {
                    LPWSTR source=nullptr, value=nullptr;
                    if (FAILED(args->get_Source(&source)) || !source) return S_OK;
                    const bool trusted=Origin(source)==startOrigin_;
                    CoTaskMemFree(source);
                    if (!trusted || closed_ || FAILED(args->TryGetWebMessageAsString(&value)) || !value) return S_OK;
                    const std::wstring message(value);
                    CoTaskMemFree(value);
                    if (message.size()<=4096) Handle(message);
                    return S_OK;
                }).Get(), &messageToken_);
            if(FAILED(messageResult)){DestroyWindow(host_);host_=nullptr;return;}
            installed_=true;
            chat_->add_NavigationStarting(
                Callback<ICoreWebView2NavigationStartingEventHandler>(
                    [this](ICoreWebView2*,ICoreWebView2NavigationStartingEventArgs*)->HRESULT
                    { Hide();return S_OK; }).Get(),&chatNavigationToken_);
        }

        void Shutdown()
        {
            closed_=true;fullscreen_=false;fullscreenRequest_={};
            if (chat_ && installed_) { chat_->remove_WebMessageReceived(messageToken_); chat_->remove_NavigationStarting(chatNavigationToken_); installed_=false; }
            for(auto& entry: tabs_)
                if (entry.second->controller) { entry.second->pending.clear();entry.second->controller->Close(); }
            tabs_.clear();
            environment_.Reset();
            if(host_&&IsWindow(host_))DestroyWindow(host_);
            host_=nullptr;chat_.Reset();
        }

        void Tick()
        {
            if (shown_ && heartbeatSeen_ && GetTickCount64()-lastHeartbeat_>8000) Hide();
            else if(shown_)Resize();
        }

        void SetContentBounds(const RECT& bounds){contentBounds_=bounds;hasContentBounds_=true;}
        void SetResizeLayers(std::function<bool(HWND)> isZone,std::function<void()> raise)
        {isResizeZone_=std::move(isZone);raiseResizeZones_=std::move(raise);}

        bool CanFullscreen()const
        {
            auto active=tabs_.find(active_);
            return host_&&shown_&&active!=tabs_.end()&&active->second->controller&&
                   bounds_.right>bounds_.left&&bounds_.bottom>bounds_.top;
        }
        void SetFullscreen(bool active)
        {
            fullscreen_=active;Resize();
        }
        void FocusActive()
        {
            auto active=tabs_.find(active_);
            if(active!=tabs_.end()&&active->second->controller)
                active->second->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        }
        void ReportFullscreen(bool active)
        {
            Send(std::wstring(kPrefix)+L"\tfullscreen\t"+(active?L"true":L"false"));
        }

        void ParentMoved()
        {
            // The compositor also needs global parent-position updates when
            // the desktop window moves without a size change.
            for(auto& entry:tabs_)if(entry.second->controller)
                entry.second->controller->NotifyParentWindowPositionChanged();
        }

        void Resize()
        {
            if (!owner_ || !host_ || closed_) return;
            RECT client{};
            if(!GetClientRect(owner_, &client))return;
            RECT content=client;
            if(hasContentBounds_)
            {
                content.left=std::clamp(contentBounds_.left,client.left,client.right);
                content.top=std::clamp(contentBounds_.top,client.top,client.bottom);
                content.right=std::clamp(contentBounds_.right,content.left,client.right);
                content.bottom=std::clamp(contentBounds_.bottom,content.top,client.bottom);
            }
            RECT rect{
                std::clamp(bounds_.left+content.left,content.left,content.right),
                std::clamp(bounds_.top+content.top,content.top,content.bottom),
                std::clamp(bounds_.right+content.left,content.left,content.right),
                std::clamp(bounds_.bottom+content.top,content.top,content.bottom)};
            if(fullscreen_)rect=client;
            const auto active=tabs_.find(active_);
            bool wanted=shown_&&active!=tabs_.end()&&active->second->controller
                &&rect.right>rect.left&&rect.bottom>rect.top;
            const bool moved=!hasHostBounds_||!EqualRect(&appliedHostBounds_,&rect);
            bool obstructed=false;
            for(HWND above=GetWindow(host_,GW_HWNDPREV);above;above=GetWindow(above,GW_HWNDPREV))
                if(IsWindowVisible(above)&&(!isResizeZone_||!isResizeZone_(above))){obstructed=true;break;}
            if(wanted&&(moved||obstructed))
            {
                // HWND_TOP is within the owner's child z-order, not desktop
                // topmost. Never activate the child or steal chat focus.
                const UINT flags=SWP_NOACTIVATE|(moved?0:(SWP_NOMOVE|SWP_NOSIZE));
                if(SetWindowPos(host_,HWND_TOP,rect.left,rect.top,rect.right-rect.left,
                                rect.bottom-rect.top,flags))
                {
                    lastHostError_=0;appliedHostBounds_=rect;hasHostBounds_=true;
                    if(moved)ParentMoved();
                }
                else {lastHostError_=GetLastError();wanted=false;}
            }
            const RECT local{0,0,rect.right-rect.left,rect.bottom-rect.top};

            // Hide nonselected controllers before showing the selected one.
            for(auto& entry:tabs_)
            {
                auto& tab=*entry.second;
                if(tab.controller&&tab.visible&&(!wanted||entry.first!=active_))
                {
                    lastVisibilityHr_=tab.controller->put_IsVisible(FALSE);
                    if(SUCCEEDED(lastVisibilityHr_))tab.visible=false;
                    else wanted=false;
                }
            }
            if(wanted)
            {
                auto& tab=*active->second;
                if(!tab.hasBounds||!EqualRect(&tab.appliedBounds,&local))
                {
                    lastBoundsHr_=tab.controller->put_Bounds(local);
                    if(SUCCEEDED(lastBoundsHr_))
                    {tab.appliedBounds=local;tab.hasBounds=true;}
                    else wanted=false;
                }
                if(wanted&&!tab.visible)
                {
                    lastVisibilityHr_=tab.controller->put_IsVisible(TRUE);
                    if(SUCCEEDED(lastVisibilityHr_))tab.visible=true;
                    else wanted=false;
                }
            }
            if(wanted)
            {
                if(!(GetWindowLongPtrW(host_,GWL_STYLE)&WS_VISIBLE))
                {
                    if(SetWindowPos(host_,HWND_TOP,0,0,0,0,SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW))lastHostError_=0;
                    else lastHostError_=GetLastError();
                }
            }
            else if(GetWindowLongPtrW(host_,GWL_STYLE)&WS_VISIBLE)ShowWindow(host_,SW_HIDE);
            if(raiseResizeZones_)raiseResizeZones_();
        }

    private:
        void Hide()
        {
            shown_=false;
            if(fullscreen_&&fullscreenRequest_)fullscreenRequest_(false);
            Resize();
        }
        void Send(const std::wstring& message)
        {
            if(chat_&&!closed_) chat_->PostWebMessageAsString(message.c_str());
        }
        void Reply(const std::wstring& id, bool ok, const std::wstring& json)
        {
            Send(std::wstring(kPrefix)+L"\treply\t"+id+(ok?L"\tok\t":L"\terror\t")+json);
        }
        void Error(const std::wstring& id,const wchar_t* message){ Reply(id,false,Quote(message)); }
        static std::wstring Source(ICoreWebView2* view)
        {
            LPWSTR value=nullptr;
            if (!view || FAILED(view->get_Source(&value)) || !value) return {};
            std::wstring result(value); CoTaskMemFree(value); return result;
        }
        static std::wstring Title(ICoreWebView2* view)
        {
            LPWSTR value=nullptr;
            if (!view || FAILED(view->get_DocumentTitle(&value)) || !value) return {};
            std::wstring result(value); CoTaskMemFree(value); return result;
        }
        static std::wstring MutedMetadata(ICoreWebView2* view)
        {
            ComPtr<ICoreWebView2_8> audio;BOOL muted=FALSE;
            if(!view||FAILED(view->QueryInterface(IID_PPV_ARGS(audio.GetAddressOf())))||!audio||FAILED(audio->get_IsMuted(&muted)))return {};
            return muted?L",\"muted\":true":L",\"muted\":false";
        }
        std::wstring PaneStatus() const
        {
            BOOL controllerVisible=FALSE;
            HRESULT query=E_HANDLE;
            const auto active=tabs_.find(active_);
            if(active!=tabs_.end()&&active->second->controller)
                query=active->second->controller->get_IsVisible(&controllerVisible);
            const auto& r=appliedHostBounds_;
            const auto truth=[](bool value){return std::wstring(value?L"true":L"false");};
            return L"{\"requested\":"+truth(shown_)+
                   L",\"visible\":"+truth(host_&&IsWindowVisible(host_))+
                   L",\"fullscreen\":"+truth(fullscreen_)+
                   L",\"bounds\":{\"x\":"+std::to_wstring(r.left)+
                   L",\"y\":"+std::to_wstring(r.top)+
                   L",\"width\":"+std::to_wstring(r.right-r.left)+
                   L",\"height\":"+std::to_wstring(r.bottom-r.top)+L"}"+
                   L",\"controller_visible\":"+(SUCCEEDED(query)?truth(controllerVisible!=FALSE):L"null")+
                   L",\"controller_query_hr\":"+std::to_wstring(static_cast<long>(query))+
                   L",\"bounds_hr\":"+std::to_wstring(static_cast<long>(lastBoundsHr_))+
                   L",\"visibility_hr\":"+std::to_wstring(static_cast<long>(lastVisibilityHr_))+
                   L",\"host_error\":"+std::to_wstring(lastHostError_)+
                   L",\"heartbeat_age_ms\":"+(heartbeatSeen_?std::to_wstring(GetTickCount64()-lastHeartbeat_):L"null")+L"}";
        }
        void Handle(const std::wstring& message)
        {
            const auto fields=Split(message,L'\t');
            if(fields.size()<2||fields[0]!=kPrefix) return;
            if(fields[1]==L"ping"&&fields.size()==2){lastHeartbeat_=GetTickCount64();Send(std::wstring(kPrefix)+L"\tready\tnative_webview2"); return;}
            if(fields[1]==L"heartbeat"&&fields.size()==2){heartbeatSeen_=true;lastHeartbeat_=GetTickCount64();return;}
            if(fields[1]==L"hide"&&fields.size()==2){Hide();return;}
            if(fields[1]==L"fullscreen"&&fields.size()==3&&(fields[2]==L"enter"||fields[2]==L"exit"))
            {if(fullscreenRequest_)fullscreenRequest_(fields[2]==L"enter");return;}
            if(fields[1]==L"bounds"&&fields.size()==6)
            {
                try
                {
                    const auto parse=[](const std::wstring& value) {
                        if(value.empty()||value.size()>6||!std::all_of(value.begin(),value.end(),
                            [](wchar_t c){return c>=L'0'&&c<=L'9';})) throw std::invalid_argument("bounds");
                        return std::stoi(value);
                    };
                    const int x=parse(fields[2]),y=parse(fields[3]),w=parse(fields[4]),h=parse(fields[5]);
                    // Fullscreen keeps the last ordinary pane rectangle. The
                    // renderer may emit intermediate resize measurements.
                    lastHeartbeat_=GetTickCount64();
                    if(!fullscreen_){bounds_={x,y,x+w,y+h};shown_=w>0&&h>0;Resize();}
                }
                catch(const std::exception&) {}
                return;
            }
            if(fields.size()!=7||fields[1]!=L"cmd"||!IsHex(fields[2],32)||!IsHex(fields[4],24)) return;
            const auto& id=fields[2];const auto& operation=fields[3];const auto& token=fields[4];
            const auto& url=fields[5];
            auto allowed=fields[6].empty()?std::vector<std::wstring>{}:Split(fields[6],L'|');
            if(url.size()>2048||allowed.size()>4||std::any_of(allowed.begin(),allowed.end(),
                [](const std::wstring& value){return Origin(value)!=value;})){Error(id,L"Invalid native browser scope.");return;}
            // The list command reattaches a reconnecting WarRoom UI to existing tabs.
            // Its validated dummy token is intentionally not looked up or created.
            if(operation==L"list")
            {
                std::wstring json=L"{\"tabs\":[";
                bool first=true,selected=false;
                size_t count=0;
                for(const auto& entry:tabs_)
                {
                    if(count>=48)break;
                    const auto& tab=entry.second;
                    if(!tab||!tab->view)continue;
                    if(!first)json+=L",";
                    first=false;++count;
                    if(entry.first==active_)selected=true;
                    json+=L"{\"tab_id\":"+Quote(entry.first)+
                          L",\"title\":"+Quote(Bounded(Title(tab->view.Get()),200))+
                          L",\"url\":"+Quote(Bounded(Source(tab->view.Get()),2048))+
                          L",\"loading\":"+std::wstring(tab->loading||tab->navigating?L"true":L"false")+MutedMetadata(tab->view.Get())+L"}";
                }
                json+=L"],\"selected_tab\":";
                json+=selected?Quote(active_):L"null";
                json+=L",\"pane\":"+PaneStatus()+L"}";
                Reply(id,true,json);return;
            }
            if(operation==L"new")
            {
                if(tabs_.count(token)||tabs_.size()>=48||creating_){Error(id,L"Native browser tab cannot be created.");return;}
                CreateTab(id,token);return;
            }
            const auto found=tabs_.find(token);
            if(found==tabs_.end()){Error(id,L"Native tab is no longer available.");return;}
            auto tab=found->second;
            if(!tab->view){Error(id,L"Native browser tab is unavailable.");return;}
            if(operation==L"status")
            {
                Reply(id,true,L"{\"url\":"+Quote(Source(tab->view.Get()))+L",\"title\":"+Quote(Title(tab->view.Get()))+L",\"loading\":"+std::wstring(tab->loading||tab->navigating?L"true":L"false")+MutedMetadata(tab->view.Get())+L"}");
            }
            else if(operation==L"mute")
            {
                if((url!=L"1"&&url!=L"0")||!allowed.empty()){Error(id,L"Invalid native tab mute request.");return;}
                ComPtr<ICoreWebView2_8> audio;BOOL muted=FALSE;
                if(FAILED(tab->view.As(&audio))||!audio||FAILED(audio->put_IsMuted(url==L"1"?TRUE:FALSE))||
                   FAILED(audio->get_IsMuted(&muted))||((muted!=FALSE)!=(url==L"1")))
                {Error(id,L"Native tab mute is unavailable.");return;}
                Reply(id,true,muted?L"{\"muted\":true}":L"{\"muted\":false}");
            }
            else if(operation==L"select"){active_=token;Resize();Reply(id,true,L"{}");}
            else if(operation==L"close")
            {
                if(fullscreen_&&active_==token&&fullscreenRequest_)fullscreenRequest_(false);
                tab->pending.clear();tab->controller->Close();tabs_.erase(found);
                if(active_==token)active_=tabs_.empty()?L"":tabs_.begin()->first;
                Resize();Reply(id,true,L"{}");
            }
            else if(!tab->pending.empty()){Error(id,L"Native browser tab is busy; inspect its status before retrying.");}
            else if(operation==L"observe"||operation==L"search_preview"||operation==L"read_preview")
            {
                const auto observedUrl=Source(tab->view.Get());
                if(tab->loading||(!url.empty()&&url!=observedUrl)||(!allowed.empty()&&
                   std::find(allowed.begin(),allowed.end(),Origin(observedUrl))==allowed.end()))
                {Error(id,L"Native browser page changed or is loading; inspect before retrying.");return;}
                const wchar_t* script=operation==L"observe"?kObserve:operation==L"search_preview"?kSearch:kRead;
                active_=token;Resize();
                tab->pending=id;
                const HRESULT hr=tab->view->ExecuteScript(script,
                    Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
                    [this,tab,id,observedUrl](HRESULT status,LPCWSTR result)->HRESULT
                    {
                        if(tab->pending!=id)return S_OK;
                        tab->pending.clear();
                        if(FAILED(status)||!result||wcslen(result)>100000||tab->loading||Source(tab->view.Get())!=observedUrl)Error(id,L"Semantic browser observation failed or page changed.");
                        else Reply(id,true,L"{\"value\":"+std::wstring(result)+L"}");
                        return S_OK;
                    }).Get());
                if(FAILED(hr)){tab->pending.clear();Error(id,L"Could not inspect native browser page.");}
            }
            else if(operation==L"navigate"||operation==L"reload"||operation==L"back"||operation==L"forward")
            {
                if(operation==L"navigate"&&Origin(url).empty()){Error(id,L"Only HTTP/S navigation is supported.");return;}
                active_=token;Resize();
                tab->pending=id;tab->allowed=std::move(allowed);tab->blocked=false;tab->navigating=true;tab->navigationId=0;
                HRESULT status=S_OK;
                if(operation==L"navigate")status=tab->view->Navigate(url.c_str());
                else if(operation==L"reload")status=tab->view->Reload();
                else
                {
                    BOOL can=FALSE;
                    if(operation==L"back"){tab->view->get_CanGoBack(&can);if(can)status=tab->view->GoBack();}
                    else {tab->view->get_CanGoForward(&can);if(can)status=tab->view->GoForward();}
                    if(!can){tab->pending.clear();tab->allowed.clear();tab->navigating=false;Reply(id,true,L"{\"ok\":true,\"status\":200}");return;}
                }
                if(FAILED(status)){tab->pending.clear();tab->allowed.clear();tab->navigating=false;Error(id,L"Native browser navigation failed.");}
            }
            else Error(id,L"Unsupported native browser operation.");
        }

        void CreateTab(const std::wstring& id,const std::wstring& token)
        {
            creating_=true;
            if(environment_){CreateController(id,token);return;}
            const HRESULT hr=CreateCoreWebView2EnvironmentWithOptions(nullptr,profile_.c_str(),nullptr,
                Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                [this,id,token](HRESULT result,ICoreWebView2Environment* env)->HRESULT
                {
                    if(closed_)return S_OK;
                    if(FAILED(result)||!env){creating_=false;Error(id,L"Native browser runtime initialization failed.");return S_OK;}
                    environment_=env;CreateController(id,token);return S_OK;
                }).Get());
            if(FAILED(hr)){creating_=false;Error(id,L"Could not create native browser environment.");}
        }
        void CreateController(const std::wstring& id,const std::wstring& token)
        {
            if(!host_||!IsWindow(host_)){creating_=false;Error(id,L"Native browser host window unavailable.");return;}
            const HRESULT hr=environment_->CreateCoreWebView2Controller(host_,
                Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                [this,id,token](HRESULT result,ICoreWebView2Controller* controller)->HRESULT
                {
                    if(closed_){if(controller)controller->Close();return S_OK;}
                    creating_=false;
                    if(FAILED(result)||!controller){Error(id,L"Native browser tab initialization failed.");return S_OK;}
                    auto tab=std::make_shared<Tab>();tab->controller=controller;
                    controller->put_IsVisible(FALSE);
                    if(FAILED(controller->get_CoreWebView2(&tab->view))||!tab->view)
                    {controller->Close();Error(id,L"Native browser tab unavailable.");return S_OK;}
                    EventRegistrationToken accelerator{};
                    controller->add_AcceleratorKeyPressed(Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
                        [this](ICoreWebView2Controller*,ICoreWebView2AcceleratorKeyPressedEventArgs* args)->HRESULT
                        {
                            if(!fullscreen_||closed_)return S_OK;
                            COREWEBVIEW2_KEY_EVENT_KIND kind{};UINT key=0;
                            args->get_KeyEventKind(&kind);args->get_VirtualKey(&key);
                            if(key==VK_ESCAPE&&(kind==COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN))
                            {args->put_Handled(TRUE);PostMessageW(owner_,kExitFullscreenMessage,0,0);}
                            return S_OK;
                        }).Get(),&accelerator);
                    Configure(tab);
                    tabs_.emplace(token,tab);active_=token;Resize();
                    Reply(id,true,L"{}");return S_OK;
                }).Get());
            if(FAILED(hr)){creating_=false;Error(id,L"Could not create native browser tab.");}
        }

        void Configure(const std::shared_ptr<Tab>& tab)
        {
            ComPtr<ICoreWebView2Settings> settings;
            if(SUCCEEDED(tab->view->get_Settings(&settings))&&settings)
            {
                // Origins in the actual browser never get the privileged chat bridge.
                settings->put_IsWebMessageEnabled(FALSE);
                settings->put_AreHostObjectsAllowed(FALSE);
                settings->put_AreDevToolsEnabled(FALSE);
                settings->put_IsStatusBarEnabled(TRUE);
            }
            std::weak_ptr<Tab> weak=tab;
            EventRegistrationToken registration{};
            ComPtr<ICoreWebView2_4> downloadEvents;
            if(SUCCEEDED(tab->view.As(&downloadEvents))&&downloadEvents)
                downloadEvents->add_DownloadStarting(Callback<ICoreWebView2DownloadStartingEventHandler>(
                    [](ICoreWebView2*,ICoreWebView2DownloadStartingEventArgs* args)->HRESULT
                    { args->put_Cancel(TRUE); return S_OK; }).Get(),&registration);
            tab->view->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
                [this,weak](ICoreWebView2*,ICoreWebView2NavigationStartingEventArgs* args)->HRESULT
                {
                    auto t=weak.lock();if(!t||closed_)return S_OK;
                    LPWSTR raw=nullptr;args->get_Uri(&raw);
                    std::wstring uri=raw?raw:L"";if(raw)CoTaskMemFree(raw);
                    const auto origin=Origin(uri);
                    UINT64 navigationId=0;args->get_NavigationId(&navigationId);
                    if(t->navigating&&!t->navigationId)t->navigationId=navigationId;
                    if((origin.empty()&&uri!=L"about:blank")||(!t->allowed.empty()&&
                       std::find(t->allowed.begin(),t->allowed.end(),origin)==t->allowed.end()))
                    {
                        args->put_Cancel(TRUE);t->blocked=true;
                    }
                    else {t->loading=true;t->loadingId=navigationId;}
                    return S_OK;
                }).Get(),&registration);
            tab->view->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>(
                [this,weak](ICoreWebView2*,ICoreWebView2NavigationCompletedEventArgs* args)->HRESULT
                {
                    auto t=weak.lock();if(!t||closed_)return S_OK;
                    UINT64 navigationId=0;args->get_NavigationId(&navigationId);
                    if(t->loadingId==navigationId){t->loading=false;t->loadingId=0;}
                    if(t->pending.empty()||!t->navigating||!t->navigationId||t->navigationId!=navigationId)return S_OK;
                    const auto id=t->pending;t->pending.clear();t->allowed.clear();t->navigating=false;
                    BOOL success=FALSE;args->get_IsSuccess(&success);
                    int code=0;
                    ComPtr<ICoreWebView2NavigationCompletedEventArgs2> extended;
                    if(SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(extended.GetAddressOf()))))
                        extended->get_HttpStatusCode(&code);
                    Reply(id,true,L"{\"ok\":"+std::wstring(success?L"true":L"false")+
                        L",\"blocked\":"+std::wstring(t->blocked?L"true":L"false")+
                        L",\"status\":"+std::to_wstring(code)+L"}");
                    return S_OK;
                }).Get(),&registration);
            tab->view->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                [weak](ICoreWebView2*,ICoreWebView2NewWindowRequestedEventArgs* args)->HRESULT
                {
                    args->put_Handled(TRUE);auto t=weak.lock();if(!t||!t->pending.empty())return S_OK;
                    BOOL initiated=FALSE;args->get_IsUserInitiated(&initiated);
                    if(!initiated)return S_OK;
                    LPWSTR raw=nullptr;args->get_Uri(&raw);
                    const std::wstring uri=raw?raw:L"";if(raw)CoTaskMemFree(raw);
                    if(!Origin(uri).empty())t->view->Navigate(uri.c_str());
                    return S_OK;
                }).Get(),&registration);
        }

        HWND owner_=nullptr,host_=nullptr;
        RECT contentBounds_{};
        bool hasContentBounds_=false;
        RECT appliedHostBounds_{};
        bool hasHostBounds_=false;
        HRESULT lastBoundsHr_=S_OK,lastVisibilityHr_=S_OK;
        DWORD lastHostError_=0;
        ComPtr<ICoreWebView2> chat_;
        ComPtr<ICoreWebView2Environment> environment_;
        EventRegistrationToken messageToken_{},chatNavigationToken_{};
        bool heartbeatSeen_=false,fullscreen_=false;
        std::function<void(bool)> fullscreenRequest_;
        std::function<bool(HWND)> isResizeZone_;
        std::function<void()> raiseResizeZones_;
        ULONGLONG lastHeartbeat_=0;
        bool installed_=false,closed_=false,creating_=false,shown_=false;
        RECT bounds_{};
        std::wstring startOrigin_,profile_,active_;
        std::map<std::wstring,std::shared_ptr<Tab>> tabs_;
    };
}
