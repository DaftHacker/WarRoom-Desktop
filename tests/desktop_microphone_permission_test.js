// Verify the native permission bridge remains narrowly scoped and only
// restores the default microphone prompt. Real Win32 compile runs separately.
const fs=require("node:fs"),path=require("node:path"),assert=require("node:assert/strict");
const main=fs.readFileSync(path.join(__dirname,"../WarRoomDesktop/src/main.cpp"),"utf8");
const source=main.slice(main.indexOf("bool MicrophonePermissionSource("),main.indexOf("void ConfigureWebView()"));
assert.match(main,/if\(HandleDesktopMicrophonePermission\(messageOrigin,message\)\)return S_OK/);
assert.match(source,/localBackend_&&!waitingForBackend_&&!OfflineSource\(source\)/);
assert.match(source,/native_browser::LocalOrigin\(origin\)&&native_browser::Origin\(source\)==origin/);
assert.match(source,/CurrentChatSource\(\)==source/);
assert.match(source,/if\(!MicrophonePermissionSource\(source\)\|\|message.size\(\)>32\)return true/);
assert.match(source,/action!=L"probe"&&action!=L"reset"/);
assert.match(source,/if\(action==L"probe"\)\{reply\(L"available"\);return true;\}/);
assert.match(source,/SetPermissionState\(COREWEBVIEW2_PERMISSION_KIND_MICROPHONE,\s*origin.c_str\(\),COREWEBVIEW2_PERMISSION_STATE_DEFAULT,/);
assert.equal((source.match(/SetPermissionState\(/g)||[]).length,1);
assert.doesNotMatch(source,/COREWEBVIEW2_PERMISSION_STATE_ALLOW|COREWEBVIEW2_PERMISSION_STATE_DENY|ClearBrowsingData/);
assert.match(source,/if\(MicrophonePermissionSource\(source\)&&webView_\)/);
assert.match(main,/ComPtr<ICoreWebView2Profile4> MicrophonePermissionProfile\(\)const/);
console.log("Desktop microphone permission scoping checks passed");
