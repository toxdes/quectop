'use strict';
import {spans,files,liveFile,disksFile,maxSnapshotBytes,historyLength,decodeLive,decodeHistory,decodeDisks,skipped as damagedRecords} from './codec.js';
import {age,colorNames} from './format.js';
import gripIcon from './icons/grip-vertical.svg' with {type:'text'};
import closeIcon from './icons/x.svg' with {type:'text'};
import {view,createTile,draw,metricKeys,metricLabel,isChart,clearInspection,queueInspection,setCharted} from './tiles.js';

const $=id=>document.getElementById(id);
const h=(tag,className,...children)=>{const e=document.createElement(tag);if(className)e.className=className;e.append(...children);return e;};
const range=$('range'),views=$('views'),statusLine=$('status'),grid=$('tiles'),edit=$('edit'),share=$('share'),nameInput=$('board-name');
const noProbes=Error('No connected devices');
const MAX_BOARDS=64,MAX_TILES=128,MAX_BOARD_NAME=40;
const validHost=id=>typeof id==='string'&&/^[A-Za-z0-9_-][A-Za-z0-9_.-]{0,63}$/.test(id);
/* A view is a board: a named list of [host, metric] tiles. A device page is
 * a board of one device's tiles; its layout is stored without the host, as
 * [metric] or [metric, col, row], and no layout means every metric.
 * The URL holds the view, so a link reproduces it; saved boards and layouts
 * live in the hub or localStorage. saved is the board index, or -1. */
let current=fromURL(),boards=loadBoards(),layouts=loadLayouts(),editing=false,adding=true,boardError='',returnTo='';
let hosts=[],hostsText='',tiles=[],pollTimer,requestController,refreshError=null,frame=0;
const sources=new Map();

function validTile(entry) {
  if(!Array.isArray(entry)||(entry.length!==2&&entry.length!==4))return false;
  const [host,metric,col,row]=entry;
  return validHost(host)&&metricKeys.includes(metric)&&(entry.length===2||
    Number.isInteger(col)&&col>=1&&col<=6&&Number.isInteger(row)&&row>=1&&row<=3*MAX_TILES);
}

function fromURL() {
  const query=new URLSearchParams(location.search);
  if(!query.has('board')){const host=query.get('host');return {kind:'device',host:validHost(host)?host:''};}
  const tiles=(query.get('tiles')||'').split(',',MAX_TILES).map(item=>item.split('~',3))
    .map(([host,metric,cell])=>/^\d+\.\d+$/.test(cell)?[host,metric,...cell.split('.').map(Number)]:[host,metric]).filter(validTile);
  return {kind:'board',name:query.get('board').slice(0,MAX_BOARD_NAME)||'board1',tiles,saved:-1};
}
function toURL() {
  const query=current.kind==='device'?(current.host?'?host='+encodeURIComponent(current.host):'?')
    :'?board='+encodeURIComponent(current.name)+'&tiles='+current.tiles.map(([host,metric,col,row])=>encodeURIComponent(host)+'~'+metric+(col?'~'+col+'.'+row:'')).join(',');
  history.replaceState(null,'',query);
}
function loadBoards() {
  try{
    const stored=JSON.parse(localStorage.getItem('quectop-boards'));
    if(Array.isArray(stored))return stored.slice(0,MAX_BOARDS).filter(b=>typeof b?.name==='string'&&b.name.trim()&&Array.isArray(b.tiles))
      .map(b=>({name:b.name.slice(0,MAX_BOARD_NAME),tiles:b.tiles.slice(0,MAX_TILES).filter(validTile)}));
  }catch{}
  return [];
}
const validLayout=(id,list)=>Array.isArray(list)&&list.length<=MAX_TILES&&list.every(entry=>Array.isArray(entry)&&validTile([id,...entry]));
// OOM kills stays out of the default so summaries fill one row; it can be added.
const defaultLayout=metricKeys.filter(metric=>metric!=='oom').map(metric=>[metric]);
// A device page shows, edits and stores only metrics the device reports.
const reported=(id,list)=>list.filter(([metric])=>available(hostMask(id),metric));
const layoutOf=id=>reported(id,layouts.get(id)||defaultLayout).map(entry=>[id,...entry]);
function loadLayouts() {
  try{
    const stored=JSON.parse(localStorage.getItem('quectop-layouts'));
    if(stored&&typeof stored==='object')return new Map(Object.entries(stored).filter(([id,list])=>validHost(id)&&validLayout(id,list)));
  }catch{}
  return new Map();
}
function storeLayouts(next) {
  try{localStorage.setItem('quectop-layouts',JSON.stringify(Object.fromEntries(next)));}catch{return false;}
  layouts=next;
  return true;
}
function storeBoards(next) {
  try{localStorage.setItem('quectop-boards',JSON.stringify(next));}catch{return false;}
  boards=next;
  return true;
}
let role='',revision=null,deviceOrder=[],aliases=new Map(),saving=false;
async function sharedBoards(){
  const response=await fetch('/boards.bin',{cache:'no-store'});
  if(!response.ok)throw Error('Cannot load shared boards');
  const bytes=new Uint8Array(await response.arrayBuffer());
  const config=bytes.length?JSON.parse(new TextDecoder().decode(bytes.subarray(4))):{boards:[],devices:[]};
  if(!Array.isArray(config.boards)||config.boards.length>MAX_BOARDS||
    !config.boards.every(b=>typeof b.name==='string'&&b.name.length<=MAX_BOARD_NAME&&
      Array.isArray(b.tiles)&&b.tiles.length<=MAX_TILES&&b.tiles.every(validTile))||
    !Array.isArray(config.devices)||!config.devices.every(([id,label,layout])=>validHost(id)&&typeof label==='string'&&(layout===undefined||validLayout(id,layout))))
    throw Error('Invalid shared boards');
  boards=config.boards;
  deviceOrder=config.devices.map(([id])=>id);
  aliases=new Map(config.devices.map(([id,label])=>[id,label]));
  layouts=new Map(config.devices.filter(([,,layout])=>layout).map(([id,,layout])=>[id,layout]));
  revision=bytes.length?new DataView(bytes.buffer).getUint32(0,true):0;
  render();
}
async function persist(next,order=deviceOrder,labels=aliases,saved=layouts){
  if(role!=='admin'||revision===null||saving)return false;
  saving=true;
  try{
    const ids=[...new Set([...order,...saved.keys()])];
    const text=JSON.stringify({boards:next,devices:ids.map(id=>[id,labels.get(id)||'',...(saved.has(id)?[saved.get(id)]:[])])});
    const payload=new TextEncoder().encode(text),body=new Uint8Array(4+payload.length);
    new DataView(body.buffer).setUint32(0,revision,true);body.set(payload,4);
    const r=await fetch('/boards.bin',{method:'POST',headers:{'X-Quectop':'1'},body,redirect:'error'});
    if(!r.ok)return false;
    revision++;boards=next;deviceOrder=ids;aliases=labels;layouts=saved;
    return true;
  }catch{return false;}finally{saving=false;}
}
const ordered=list=>[...new Set([...deviceOrder.filter(id=>list.includes(id)),...list])];
const hostInfo=id=>hosts.find(x=>x.id===id);
/* A device shows its label, or the name it was added with; the hostname it reports is shown beside. */
const hostName=id=>aliases.get(id)||id;
// Older host indexes have no mask. Keep their existing tiles visible.
const hostMask=id=>hostInfo(id)?.mask??-1;
const requiresMask={swap:32,temp:64,temperature:64,pressure:14,frequency:128,network:256,traffic:256,services:512,disks:1024,oom:4096,swapio:16384,io:8192,busy:32768,latency:8192};
function available(mask,key) {
  const bits=requiresMask[key];
  return !bits||Boolean(mask&bits);
}
const metricsFor=id=>metricKeys.filter(key=>available(hostMask(id),key));

