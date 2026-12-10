import {Monome} from './monome.mjs';
import {spawn,execFile} from 'node:child_process';import {promisify} from 'node:util';import {createInterface} from 'node:readline';import {MidiStream} from './midi-stream.mjs';
import http from 'node:http';import fs from 'node:fs';import path from 'node:path';import os from 'node:os';import {Worker} from 'node:worker_threads';import {fileURLToPath} from 'node:url';import {randomBytes} from 'node:crypto';
const here=path.dirname(fileURLToPath(import.meta.url));const token=randomBytes(24).toString('hex');const wasm=path.resolve(process.argv[2]||path.join(here,'../build_wasm/mcl.wasm'));const root=process.argv[3]||path.join(os.homedir(),'Library','Application Support','MCL Desktop','data');
if(!fs.existsSync(wasm)){console.error('Firmware missing. Run bash desktop-macos/build-wasm.sh first.');process.exit(1)}
const worker=new Worker(new URL('./worker.mjs',import.meta.url),{workerData:{wasm,root,monome:process.env.MCL_MONOME==='1',headlessPi:process.env.MCL_PI==='1',clockTrace:process.env.MCL_CLOCK_TRACE==='1'}});let workerStopped=false,workerClean=false,workerFailure=null;const native=[null,null,null];const nativeMode=process.env.MCL_COREMIDI||(process.env.MCL_PI==='1'?'auto':undefined);
const autoMidi=nativeMode==='auto';
const bridge=process.env.MCL_MIDI_BRIDGE||path.join(here,'coremidi-bridge');
const midiPrefs=process.env.MCL_MIDI_PREFS||path.join(path.dirname(path.resolve(root)),'midi-preferences.json');
const validId=n=>Number.isInteger(n)&&n>=-2147483648&&n<=2147483647;
function normalizePrefs(p){
  const ports=Array.isArray(p?.ports)?p.ports:[p,{input:null,output:null},{input:null,output:null}];
  if(ports.length!==3||ports.some(x=>!x||!['input','output'].every(k=>x[k]===null||validId(x[k]))))throw Error('Invalid MIDI port configuration');
  if(ports[0].input===null||ports[0].output===null)throw Error('Port 1 requires input and output');
  for(const key of ['input','output']){const ids=ports.map(p=>p[key]).filter(x=>x!==null);if(new Set(ids).size!==ids.length)throw Error('Do not assign the same MIDI '+key+' to multiple ports')}
  return {ports:ports.map(({input,output})=>({input,output}))};
}
function readMidiPrefs(){try{return normalizePrefs(JSON.parse(fs.readFileSync(midiPrefs,'utf8')))}catch{return null}}
async function listMidi(){const {stdout}=await promisify(execFile)(bridge,['--list-ids'],{timeout:3000,maxBuffer:1024*1024});return stdout.split('\n').flatMap(line=>{const m=/^(IN|OUT) (-?\d+) ([0-9a-f]*)$/.exec(line);return m&&validId(Number(m[2]))?[{direction:m[1],id:Number(m[2]),name:Buffer.from(m[3],'hex').toString('utf8')}]:[]})}
const activeMidi=[null,null,null];
const readyMidi=[false,false,false];
const midiState=['disabled','disabled','disabled'];
let shuttingDown=false;
const desiredMidi=autoMidi?readMidiPrefs()?.ports??[]:[];
const nativeParsers=Array.from({length:3},(_,port)=>new MidiStream(bytes=>{const child=native[port];if(!readyMidi[port]||!child?.stdin.writable)return;if(child.stdin.writableLength>65536){disconnectNative(port,'Output congestion');return}child.stdin.write(Buffer.from(bytes).toString('hex')+'\n')}));
function disconnectNative(port,reason){const child=native[port];native[port]=null;readyMidi[port]=false;activeMidi[port]=null;nativeParsers[port].reset();midiState[port]=shuttingDown?'disabled':'waiting';if(child)child.kill();console.log('MIDI port '+(port+1)+': '+reason);}

