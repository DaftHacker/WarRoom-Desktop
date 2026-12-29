const assert=require('node:assert/strict');
const fs=require('node:fs');
const vm=require('node:vm');
const path=require('node:path');
const root=path.resolve(__dirname,'..');
const source=fs.readFileSync(path.join(root,'WarRoomDesktop/src/DesktopDownloadPanelScript.h'),'utf8');
const main=fs.readFileSync(path.join(root,'WarRoomDesktop/src/main.cpp'),'utf8');
const native=fs.readFileSync(path.join(root,'WarRoomDesktop/src/DesktopDownloads.h'),'utf8');
assert.doesNotMatch(source,/[^\x00-\x7f]/,'Native script must be ASCII source; use JavaScript Unicode escapes');
const body=source.match(/LR"WRDL\(([\s\S]*?)\)WRDL"/)[1];
const script='(() => { const expectedOrigin="http://127.0.0.1:7860"'+body;
function fixture(origin='http://127.0.0.1:7860',iframe=false,hasBell=true,hasShortcut=true){
  const posted=[],listeners={},focuses=[];let closed=0;
  function node(tag){
    return {tag,id:'',className:'',textContent:'',hidden:false,children:[],attrs:{},events:{},
      append(...args){for(const child of args){child.parentElement=this;this.children.push(child);}},
      prepend(child){child.parentElement=this;this.children.unshift(child);},
      insertBefore(child,before){child.parentElement=this;this.children.splice(this.children.indexOf(before),0,child);},
      remove(){this.parentElement.children=this.parentElement.children.filter(x=>x!==this);},
      setAttribute(k,v){this.attrs[k]=v;},removeAttribute(k){delete this.attrs[k];if(k==='value')delete this.value;},
      addEventListener(k,v){this.events[k]=v;},focus(){focuses.push(this);},click(trusted=true){this.events.click?.({isTrusted:trusted,preventDefault(){},stopImmediatePropagation(){}});}};
  }
  const head=node('head'),page=node('body'),shell=node('div');shell.id='app-shell';page.append(shell);
  if(hasBell){const bell=node('button');bell.id='notification-bell';shell.append(bell);}
  if(hasShortcut){const notification=node('section');notification.id='notification-panel';const toggle=node('button');toggle.id='notification-downloads';toggle.textContent='Downloads';const progress=node('span');progress.id='notification-downloads-progress';progress.hidden=true;toggle.append(progress);notification.append(toggle);page.append(notification);}
  const walk=n=>[n,...n.children.flatMap(walk)];
  const all=()=>[...walk(head),...walk(page)];
  const document={head,body:page,createElement:node,getElementById:id=>all().find(n=>n.id===id)};
  const window={chrome:{webview:{postMessage:x=>posted.push(x),addEventListener:(k,v)=>listeners[k]=v}},openNotificationCenter:open=>{if(!open)closed++;}};
  window.top=iframe?{}:window;
  const context=vm.createContext({window,location:{origin},document});
  vm.runInContext(script,context);
  const send=(items,open=false)=>listeners.message?.({data:'WR_DESKTOP_DOWNLOAD/1\tstate\t'+(open?'1':'0')+'\t'+JSON.stringify(items)});
  return {posted,all,document,context,send,find:text=>all().find(n=>n.textContent===text),panel:document.getElementById('wr-desktop-download-panel'),toggle:document.getElementById('notification-downloads'),indicator:document.getElementById('notification-downloads-progress'),focuses,closed:()=>closed};
}
for(const config of [['https://elsewhere.invalid',false,true],['http://127.0.0.1:7860',true,true],['http://127.0.0.1:7860',false,false],['http://127.0.0.1:7860',false,true,false]]){
  const x=fixture(...config);assert.deepEqual(x.posted,[]);assert.equal(x.panel,undefined);
}
const x=fixture();assert.deepEqual(x.posted,['WR_DESKTOP_DOWNLOAD/1\tready']);
assert.equal(x.panel.hidden,true);assert.equal(x.toggle.hidden,false);
assert.equal(x.toggle.textContent,'Downloads');assert.equal(x.document.getElementById('wr-desktop-download-toggle'),undefined);
assert.equal(x.toggle.attrs['aria-controls'],x.panel.id);
x.toggle.click(false);assert.equal(x.panel.hidden,true);
x.toggle.click();assert.equal(x.panel.hidden,false);assert.equal(x.closed(),1);
assert.equal(x.focuses.at(-1).attrs['aria-label'],'Close downloads');assert.ok(x.find('No downloads recorded in this WarRoom session. All downloads opens browser history.'));
x.find('×').click();assert.equal(x.panel.hidden,true);assert.equal(x.focuses.at(-1).id,'notification-bell');
const item={id:'1',name:'<img onerror=alert(1)>.md',state:'downloading',received:512,total:1024};
x.send([item],true);
assert.equal(x.panel.hidden,false);assert.equal(x.toggle.hidden,false);assert.equal(x.indicator.hidden,false);assert.equal(x.indicator.textContent,'1 active');
assert.ok(x.find(item.name));assert.equal(x.all().find(n=>n.tag==='progress').value,.5);
const cancel=x.find('Cancel');cancel.click(false);assert.equal(x.posted.length,1);
cancel.click();assert.equal(x.posted.at(-1),'WR_DESKTOP_DOWNLOAD/1\tcancel\t1');
x.send([{...item,state:'completed',received:1024}]);
assert.equal(cancel.hidden,true);assert.equal(x.indicator.hidden,true);
assert.ok(x.find('Complete \u00b7 1.0 KB'));
const folder=x.find('Show in folder');assert.equal(folder.hidden,false);folder.click();
assert.equal(x.posted.at(-1),'WR_DESKTOP_DOWNLOAD/1\tfolder\t1');
x.find('×').click();assert.equal(x.panel.hidden,true);
x.send([{...item,state:'interrupted'}]);assert.equal(x.panel.hidden,true);
assert.equal(folder.hidden,true);x.toggle.click();assert.equal(x.panel.hidden,false);
x.find('All downloads').click();assert.equal(x.posted.at(-1),'WR_DESKTOP_DOWNLOAD/1\tmore');assert.equal(x.panel.hidden,true);
x.send([{...item,id:'2',total:-1}],true);assert.equal(x.panel.hidden,false);
assert.equal(x.all().find(n=>n.tag==='progress').value,undefined);
vm.runInContext(script,x.context);assert.equal(x.all().filter(n=>n.id==='wr-desktop-download-panel').length,1);assert.equal(x.all().filter(n=>n.id==='notification-downloads').length,1);assert.equal(x.document.getElementById('wr-desktop-download-toggle'),undefined);
assert.match(source,/var\(--desktop-chrome-height,0px\) \+ 12px/);
assert.match(native,/if\(!Ready\(\)\|\|!dialog_\|\|!args\)return S_OK/);
assert.match(native,/put_Handled\(TRUE\)/);
assert.doesNotMatch(native,/put_ResultFilePath|args->put_Cancel|ShellExecute/);
assert.match(native,/state==COREWEBVIEW2_DOWNLOAD_STATE_COMPLETED/);
assert.match(native,/put_DefaultDownloadDialogMargin\(margin\)/);
assert.ok(main.indexOf('downloads_.Layout(GetDpiForWindow')<main.indexOf('webViewController_->put_Bounds(bounds)'));
assert.match(main,/trusted&&CurrentChatSource\(\)==messageOrigin&&downloads_\.Message\(message\)/);
console.log('Desktop download panel: theme placement, origin/iframe gate, progress, safe actions, fallback and duplicate injection checks passed.');