function source(id) {
  let src=sources.get(id);
  if(!src)sources.set(id,src={id,mask:hostMask(id),state:null,visible:[],history:null,skipped:0,disks:null,diskError:'',iface:0,drive:0,changedAt:0,error:null,
    touch(){for(const t of tiles)if(t.src===src)t.update();queueDraw();}});
  return src;
}
function render() {
  clearInspection();
  refreshPicker=null;
  if(current.kind==='device'&&!editing)current.tiles=current.host?layoutOf(current.host):[];
  const board=current.kind==='board',list=current.tiles;
  const retained=new Map();
  for(const [host,metric] of list)retained.set(host,retained.get(host)||isChart(metric));
  for(const [id,src] of sources) {
    if(!retained.has(id))sources.delete(id);
    else if(!retained.get(id)){src.history=null;src.visible=[];src.pending=[];src.skipped=0;}
  }
  tiles=list.map(([host,metric,col,row])=>{const t=createTile(metric,source(host),board||editing?hostName(host):'');t.optional=!board;pin(t,col,row);return t;});
  grid.classList.toggle('overview',!board);
  if(editing)tiles.forEach(decorate);
  grid.replaceChildren(...tiles.map(t=>t.el),...(editing?[addTile()]:[]));
  setCharted(tiles.filter(t=>isChart(t.metric)));
  edit.hidden=role&&role!=='admin'||!board&&!current.host;$('delete').hidden=!editing||!board||current.saved<0;$('cancel-edit').hidden=!editing;
  edit.setAttribute('aria-pressed',String(editing));
  edit.setAttribute('aria-label',!board?(editing?'Save layout':'Edit layout'):editing?(current.saved<0?'Save as new board':'Save board'):'Edit board');
  nameInput.hidden=!editing||!board;$('title').hidden=editing&&board;
  fillViews();updateAll();
}
function fillViews() {
  const option=(value,label)=>new Option(label,value),group=(label,...options)=>{const g=h('optgroup','',...options);g.label=label;return g;};
  const unsaved=current.kind==='board'&&current.saved<0;
  const add=option('new','New board');add.disabled=role&&role!=='admin'||boards.length>=MAX_BOARDS;
  views.replaceChildren(group('Devices',...ordered(hosts.map(x=>x.id)).map(id=>option('h:'+id,hostName(id)+(hosts.find(x=>x.id===id).connected?'':' (offline)')))),
    group('Boards',...boards.map((b,i)=>option('b:'+i,b.name)),...(unsaved?[option('b:-1',current.name+' (unsaved)')]:[]),add));
  views.value=current.kind==='device'?'h:'+current.host:'b:'+current.saved;
}
function updateAll() {
  for(const t of tiles) {
    if(t.host){
      t.el.hidden=!editing&&!available(t.src.mask,t.metric);
      if(t.el.hidden)continue;
    }
    t.update();
    if(t.host){const issue=sourceIssue(t.src);t.host.textContent=hostName(t.src.id)+(issue?' - '+issue:'');t.host.title=issue?t.host.textContent:'';t.host.dataset.state=issue?'error':'ok';}
  }
  const src=current.kind==='device'&&sources.get(current.host),s=src&&src.state;
  $('host').textContent=current.kind==='board'?current.name:hostName(current.host)||'Overview';
  document.title=($('host').textContent?$('host').textContent+' - ':'')+'quectop';
  $('detail').textContent=s?'Sample '+s.interval/1000+'s - '+src.visible.length+' windows - '+age(s.widths[view.index]*1000)+'/window'+(src.skipped?' - '+src.skipped+' damaged records skipped':''):'';
  status();queueDraw();
}
function quietTime(src){return Date.now()-src.changedAt;}
function stale(src) {
  const {interval,publish}=src.state;
  return quietTime(src)>Math.max(90000,3*Math.ceil(publish/interval)*interval);
}
function sourceIssue(src) {
  if(refreshError||src.error||src.diskError)return 'refresh failed';
  if(!hosts.find(x=>x.id===src.id)?.connected)return 'offline';
  if(!src.state)return 'awaiting data';
  return stale(src)?'stale':'';
}
function status() {
  if(boardError) {
    statusLine.dataset.state='error';statusLine.textContent=boardError;statusLine.title='';return;
  }
  if(refreshError) {
    const cached=[...sources.values()].some(src=>src.state);
    statusLine.dataset.state='error';
    statusLine.textContent=cached?'Refresh failed - showing last snapshot':refreshError===noProbes?(role==='admin'?'No devices yet. Open Settings to add one.':refreshError.message):'Cannot load data from quectop-hub';
    statusLine.title=refreshError.message;
    return;
  }
  if(current.kind==='board') {
    const issues=[],counts=new Map();
    let cached=false;
    for(const src of sources.values()) {
      const issue=sourceIssue(src);
      if(!issue)continue;
      counts.set(issue,(counts.get(issue)||0)+1);
      const reason=src.error?.message||src.diskError;
      issues.push(hostName(src.id)+' - '+issue+(reason?' - '+reason:''));
      cached||=Boolean(src.state);
    }
    const size=sources.size,down=issues.length;
    statusLine.dataset.state=down?'error':size?'ok':'';
    statusLine.textContent=size?size+(size===1?' device':' devices')+(down?' - '+[...counts].map(([label,count])=>count+' '+label).join(', ')+(cached?' - showing last data':''):' connected'):editing?'Add tiles below':'Empty board';
    statusLine.title=issues.join('\n');return;
  }
  const src=sources.get(current.host),s=src?.state,connected=hosts.find(x=>x.id===current.host)?.connected;
  if(src?.error){statusLine.dataset.state='error';statusLine.textContent=s?'Refresh failed - showing last snapshot':'Cannot load data from quectop-hub';statusLine.title=src.error.message;return;}
  if(!s){statusLine.dataset.state='';statusLine.textContent='Loading data';statusLine.title='';return;}
  /* Freshness uses only the browser clock: the device clock may be wrong. */
  const delayed=stale(src);
  statusLine.dataset.state=!connected||delayed?'error':'ok';
  const hostname=s.hostname&&s.hostname!==hostName(current.host)?'hostname: '+s.hostname+' - ':'';
  statusLine.textContent=hostname+'uptime: '+age(s.uptime)+(!connected?' - offline':delayed?' - no new data for '+age(quietTime(src)):' - connected');
  statusLine.title=!connected?'The hub has no connection from this device.':delayed?'The device is connected, but no new data has arrived.':'';
}
function redraw() {
  const count=Math.max(2,...[...sources.values()].map(src=>Math.max(src.state?.cores||0,src.state?.frequencies||0)));
  if(view.colors?.theme!==theme+font||view.colors.palette.length!==count) {
    const style=getComputedStyle(document.documentElement),lightness=style.getPropertyValue('--series-lightness').trim();
    view.colors={theme:theme+font,font:style.getPropertyValue('--font').trim(),grid:style.getPropertyValue('--grid'),muted:style.getPropertyValue('--muted'),
      palette:Array.from({length:count},(_,k)=>k<colorNames.length?style.getPropertyValue(colorNames[k]).trim():'hsl('+((k*137.508)%360).toFixed(1)+' 55% '+lightness+')')};
  }
  for(const t of tiles)if(!t.el.hidden&&isChart(t.metric))draw(t);
  queueInspection();
}
function queueDraw(){if(!frame)frame=requestAnimationFrame(()=>{frame=0;redraw();});}

