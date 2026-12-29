'use strict';
// Exercise the shipped app as a black box, including minified release assets.
const fs=require('fs'),vm=require('vm');
const fixture=process.argv.at(-1),assets=process.env.QUECTOP_TEST_ASSETS||'web';
if(!fixture||fixture.endsWith('.js'))throw Error('Usage: bun test/frontend.js FIXTURE_DIRECTORY');
const html=fs.readFileSync(assets+'/index.html','utf8');
let source=fs.readFileSync(assets+'/app.js','utf8');
if(assets==='web'){
  const bundle=await Bun.build({entrypoints:[assets+'/app.js'],target:'browser',format:'esm',banner:'"use strict";',write:false});
  if(!bundle.success)throw new AggregateError(bundle.logs,'Frontend bundle failed');
  source=await bundle.outputs[0].text();
}
const ids=[...html.matchAll(/id="([^"]+)"/g)].map(m=>m[1]);
let strokes=0,failNext=false,failHosts=false,failStorage=false,wrongLength='',timer,created=0;
const frames=[],noop=()=>{},context2d=new Proxy({},{get:(_,key)=>key==='stroke'?()=>strokes++:key==='measureText'?value=>({width:String(value).length*8.4}):noop,set:()=>true});
// A minimal element: real child lists, listeners and attributes.
const node=()=>{const e={value:'',dataset:{},style:{setProperty:noop},textContent:'',className:'',children:[],listeners:{},attributes:{},offsetWidth:210,offsetHeight:180,
  classList:{add:noop,remove:noop,toggle:noop},focus(){document.activeElement=this;},setPointerCapture:noop,
  addEventListener(name,fn){this.listeners[name]=fn;},removeEventListener:noop,setAttribute(name,value){this.attributes[name]=value;},
  replaceChildren(...children){this.children=children;},append(...children){this.children=this.children.concat(children);},prepend(...children){this.children=children.concat(this.children);},
  getBoundingClientRect:()=>({width:400,height:220,left:0,top:0}),getContext:()=>context2d};
  e.classList.contains=name=>e.className.split(' ').includes(name);return e;};
