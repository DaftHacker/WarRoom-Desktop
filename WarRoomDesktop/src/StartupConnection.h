#pragma once
#include <windows.h>
#include <winhttp.h>
#include <string>
#include <regex>
#include "NativeBrowserPane.h"

#pragma comment(lib, "winhttp.lib")

namespace startup_connection
{
    enum class State { Offline, Starting, Ready };

    struct Handle
    {
        HINTERNET value=nullptr;
        explicit Handle(HINTERNET handle):value(handle){}
        ~Handle(){if(value)WinHttpCloseHandle(value);}
        Handle(const Handle&)=delete;
        Handle& operator=(const Handle&)=delete;
        explicit operator bool()const{return value!=nullptr;}
    };

    // Probe only the configured loopback origin, with no proxy or redirects.
    // The health endpoint carries the actual WarRoom startup state, not just TCP reachability.
    inline State Probe(const std::wstring& url)
    {
        if(!native_browser::LocalOrigin(native_browser::Origin(url)))return State::Offline;
        URL_COMPONENTS parts{};
        parts.dwStructSize=sizeof(parts);
        parts.dwHostNameLength=static_cast<DWORD>(-1);
        parts.dwSchemeLength=static_cast<DWORD>(-1);
        if(!WinHttpCrackUrl(url.c_str(),0,0,&parts)||!parts.lpszHostName||!parts.dwHostNameLength)return State::Offline;
        std::wstring host(parts.lpszHostName,parts.dwHostNameLength);
        if(host.size()>2&&host.front()==L'['&&host.back()==L']')host=host.substr(1,host.size()-2);
        Handle session(WinHttpOpen(L"WarRoom Desktop/1",WINHTTP_ACCESS_TYPE_NO_PROXY,
                                   WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0));
        if(!session)return State::Offline;
        WinHttpSetTimeouts(session.value,500,700,700,1000);
        Handle connection(WinHttpConnect(session.value,host.c_str(),parts.nPort,0));
        if(!connection)return State::Offline;
        const DWORD flags=parts.nScheme==INTERNET_SCHEME_HTTPS?WINHTTP_FLAG_SECURE:0;
        Handle request(WinHttpOpenRequest(connection.value,L"GET",L"/api/health",nullptr,
                           WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,flags));
        if(!request)return State::Offline;
        DWORD disable=WINHTTP_DISABLE_REDIRECTS;
        if(!WinHttpSetOption(request.value,WINHTTP_OPTION_DISABLE_FEATURE,&disable,sizeof(disable)))return State::Offline;
        if(!WinHttpSendRequest(request.value,WINHTTP_NO_ADDITIONAL_HEADERS,0,WINHTTP_NO_REQUEST_DATA,0,0,0)||
           !WinHttpReceiveResponse(request.value,nullptr))return State::Offline;
        DWORD code=0,length=sizeof(code);
        if(!WinHttpQueryHeaders(request.value,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
             WINHTTP_HEADER_NAME_BY_INDEX,&code,&length,WINHTTP_NO_HEADER_INDEX)||code!=200)return State::Offline;
        std::string body;
        char buffer[1024];
        DWORD read=0;
        const ULONGLONG deadline=GetTickCount64()+4000;
        do {
            if(GetTickCount64()>deadline)return State::Offline;
            if(!WinHttpReadData(request.value,buffer,sizeof(buffer),&read))return State::Offline;
            body.append(buffer,read);
            if(body.size()>8192)return State::Offline;
        } while(read);
        static const std::regex ok(R"wr("status"\s*:\s*"ok")wr");
        static const std::regex startup(R"wr("startup"\s*:\s*"([^"]+)")wr");
        std::smatch match;
        if(!std::regex_search(body,ok)||!std::regex_search(body,match,startup))return State::Offline;
        if(match[1]=="ready"||match[1]=="degraded")return State::Ready;
        return match[1]=="starting"||match[1]=="initializing"?State::Starting:State::Offline;
    }

    // Mirrored from WarRoom web/index.html connection-overlay (standalone fallback only).
    // No remote resources, host objects, navigation or arbitrary messages are needed.
    inline std::wstring Page(State state)
    {
        std::wstring html=LR"wrhtml(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; base-uri 'none'; form-action 'none'">
<title>WarRoom</title><style>
:root{--red:#ff5252;--neon-blue:#58aaff;color-scheme:dark;font-family:system-ui,'Segoe UI',sans-serif}
*{box-sizing:border-box}body{margin:0;min-height:100vh;background:linear-gradient(140deg,#101a2b,#070c15);color:#f2f7ff}
/* Full-screen startup and automatic backend reconnection state. */
.connection-overlay{
  position:fixed;inset:0;z-index:12000;display:grid;place-items:center;padding:22px;
  background:rgba(5,10,20,.46);backdrop-filter:blur(13px) saturate(.72);
  -webkit-backdrop-filter:blur(13px) saturate(.72);
  opacity:1;visibility:visible;transition:opacity .24s ease,visibility .24s ease;
}
.connection-overlay.is-hidden{opacity:0;visibility:hidden;pointer-events:none}
.connection-card{
  display:flex;align-items:center;gap:17px;width:min(100%,580px);padding:22px 24px;
  border:1px solid rgba(133,169,215,.28);border-radius:15px;
}
.connection-overlay[data-state="disconnected"] .connection-card{border-color:rgba(255,82,82,.78)}
.connection-card{
  background:linear-gradient(145deg,rgba(22,37,61,.97),rgba(11,20,37,.97));
  box-shadow:0 24px 80px rgba(0,0,0,.48),inset 0 1px 0 rgba(255,255,255,.05);
}
.connection-spinner{
  width:46px;height:46px;flex:0 0 46px;border-radius:50%;
  border:3px solid rgba(88,170,255,.18);
  border-top-color:var(--neon-blue,#58aaff);
  border-right-color:transparent;
  box-shadow:0 0 22px rgba(88,170,255,.16);
  animation:connection-spin .82s linear infinite;
}
.connection-overlay[data-state="disconnected"] .connection-spinner{
  display:block!important;
  border-top-color:var(--red);border-right-color:transparent;
  box-shadow:0 0 22px rgba(255,82,82,.16);
  transform-origin:center;will-change:transform;
  animation:connection-spin .82s linear infinite!important;
}
.connection-copy{display:grid;gap:5px;min-width:0;flex:1;text-align:center}
.connection-copy strong{color:#f2f7ff;font-size:15px;font-weight:750;letter-spacing:.1px}
.connection-copy span{color:#9eb0cb;font-size:12px;line-height:1.55;overflow-wrap:anywhere;white-space:pre-line}
.connection-state{
  flex:0 0 auto;padding:4px 7px;border:1px solid rgba(93,226,208,.25);border-radius:99px;
  color:#80e8dc;font-size:9px;font-weight:800;letter-spacing:.8px;text-transform:uppercase;
}
.connection-overlay[data-state="disconnected"] .connection-state{color:#ff9cac;border-color:rgba(255,113,140,.35)}
@keyframes connection-spin{to{transform:rotate(360deg)}}
@media(max-width:520px){
  .connection-card{align-items:flex-start;flex-wrap:wrap;padding:18px}
  .connection-state{margin-left:53px}
}
@media(prefers-reduced-motion:reduce){
  .connection-spinner{animation-duration:2.5s}
  .connection-overlay{transition:none}
}
.connection-retry{display:block;margin:8px auto 0;padding:6px 12px;color:#9eb0cb;background:#132744;border:1px solid rgba(133,169,215,.28);border-radius:7px;font:inherit;font-size:12px;cursor:pointer}
.connection-retry:focus-visible{outline:2px solid #58aaff;outline-offset:2px}
.desktop-chrome{position:fixed;inset:0 0 auto;height:30px;display:flex;align-items:center;gap:0;padding:0 0 0 10px;z-index:12001;background:transparent;color:inherit;border-bottom:1px solid rgba(133,169,215,.18);user-select:none;-webkit-app-region:drag;app-region:drag}
.desktop-chrome[hidden]{display:none!important}
.desktop-chrome-title{font-size:13px;font-weight:600;white-space:nowrap;margin-right:8px}
.desktop-chrome-spacer{flex:1;min-width:0}
.desktop-chrome button{display:grid;place-items:center;width:42px;height:29px;margin:0;padding:0;border:0;border-radius:0;background:transparent;color:inherit;cursor:pointer;outline:none;-webkit-app-region:no-drag;app-region:no-drag}
.desktop-chrome button svg{width:12px;height:12px;fill:none;stroke:currentColor;stroke-width:1.2;pointer-events:none}
.desktop-chrome button:hover{background:rgba(158,176,203,.14)}
.desktop-chrome button[data-chrome="close"]:hover{background:#c42b37;color:#fff}
.desktop-chrome button:focus-visible{outline:1px solid #58aaff;outline-offset:-2px}
.desktop-chrome .restore-icon,.desktop-chrome[data-maximized="true"] .maximize-icon{display:none}
.desktop-chrome[data-maximized="true"] .restore-icon{display:block}
body.desktop-chrome-active .connection-overlay{padding-top:52px}
</style></head><body>
<header class="desktop-chrome" id="desktop-chrome" hidden aria-label="WarRoom window">
  <span class="desktop-chrome-title">WarRoom</span><span class="desktop-chrome-spacer"></span>
  <button type="button" data-chrome="minimize" title="Minimize" aria-label="Minimize"><svg viewBox="0 0 12 12" aria-hidden="true"><path d="M2 8h8"/></svg></button>
  <button type="button" data-chrome="toggle_maximize" id="desktop-maximize" title="Maximize" aria-label="Maximize"><svg class="maximize-icon" viewBox="0 0 12 12" aria-hidden="true"><rect x="2" y="2" width="8" height="8"/></svg><svg class="restore-icon" viewBox="0 0 12 12" aria-hidden="true"><path d="M4 2h6v6M2 4h6v6H2z"/></svg></button>
  <button type="button" data-chrome="close" title="Close" aria-label="Close"><svg viewBox="0 0 12 12" aria-hidden="true"><path d="m2 2 8 8M10 2l-8 8"/></svg></button>
</header>
<div id="connection-overlay" class="connection-overlay" data-state="WR_STATE" role="status" aria-live="polite" aria-atomic="true">
  <div class="connection-card">
    <div class="connection-spinner" aria-hidden="true"></div>
    <div class="connection-copy">
      <strong id="connection-title">WR_TITLE</strong>
      <span id="connection-detail">WR_DETAIL</span>
      <button class="connection-retry" type="button" id="retry">Retry now</button>
    </div>
    <span class="connection-state" id="connection-state-label">WR_LABEL</span>
  </div>
</div>
<script>
(() => {
  const bridge=window.chrome?.webview;
  document.getElementById("retry").addEventListener("click",()=>bridge?.postMessage("WR_DESKTOP_RETRY/1"));
  if (!bridge) return;
  const prefix="WR_DESKTOP_CHROME/1", header=document.getElementById("desktop-chrome");
  const send=command=>bridge.postMessage(prefix+"\t"+command);
  let acknowledged=false,attempts=0;
  const probe=setInterval(()=>{if(acknowledged||++attempts>8)clearInterval(probe);else send("probe")},900);
  bridge.addEventListener("message",event=>{
    if(typeof event.data!=="string")return;
    const fields=event.data.split("\t");
    if(fields[0]!==prefix)return;
    if(fields.length===2&&fields[1]==="available"){
      header.hidden=false;
      document.body.classList.add("desktop-chrome-active");
      requestAnimationFrame(()=>requestAnimationFrame(()=>send("ready")));
    }else if(fields.length===3&&fields[1]==="state"&&(fields[2]==="normal"||fields[2]==="maximized")){
      acknowledged=true;clearInterval(probe);
      const maximized=fields[2]==="maximized",button=document.getElementById("desktop-maximize");
      header.dataset.maximized=String(maximized);
      button.title=maximized?"Restore":"Maximize";button.setAttribute("aria-label",button.title);
    }
  });
  for(const button of header.querySelectorAll("button[data-chrome]"))
    button.addEventListener("click",event=>{if(event.isTrusted&&acknowledged)send(button.dataset.chrome)});
  send("probe");
})();
</script>
</body></html>)wrhtml";
        const auto replace=[&html](const wchar_t* from,const wchar_t* to){
            const auto at=html.find(from);if(at!=std::wstring::npos)html.replace(at,wcslen(from),to);
        };
        const bool starting=state==State::Starting;
        replace(L"WR_STATE",starting?L"loading":L"disconnected");
        replace(L"WR_TITLE",starting?L"Starting WarRoom":L"Disconnected - waiting for server...");
        replace(L"WR_DETAIL",starting?L"Connecting to the local server and loading your workspace\u2026":L"The connection to the WarRoom server was lost.\nReconnecting automatically\u2026");
        replace(L"WR_LABEL",starting?L"LOADING":L"OFFLINE");
        return html;
    }
}