async function request(name,signal) {
  const response=await fetch(name,{cache:'no-cache',signal:AbortSignal.any([signal,AbortSignal.timeout(10000)])});
  if(response.status===401&&name==='hosts.txt'&&response.headers.get('WWW-Authenticate')===null)
    location.replace('/login');
  if(name==='hosts.txt'&&response.headers.has('X-Quectop-Role')){
    const button=$('account');
    role=response.headers.get('X-Quectop-Role');
    const admin=role==='admin',guest=role==='guest';
    if(revision===null)await sharedBoards();
    if(!admin&&panel.open)panel.close();
    button.hidden=false;
    $('open-settings').hidden=!admin;
    /* A guest browses without a password; only admins need to sign in. */
    button.textContent=guest?'Sign in':'Sign out';
    button.onclick=guest?()=>location.assign('/login'):async()=>{
      const result=await fetch('/logout',{method:'POST',headers:{'X-Quectop':'1'}});
      if(result.ok)location.replace('/');
    };
  }
  if(!response.ok)throw Error(name+': HTTP '+response.status);
  return response;
}
async function download(id,name,signal,expected) {
  const limit=expected??maxSnapshotBytes;
  const invalid=()=>Error(name+' has an unexpected length');
  if(limit>256*1024*1024)throw invalid();
  const response=await request('h/'+encodeURIComponent(id)+'/'+name,signal);
  const length=response.type==='cors'||response.headers.has('Content-Encoding')?null:response.headers.get('Content-Length');
  const announced=length===null?null:Number(length);
  if(announced!==null&&(!Number.isSafeInteger(announced)||announced<0||announced>limit||expected!==undefined&&announced!==expected)){
    void response.body?.cancel().catch(()=>{});
    throw invalid();
  }
  const reader=response.body?.getReader();
  if(!reader)throw invalid();
  let data=new Uint8Array(announced??0),size=0;
  try {
    for(;;) {
      const {done,value}=await reader.read();
      if(done)break;
      const end=size+value.byteLength;
      if(end>limit){void reader.cancel().catch(()=>{});throw invalid();}
      if(end>data.length){const grown=new Uint8Array(Math.min(limit,Math.max(end,data.length*2)));grown.set(data);data=grown;}
      data.set(value,size);size=end;
    }
  }finally{reader.releaseLock();}
  signal.throwIfAborted();
  if(expected!==undefined&&size!==expected)throw invalid();
  return size===data.length?data.buffer:data.buffer.slice(0,size);
}
/* Hub lines: id, connected (0/1), hostname, optional metric mask. */
async function loadHosts(signal) {
  const text=await (await request('hosts.txt',signal)).text();
  signal.throwIfAborted();
  if(text===hostsText)return;
  hostsText=text;
  hosts=text.split('\n').map(line=>{const[id,connected,name,mask]=line.split('\t');return{id,connected:connected==='1',name:name||id,mask:Number(mask??-1)};}).filter(x=>validHost(x.id));
  if(panel.open&&role==='admin')listDevices();
  if(current.kind==='device'&&!hosts.some(x=>x.id===current.host)){
    const pick=hosts.find(x=>x.connected)||hosts[0];
    if(pick){current.host=pick.id;toURL();render();return;}
  }
  const changed=current.kind==='device'&&sources.get(current.host)?.mask!==hostMask(current.host);
  for(const src of sources.values())src.mask=hostMask(src.id);
  if(changed){render();return;}
  refreshPicker?.();
  fillViews();
}
/* Fetches what the view's tiles of one device need: the live snapshot,
 * history only for charts, capacities only for a Disks tile. */
