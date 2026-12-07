import {spawn} from 'node:child_process';import {createInterface} from 'node:readline';import {MidiStream} from './midi-stream.mjs';
import http from 'node:http';import fs from 'node:fs';import path from 'node:path';import os from 'node:os';import {Worker} from 'node:worker_threads';import {fileURLToPath} from 'node:url';import {randomBytes} from 'node:crypto';
const here=path.dirname(fileURLToPath(import.meta.url));const token=randomBytes(24).toString('hex');const wasm=path.resolve(process.argv[2]||path.join(here,'../build_wasm/mcl.wasm'));const root=process.argv[3]||path.join(os.homedir(),'Library','Application Support','MCL Desktop','data');
if(!fs.existsSync(wasm)){console.error('Firmware missing. Run bash desktop-macos/build-wasm.sh first.');process.exit(1)}
const worker=new Worker(new URL('./worker.mjs',import.meta.url),{workerData:{wasm,root}});let native=null;const nativeMode=process.env.MCL_COREMIDI;
if(nativeMode){
  const indices=nativeMode.split(',');
  if(indices.length!==2||indices.some(x=>!/^\d+$/.test(x))){console.error('Set MCL_COREMIDI=inputIndex,outputIndex');worker.terminate();process.exit(1)}
  native=spawn(path.join(here,'coremidi-bridge'),indices,{stdio:['pipe','pipe','inherit']});
  native.on('error',e=>{console.error('CoreMIDI:',e.message);process.exit(1)});
  native.on('exit',code=>{console.error('CoreMIDI exited:',code);process.exit(1)});
  native.stdin.on('error',e=>{console.error('CoreMIDI output:',e.message);process.exit(1)});
  let lastClock=null, intervals=[], duplicateStamps=0;
  function measureClock(stamp) {
    if(lastClock!==null){
      const ms=Number(stamp-lastClock)/1e6;
      if(ms===0)duplicateStamps++;
      if(ms>0&&ms<1000)intervals.push(ms);
      if(intervals.length===96){
        const mean=intervals.reduce((a,b)=>a+b,0)/intervals.length;
        const sd=Math.sqrt(intervals.reduce((a,b)=>a+(b-mean)**2,0)/intervals.length);
        console.log('[clock] pulses=96 mean='+mean.toFixed(3)+'ms min='+Math.min(...intervals).toFixed(3)+'ms max='+Math.max(...intervals).toFixed(3)+'ms sd='+sd.toFixed(3)+'ms bpm='+(2500/mean).toFixed(3)+' duplicate='+duplicateStamps);
        intervals=[];duplicateStamps=0;
      }
    }
    lastClock=stamp;
  }
  createInterface({input:native.stdout}).on('line',line=>{
    const match=/^(\d+) ([0-9a-f]+)$/.exec(line);
    if(!match||match[2].length%2)return;
    const bytes=Array.from(Buffer.from(match[2],'hex'));
    for(const b of bytes)if(b===0xf8)measureClock(BigInt(match[1]));
    worker.postMessage({type:'midi',port:0,bytes,timestampNs:match[1]});
  });
}
const nativeParser=new MidiStream(bytes=>{if(native)native.stdin.write(Buffer.from(bytes).toString('hex')+'\n')});
let controller=null;
if(process.env.MCL_ENCDR==='1'){
  controller=spawn(path.join(here,'encdr/target/release/mcl-encdr'),[],{stdio:['pipe','pipe','inherit']});
  const held=new Set();
  function releaseController(){for(const id of held){worker.postMessage({type:'button',id,down:false});if(id<4)worker.postMessage({type:'encoderButton',id,down:false})}held.clear()}
  controller.on('error',e=>{console.error('ENCDR:',e.message);releaseController();controller=null});
  controller.on('exit',code=>{console.error('ENCDR exited:',code);releaseController();controller=null});
  controller.stdin.on('error',()=>{});
  createInterface({input:controller.stdout}).on('line',line=>{
    try{const m=JSON.parse(line);
      if(!['button','encoder','encoderButton'].includes(m.type)||!Number.isInteger(m.id)||m.id<0||m.id>(m.type==='button'?7:3))return;
      if(m.type==='encoder'){if(!Number.isInteger(m.delta)||Math.abs(m.delta)>127)return}
      else {if(typeof m.down!=='boolean')return;if(m.type==='button'){if(m.down)held.add(m.id);else held.delete(m.id)}}
      worker.postMessage(m);
    }catch{}
  });
}
let client=null,frame=null,status={type:'status',message:'Starting firmware'};function send(m){if(client&&!client.destroyed)client.write('data: '+JSON.stringify(m)+'\n\n')};worker.on('message',m=>{if(native&&m.type==='midiByte'&&m.port===0)nativeParser.push(m.byte);if(m.type==='frame'){m.bytes=Array.from(m.bytes);frame=m;if(controller?.stdin.writable&&!controller.stdin.writableNeedDrain)controller.stdin.write(JSON.stringify(m.bytes)+'\n')}else if(m.type==='encoderValues'){if(controller?.stdin.writable&&!controller.stdin.writableNeedDrain)controller.stdin.write(JSON.stringify(m)+'\n')}else if(m.type==='ready'||m.type==='error')status=m;send(m)});worker.on('error',e=>{status={type:'error',message:String(e)};send(status)});
const server=http.createServer((req,res)=>{const u=new URL(req.url,'http://127.0.0.1');if(req.method==='GET'&&u.pathname==='/'){res.writeHead(200,{'Content-Type':'text/html; charset=utf-8','Cache-Control':'no-store'});res.end(fs.readFileSync(path.join(here,'panel.html'),'utf8').replace('__TOKEN__',token).replace('__NATIVE__',native?'true':'false'));return}if(req.method==='GET'&&u.pathname==='/midi-stream.mjs'){res.writeHead(200,{'Content-Type':'text/javascript'});res.end(fs.readFileSync(path.join(here,'midi-stream.mjs')));return}if(req.method==='GET'&&u.pathname==='/events'&&u.searchParams.get('token')===token){if(client){client.end();worker.postMessage({type:'release'})}client=res;res.writeHead(200,{'Content-Type':'text/event-stream','Cache-Control':'no-cache','Connection':'keep-alive'});send(status);if(frame)send(frame);res.on('close',()=>{if(client===res){client=null;worker.postMessage({type:'release'})}});return}if(req.method==='POST'&&u.pathname==='/input'&&req.headers['x-mcl-token']===token){let body='';req.on('data',b=>{body+=b;if(body.length>300000)req.destroy()});req.on('end',()=>{try{const m=JSON.parse(body);if(!['button','encoder','encoderButton','release','midi'].includes(m.type))throw Error();if(!(native&&m.type==='midi'))worker.postMessage(m);res.writeHead(204);res.end()}catch{res.writeHead(400);res.end()}});return}res.writeHead(404);res.end()});server.listen(0,'127.0.0.1',()=>console.log('Open http://127.0.0.1:'+server.address().port));process.on('SIGINT',()=>{controller?.stdin.end();native?.kill();worker.postMessage({type:'stop'});server.close();setTimeout(()=>process.exit(),200)});