function connectNative(port,args,selection=null){
  const child=spawn(bridge,args,{stdio:['pipe','pipe','inherit']});native[port]=child;readyMidi[port]=false;midiState[port]='connecting';nativeParsers[port].reset();
  const timeout=setTimeout(()=>{if(native[port]===child&&!readyMidi[port]){disconnectNative(port,'Bridge startup timed out');if(!autoMidi&&!shuttingDown)process.exit(1)}},5000);
  function failed(reason){clearTimeout(timeout);if(native[port]!==child)return;disconnectNative(port,reason);if(!autoMidi&&!shuttingDown)process.exit(1)}
  child.on('error',e=>failed(e.message));
  child.on('exit',code=>failed('exited '+code));
  child.stdin.on('error',e=>{failed(e.message);child.kill()});
  let lastClock=null, intervals=[], duplicateStamps=0;
  function measureClock(stamp) {
    if(lastClock!==null){
      const ms=Number(stamp-lastClock)/1e6;
      if(ms===0)duplicateStamps++;
      if(ms>0&&ms<1000)intervals.push(ms);
      if(intervals.length===96){
        const mean=intervals.reduce((a,b)=>a+b,0)/intervals.length;
        const sd=Math.sqrt(intervals.reduce((a,b)=>a+(b-mean)**2,0)/intervals.length);
        console.log('[clock port '+(port+1)+'] pulses=96 mean='+mean.toFixed(3)+'ms min='+Math.min(...intervals).toFixed(3)+'ms max='+Math.max(...intervals).toFixed(3)+'ms sd='+sd.toFixed(3)+'ms bpm='+(2500/mean).toFixed(3)+' duplicate='+duplicateStamps);
        intervals=[];duplicateStamps=0;
      }
    }
    lastClock=stamp;
  }
  createInterface({input:child.stdout}).on('line',line=>{
    if(native[port]!==child||shuttingDown)return;
    if(line==='READY'){clearTimeout(timeout);nativeParsers[port].reset();readyMidi[port]=true;activeMidi[port]=selection;midiState[port]='connected';console.log('MIDI port '+(port+1)+' connected');return}
    if(!readyMidi[port])return;
    const match=/^(\d+) ([0-9a-f]+)$/.exec(line);
    if(!match||match[2].length%2)return;
    const bytes=Array.from(Buffer.from(match[2],'hex'));
    for(const b of bytes)if(b===0xf8)measureClock(BigInt(match[1]));
    worker.postMessage({type:'midi',port,bytes,timestampNs:match[1],...(process.env.MCL_CLOCK_TRACE==='1'?{queuedAtNs:process.hrtime.bigint().toString()}:{})});
  });
}
let scanInProgress=false;
async function reconcileMidi(){
  if(shuttingDown||scanInProgress||!desiredMidi.length)return;
  scanInProgress=true;
  try{
    const devices=await listMidi();
    if(shuttingDown)return;
    for(const [port,p] of desiredMidi.entries()){
      if(p.input===null&&p.output===null)continue;
      const available=['input','output'].every(k=>p[k]===null||devices.some(d=>d.direction===(k==='input'?'IN':'OUT')&&d.id===p[k]));
      if(!available){if(native[port])disconnectNative(port,'Endpoint offline');else midiState[port]='waiting';continue}
      if(!native[port])connectNative(port,['--uid',String(p.input??'none'),String(p.output??'none')],p);
    }
  }catch(e){console.error('MIDI discovery:',e.message)}finally{scanInProgress=false}
}
let midiTimer=null;
if(autoMidi){
  // Install worker listeners before asynchronous MIDI discovery.
  midiTimer=setInterval(reconcileMidi,2500);
}else if(nativeMode){
  const indices=nativeMode.split(',');
  if(indices.length!==2||indices.some(x=>!/^\d+$/.test(x))){console.error('Set MCL_COREMIDI=inputIndex,outputIndex or auto');worker.terminate();process.exit(1)}
  connectNative(0,indices);
}