async function load(src,index,need,signal) {
  const next=decodeLive(await download(src.id,liveFile,signal));next.index=index;
  if(need.chart) {
    const active=next.active[index],key=[index,next.points,next.interval,next.cores,next.idBits,next.frequencies,next.frequencyBits,next.interfaces,next.metadataHash,next.committed[index]].join(':');
    if(src.history?.key!==key){const data=decodeHistory(await download(src.id,files[index],signal,historyLength(next,index)),index,next);src.history={key,data};src.skipped=damagedRecords;}
    const cutoff=next.latestTime-spans[index]*1000,width=next.widths[index]*1000;
    const recent=index===0?next.pending.slice():[];if(active)recent.push(active);
    const first=recent.length?recent[0].start:Infinity,newest=active?.start??next.latestTime,rows=[];
    for(const r of src.history.data)if(r.start+width>cutoff&&r.start<first&&r.start<=newest)rows.push(r);
    for(const r of recent)if(r.start+width>cutoff)rows.push(r);
    src.pending=rows.length>next.points?rows.slice(-next.points):rows;
  }else src.pending=[];
  if(need.disks&&(!src.disks||src.disks.generated!==next.disksGenerated)){
    try{const snapshot=decodeDisks(await download(src.id,disksFile,signal));if(snapshot.generated>=next.disksGenerated){src.disks=snapshot;src.diskError='';}}
    catch(error){signal.throwIfAborted();src.diskError=error.message;}
  }
  if(!need.disks||src.disks?.generated===next.disksGenerated)src.diskError='';
  next.active=next.pending=null; // visible rows keep the buckets the charts use
  if(next.generated!==src.state?.generated)src.changedAt=Date.now();
  if(src.iface>=next.interfaces)src.iface=0;
  if(src.drive>=next.drives)src.drive=0;
  return next;
}
async function refresh() {
  clearTimeout(pollTimer);if(document.hidden||requestController)return;
  requestController=new AbortController();const {signal}=requestController;
  const index=Number(range.value);let failure=null;
  try {
    try{await loadHosts(signal);refreshError=null;}
    catch(error){if(signal.aborted)return;refreshError=error;throw error;}
    if(current.kind==='device'&&!current.host)throw noProbes;
    const needs=new Map();
    for(const t of tiles){
      const need=needs.get(t.src)||{chart:false,disks:false};
      if(available(t.src.mask,t.metric)){
        need.chart||=isChart(t.metric);need.disks||=t.metric==='disks';
      }
      needs.set(t.src,need);
    }
    const loaded=[];
    for(const [src,need] of needs){try{loaded.push([src,await load(src,index,need,signal)]);src.error=null;}catch(error){if(signal.aborted)return;src.error=error;failure||=error;}}
    if(index!==Number(range.value))return;
    if(failure&&index!==view.index){range.value=String(view.index);return;}
    view.index=index;
    for(const [src,next] of loaded){src.state=next;src.visible=src.pending||[];}
  }catch(error){failure=error;if(error===noProbes)refreshError=error;if(index!==view.index)range.value=String(view.index);}
  finally{
    requestController=null;
    if(signal.aborted)refresh();
    else{updateAll();if(!document.hidden)pollTimer=setTimeout(refresh,index!==Number(range.value)?0:15000);}
  }
}

/* Edit mode: tiles gain a drag handle (arrow keys also move it) and a remove
 * button; an extra tile adds new ones. Changes apply at once; save stores. */
function decorate(t) {
  const handle=h('button','tile-drag'),remove=h('button','tile-remove');handle.innerHTML=gripIcon;remove.innerHTML=closeIcon;
  handle.setAttribute('aria-label','Move '+metricLabel(t.metric)+' of '+hostName(t.src.id)+'; use the arrow keys');
  remove.setAttribute('aria-label','Remove '+metricLabel(t.metric)+' of '+hostName(t.src.id));
  t.el.prepend(h('div','tile-edit',handle,remove));t.el.classList.add('editing');
  remove.addEventListener('click',()=>{current.tiles.splice(tiles.indexOf(t),1);changed();});
  handle.addEventListener('keydown',event=>{
    const step={ArrowLeft:-1,ArrowUp:-1,ArrowRight:1,ArrowDown:1}[event.key];
    if(!step)return;event.preventDefault();move(tiles.indexOf(t),tiles.indexOf(t)+step);handle.focus();
  });
  handle.addEventListener('pointerdown',event=>{
    event.preventDefault();
    const capture=()=>{try{handle.setPointerCapture(event.pointerId);}catch{}};capture();
    /* The tile's slot stays as a dashed placeholder; a copy follows the pointer. */
    const box=t.el.getBoundingClientRect(),dx=event.clientX-box.left,dy=event.clientY-box.top,lifted=liftedCopy(t.el,box);
    t.el.classList.add('dragging');
    let last=[-99,-99];
    const place=e=>{lifted.style.left=e.clientX-dx+'px';lifted.style.top=e.clientY-dy+'px';};
    const follow=e=>{
      if(e.pointerId!==event.pointerId)return;
      place(e);
      if(performance.now()<settled||Math.hypot(e.clientX-last[0],e.clientY-last[1])<24)return;
      const over=document.elementFromPoint(e.clientX,e.clientY)?.closest('.tile'),to=tiles.findIndex(x=>x.el===over),i=tiles.indexOf(t);
      if(to>=0){if(tiles[to]!==t){unpin(i);move(i,to);capture();last=[e.clientX,e.clientY];}return;}
      const cell=freeCell(t,e.clientX,e.clientY);
      if(cell){animate(()=>{current.tiles[i]=[...current.tiles[i].slice(0,2),...cell];pin(t,...cell);});last=[e.clientX,e.clientY];}
    };
    // Re-inserting tiles drops pointer capture: listen on the window, and recapture after each move.
    const stop=e=>{
      if(e.pointerId!==event.pointerId)return;
      removeEventListener('pointermove',follow);removeEventListener('pointerup',stop);removeEventListener('pointercancel',stop);
      const from=lifted.getBoundingClientRect(),to=t.el.getBoundingClientRect();lifted.remove();t.el.classList.remove('dragging');
      slide(t.el,from.left-to.left,from.top-to.top);
    };
    addEventListener('pointermove',follow);addEventListener('pointerup',stop);addEventListener('pointercancel',stop);
  });
}
/* Pins: on wide screens a tile dropped into an empty cell keeps that cell
 * (grid lines col, row); other tiles pack around it. Narrower screens use
 * other spans, so there every tile packs in list order. */
