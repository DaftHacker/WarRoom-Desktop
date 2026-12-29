#pragma once

namespace desktop_downloads
{
    inline constexpr wchar_t kScriptPrefix[]=L"(() => { const expectedOrigin=";
    inline constexpr wchar_t kScript[]=LR"WRDL(
;
  if (window.top!==window || location.origin!==expectedOrigin || !window.chrome?.webview) return;
  const bridge=window.chrome.webview, prefix='WR_DESKTOP_DOWNLOAD/1';
  const send=(action,id='')=>bridge.postMessage(prefix+'\t'+action+(id?'\t'+id:''));
  if (document.getElementById('wr-desktop-download-panel')) { send('ready'); return; }
  const bell=document.getElementById('notification-bell');
  const toggle=document.getElementById('notification-downloads');
  if (!document.getElementById('app-shell') || !bell || !toggle) return;
  const make=(tag,cls,text)=>{
    const node=document.createElement(tag);
    if(cls)node.className=cls;
    if(text!==undefined)node.textContent=text;
    return node;
  };
  const style=make('style');
  style.textContent=
    '#wr-desktop-download-panel{position:fixed;z-index:9100;top:calc(var(--desktop-chrome-height,0px) + 12px);right:16px;width:min(400px,calc(100vw - 32px));max-height:calc(100dvh - var(--desktop-chrome-height,0px) - 24px);overflow:auto;background:var(--panel,#101a2a);color:var(--text,#e4edf8);border:1px solid var(--line,#354760);border-radius:12px;box-shadow:0 12px 30px #0006;padding:12px;font:inherit;box-sizing:border-box;}' +
    '#wr-desktop-download-panel[hidden],#wr-desktop-download-panel [hidden]{display:none!important}' +
    '#wr-desktop-download-panel .wr-dl-header{display:flex;align-items:center;justify-content:space-between;gap:10px;margin-bottom:10px}' +
    '#wr-desktop-download-panel .wr-dl-heading{font-size:15px;font-weight:700;margin:0;color:var(--text,#e4edf8)}' +
    '#wr-desktop-download-panel .wr-dl-actions{display:flex;gap:6px;align-items:center;flex-wrap:wrap}' +
    '#wr-desktop-download-panel button{cursor:pointer;color:var(--text,#e4edf8);background:var(--panel2,#1b293c);border:1px solid var(--line,#354760);border-radius:7px;padding:5px 9px;font:inherit;font-size:12px}' +
    '#wr-desktop-download-panel button:hover{border-color:var(--accent,#5de2d0)}' +
    '#wr-desktop-download-panel .wr-dl-row{border-top:1px solid var(--line,#354760);padding:10px 2px;display:grid;gap:7px}' +
    '#wr-desktop-download-panel .wr-dl-name{font-size:13px;font-weight:600;overflow-wrap:anywhere}' +
    '#wr-desktop-download-panel .wr-dl-status{font-size:12px;color:var(--muted,#8da4bd)}' +
    '#wr-desktop-download-panel progress{width:100%;height:7px;accent-color:var(--accent,#5de2d0)}';
  document.head.append(style);
  const panel=make('section');
  panel.id='wr-desktop-download-panel';panel.hidden=true;
  panel.setAttribute('role','region');panel.setAttribute('aria-label','Desktop downloads');
  const header=make('div','wr-dl-header');
  const title=make('h3','wr-dl-heading','Downloads');
  const actions=make('div','wr-dl-actions');
  function button(label,handler){const b=make('button',null,label);b.type='button';b.addEventListener('click',event=>{if(event.isTrusted)handler();});return b;}
  toggle.setAttribute('aria-controls',panel.id);
  toggle.setAttribute('aria-expanded','false');
  function show(open,focus=false){
    panel.hidden=!open;toggle.setAttribute('aria-expanded',String(open));
    if(focus){if(open)close.focus();else bell.focus();}
  }
  // Capture the actual trusted click before legacy WarRoom pages can route it
  // to model downloads. The existing Notification header is the only launcher.
  toggle.addEventListener('click',event=>{
    if(!event.isTrusted)return;
    event.preventDefault();event.stopImmediatePropagation();
    if(typeof window.openNotificationCenter==='function')window.openNotificationCenter(false);
    show(true,true);
  },true);
  const more=button('All downloads',()=>{show(false,true);send('more');});
  const close=button('\u00d7',()=>show(false,true));close.setAttribute('aria-label','Close downloads');
  actions.append(more,close);header.append(title,actions);panel.append(header);
  const list=make('div');list.setAttribute('aria-live','polite');
  const empty=make('p','wr-dl-status','No downloads recorded in this WarRoom session. All downloads opens browser history.');
  list.append(empty);panel.append(list);document.body.append(panel);
  panel.addEventListener('keydown',event=>{if(event.key==='Escape'){event.stopPropagation();show(false,true);}});
  const rows=new Map();
  const bytes=n=>{
    if(!Number.isFinite(n)||n<0)return '';
    if(n<1024)return Math.floor(n)+' B';
    if(n<1048576)return (n/1024).toFixed(1)+' KB';
    if(n<1073741824)return (n/1048576).toFixed(1)+' MB';
    return (n/1073741824).toFixed(1)+' GB';
  };
  function update(items,open) {
    const valid=items.filter(item=>item&&/^\d{1,20}$/.test(String(item.id))&&typeof item.name==='string'&&['downloading','completed','interrupted'].includes(item.state)).slice(0,20);
    const ids=new Set(valid.map(item=>item.id));
    for(const [id,row] of rows){if(!ids.has(id)){row.root.remove();rows.delete(id);}}
    for(const item of [...valid].reverse()){
      let row=rows.get(item.id);
      if(!row){
        const root=make('article','wr-dl-row'),name=make('div','wr-dl-name'),status=make('div','wr-dl-status');
        const progress=make('progress');progress.max=1;
        const controls=make('div','wr-dl-actions');
        const cancel=button('Cancel',()=>send('cancel',item.id));
        const folder=button('Show in folder',()=>send('folder',item.id));
        controls.append(cancel,folder);root.append(name,status,progress,controls);list.prepend(root);
        row={root,name,status,progress,cancel,folder};rows.set(item.id,row);
      }
      const name=item.name.slice(0,200);if(row.name.textContent!==name)row.name.textContent=name;
      row.progress.hidden=item.state!=='downloading';
      if(item.total>0)row.progress.value=Math.min(1,Math.max(0,item.received/item.total));
      else row.progress.removeAttribute('value');
      const status=item.state==='completed'?'Complete \u00b7 '+bytes(item.received):
        item.state==='interrupted'?'Interrupted \u00b7 open All downloads for details':
        bytes(item.received)+(item.total>0?' / '+bytes(item.total):'');
      if(row.status.textContent!==status)row.status.textContent=status;
      row.cancel.hidden=item.state!=='downloading';row.folder.hidden=item.state!=='completed';
    }
    empty.hidden=valid.length>0;
    if(typeof window.updateDesktopDownloadShortcut==='function')window.updateDesktopDownloadShortcut(valid);
    else{
      // Older WebUI builds still get a correct native-only count.
      const active=valid.filter(item=>item.state==='downloading');
      const indicator=document.getElementById('notification-downloads-progress');
      if(indicator){indicator.hidden=!active.length;indicator.textContent=active.length?active.length+' active':'';}
      const description='Open downloads'+(active.length?' - '+active.length+' active':'');
      toggle.title=description;toggle.setAttribute('aria-label',description);
    }
    if(open&&valid.length)show(true);
  }
  bridge.addEventListener('message',event=>{
    const data=event.data;
    if(typeof data!=='string'||!data.startsWith(prefix+'\tstate\t'))return;
    const rest=data.slice((prefix+'\tstate\t').length),split=rest.indexOf('\t');
    if(split<0||rest.length>60000)return;
    let items;try{items=JSON.parse(rest.slice(split+1));}catch{return;}
    if(Array.isArray(items))update(items,rest.slice(0,split)==='1');
  });
  send('ready');
})()
)WRDL";
}
