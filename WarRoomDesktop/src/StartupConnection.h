#pragma once
#include <windows.h>
#include <winhttp.h>
#include <string>
#include <regex>
#include "NativeBrowserPane.h"
#include "StartupReconnectPolicy.h"
#include "NativeTitleBar.h"

#pragma comment(lib, "winhttp.lib")

namespace startup_connection
{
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
    inline std::wstring Page(State state,const desktop_title::Palette* palette=nullptr,
                             bool directChrome=false,bool maximized=false)
    {
        // Separate runtime appends avoid MSVC's per-literal size limit (C2026).
        // Keep the raw HTML/JS source ASCII; JS Unicode escapes avoid native compiler code-page drift.
        std::wstring html=LR"wrhtml(<!doctype html>
<html lang="en" data-warroom-theme="classic"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; base-uri 'none'; form-action 'none'">
<title>WarRoom</title><style>
:root{
  color-scheme:dark;--bg:#030610;--panel:#080e1b;--panel2:#0c1526;
  --line:rgba(70,207,222,.82);--text:#dce9ff;--muted:#8298b9;
  --accent:#5deee3;--accent2:#a58bff;--red:#ff668a;--neon-blue:#58aaff;
  --desktop-chrome-height:40px;
}
*{box-sizing:border-box}html{background:var(--bg)}
body{
  margin:0;min-height:100vh;color:#e4f2ff;line-height:1.5;
  font-family:Inter,"Segoe UI Variable","Segoe UI",Arial,sans-serif;font-size:13px;
  background-color:var(--bg);
  background-image:
    radial-gradient(ellipse at 16% 0%,rgba(25,116,155,.15),transparent 42%),
    radial-gradient(ellipse at 92% 14%,rgba(94,57,174,.14),transparent 38%),
    radial-gradient(ellipse at 54% 100%,rgba(14,86,111,.10),transparent 48%),
    linear-gradient(145deg,#030610 0%,#060a16 48%,#050817 100%);
  background-attachment:fixed;accent-color:var(--accent);
}
button{font:inherit;color:inherit;cursor:pointer}
::selection{background:rgba(93,238,227,.24);color:#f4ffff}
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
  border:1px solid rgba(93,238,227,.26);border-radius:15px;
}
.connection-overlay[data-state="disconnected"] .connection-card{border-color:rgba(255,82,82,.78)}
.connection-card{
  background:linear-gradient(145deg,rgba(10,19,36,.99),rgba(4,9,20,.99));
  box-shadow:0 28px 100px rgba(0,0,0,.72),0 0 42px rgba(45,218,218,.09),0 0 80px rgba(135,100,255,.045);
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
)wrhtml";
        html+= LR"wrhtml(@keyframes warroom-ui-entry-pop{from{opacity:0;transform:translateY(6px) scale(.99)}to{opacity:1;transform:translateY(0) scale(1)}}
.connection-overlay[data-state="disconnected"] .connection-card{animation:warroom-ui-entry-pop .2s cubic-bezier(.2,.75,.25,1) both}
@supports (mask-image:radial-gradient(#000,transparent)) and (background:conic-gradient(red,blue)){
  html[data-warroom-theme] .connection-overlay .connection-spinner{
    --connection-spinner-stops:color-mix(in srgb,var(--accent) 35%,var(--line)),var(--accent),var(--accent2,var(--accent));
    border:0;box-shadow:none;background:conic-gradient(from 42deg,transparent 0 16%,var(--connection-spinner-stops));
    mask-image:radial-gradient(farthest-side,transparent calc(100% - 4px),#000 calc(100% - 3px))
  }
  html[data-warroom-theme] .connection-overlay[data-state="disconnected"] .connection-spinner{
    --connection-spinner-stops:color-mix(in srgb,var(--red,#ef7777) 45%,var(--line)),var(--red,#ef7777),color-mix(in srgb,var(--red,#ef7777) 72%,var(--text))
  }
}
@media(max-width:520px){
  .connection-card{align-items:flex-start;flex-wrap:wrap;padding:18px}
  .connection-state{margin-left:53px}
}
@media(prefers-reduced-motion:reduce){
  .connection-overlay .connection-spinner,
  .connection-overlay[data-state="disconnected"] .connection-spinner{animation:connection-spin 2.5s linear infinite!important}
  .connection-overlay[data-state="disconnected"] .connection-card{animation:none!important}
  .connection-overlay{transition:none}
}
#desktop-window-chrome[hidden]{display:none!important}
#desktop-window-chrome{position:fixed;inset:0 0 auto 0;height:var(--desktop-chrome-height,40px);z-index:2147483000;display:flex;align-items:center;justify-content:flex-end;gap:0;padding:0;border:0;background:transparent;color:var(--text);user-select:none;-webkit-user-select:none;-webkit-app-region:drag;app-region:drag}
#desktop-window-chrome .desktop-chrome-spacer{flex:1;min-width:0}
#desktop-window-chrome .desktop-window-buttons{display:flex;height:100%;align-items:stretch;-webkit-app-region:no-drag;app-region:no-drag}
#desktop-window-chrome button{width:42px;height:100%;display:grid;place-items:center;padding:0;margin:0;background:transparent;border:0;color:var(--text);border-radius:0;box-shadow:none;-webkit-app-region:no-drag;app-region:no-drag}
#desktop-window-chrome button svg{width:12px;height:12px;display:block;stroke:currentColor;fill:none;stroke-width:1.3;stroke-linecap:square}
#desktop-window-chrome button:hover{background:color-mix(in srgb,var(--text) 13%,transparent)}
#desktop-window-chrome button:focus-visible{outline:1px solid var(--accent);outline-offset:-2px}
#desktop-window-chrome #desktop-window-close:hover{background:#c42b1c;color:white}
#desktop-window-chrome .desktop-restore-glyph{display:none}
#desktop-window-chrome[data-window-state="maximized"] .desktop-maximize-glyph{display:none}
#desktop-window-chrome[data-window-state="maximized"] .desktop-restore-glyph{display:block}
/* The scrim spans the entire window behind the transparent title controls.
   Padding, not a different overlay origin, keeps the card centered below them. */
html[data-warroom-desktop-chrome] .connection-overlay{top:0!important;padding-top:calc(22px + var(--desktop-chrome-height))}
.connection-overlay[data-state="loading"] .connection-card{width:auto;padding:0;border:0;background:transparent;box-shadow:none}
.connection-overlay[data-state="loading"] .connection-spinner{width:96px;height:96px;flex:0 0 96px}
)wrhtml";
        html+= LR"wrhtml(.connection-overlay[data-state="loading"] :is(.connection-copy,.connection-state){display:none}
.connection-card[hidden]{display:none!important}
.connection-overlay[data-state="disconnected"] .desktop-update-card{border-color:var(--line)}
.desktop-update-card .connection-copy{gap:9px}
.desktop-update-card .desktop-update-actions{display:flex;justify-content:center;gap:8px}
.desktop-update-card .desktop-update-actions button{padding:7px 13px;border-radius:8px;border:1px solid var(--line);background:var(--panel);color:var(--text)}
.desktop-update-card .desktop-update-actions .primary{background:var(--accent);color:var(--bg);border-color:var(--accent)}
.desktop-update-card button:disabled{opacity:.6;cursor:default}
.desktop-update-card .connection-spinner{border-top-color:var(--accent)!important}
.desktop-update-card .connection-spinner[hidden]{display:none!important}
</style></head><body>
<header id="desktop-window-chrome" aria-label="WarRoom window controls" hidden data-window-state="normal">
  <span class="desktop-chrome-spacer" aria-hidden="true"></span>
  <div class="desktop-window-buttons">
    <button id="desktop-window-minimize" data-chrome="minimize" type="button" title="Minimize" aria-label="Minimize"><svg viewBox="0 0 16 16" aria-hidden="true"><path d="M2 8h12"/></svg></button>
    <button id="desktop-window-maximize" data-chrome="toggle_maximize" type="button" title="Maximize" aria-label="Maximize"><svg class="desktop-maximize-glyph" viewBox="0 0 16 16" aria-hidden="true"><rect x="2.5" y="2.5" width="11" height="11"/></svg><svg class="desktop-restore-glyph" viewBox="0 0 16 16" aria-hidden="true"><path d="M5 4V2.5h8.5V11H12M2.5 5.5H10.5V13.5H2.5z"/></svg></button>
    <button id="desktop-window-close" data-chrome="close" type="button" title="Close" aria-label="Close"><svg viewBox="0 0 16 16" aria-hidden="true"><path d="M3 3l10 10M13 3L3 13"/></svg></button>
  </div>
</header>
<div id="connection-overlay" class="connection-overlay" data-state="WR_STATE" role="status" aria-live="polite" aria-atomic="true">
  <div id="offline-connection-card" class="connection-card">
    <div class="connection-spinner" aria-hidden="true"></div>
    <div class="connection-copy">
      <strong id="connection-title">WR_TITLE</strong>
      <span id="connection-detail">WR_DETAIL</span>
    </div>
    <span class="connection-state" id="connection-state-label">WR_LABEL</span>
  </div>
  <div id="offline-desktop-update" class="connection-card desktop-update-card" hidden role="dialog" aria-modal="true" aria-labelledby="offline-update-title">
    <div id="offline-update-spinner" class="connection-spinner" aria-hidden="true" hidden></div>
    <div class="connection-copy">
      <strong id="offline-update-title">WarRoom Desktop update available</strong>
      <span id="offline-update-version"></span><span id="offline-update-detail" role="status"></span>
      <div class="desktop-update-actions">
        <button id="offline-update-later" type="button">Not now</button>
        <button id="offline-update-install" type="button" class="primary">Update &amp; restart</button>
      </div>
    </div>
  </div>
</div>
<script>
(() => {
  const bridge=window.chrome?.webview;
  if (!bridge) return;
  const prefix="WR_DESKTOP_CHROME/1", header=document.getElementById("desktop-window-chrome");
  const send=command=>bridge.postMessage(prefix+"\t"+command);
  const updatePrefix="WR_DESKTOP_UPDATE/1",updateSend=command=>bridge.postMessage(updatePrefix+"\t"+command);
  const offlineCard=document.getElementById("offline-connection-card"),updateCard=document.getElementById("offline-desktop-update");
  const install=document.getElementById("offline-update-install"),later=document.getElementById("offline-update-later");
  install.addEventListener("click",event=>{if(event.isTrusted){install.disabled=true;updateSend("install")}});
  later.addEventListener("click",event=>{if(event.isTrusted)updateSend("dismiss")});
  function renderUpdate(fields){
    if(fields.length!==6)return;
    const [,state,current,version,detail,offer]=fields;
    const show=offer==="1"&&["available","downloading","download_ready","restarting"].includes(state);
    updateCard.hidden=!show;offlineCard.hidden=show;
    if(!show)return;
    const busy=state==="downloading"||state==="restarting";
    document.getElementById("offline-update-title").textContent=busy?"Updating WarRoom Desktop\u2026":"WarRoom Desktop update available";
    document.getElementById("offline-update-version").textContent="Version "+current+" \u2192 "+version;
    document.getElementById("offline-update-detail").textContent=detail;
    document.getElementById("offline-update-spinner").hidden=!busy;
    install.disabled=busy;later.disabled=busy;
    install.textContent=state==="download_ready"?"Restart and install":"Update & restart";
  }
  let acknowledged=false,updateAcknowledged=false;
  const probe=setInterval(()=>{if(acknowledged&&updateAcknowledged)clearInterval(probe);else {if(!acknowledged)send("probe");if(!updateAcknowledged)updateSend("probe")}},900);
  bridge.addEventListener("message",event=>{
    if(typeof event.data!=="string")return;
    const fields=event.data.split("\t");
    if(fields[0]===updatePrefix){updateAcknowledged=true;renderUpdate(fields);return;}
    if(fields[0]!==prefix)return;
    if(fields.length===2&&fields[1]==="available"){
      header.hidden=false;
      document.documentElement.setAttribute("data-warroom-desktop-chrome","");
      // The native host deliberately keeps WebView2 hidden during startup.
      // RAF may stop until it is visible; force a real layout measurement
      // and let the existing probe retry if the header has no geometry yet.
      const rect=header.getBoundingClientRect();
      if(rect.width>0&&rect.height>0)send("ready");
    }else if(fields.length===2&&fields[1]==="fallback"){
      header.hidden=true;
      document.documentElement.removeAttribute("data-warroom-desktop-chrome");
    }else if(fields.length===3&&fields[1]==="state"&&(fields[2]==="normal"||fields[2]==="maximized")){
      acknowledged=true;if(updateAcknowledged)clearInterval(probe);
      const maximized=fields[2]==="maximized",button=document.getElementById("desktop-window-maximize");
      header.dataset.windowState=maximized?"maximized":"normal";
      button.title=maximized?"Restore":"Maximize";button.setAttribute("aria-label",button.title);
    }
  });
  for(const button of header.querySelectorAll("button[data-chrome]"))
    button.addEventListener("click",event=>{if(event.isTrusted&&acknowledged)send(button.dataset.chrome)});
  send("probe");updateSend("probe");
})();
</script>
</body></html>)wrhtml";
        const auto replace=[&html](const wchar_t* from,const wchar_t* to){
            const auto at=html.find(from);if(at!=std::wstring::npos)html.replace(at,wcslen(from),to);
        };
        if(directChrome)
        {
            replace(L"<html lang=\"en\" data-warroom-theme=\"classic\">",L"<html lang=\"en\" data-warroom-theme=\"classic\" data-warroom-desktop-chrome>");
            replace(L"hidden data-window-state=\"normal\"",maximized?L"data-window-state=\"maximized\"":L"data-window-state=\"normal\"");
            if(maximized)replace(L"title=\"Maximize\" aria-label=\"Maximize\"",L"title=\"Restore\" aria-label=\"Restore\"");
        }
        if(palette&&palette->Valid()&&palette->mode!=1)
        {
            const wchar_t* names[]={L"--bg",L"--text",L"--accent",L"--line",L"--panel",L"--panel2",L"--muted"};
            std::wstring style=L"<style>:root{";
            for(size_t i=0;i<palette->colors.size();++i)
                style+=std::wstring(names[i])+L":"+desktop_title::HexColor(palette->colors[i])+L";";
            style+=L"--accent2:color-mix(in srgb,var(--accent) 76%,var(--text));"
                L"}body{background:var(--bg);color:var(--text)}"
                L".connection-overlay{background:color-mix(in srgb,var(--bg) 76%,transparent)}"
                L".connection-card{background:linear-gradient(145deg,var(--panel2),var(--panel));box-shadow:0 24px 80px #0008}"
                L".connection-overlay[data-state=disconnected] .connection-card{border-color:var(--red,#ef7777)}"
                L".connection-copy strong{color:var(--text)}.connection-copy span{color:var(--muted)}"
                L".connection-overlay:not([data-state=disconnected]) .connection-state{color:var(--accent);border-color:var(--line)}"
                L".connection-overlay:not([data-state=disconnected]) .connection-spinner{border-top-color:var(--accent)}</style>";
            replace(L"</head>",(style+L"</head>").c_str());
        }
        const bool starting=state==State::Starting;
        const bool pageUnavailable=state==State::PageUnavailable;
        replace(L"WR_STATE",starting?L"loading":L"disconnected");
        replace(L"WR_TITLE",starting?L"Starting WarRoom":pageUnavailable?L"WarRoom page could not load":L"Disconnected - waiting for server...");
        replace(L"WR_DETAIL",starting?L"Connecting to the local server and loading your workspace\u2026":pageUnavailable?
            L"The local server responded, but the WarRoom page did not load.\nRetrying automatically\u2026":
            L"The connection to the WarRoom server was lost.\nReconnecting automatically\u2026");
        replace(L"WR_LABEL",starting?L"LOADING":pageUnavailable?L"RETRYING":L"OFFLINE");
        return html;
    }
}
