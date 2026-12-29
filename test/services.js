'use strict';
const fs=require('fs'),path=process.argv.at(-1);
const NativeTextDecoder=globalThis.TextDecoder;
let decoderCount=0;
globalThis.TextDecoder=class extends NativeTextDecoder{constructor(...args){super(...args);decoderCount++;}};
const {decodeLive:decode}=require('../web/codec.js');
const bytes=fs.readFileSync(path+'/live.v2.bin'),entry=fs.readFileSync(path+'/service-entry.bin');
const array=data=>data.buffer.slice(data.byteOffset,data.byteOffset+data.byteLength);
const assert=(value,message)=>{if(!value)throw Error(message);};
const row=decode(array(bytes)).services[0];
assert(decoderCount===1,'one decoder shared by interface and service names');
assert(row.openrc&&row.processAge&&row.status===2,'backend and uptime origin');
assert(row.cpu===12.5,'service CPU share');
assert(row.memory===987654&&row.rss===1200*1024&&row.pss===900*1024,'lossless memory totals');
for(const [field,expected] of [['uss',600],['anon',450],['file',300],['shmem',150]])assert(row[field]===expected*1024,'lossless component values: '+field);
const entryAt=bytes.length-4-entry.length;
let maskAt=entryAt+2+entry[0];
for(let field=0;field<2;field++)while(bytes[maskAt++]&128){}
function corrupt(offset,value){
  const changed=Buffer.from(bytes);changed[offset]=value;
  let hash=2166136261;for(const byte of changed.subarray(0,-4))hash=Math.imul(hash^byte,16777619)>>>0;
  changed.writeUInt32LE(hash,changed.length-4);
  let failed=false;try{decode(array(changed));}catch{failed=true;}
  assert(failed,'reject malformed memory extension');
}
corrupt(maskAt,128);
corrupt(maskAt,8);
corrupt(entryAt+1,128);
/* Windows reports RSS and USS without PSS: 300 KiB as a varint, 200.0 KiB packed. */
const windows=Buffer.concat([bytes.subarray(0,entryAt),Buffer.from([1,34,119,5,0xac,2,0x84,0x3e,0]),Buffer.alloc(4)]);
let sum=2166136261;for(const byte of windows.subarray(0,-4))sum=Math.imul(sum^byte,16777619)>>>0;
windows.writeUInt32LE(sum,windows.length-4);
const [service]=decode(array(windows)).services;
assert(service.name==='w'&&service.rss===300*1024&&service.uss===200*1024&&service.pss===null,'private memory without PSS');
console.log('service wire: CPU, totals, components, backend flags and malformed extensions passed');