const wide=matchMedia('(min-width: 1281px)');
function pin(t,col,row){t.el.classList.toggle('pinned',Boolean(col));if(col){t.el.style.setProperty('--col',col);t.el.style.setProperty('--row',row);}}
function unpin(i){if(current.tiles[i].length>2){current.tiles[i]=current.tiles[i].slice(0,2);pin(tiles[i]);}}
/* Track start offsets of a grid axis, from its resolved track sizes. */
function lines(sizes,start,gap){const at=[];for(const size of sizes.split(' ').map(parseFloat)){at.push(start);start+=size+gap;}at.push(start);return at;}
/* The free cell under the pointer that fits tile t, as [col, row], or null. */
function freeCell(t,x,y) {
  if(!wide.matches)return null;
  const style=getComputedStyle(grid),area=grid.getBoundingClientRect(),gap=parseFloat(style.columnGap);
  const cols=lines(style.gridTemplateColumns,area.left,gap),rows=lines(style.gridTemplateRows,area.top,gap);
  const index=(at,v)=>{let i=0;while(i<at.length-2&&v>=at[i+1]-gap/2)i++;return i;};
  if(x<area.left||x>area.right||y<area.top)return null;
  const span=t.el.classList.contains('summary')?[1,1]:[2,3],col=index(cols,x),row=y>area.bottom?rows.length-1:index(rows,y);
  if(col+span[0]>cols.length-1)return null;
  for(const other of grid.children){
    if(other===t.el)continue;
    const r=other.getBoundingClientRect(),c0=index(cols,r.left+1),r0=index(rows,r.top+1),c1=index(cols,r.right-1),r1=index(rows,r.bottom-1);
    if(c0<col+span[0]&&col<=c1&&r0<row+span[1]&&row<=r1)return null;
  }
  return [col+1,row+1];
}
function liftedCopy(el,box) {
  const copy=el.cloneNode(true),sources=el.querySelectorAll('canvas');
  copy.querySelectorAll('canvas').forEach((canvas,i)=>{canvas.width=sources[i].width;canvas.height=sources[i].height;canvas.getContext('2d').drawImage(sources[i],0,0);});
  copy.classList.add('lifted');
  Object.assign(copy.style,{left:box.left+'px',top:box.top+'px',width:box.width+'px',height:box.height+'px'});
  document.body.append(copy);return copy;
}
/* Moves animate: each tile slides from its old position to its new one. */
const still=matchMedia('(prefers-reduced-motion: reduce)').matches;
let settled=0;
function slide(el,x,y){if(!still&&(x||y))el.animate([{transform:'translate('+x+'px,'+y+'px)'},{transform:'none'}],{duration:180,easing:'ease-out'});}
/* Applies a layout change, then slides every tile from its old position. */
function animate(change) {
  const before=new Map(tiles.map(t=>[t.el,t.el.getBoundingClientRect()]));
  change();
  for(const [el,old] of before){const now=el.getBoundingClientRect();slide(el,old.left-now.left,old.top-now.top);}
  // Ignore the pointer while tiles slide, so a tile moving under it does not swap back.
  settled=performance.now()+180;
  toURL();queueDraw();
}
function move(from,to) {
  if(to<0||to>=tiles.length||from===to)return;
  animate(()=>{
    tiles.splice(to,0,...tiles.splice(from,1));current.tiles.splice(to,0,...current.tiles.splice(from,1));
    grid.replaceChildren(...tiles.map(t=>t.el),...[...grid.children].filter(e=>e.classList.contains('add-tile')));
  });
}
let addHost='',addMetric=metricKeys[0],refreshPicker;
function addTile() {
  if(!adding||current.tiles.length>=MAX_TILES)return addTileClosed();
  const host=h('select'),metric=h('select'),add=h('button','','Add tile'),own=current.kind==='device';
  host.setAttribute('aria-label','Device');metric.setAttribute('aria-label','Metric');
  function choose(){
    const keys=metricsFor(host.value),last=metric.value||addMetric;
    metric.replaceChildren(...keys.map(key=>new Option(metricLabel(key),key)));
    metric.value=keys.includes(last)?last:keys[0];
    add.disabled=!host.value;
  }
  refreshPicker=()=>{
    const ids=own?[current.host]:hosts.map(x=>x.id),last=host.value||addHost;
    host.replaceChildren(...ids.map(id=>new Option(hostName(id),id)));
    host.value=ids.includes(last)?last:ids[0]||'';choose();
  };
  host.hidden=own;refreshPicker();host.addEventListener('change',choose);
  add.addEventListener('click',()=>{
    const tile=[host.value,metric.value];
    if(!validTile(tile)||!available(hostMask(host.value),metric.value))return;
    addHost=host.value;addMetric=metric.value;current.tiles.push(tile);changed();
  });
  const cancel=h('button','','Cancel');
  cancel.addEventListener('click',()=>{adding=false;render();});
  return h('div','tile add-tile',host,metric,add,cancel);
}
/* With the form closed, the last tile reopens it or saves the board. */
function addTileClosed() {
  const open=h('button','','Add tile'),done=h('button','',current.saved<0?'Save as new':'Save and exit');
  open.disabled=current.tiles.length>=MAX_TILES;
  if(open.disabled)open.title='Board tile limit reached';
  open.addEventListener('click',()=>{adding=true;render();});
  done.addEventListener('click',save);
  return h('div','tile add-tile',open,done);
}
function changed(){requestController?.abort();toURL();render();refresh();}
function boardFailure(message){boardError=message;status();}
async function save() {
  if(current.kind==='device')return saveLayout();
  if(current.saved<0&&boards.length>=MAX_BOARDS){
    boardFailure('Board limit reached. Delete a saved board to save this one.');return;
  }
  const name=nameInput.value.trim().slice(0,MAX_BOARD_NAME)||current.name;
  let chosen=name;
  for(let i=2;boards.some((b,index)=>index!==current.saved&&b.name===chosen);i++){
    const suffix=' ('+i+')';chosen=name.slice(0,MAX_BOARD_NAME-suffix.length)+suffix;
  }
  const next=boards.slice(),index=current.saved<0?next.length:current.saved;
  next[index]={name:chosen,tiles:current.tiles.map(entry=>[...entry])};
  if(!(role?await persist(next):storeBoards(next))) {
    current.name=name;toURL();fillViews();
    boardFailure('Could not save board. Copy the link to keep your draft.');
    return;
  }
  current.name=chosen;current.saved=index;boardError='';editing=false;toURL();render();
}
async function saveLayout() {
  const list=current.tiles.map(([,...entry])=>entry),next=new Map(layouts);
  if(JSON.stringify(list)===JSON.stringify(reported(current.host,defaultLayout)))next.delete(current.host);else next.set(current.host,list);
  if(!(role?await persist(boards,deviceOrder,aliases,next):storeLayouts(next))){boardFailure('Could not save layout. Try again.');return;}
  boardError='';editing=false;render();
}
function nextName(){let n=1;while(boards.some(b=>b.name==='board'+n))n++;return 'board'+n;}
function beginEditing(){nameInput.value=current.name||'';editing=adding=true;}
edit.addEventListener('click',()=>{if(editing)save();else{beginEditing();render();nameInput.focus();}});
nameInput.addEventListener('keydown',event=>{if(event.key==='Enter')save();else if(event.key==='Escape')cancelEditing();});
/* Cancel drops unsaved changes: a saved view reloads, a new board returns to the view it came from. */
function cancelEditing(){
  const first='h:'+(hosts.find(x=>x.connected)?.id||hosts[0]?.id||'');
  pickView(current.kind==='device'?'h:'+current.host:current.saved>=0?'b:'+current.saved:returnTo||first);
}
$('cancel-edit').addEventListener('click',cancelEditing);
$('delete').addEventListener('click',async()=>{
  if(current.saved<0)return;
  if(!confirm('Delete '+boards[current.saved].name+'?'))return;
  const next=boards.filter((_,index)=>index!==current.saved);
  if(!(role?await persist(next):storeBoards(next))){
    boardFailure('Could not delete board. Try again.');return;
  }
  boardError='';editing=false;current={kind:'device',host:hosts.find(x=>x.connected)?.id||hosts[0]?.id||''};changed();
});
share.addEventListener('click',async()=>{
  let copied=true;try{await navigator.clipboard.writeText(location.href);}catch{copied=false;}
  share.dataset.copied=String(copied);share.title=copied?'Link copied':'Copy failed; use the address bar';
  setTimeout(()=>{delete share.dataset.copied;share.title='Copy link to this view';},2000);
});
views.addEventListener('change',()=>pickView(views.value));
function pickView(value){
  boardError='';editing=false;
  if(value==='new'){returnTo=current.kind==='device'?'h:'+current.host:current.saved>=0?'b:'+current.saved:'';current={kind:'board',name:nextName(),tiles:[],saved:-1};beginEditing();}
  else if(value.startsWith('h:'))current={kind:'device',host:value.slice(2)};
  else if(value!=='b:-1'){const i=Number(value.slice(2));current={kind:'board',name:boards[i].name,tiles:boards[i].tiles.map(entry=>[...entry]),saved:i};}
  changed();
}
range.addEventListener('change',()=>{clearInspection();refresh();});
/* Keep the font choice per browser. */
const fontSelect=$('font');let font;try{font=localStorage.getItem('quectop-font');}catch{}
if(font!=='mono')font='sans';
function setFont(){document.documentElement.dataset.font=fontSelect.value=font;queueDraw();}
fontSelect.addEventListener('change',()=>{font=fontSelect.value;try{localStorage.setItem('quectop-font',font);}catch{}setFont();});
let theme;try{theme=localStorage.getItem('quectop-theme');}catch{}
if(theme!=='dark'&&theme!=='light')theme=matchMedia('(prefers-color-scheme: dark)').matches?'dark':'light';
function setTheme(){document.documentElement.dataset.theme=theme;$('theme').setAttribute('aria-label','Use '+(theme==='light'?'dark':'light')+' theme');queueDraw();}
setFont();setTheme();$('theme').addEventListener('click',()=>{theme=theme==='light'?'dark':'light';try{localStorage.setItem('quectop-theme',theme);}catch{}setTheme();});
new ResizeObserver(queueDraw).observe(grid);
document.addEventListener('visibilitychange',()=>{if(document.hidden)clearTimeout(pollTimer);else refresh();});
render();refresh();