let controller=null, controllerRetry=null, controllerState=process.env.MCL_ENCDR==='1'?'waiting':'disabled';
let client=null,frame=null,encoderValues=null,surfaceState=null,status={type:'status',message:'Starting firmware'};
const heldBySource={panel:new Set(),controller:new Set()};
function buttonInput(source,m){
  if(m.type==='release'){
    for(const key of [...heldBySource[source]]){const [type,id]=key.split(':');buttonInput(source,{type,id:Number(id),down:false})}
    return;
  }
  if(m.type!=='button'&&m.type!=='encoderButton'){worker.postMessage(m);return}
  if(!Number.isInteger(m.id)||m.id<0||m.id>=(m.type==='button'?38:4)||typeof m.down!=='boolean')return;
  const key=m.type+':'+m.id;
  const other=source==='panel'?'controller':'panel';
  const before=heldBySource[source].has(key)||heldBySource[other].has(key);
  if(m.down)heldBySource[source].add(key);else heldBySource[source].delete(key);
  const after=heldBySource[source].has(key)||heldBySource[other].has(key);
  if(before!==after)worker.postMessage({...m,down:after});
}
function controllerFrame(child=controller){
  if(!child||controller!==child||controllerState!=='connected'||!child.stdin.writable||child.stdin.writableNeedDrain)return;
  const right=()=>{if(frame&&child.lastFrame!==frame){child.lastFrame=frame;child.stdin.write(JSON.stringify(frame.bytes)+'\n');}};
  const left=()=>{if(surfaceState&&child.lastSurface!==surfaceState){child.lastSurface=surfaceState;child.stdin.write(JSON.stringify(surfaceState)+'\n');}};
  const first=child.preferRight?right:left, second=child.preferRight?left:right;
  child.preferRight=!child.preferRight;first();if(!child.stdin.writableNeedDrain)second();
}
function startController(){
  if(shuttingDown||controller||process.env.MCL_ENCDR!=='1')return;
  const binary=path.join(here,'encdr/target/release/mcl-encdr');
  if(!fs.existsSync(binary)){controllerState='unavailable';return}
  controllerState='waiting';
  const child=spawn(binary,[],{stdio:['pipe','pipe','inherit']});
  controller=child;
  let failed=false;
  function retry(reason){
    if(failed)return;failed=true;
    if(controller!==child)return;
    controller=null;controllerState='waiting';buttonInput('controller',{type:'release'});
    console.log('ENCDR: '+reason);
    child.kill();
    if(!shuttingDown)controllerRetry=setTimeout(startController,2500);
  }
  child.on('error',e=>retry(e.message));
  child.on('exit',code=>retry('exited '+code));
  child.stdin.on('error',e=>retry(e.message));
  child.stdin.on('drain',()=>{if(controller===child)controllerFrame(child)});
  let lastSentFrame=null;
  createInterface({input:child.stdout}).on('line',line=>{
    if(controller!==child||shuttingDown)return;
    try{const m=JSON.parse(line);
      if(m.type==='controllerState'&&['connected','released'].includes(m.state)){
        controllerState=m.state;
        if(m.state==='released')buttonInput('controller',{type:'release'});
        else {child.lastFrame=null;child.lastSurface=null;controllerFrame(child)}
        return;
      }
      if(controllerState==='connected'&&['perfDelta','mixerDelta','mixerMute','fxDelta'].includes(m.type)){if(Number.isInteger(m.id)&&m.id>=0&&m.id<(m.type==='perfDelta'?4:16)&&(m.type==='mixerMute'||(Number.isInteger(m.delta)&&Math.abs(m.delta)<=127)))worker.postMessage(m);return}
      if(controllerState!=='connected'||!['button','encoder','encoderButton'].includes(m.type)||!Number.isInteger(m.id)||m.id<0||m.id>(m.type==='button'?37:3))return;
      if(m.type==='encoder'){if(!Number.isInteger(m.delta)||Math.abs(m.delta)>127)return;worker.postMessage(m)}
      else buttonInput('controller',m);
    }catch{}
  });
}
startController();
let monomeState=null;const heldGridKeys=new Map();const releaseMonome=()=>{heldGridKeys.clear();worker.postMessage({type:'monomeAction',op:'release'})};
const monome=process.env.MCL_MONOME==='1'?new Monome({deviceId:process.env.MCL_MONOME_ID,onDisconnect:releaseMonome,onKey:(x,y,s)=>{
  const key=y*16+x;
  if(s===0){const held=heldGridKeys.get(key);if(held){heldGridKeys.delete(key);worker.postMessage({...held,down:0})}return}
  if(monomeState?.view==='seq'){const {focus,tonal,page,length,notes}=monomeState;if(focus===255||y>=(tonal?8:4)||heldGridKeys.size)return;const step=tonal?page*16+x:y*16+x,note=tonal?notes[7-y]:-1;if(step>=length||note===255)return;const event={type:'monomeAction',op:'step',track:focus,step,note,down:1};heldGridKeys.set(key,event);worker.postMessage(event);return}

  if(s!==1||y>=6||!monomeState)return;
  worker.postMessage({type:'monomeAction',op:'gridPress',row:monomeState.offset+y,mask:1<<x,mode:monomeState.mode});
}}):null;
function send(m){if(client&&!client.destroyed){if(client.writableLength>262144){client.destroy();return}client.write('data: '+JSON.stringify(m)+'\n\n')}};worker.on('message',m=>{if(m.type==='clockTrace'){const line='CLOCK_TRACE '+JSON.stringify(m);console.log(line);if(process.env.MCL_CLOCK_TRACE_FILE){try{fs.appendFileSync(process.env.MCL_CLOCK_TRACE_FILE,line+'\n')}catch(e){console.error('Clock trace file: '+e.message)}}return}if(m.type==='monomeState'){if(monomeState?.view!==m.view||monomeState?.focus!==m.focus)heldGridKeys.clear();monomeState=m;monome?.update(m);return}if(m.type==='monomeResult'){console.log('Monome request:',m.op,m.row,m.accepted?'queued':'rejected');return}if(m.type==='stopped'){workerClean=m.clean===true;return}if(m.type==='error')workerFailure=m.message||'Firmware error';if(nativeMode&&m.type==='midiByte'&&readyMidi[m.port])nativeParsers[m.port]?.push(m.byte);if(m.type==='frame'){m.bytes=Array.from(m.bytes);frame=m;controllerFrame()}else if(m.type==='encoderValues'){encoderValues=m}else if(m.type==='surfaceState'){surfaceState=m;controllerFrame();return}else if(m.type==='ready'||m.type==='error')status=m;send(m)});worker.on('error',e=>{workerFailure=String(e);status={type:'error',message:workerFailure};send(status)});worker.on('exit',code=>{workerStopped=true;if(!shuttingDown){workerFailure=workerFailure||'Firmware worker exited ('+code+')';console.error(workerFailure);shutdown(1)}else finishShutdown()});
const server=http.createServer((req,res)=>{const u=new URL(req.url,'http://127.0.0.1');if(req.method==='GET'&&u.pathname==='/connection-state'&&req.headers['x-mcl-token']===token){res.writeHead(200,{'Content-Type':'application/json','Cache-Control':'no-store'});res.end(JSON.stringify({native:!!nativeMode,states:midiState,controller:controllerState}));return}if(autoMidi&&req.headers['x-mcl-token']===token&&u.pathname==='/native-midi'){
  const json=(code,value)=>{res.writeHead(code,{'Content-Type':'application/json','Cache-Control':'no-store'});res.end(JSON.stringify(value))};
  if(req.method==='GET'){listMidi().then(devices=>json(200,{devices,saved:readMidiPrefs(),active:activeMidi,states:midiState})).catch(e=>json(503,{error:e.message}));return}
  if(req.method==='POST'){let body='';req.on('data',b=>{body+=b;if(body.length>4096)req.destroy()});req.on('end',async()=>{try{const p=normalizePrefs(JSON.parse(body));const devices=await listMidi();if(p.ports.some(port=>!['input','output'].every(k=>port[k]===null||devices.some(d=>d.direction===(k==='input'?'IN':'OUT')&&d.id===port[k]))))throw Error('MIDI endpoint unavailable; refresh list');fs.mkdirSync(path.dirname(midiPrefs),{recursive:true});const tmp=midiPrefs+'.'+randomBytes(8).toString('hex');fs.writeFileSync(tmp,JSON.stringify(p),{mode:0o600});fs.renameSync(tmp,midiPrefs);json(200,{restartRequired:true})}catch(e){json(400,{error:e.message})}});return}
}if(req.method==='GET'&&u.pathname==='/'){res.writeHead(200,{'Content-Type':'text/html; charset=utf-8','Cache-Control':'no-store'});res.end(fs.readFileSync(path.join(here,'panel.html'),'utf8').replace('__TOKEN__',token).replace('__NATIVE__',nativeMode?'true':'false'));return}if(req.method==='GET'&&u.pathname==='/midi-stream.mjs'){res.writeHead(200,{'Content-Type':'text/javascript'});res.end(fs.readFileSync(path.join(here,'midi-stream.mjs')));return}if(req.method==='GET'&&u.pathname==='/events'&&u.searchParams.get('token')===token){if(client){client.end();buttonInput('panel',{type:'release'})}client=res;res.writeHead(200,{'Content-Type':'text/event-stream','Cache-Control':'no-cache','Connection':'keep-alive'});send(status);if(frame)send(frame);if(encoderValues)send(encoderValues);res.on('close',()=>{if(client===res){client=null;buttonInput('panel',{type:'release'})}});return}if(req.method==='POST'&&u.pathname==='/input'&&req.headers['x-mcl-token']===token){let body='';req.on('data',b=>{body+=b;if(body.length>300000)req.destroy()});req.on('end',()=>{try{const m=JSON.parse(body);if(m.type==='monomeAction'&&monome&&['offset','load','save','page','tonal','release'].includes(m.op)){if(['view','page','tonal','release'].includes(m.op))releaseMonome();worker.postMessage(m);res.writeHead(204);res.end();return}if(!['button','encoder','encoderButton','release','midi','perfDelta','mixerDelta','mixerMute','pointer'].includes(m.type))throw Error();if(!(nativeMode&&m.type==='midi'))buttonInput('panel',m);res.writeHead(204);res.end()}catch{res.writeHead(400);res.end()}});return}res.writeHead(404);res.end()});server.listen(Number(process.env.MCL_HTTP_PORT||0),'127.0.0.1',()=>console.log('Open http://127.0.0.1:'+server.address().port));let exitCode=0,shutdownTimer=null;
let shutdownFinishing=false,monomeClosed=Promise.resolve();
async function finishShutdown(){
  if(!workerStopped||shutdownFinishing)return;shutdownFinishing=true;
  // All worker MIDI messages precede its exit. Close bridge stdin, allowing
  // the helper to consume queued messages before it exits naturally.
  const drains=native.filter(Boolean).map(child=>new Promise(resolve=>{
    if(child.exitCode!==null||child.signalCode!==null){resolve();return}
    child.once('exit',resolve);child.once('error',resolve);child.stdin.end();
  }));
  await Promise.all([monomeClosed,...drains]);
  clearTimeout(shutdownTimer);
  process.exit(exitCode||(!workerClean||workerFailure?1:0));
}
function shutdown(code=0){
  if(shuttingDown)return;shuttingDown=true;exitCode=typeof code==='number'?code:0;
  clearInterval(midiTimer);clearTimeout(controllerRetry);monomeClosed=monome?.close()??Promise.resolve();
  controller?.stdin.end();controller?.kill();
  client?.end();server.close();
  shutdownTimer=setTimeout(()=>{console.error('Device shutdown timed out');for(let i=0;i<3;i++)disconnectNative(i,'Shutdown timeout');process.exit(1)},4000);
  if(workerStopped){finishShutdown();return}
  worker.postMessage({type:'stop'});
}
process.on('SIGINT',()=>shutdown());process.on('SIGTERM',()=>shutdown());
if(autoMidi)void reconcileMidi();