const nodes=Object.fromEntries(ids.map(id=>[id,node()])),requests=[],hostRequests=[],windowListeners={},stored={};
const location={search:''};
let hostsText='fixture\t1\tfixture-host\nother\t0\tother-host\n';
nodes.range.value='1';
const document={hidden:false,documentElement:node(),listeners:{},createElement(){created++;return node();},getElementById(id){if(!nodes[id])throw Error('Missing element '+id);return nodes[id];},addEventListener(name,fn){this.listeners[name]=fn;}};
class Option{constructor(text,value){Object.assign(this,node(),{textContent:text,value});}}
const context=vm.createContext({document,console,location,Option,performance,URLSearchParams,addEventListener(name,fn){windowListeners[name]=fn;},DataView,Uint8Array,Date,Math,Number,Error,Promise,AbortSignal,AbortController,TextDecoder,TextEncoder,
  history:{replaceState(_,__,url){location.search=url;}},navigator:{clipboard:{writeText:async()=>{}}},confirm:()=>true,
  devicePixelRatio:1,getComputedStyle:()=>({getPropertyValue:()=> '#567890'}),
  requestAnimationFrame(fn){frames.push(fn);return 1;},clearTimeout(){timer=null;},setTimeout(fn){timer=fn;return 1;},
  ResizeObserver:class{observe(){}},matchMedia:()=>({matches:false}),localStorage:{getItem:key=>stored[key]??null,setItem(key,value){if(failStorage)throw Error('storage unavailable');stored[key]=value;}},
  async fetch(name,options){
    if(name==='hosts.txt'||name.startsWith('h/')){
      assert(options.cache==='no-cache'&&options.signal instanceof AbortSignal,'poll cache and abort signal');
    }
    if(name==='hosts.txt'){if(failHosts)throw Error('index unreachable');return new Response(hostsText);}
    hostRequests.push(name);name=name.replace(/^h\/fixture\//,'');requests.push(name);
    if(failNext){failNext=false;throw Error('simulated disconnect');}
    const bytes=fs.readFileSync(fixture+'/'+name);
    return name===wrongLength?new Response(Buffer.concat([bytes,Buffer.from([0])])):new Response(bytes,{headers:{'Content-Length':String(bytes.length)}});}
});
const assert=(value,message)=>{if(!value)throw Error(message);};
async function settle(){await Bun.sleep(5);while(frames.length)frames.shift()();}
async function poll(){const fn=timer;assert(fn,'refresh scheduled');await fn();await settle();}
async function select(index){nodes.range.value=String(index);nodes.range.listeners.change();await settle();}
async function view(value){nodes.views.value=value;nodes.views.listeners.change();await settle();}
// Tiles are generated: find one by metric, and its parts by class.
const tile=metric=>nodes.tiles.children.find(t=>t.dataset?.metric===metric);
function part(element,name) {
  for(const child of element.children||[]){
    if(typeof child!=='object')continue;
    if(child.className.split(' ').includes(name))return child;
    const found=part(child,name);if(found)return found;
  }
}
async function main(){
  const appScript=[...html.matchAll(/<script\b([^>]*)>/g)].find(([,attributes])=>/\bsrc=["']app\.js["']/.test(attributes));
  assert(appScript&&/\bdefer\b/.test(appScript[1])&&!/\btype=/.test(appScript[1]),'classic deferred application script');
  const start=()=>vm.runInContext('(()=>{'+source+'\n})()',context);
  start();await settle();
  assert(/^hostname: .+ - uptime: .+ - connected$/.test(nodes.status.textContent),'initial data load: '+nodes.status.title);
  assert(strokes>30,'all eleven graphs drawn');
  assert(hostRequests.every(name=>name.startsWith('h/fixture/')),'data comes from the connected host');
  assert(location.search==='?host=fixture','the device view is kept in the URL');
  const devices=nodes.views.children[0].children;
  assert(devices.length===2&&devices[1].textContent==='other (offline)','view picker lists hub hosts');
  assert(part(tile('cpu'),'graph-dots').children.length===4&&part(tile('pressure'),'graph-dots').children.length===3,'iowait, steal and pressure series');
  assert(part(tile('busy'),'graph-dots').children.length===1&&part(tile('io'),'legend-head').children[0].children[0]==='sda -','tracked disk charts');
  assert(part(tile('io'),'chart-control').hidden,'one disk needs no disk switch');
  const latency=part(tile('latency'),'plot').children[0].attributes['aria-label'];
  assert(part(tile('latency'),'graph-dots').children.length===1&&latency.endsWith('Latest: sda 5 ms'),'disk latency chart: '+latency);
  assert(part(tile('swapio'),'graph-dots').children.length===1&&part(tile('swapio'),'unit').textContent==='(M/s)','swap activity chart');
  assert(!tile('oom'),'OOM kills is not in the default device layout');
  nodes.edit.listeners.click();await settle();
  const [,oomMetric,addOom]=nodes.tiles.children.at(-1).children;oomMetric.value='oom';addOom.listeners.click();await settle();await poll();
  const kills=part(tile('oom'),'value').textContent;
  assert(/^[1-9][0-9]*\+?$/.test(kills)&&part(tile('oom'),'tile-sub').textContent.startsWith('latest '),'OOM kills over the shown range: '+kills);
  part(tile('oom'),'tile-remove').listeners.click();await settle();nodes.edit.listeners.click();await settle();
  assert(!tile('oom')&&nodes.edit.attributes['aria-pressed']==='false','device layout back to the default');
  assert(nodes.host.textContent&&document.title===nodes.host.textContent+' - quectop','host name identifies the device');
  const overall=part(tile('usage'),'value').textContent;
  assert(overall.endsWith('%'),'whole-machine summary');
  if(process.env.QUECTOP_TEST_EXPECT_OVERALL)assert(overall===process.env.QUECTOP_TEST_EXPECT_OVERALL,'weighted overall counter');
  const cores=Number(part(tile('usage'),'tile-sub').textContent.split(' ')[0]);
  assert(cores>0,'detected CPU count');
  assert(part(tile('cores'),'graph-dots').children.length===cores,'all cores shown in one graph');
  assert(part(tile('time'),'value').textContent.endsWith('%'),'user/system summary');
  const services=tile('services');
  if(process.env.QUECTOP_TEST_SERVICES){
    const mode=part(services,'chart-control'),table=part(services,'service-table'),rows=table.children[2],heading=table.children[1].children[0].children[1];
    assert(!services.hidden&&rows.children.length===1,'service table shown');
    if(process.env.QUECTOP_TEST_SERVICES==='rss'){
      const [name,memory,share,uptime]=rows.children[0].children;
      assert(mode.children.length===1&&mode.value==='rss'&&heading.textContent==='RSS','only the reported figure is offered');
      assert(name.title==='user/homebrew.mxcl.example','launchd label preserved');
      assert(memory.textContent==='64.0K'&&share.textContent==='12.5%','RSS and CPU without PSS');
      assert(name.children[1].children[1].children.filter(e=>!e.hidden).length===2,'breakdown omits missing figures');
      assert(uptime.title.includes('main service process'),'process age');
    }else{
      mode.value='pss';mode.listeners.change();
      assert(heading.textContent==='PSS','PSS heading');
      assert(rows.children[0].children[1].textContent!=='-','PSS value');
      assert(rows.children[0].children[0].children[1].children[1].children.length===14,'memory breakdown fields');
      mode.value='rss';mode.listeners.change();
      assert(heading.textContent==='RSS','RSS selector');
      mode.value='memory';mode.listeners.change();
      assert(rows.children[0].children[1].title.includes('cgroup'),'cgroup semantics');
      assert(rows.children[0].children[2].textContent==='12.5%','service CPU share');
      assert(rows.children[0].children[3].title.includes('main service process'),'OpenRC uptime semantics');
    }
  }else assert(services.hidden,'device view hides an empty service tile');
  assert(part(tile('temp'),'value').textContent.endsWith('C'),'temperature summary');
  assert(requests.filter(x=>x==='1d.v2.bin').length===1,'initial selected history');
  await poll();assert(requests.filter(x=>x==='1d.v2.bin').length===1,'reuse completed windows');
  failNext=true;await select(4);
  assert(nodes.range.value==='1'&&nodes.status.dataset.state==='error','failed range change restores selection');
  for(const [index,file] of [[0,'1h.v2.bin'],[2,'7d.v2.bin'],[3,'30d.v2.bin'],[5,'180d.v2.bin'],[6,'365d.v2.bin'],[4,'90d.v2.bin']]){
    await select(index);assert(requests.includes(file),'range '+file);
    const match=nodes.detail.textContent.match(/- (\d+) windows/);
    assert(match&&Number(match[1])<=1000,'point budget');
  }
  const coreTile=tile('cores'),canvas=part(coreTile,'plot').children[0],tooltip=part(coreTile,'graph-tip'),details=part(coreTile,'sr');
  canvas.listeners.pointermove({clientX:392,clientY:100});await settle();assert(!tooltip.hidden,'floating tooltip');
  assert(details.textContent.includes('peak'),'peak timestamp accessible');
  assert(details.textContent.includes('maximum')&&!details.textContent.includes('range'),'CPU buckets keep no minimum');
  assert(!part(tile('ram'),'graph-guide').hidden,'cursor shared by every chart');
  part(tile('ram'),'plot').children[0].listeners.pointermove({clientX:392,clientY:100});await settle();
  assert(part(tile('ram'),'sr').textContent.includes('range'),'memory buckets keep a minimum');
  part(coreTile,'plot').listeners.pointerleave();await settle();assert(tooltip.hidden,'tooltip dismiss');
  canvas.listeners.focus();canvas.listeners.keydown({key:'Home',preventDefault:noop});await settle();const oldest=details.textContent;
  canvas.listeners.keydown({key:'End',preventDefault:noop});await settle();assert(oldest!==details.textContent,'keyboard history navigation');canvas.listeners.blur();
  nodes.theme.listeners.click();await settle();assert(document.documentElement.dataset.theme==='dark','theme switch');
  assert(nodes.status.dataset.state==='ok'&&nodes.status.textContent.endsWith(' - connected'),'connected device: '+nodes.status.textContent);
  hostsText='fixture\t0\tfixture-host\nother\t0\tother-host\n';await poll();
  assert(nodes.status.dataset.state==='error'&&nodes.status.textContent.endsWith(' - offline'),'hub reports the device offline: '+nodes.status.textContent);
  assert(nodes.views.children[0].children[0].textContent==='fixture (offline)','view picker follows hosts.txt');
  hostsText='fixture\t1\tfixture-host\nother\t0\tother-host\n';await poll();
  assert(nodes.status.dataset.state==='ok','device reconnects');
  const previous=part(tile('usage'),'value').textContent;failNext=true;await poll();assert(nodes.status.dataset.state==='error','failed refresh state');
  assert(part(tile('usage'),'value').textContent===previous,'retain last good measurements');
  await poll();
  hostsText='fixture\t1\tfixture-host\t20\nother\t0\tother-host\t80\n';await poll();
  assert(!tile('temp')&&!tile('temperature')&&!tile('services')&&!tile('swap')&&!tile('frequency')&&!tile('traffic')&&!tile('disks')&&!tile('io')&&!tile('busy')&&!tile('latency')&&!tile('swapio'),'unsupported tiles omitted');
  assert(part(tile('ram'),'chart-control').hidden,'no swap history toggle');
  assert(part(tile('cpu'),'graph-dots').children.length===2&&part(tile('pressure'),'graph-dots').children.length===1,'partial chart series');
  const allocated=created;
  await poll();
  assert(created===allocated,'stable capability mask retains tiles and legends');
  hostsText='fixture\t1\tfixture-host\t24592\nother\t0\tother-host\t16\n';await poll();
  assert(tile('io')&&tile('latency')&&tile('swapio')&&!tile('busy'),'disk busy and swap activity are separate from disk I/O and OOM kills');
  hostsText='fixture\t1\tfixture-host\t65535\nother\t0\tother-host\t16\n';await poll();
  // A device page edits like a board of that device's tiles; the default layout stores nothing.
  assert(!nodes.edit.hidden&&nodes.edit.attributes['aria-label']==='Edit layout','device page is editable');
  const reorder=async key=>{nodes.edit.listeners.click();await settle();part(tile('usage'),'tile-drag').listeners.keydown({key,preventDefault:noop});nodes.edit.listeners.click();await settle();};
  nodes.edit.listeners.click();await settle();
  const own=nodes.tiles.children.at(-1).children[0];
  assert(own.hidden&&own.children.length===1&&own.value==='fixture'&&nodes['board-name'].hidden,'device page adds tiles only from its device');
  nodes.edit.listeners.click();await settle();
  await reorder('ArrowRight');
  assert(JSON.parse(stored['quectop-layouts']).fixture.slice(0,2).join()==='time,usage'&&nodes.tiles.children[1].dataset.metric==='usage'&&location.search==='?host=fixture','device layout saved');
  await reorder('ArrowLeft');
  assert(stored['quectop-layouts']==='{}'&&nodes.tiles.children[0].dataset.metric==='usage','default device layout');
  // Boards: Cancel on a new board returns to the view it came from.
  await view('new');
  assert(!nodes['cancel-edit'].hidden,'cancel shown while editing');
  nodes['cancel-edit'].listeners.click();await settle();
  assert(nodes.views.value==='h:fixture'&&nodes['cancel-edit'].hidden&&nodes.edit.attributes['aria-pressed']==='false'&&!stored['quectop-boards'],'cancel discards a new board');
  // A new board opens in edit mode; added tiles and the name reach the URL and storage.
  await view('new');
  assert(nodes.host.textContent==='board1'&&!nodes['board-name'].hidden&&nodes.edit.attributes['aria-pressed']==='true','new board in edit mode');
  nodes['board-name'].value='Edge';
  const [chooser,metric]=nodes.tiles.children.at(-1).children;
  const original=hostRequests.length;
  chooser.value='other';chooser.listeners.change();
  assert(!metric.children.some(x=>x.value==='temp'||x.value==='pressure'),'offline device filters picker');
  chooser.value='fixture';chooser.listeners.change();
  assert(metric.children.some(x=>x.value==='temp')&&hostRequests.length===original,'switching devices uses the index');
  for(const metric of ['usage','cpu','temp']){
    const form=nodes.tiles.children.at(-1),[device,chosen,add]=form.children;
    device.value='fixture';chosen.value=metric;add.listeners.click();await settle();
  }
  part(tile('temp'),'tile-remove').listeners.click();await settle();
  assert(location.search==='?board=board1&tiles=fixture~usage,fixture~cpu','board in the URL: '+location.search);
  const last=()=>nodes.tiles.children.at(-1);
  last().children[3].listeners.click();
  assert(last().children.length===2&&last().children[0].children[0]==='Add tile','Cancel closes the add form');
  last().children[0].listeners.click();
  assert(last().children.length===4,'Add tile reopens the form');
  assert(nodes['board-name'].value==='Edge','tile changes and form toggles preserve the draft name');
  await poll();
  assert(part(tile('usage'),'value').textContent.endsWith('%')&&part(tile('usage'),'tile-host').textContent==='fixture','board tile names its device');
  failStorage=true;nodes.edit.listeners.click();await poll();
  assert(!stored['quectop-boards']&&nodes.views.value==='b:-1'&&!nodes['board-name'].hidden,'failed save keeps the board unsaved and editable');
  assert(nodes.status.textContent.includes('Could not save')&&location.search.startsWith('?board=Edge&'),'failed save keeps a shareable draft and reports the failure');
  failStorage=false;nodes.edit.listeners.click();await settle();
  assert(JSON.parse(stored['quectop-boards'])[0].name==='Edge'&&location.search.startsWith('?board=Edge&'),'saved board');
  assert(nodes.views.children[1].children[0].textContent==='Edge'&&nodes.views.value==='b:0','board listed in the picker');
  failHosts=true;await poll();
  assert(nodes.status.textContent.includes('showing last snapshot')&&nodes.status.dataset.state==='error','board status follows a failed index refresh');
  failHosts=false;await poll();
  const now=Date.now;
  try{Date.now=()=>now()+120000;await poll();assert(nodes.status.textContent.includes('stale'),'board flags an unchanged snapshot');}
  finally{Date.now=now;}
  await poll();
  failNext=true;await poll();
  assert(nodes.status.textContent.includes('refresh failed')&&nodes.status.textContent.includes('showing last data'),'board status follows a failed device refresh');
  await poll();
  const historyRequests=requests.filter(x=>x==='90d.v2.bin').length;
  await view('h:other');assert(location.search==='?host=other','device choice is kept in the URL');
  await view('b:0');
  assert(requests.filter(x=>x==='90d.v2.bin').length===historyRequests+1,'leaving a host releases its cached history');
  wrongLength='1d.v2.bin';await select(1);
  assert(nodes.range.value==='4'&&nodes.status.title.includes('unexpected length'),'overlong streamed history rejected');
  wrongLength='';await poll();
  document.hidden=true;const count=requests.length;document.listeners.visibilitychange();await settle();assert(requests.length===count,'hidden tab skips fetch');
  const saved=JSON.parse(stored['quectop-boards'])[0];
  stored['quectop-boards']=JSON.stringify([saved,{name:'Recovered',tiles:[null,['fixture','constructor'],['..','temp'],['fixture','temp',1,2]]}]);
  location.search='?board=Edge&tiles=fixture~network';document.hidden=false;start();await settle();
  assert(nodes.views.value==='b:-1'&&nodes['delete'].hidden,'shared URL has no ownership of saved board');
  nodes.edit.listeners.click();nodes.edit.listeners.click();await settle();
  const subsequent=JSON.parse(stored['quectop-boards']);
  assert(JSON.stringify(subsequent[0])===JSON.stringify(saved)&&subsequent[2]?.name==='Edge (2)','shared board saves as a new board');
  nodes.edit.listeners.click();failStorage=true;nodes['delete'].listeners.click();await poll();
  assert(JSON.parse(stored['quectop-boards']).length===3&&nodes.views.value==='b:2'&&!nodes['delete'].hidden,'failed deletion leaves the saved board selected');
  assert(nodes.status.textContent.includes('Could not delete'),'failed deletion reports the failure');
  failStorage=false;nodes['delete'].listeners.click();await settle();
  assert(JSON.parse(stored['quectop-boards']).length===2,'delete retry removes the saved board');
  await view('b:1');
  assert(nodes.tiles.children.length===1&&tile('temp'),'valid entries survive malformed saved tiles');
  hostsText='fixture\t1\tfixture-host\t16\n';await poll();
  assert(tile('temp').hidden,'unavailable saved tile hidden');
  hostsText='fixture\t0\tfixture-host\t80\n';await poll();
  assert(!tile('temp').hidden,'existing tile restored without editing the board');
  location.search='?board=Mac&tiles=fixture~time,fixture~services';start();await settle();
  assert(tile('services').hidden,'saved service tile hidden');
  part(tile('time'),'summary-body').listeners.click();
  assert(tile('services').hidden,'changing a summary keeps unsupported tiles hidden');
  nodes.edit.listeners.click();
  assert(!tile('services').hidden&&part(tile('services'),'tile-remove'),'unavailable tile can still be removed');
  nodes['cancel-edit'].listeners.click();
  hostsText='fixture\t1\tfixture-host\t65535\nother\t0\tother-host\t16\n';await view('b:1');await poll();
  const priorFetch=context.fetch;
  let shared=new Uint8Array(),role='admin',copied='',viewerMode='off';
  context.navigator.clipboard.writeText=async text=>{copied=text;};
  context.fetch=async(name,options)=>{
    if(name==='hosts.txt')return new Response(hostsText,{headers:{'X-Quectop-Role':role}});
    if(name==='/admin/renew'||name==='/admin/add'){
      assert(['192.0.2.10:7071','[2001:db8::1]:7071'].includes(options.headers['X-Endpoint']),'submit the entered address');
      return new Response('qt2_'+options.headers['X-Endpoint']+'/'+options.headers['X-Device']+'/test');
    }
    if(name==='/admin/viewer'||name==='/admin/viewer/disable'){
      if(options.method==='POST')viewerMode=name.endsWith('disable')?'off':options.headers['X-Quectop-Key']?'on':'open';
      return new Response(viewerMode);
    }
    if(name==='/admin/address')return new Response('192.0.2.10:7071');
    if(name==='/admin/devices')return new Response('fixture\n!new-probe\n');
    if(name==='/boards.bin'){
      if(options.method==='POST'){
        shared=options.body.slice();shared[0]++;
        return new Response('');
      }
      return new Response(shared);
    }
    return priorFetch(name,options);
  };
  location.search='';start();await settle();
  assert(!nodes['open-settings'].hidden&&nodes.account.textContent==='Sign out','admin controls');
  nodes.settings.showModal=()=>{nodes.settings.open=true;};
  nodes['open-settings'].onclick();await settle();
  assert(nodes.endpoint.value==='192.0.2.10:7071','use hub suggestion through localhost');
  assert(nodes['device-count'].textContent==='1 of 3 connected','device summary');
  // Rows: grip, name, status, actions. Children of generated elements are their text.
  const rowOf=(list,key)=>nodes[list].children.find(r=>r.dataset?.key===key);
  const device=id=>rowOf('device-list','d:'+id);
  const state=id=>device(id).children[2].children[0];
  const actions=item=>item.children[3].children.map(b=>b.children[0]);
  const act=(item,label)=>item.children[3].children.find(b=>b.children[0]===label);
  assert(state('fixture')==='Connected'&&state('new-probe')==='Pending'&&state('other')==='History only','device states');
  assert(actions(device('other')).join()==='Rename','history has no credential controls');
  assert(actions(device('new-probe')).join()==='New command,Rename,Revoke','pending device actions');
  await act(device('new-probe'),'New command').onclick();
  assert(!nodes.enroll.hidden&&nodes['enroll-form'].hidden&&!nodes.issued.hidden,'new command without another form');
  assert(nodes['target-id'].textContent==='new-probe'&&nodes['open-device'].hidden,'waiting for connection');
  assert(/<div class="cmd"><code id="credential"><\/code><button type="button" id="copy">/.test(html),'copy and command share a block');
  await nodes.copy.onclick();
  assert(nodes.copy.textContent==='Copied'&&copied===nodes.credential.textContent&&copied==='echo qt2_192.0.2.10:7071/new-probe/test | sudo quectop up --stdin','copy entire command');
  nodes['enroll-cancel'].onclick();
  assert(nodes.enroll.hidden&&!nodes['add-device'].hidden,'cancel enrollment');
  nodes['add-device'].onclick();
  assert(!nodes['enroll-form'].hidden&&nodes.issued.hidden&&!nodes['device-id'].disabled&&!nodes.credential.textContent&&nodes['add-device'].hidden,'add opens an empty form');
  nodes['device-id'].value='new-host';
  await nodes['enroll-form'].onsubmit({preventDefault:noop});
  assert(nodes['target-id'].textContent==='new-host'&&nodes.credential.textContent.includes('/new-host/test | '),'target matches issued command');
  hostsText+='new-host\t1\tnew-host\n';timer();await settle();
  assert(!nodes['open-device'].hidden&&nodes['issued-state'].children[0].children[0]==='Connected','live connection status');
  nodes.done.onclick();
  assert(nodes.enroll.hidden&&!nodes.credential.textContent,'close enrollment');
  nodes['add-device'].onclick();nodes['device-id'].value='six';nodes.endpoint.value='[2001:db8::1]:7071';
  await nodes['enroll-form'].onsubmit({preventDefault:noop});
  assert(nodes.credential.textContent==="echo 'qt2_[2001:db8::1]:7071/six/test' | sudo quectop up --stdin",'quote an IPv6 token');
  nodes.done.onclick();
  act(device('fixture'),'Rename').onclick();
  const input=device('fixture').children[1].children[0];
  assert(document.activeElement===input,'rename field focused');
  input.value='Fixture box';await act(device('fixture'),'Save').onclick();await settle();
  let devicesSaved=JSON.parse(new TextDecoder().decode(shared.slice(4)));
  assert(devicesSaved.devices.find(([id])=>id==='fixture')[1]==='Fixture box'&&device('fixture').children[1].children[0].children[0]==='Fixture box','rename device');
  device('fixture').children[0].onkeydown({key:'ArrowDown',preventDefault:noop});await settle();
  devicesSaved=JSON.parse(new TextDecoder().decode(shared.slice(4)));
  assert(devicesSaved.devices[0][0]!=='fixture'&&devicesSaved.devices[1][0]==='fixture'&&nodes['device-list'].children[1].dataset.key==='d:fixture','move device with the keyboard');
  assert(nodes['viewer-state'].children[0].children[0]==='Off'&&nodes['viewer-change'].textContent==='Set password'&&nodes['viewer-disable'].hidden,'viewer access off');
  const viewerBadge=()=>nodes['viewer-state'].children[0].children[0],typeKey=value=>{nodes['viewer-key'].value=value;nodes['viewer-key'].oninput();};
  nodes['viewer-change'].onclick();
  assert(!nodes['viewer-form'].hidden&&nodes['viewer-row'].hidden&&nodes['viewer-hint'].textContent.startsWith('No password'),'set password form');
  typeKey('short');
  assert(nodes['viewer-hint'].textContent.startsWith('Weak password'),'weak password notice');
  await nodes['viewer-form'].onsubmit({preventDefault:noop});
  assert(viewerBadge()==='Password'&&nodes['viewer-notice'].textContent==='Saved. The password is weak.'&&nodes['viewer-form'].hidden&&!nodes['viewer-disable'].hidden&&!nodes['viewer-key'].value,'weak password allowed');
  nodes['viewer-change'].onclick();typeKey('');
  await nodes['viewer-form'].onsubmit({preventDefault:noop});
  assert(viewerBadge()==='Open'&&nodes['viewer-info'].textContent.endsWith('without signing in.')&&!nodes['viewer-disable'].hidden,'empty password opens viewer access');
  nodes['viewer-change'].onclick();typeKey('test viewer password');
  await nodes['viewer-form'].onsubmit({preventDefault:noop});
  assert(viewerBadge()==='Password','viewer access on');
  nodes['viewer-change'].onclick();typeKey('another viewer password');
  assert(nodes['viewer-hint'].textContent==='Current viewers will be signed out.','password change warns about sign-out');
  nodes['viewer-cancel'].onclick();
  await nodes['viewer-disable'].onclick();
  assert(viewerBadge()==='Off','viewer access off again');
  assert(/<code id="rotate-command">sudo quectop-hub admin rotate<\/code><button type="button" id="rotate-copy">/.test(html),'admin key tip');
  await nodes['rotate-copy'].onclick();
  assert(copied===nodes['rotate-command'].textContent&&nodes['rotate-copy'].textContent==='Copied','copy admin key command');
  nodes.settings.open=false;
  await view('new');nodes['board-name'].value='Shared';nodes.edit.listeners.click();await settle();
  assert(shared[0]===3&&JSON.parse(new TextDecoder().decode(shared.slice(4))).boards[0].name==='Shared','shared save');
  nodes['open-settings'].onclick();await settle();
  const board=rowOf('board-list','b:0');
  assert(board.children[1].children[0].children[0]==='Shared'&&board.children[2].children[0]==='0 tiles','board row');
  act(board,'Rename').onclick();
  rowOf('board-list','b:0').children[1].children[0].value='Ops';
  await act(rowOf('board-list','b:0'),'Save').onclick();
  assert(JSON.parse(new TextDecoder().decode(shared.slice(4))).boards[0].name==='Ops'&&nodes.host.textContent==='Ops','rename open board');
  await act(rowOf('board-list','b:0'),'Delete').onclick();
  assert(JSON.parse(new TextDecoder().decode(shared.slice(4))).boards.length===0&&nodes['board-list'].children[0].className==='empty','delete board');
  nodes.settings.open=false;
  await view('new');nodes['board-name'].value='Shared';nodes.edit.listeners.click();await settle();
  await view('h:fixture');nodes.edit.listeners.click();await settle();
  part(tile('usage'),'tile-drag').listeners.keydown({key:'ArrowRight',preventDefault:noop});nodes.edit.listeners.click();await settle();
  const fixtureEntry=JSON.parse(new TextDecoder().decode(shared.slice(4))).devices.find(([id])=>id==='fixture');
  assert(fixtureEntry[1]==='Fixture box'&&fixtureEntry[2].slice(0,2).join()==='time,usage','shared device layout');
  role='viewer';location.search='';start();await settle();
  assert(nodes.account.textContent==='Sign out'&&nodes['open-settings'].hidden&&nodes.views.children[1].children[0].textContent==='Shared','shared viewer');
  await view('b:0');assert(nodes.edit.hidden,'viewer cannot edit');
  await view('h:fixture');assert(nodes.edit.hidden&&nodes.tiles.children[1].dataset.metric==='usage','viewer sees the shared device layout');
  role='guest';location.search='';start();await settle();
  assert(nodes.account.textContent==='Sign in'&&nodes['open-settings'].hidden,'guest can sign in');
  await view('b:0');assert(nodes.edit.hidden,'guest cannot edit');
  console.log('Application: eleven graphs, seven ranges and dynamic cores, cache, view picker, boards, pointer/keyboard details, theme, refresh errors and hidden tabs passed ('+assets+')');
}
main().catch(error=>{console.error(error);process.exitCode=1;});