/* Settings: devices, boards and viewer access on one page. Devices and
 * boards are ordered lists: drag a row's grip, or focus it and press Up or
 * Down. A rename in progress or a drag pauses list rebuilds. */
const panel=$('settings'),addDevice=$('add-device'),enroll=$('enroll'),enrollForm=$('enroll-form'),issued=$('issued');
const copy=$('copy'),command=$('credential'),field=$('endpoint'),deviceId=$('device-id'),viewerForm=$('viewer-form');
const deviceNotice=$('device-notice'),boardNotice=$('board-notice'),viewerNotice=$('viewer-notice');
let registry={ids:new Set(),pending:new Set()},renaming='',held=false,focusNext=null,viewerMode='off';
let listVersion=0,enrollVersion=0,addressRequest=0,watched='';
function say(target,text='',ok=false){target.textContent=text;if(ok)target.dataset.ok='';else delete target.dataset.ok;}
const count=(n,noun)=>n+' '+noun+(n===1?'':'s');
const badge=state=>h('span','badge '+state.split(' ')[0].toLowerCase(),state);
function action(text,run,className=''){const b=h('button','link '+className,text);b.type='button';b.onclick=run;return b;}
function openView(value){panel.close();pickView(value);}
function moved(items,from,to){const next=items.slice();next.splice(to,0,...next.splice(from,1));return next;}
async function deviceRequest(action,id,endpoint){
  const headers={'X-Quectop':'1'};
  if(id)headers['X-Device']=id;
  if(endpoint)headers['X-Endpoint']=endpoint;
  const response=await fetch('/admin/'+action,{method:id?'POST':'GET',headers,cache:'no-store',redirect:'error'});
  if(!response.ok)throw Error(({400:'Check the device name and hub address.',403:'Sign in again.',404:'Device already revoked.',409:'Device '+id+' already exists.',412:'Device already connected.',423:'The hub is busy. Try again.',507:'Device limit reached. Revoke an unused device first.'})[response.status]||'Cannot update devices.');
  return response.text();
}

/* One list row: grip, name, a status column and actions, or a rename field. */
function row(spec){
  const grip=h('button','grip');
  grip.innerHTML=gripIcon;grip.hidden=spec.total<2;
  grip.setAttribute('aria-label','Move '+spec.name+' (Up or Down)');
  grip.onkeydown=e=>{const step=e.key==='ArrowUp'?-1:e.key==='ArrowDown'?1:0;if(step){e.preventDefault();spec.move(step,true);}};
  grip.onpointerdown=e=>{if(!e.button)drag(e,grip,spec.move);};
  let li;
  if(renaming===spec.key){
    const input=h('input'),cancel=()=>{renaming='';spec.render();};
    Object.assign(input,{value:spec.value,placeholder:spec.placeholder||'',maxLength:spec.max});
    input.setAttribute('aria-label','Name');
    const save=action('Save',()=>spec.rename(input.value.trim()));
    input.onkeydown=e=>{if(e.key==='Enter'){e.preventDefault();save.onclick();}else if(e.key==='Escape'){e.preventDefault();cancel();}};
    li=h('li','item',grip,h('span','name',input),spec.status,h('span','acts',save,action('Cancel',cancel)));
    focusNext=input;
  }else li=h('li','item',grip,h('span','name',...spec.label),spec.status,h('span','acts',...spec.actions));
  li.dataset.key=spec.key;
  return li;
}
function fill(list,rows,empty){
  list.replaceChildren(...rows);
  if(!rows.length)list.append(h('li','empty',empty));
  focusNext?.focus();focusNext=null;
}
function drag(e,grip,move){
  const item=grip.parentNode,list=item.parentNode,from=[...list.children].indexOf(item);
  e.preventDefault();grip.setPointerCapture(e.pointerId);held=true;item.classList.add('dragging');
  grip.onpointermove=m=>{
    const all=[...list.children],over=all.find(other=>{const r=other.getBoundingClientRect();return other!==item&&m.clientY>r.top&&m.clientY<r.bottom;});
    /* Move the neighbour, not the dragged row: detaching it would drop pointer capture. */
    if(over)list.insertBefore(over,all.indexOf(over)>all.indexOf(item)?item:item.nextSibling);
  };
  grip.onpointerup=grip.onpointercancel=()=>{
    grip.onpointermove=grip.onpointerup=grip.onpointercancel=null;held=false;item.classList.remove('dragging');
    move([...list.children].indexOf(item)-from,false);
  };
}

