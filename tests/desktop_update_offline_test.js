const path=require("node:path");
const vm=require('node:vm'),assert=require('node:assert/strict'),fs=require('node:fs');
function fixture(){
 const nodes=new Map(),wire=[],listeners=new Map();
 function element(id){if(!nodes.has(id))nodes.set(id,{hidden:true,disabled:false,open:false,textContent:"",dataset:{state:"loading"},events:{},
 addEventListener(n,f){this.events[n]=f},close(){this.open=false},querySelectorAll(){return []},getBoundingClientRect(){return {width:100,height:40}},setAttribute(){},removeAttribute(){}});return nodes.get(id);}
 const bridge={postMessage:m=>wire.push(m),addEventListener:(name,fn)=>{const a=listeners.get(name)||[];a.push(fn);listeners.set(name,a)}};
 const receive=(data)=>listeners.get("message").forEach(fn=>fn({data}));
 const click=(id,trusted=true)=>element(id).events.click({isTrusted:trusted,currentTarget:element(id)});
 const document={documentElement:element("html"),getElementById:element};
 const context={$:element,window:{chrome:{webview:bridge},addEventListener(){}},document,MutationObserver:class{constructor(fn){this.fn=fn}observe(){}disconnect(){}},setInterval:()=>1,clearInterval(){},setTimeout(){},desktopChromeActive:()=>true,showDesktopAwareDialog:d=>{d.open=true},nativeBrowserBounds(){},console};
 return {element,bridge,receive,click,wire,context};
}
const p="WR_DESKTOP_UPDATE/1",message=(state,offer)=>[p,state,"0.1.0","0.2.0","Status",offer].join("\t");
{
 const f=fixture();vm.runInNewContext((()=>{const header=fs.readFileSync(path.join(__dirname,"../WarRoomDesktop/src/StartupConnection.h"),"utf8");assert.ok([...header].every(c=>c.codePointAt(0)<128),"Embedded offline HTML must not depend on MSVC source encoding");assert.ok(!header.includes("offline-update-spinner"),"Update UI must not flash a spinner");assert.ok(header.includes('id="offline-connection-card" class="connection-card">\n    <div class="connection-spinner"'),"Normal reconnect spinner remains");return header.slice(header.indexOf("<script>")+8,header.indexOf("</script>"));})(),f.context);
 assert.ok(f.wire.includes(p+"\tprobe"));
 f.receive(message("available","1"));assert.equal(f.element("offline-connection-card").hidden,true);assert.equal(f.element("offline-desktop-update").hidden,false);
 assert.equal(f.element("offline-update-version").textContent,"Version 0.1.0 \u2192 0.2.0");
 f.click("offline-update-later");assert.equal(f.wire.at(-1),p+"\tdismiss");
 f.receive(message("available","0"));assert.equal(f.element("offline-connection-card").hidden,false);assert.equal(f.element("offline-desktop-update").hidden,true);
 f.receive(message("available","1"));f.click("offline-update-install");assert.equal(f.wire.at(-1),p+"\tinstall");
 assert.equal(f.element("offline-update-install").disabled,true);const submitted=f.wire.length;f.click("offline-update-install");assert.equal(f.wire.length,submitted);
 f.receive(message("downloading","1"));assert.equal(f.element("offline-update-later").disabled,true);assert.equal(f.element("offline-update-install").disabled,true);
 assert.equal(f.element("offline-update-title").textContent,"Updating WarRoom Desktop\u2026");
 f.receive(message("restarting","1"));assert.equal(f.element("offline-update-install").disabled,true);assert.equal(f.element("offline-update-later").disabled,true);assert.equal(f.element("offline-desktop-update").hidden,false);
}
console.log("Desktop offline update checks passed");