$('open-settings').onclick=()=>{
  closeEnroll();renaming='';field.value='';
  for(const notice of [deviceNotice,boardNotice,viewerNotice])say(notice);
  panel.showModal();listDevices();renderBoards();loadViewer();
  const session=++addressRequest;
  deviceRequest('address').then(address=>{
    if(panel.open&&session===addressRequest&&!field.value)field.value=address;
  }).catch(()=>{ /* The address can also be entered manually. */ });
};
$('close').onclick=()=>panel.close();
panel.addEventListener('close',()=>{closeEnroll();renaming='';});

/* Devices */
async function listDevices(){
  const version=++listVersion;
  try{
    const rows=(await deviceRequest('devices')).split('\n');
    if(version!==listVersion||!panel.open)return;
    registry={pending:new Set(rows.filter(r=>r.startsWith('!')).map(r=>r.slice(1))),ids:new Set(rows.map(r=>r.replace(/^!/,'')).filter(validHost))};
    if(!renaming.startsWith('d:')&&!held)renderDevices();
  }catch(error){if(version===listVersion)say(deviceNotice,error.message);}
}
function renderDevices(){
  const all=ordered([...registry.ids,...hosts.map(x=>x.id)]);
  let online=0;
  const rows=all.map((id,i)=>{
    const host=hosts.find(x=>x.id===id),name=aliases.get(id)||id;
    const state=!registry.ids.has(id)?'History only':registry.pending.has(id)?'Pending':host?.connected?'Connected':'Offline';
    if(state==='Connected')online++;
    const actions=[action('Rename',()=>{renaming='d:'+id;renderDevices();})];
    if(state==='Pending')actions.unshift(action('New command',()=>startEnroll(id)));
    if(registry.ids.has(id))actions.push(action('Revoke',()=>revoke(id,name),'danger'));
    return row({key:'d:'+id,name,total:all.length,status:badge(state),actions,render:renderDevices,
      label:[host?action(name,()=>openView('h:'+id)):h('b','',name),...(name===id?[]:[h('code','',id)]),...(host&&host.name!==name&&host.name!==id?[h('span','hint',host.name)]:[])],
      value:aliases.get(id)||'',placeholder:id,max:64,rename:label=>saveDevices(all,new Map(aliases).set(id,label)),
      move:(step,keyboard)=>saveDevices(moved(all,i,Math.max(0,Math.min(all.length-1,i+step))),aliases,keyboard&&i+step)});
  });
  $('device-count').textContent=all.length?online+' of '+all.length+' connected':'';
  fill($('device-list'),rows,'No devices yet.');
}
async function saveDevices(order,labels,focus){
  if(await persist(boards,order,labels)){renaming='';render();}
  else say(deviceNotice,'Save failed. Reload and try again.');
  renderDevices();
  if(typeof focus==='number')$('device-list').children[focus]?.children[0].focus();
}
async function revoke(id,name){
  if(!confirm('Revoke '+name+'? It stops reporting. History is kept.'))return;
  try{await deviceRequest('revoke',id);say(deviceNotice);}catch(error){say(deviceNotice,error.message);}
  await listDevices();
}

/* Enrollment: a form, then the command and its live connection state. */
function closeEnroll(){enroll.hidden=true;addDevice.hidden=false;command.textContent='';watched='';enrollVersion++;}
function startEnroll(id){
  closeEnroll();say(deviceNotice);
  enroll.hidden=enrollForm.hidden=addDevice.hidden=false;issued.hidden=true;addDevice.hidden=true;
  deviceId.value=id;deviceId.disabled=!!id;
  if(id&&field.value.trim())return issue(id);
  (id?field:deviceId).focus();
}
addDevice.onclick=()=>startEnroll('');
$('enroll-cancel').onclick=$('done').onclick=closeEnroll;
enrollForm.onsubmit=e=>{e.preventDefault();return issue(deviceId.disabled?deviceId.value:'');};
async function issue(previous){
  const id=previous||deviceId.value.trim(),endpoint=field.value.trim(),button=$('submit-device');
  if(!validHost(id)){say(deviceNotice,'Use letters, numbers, dots, dashes or underscores for the name.');deviceId.focus();return;}
  if(!endpoint){say(deviceNotice,'Enter the hub address.');field.focus();return;}
  if(button.disabled)return;
  const session=enrollVersion;say(deviceNotice);button.disabled=true;
  try{
    const token=await deviceRequest(previous?'renew':'add',id,endpoint);
    listDevices();
    if(!panel.open||session!==enrollVersion)return;
    if(!/^qt2_[a-zA-Z0-9_.:/[\]-]+$/.test(token))throw Error('Invalid token');
    enrollForm.hidden=true;issued.hidden=false;
    // Quote [IPv6] so shells do not expand the brackets.
    command.textContent='echo '+(token[4]==='['?"'"+token+"'":token)+' | sudo quectop up --stdin';
    $('target-id').textContent=id;
    $('expiry').textContent=new Date(Date.now()+600000).toLocaleTimeString([],{hour:'2-digit',minute:'2-digit',hour12:false});
    copy.textContent='Copy';copy.focus();
    watch(id);
  }catch(error){if(session===enrollVersion)say(deviceNotice,error.message);}
  finally{button.disabled=false;}
}
/* Poll the device list until the new device connects or the panel closes. */
function connected(id){
  const live=!!hosts.find(x=>x.id===id)?.connected;
  $('issued-state').replaceChildren(live?badge('Connected'):h('span','hint','Waiting for the device to connect...'));
  $('open-device').hidden=!live;$('open-device').onclick=()=>openView('h:'+id);
  return live;
}
async function watch(id){
  watched=id;
  while(watched===id&&panel.open&&!connected(id)){
    await new Promise(resolve=>setTimeout(resolve,3000));
    if(watched!==id)return;
    try{await loadHosts(AbortSignal.timeout(5000));}catch{ /* Keep waiting; the next poll retries. */ }
  }
}
copy.onclick=async()=>{
  try{await navigator.clipboard.writeText(command.textContent);copy.textContent='Copied';say(deviceNotice);}
  catch{getSelection().selectAllChildren(command);say(deviceNotice,'Copy the selected command.');}
};

/* Boards */
function renderBoards(){
  const rows=boards.map((board,i)=>row({key:'b:'+i,name:board.name,total:boards.length,render:renderBoards,
    label:[action(board.name,()=>openView('b:'+i))],status:h('span','hint',count(board.tiles.length,'tile')),
    actions:[action('Rename',()=>{renaming='b:'+i;renderBoards();}),action('Delete',()=>deleteBoard(i),'danger')],
    value:board.name,max:MAX_BOARD_NAME,rename:name=>renameBoard(i,name),
    move:(step,keyboard)=>moveBoard(i,Math.max(0,Math.min(boards.length-1,i+step)),keyboard)}));
  $('add-board').disabled=boards.length>=MAX_BOARDS||editing;
  $('add-board').onclick=()=>openView('new');
  fill($('board-list'),rows,'No boards yet.');
  $('import-boards').hidden=!loadBoards().some(local=>!boards.some(b=>b.name===local.name));
}
async function saveBoards(next,failure){
  const selected=current.kind==='board'?boards[current.saved]:null;
  if(!await persist(next)){say(boardNotice,failure);renderBoards();return false;}
  say(boardNotice);renaming='';
  if(selected)current.saved=next.indexOf(selected);
  fillViews();renderBoards();
  return true;
}
async function moveBoard(from,to,keyboard){
  if(await saveBoards(moved(boards,from,to),'Save failed. Reload and try again.')&&keyboard)$('board-list').children[to].children[0].focus();
}
async function renameBoard(i,name){
  if(!name||boards.some((b,k)=>k!==i&&b.name===name)){say(boardNotice,name?'Another board has this name.':'Enter a name.');return;}
  const next=boards.slice(),open=current.kind==='board'&&current.saved===i;next[i]={...boards[i],name};
  if(await saveBoards(next,'Save failed. Reload and try again.')&&open){current.saved=i;current.name=name;toURL();fillViews();updateAll();}
}
async function deleteBoard(i){
  if(!confirm('Delete '+boards[i].name+' for everyone?'))return;
  const open=current.kind==='board'&&current.saved===i;
  if(!await saveBoards(boards.filter((_,k)=>k!==i),'Delete failed. Reload and try again.'))return;
  if(open){editing=false;current={kind:'device',host:hosts.find(x=>x.connected)?.id||hosts[0]?.id||''};changed();}
}
$('import-boards').onclick=async()=>{
  const next=boards.slice();
  for(const board of loadBoards())if(!next.some(b=>b.name===board.name))next.push(board);
  if(next.length>MAX_BOARDS){say(boardNotice,'Board limit reached.');return;}
  if(confirm('Share boards from this browser with all viewers?'))await saveBoards(next,'Import failed. Reload and try again.');
};

/* Viewer access: off, on (shared password) or open (no password). */
const viewerKey=$('viewer-key');
function viewerState(mode,changing=false){
  viewerMode=mode;
  $('viewer-state').replaceChildren(h('span','badge'+(mode==='off'?'':' connected'),{off:'Off',on:'Password',open:'Open'}[mode]));
  $('viewer-info').textContent={off:'Only admins can sign in.',on:'Viewers sign in at '+location.origin+' with the shared password.',open:'Anyone who can reach '+location.origin+' can view without signing in.'}[mode];
  $('viewer-change').textContent=mode==='on'?'Change password':'Set password';
  $('viewer-disable').hidden=mode==='off';
  $('viewer-row').hidden=changing;viewerForm.hidden=!changing;
  viewerKey.value='';viewerHint();
}
function viewerHint(){
  const n=viewerKey.value.trim().length;
  $('viewer-hint').textContent=!n?'No password. Anyone who can reach the hub can view.':n<12?'Weak password. It is easy to guess.':viewerMode==='on'?'Current viewers will be signed out.':'';
}
viewerKey.oninput=viewerHint;
async function loadViewer(){
  $('viewer-state').replaceChildren();$('viewer-row').hidden=viewerForm.hidden=true;
  try{const mode=await deviceRequest('viewer');viewerState(['off','on','open'].includes(mode)?mode:'off');}catch{say(viewerNotice,'Cannot load viewer access.');}
}
$('viewer-change').onclick=()=>{viewerState(viewerMode,true);say(viewerNotice);viewerKey.focus();};
$('viewer-cancel').onclick=()=>{viewerState(viewerMode);$('viewer-change').focus();};
async function saveViewer(off){
  const key=viewerKey.value.trim(),mode=off?'off':key?'on':'open';
  if(!off&&(!/^[ -~]*$/.test(key)||key.startsWith('qtadmin_'))){
    say(viewerNotice,key.startsWith('qtadmin_')?'Choose a different password.':'Use printable ASCII characters only.');return;
  }
  const headers={'X-Quectop':'1'};
  if(!off)headers['X-Quectop-Key']=key;
  try{
    const r=await fetch('/admin/viewer'+(off?'/disable':''),{method:'POST',headers,redirect:'error'});
    if(!r.ok)throw Error();
    viewerState(mode);
    say(viewerNotice,mode==='on'&&key.length<12?'Saved. The password is weak.':'Saved.',true);
  }catch{say(viewerNotice,'Could not update viewer access.');}
}
viewerForm.onsubmit=e=>{e.preventDefault();return saveViewer(false);};
$('viewer-disable').onclick=()=>{if(confirm('Turn off viewer access and sign out all viewers?'))return saveViewer(true);};
$('rotate-copy').onclick=async()=>{
  let copied=true;try{await navigator.clipboard.writeText($('rotate-command').textContent);}catch{copied=false;}
  $('rotate-copy').textContent=copied?'Copied':'Copy failed';
};
