import dgram from 'node:dgram';
export function osc(address, ...args) {
  const str=s=>{const b=Buffer.from(s+'\0');return Buffer.concat([b,Buffer.alloc((4-b.length%4)%4)])};
  return Buffer.concat([str(address),str(','+args.map(v=>typeof v==='string'?'s':'i').join('')), ...args.map(v=>{if(typeof v==='string')return str(v);const b=Buffer.alloc(4);b.writeInt32BE(v);return b})]);
}
export function decodeOsc(b) {
  let i=0;
  const str=()=>{const end=b.indexOf(0,i);if(end<0)throw Error('OSC string');const s=b.toString('utf8',i,end);i=(end+4)&~3;if(i>b.length)throw Error('OSC padding');return s};
  const address=str(), types=str();if(!address.startsWith('/')||!types.startsWith(','))throw Error('OSC header');
  const args=[];for(const t of types.slice(1)){if(t==='s')args.push(str());else if(t==='i'){args.push(b.readInt32BE(i));i+=4}else throw Error('OSC type')}
  if(i!==b.length)throw Error('OSC length');return {address,args};
}
export function renderGrid(state, pulse=true, activeLevel=12) {
  const out=Array(128).fill(0);
  for(let y=0;y<6;y++)for(let x=0;x<16;x++){
    const row=state.offset+y, t=state.tracks[x]>>>0;
    const stored=!!(state.rows[y]&(1<<x)), active=(t&255)===row;
    const pending=((t>>>8)&255)===row||((t>>>16)&255)===row||!!(state.queued[y]&(1<<x));
    const cursor=state.cursorRow===row&&state.cursorCol===x;
    out[y*16+x]=cursor?15:!stored?0:pending?(pulse?11:2):active?(state.clock===255?8:activeLevel):4;
  }
  if(Number.isInteger(state.clock)&&state.clock>=0&&state.clock<64){
    const bar=Math.floor(state.clock/16),step=state.clock%16;
    out[96+bar]=3;
    out[96+step]=15;
  }
  return out;
}
// Use a single shared mapping for rendering and key input. Notes outside
// the selected scale/window remain visible as dim trigs at the nearest row.
export function sequenceNoteRow(notes,note) {
  let best=-1,distance=Infinity;
  for(let y=0;y<8;y++){const n=notes[7-y];if(!Number.isInteger(n)||n===255)continue;const d=Math.abs(n-note);if(d<distance){best=y;distance=d}}
  return best<0?7:best;
}
export function renderSequence(state) {
  const out=Array(128).fill(0);
  if(state.focus===255)return out;
  if(!state.tonal){
    for(let step=0;step<Math.min(64,state.length);step++){
      const v=state.steps[step]>>>0;
      out[step]=(v&1)?((v&2)?12:15):step===state.playhead?7:0;
    }
    return out;
  }
  for(let x=0;x<16;x++){
    const step=state.page*16+x;
    if(step>=state.length)continue;
    const v=state.steps[step]>>>0;
    // Show the time cursor independently of pitch availability or selected page.
    if(state.playhead!==255&&x===state.playhead%16)
      for(let y=0;y<8;y++)out[y*16+x]=Math.floor(state.playhead/16)===state.page?7:2;
    if(v&1){
      const note=(v>>>8)&255,degree=(v>>>16)&255,y=degree>=1&&degree<=8?8-degree:degree===9?7:degree===10?0:sequenceNoteRow(state.notes,note);
      const exact=degree!==9&&degree!==10&&state.notes[7-y]===note&&note!==255;
      out[y*16+x]=(v&2)?12:exact?15:5;
    }
  }
  return out;
}
// serialosc is external; no native dependency or additional playback engine.
export class Monome {
  constructor({onKey,onDisconnect,deviceId,log=console.log}={}) {
    this.onKey=onKey;this.onDisconnect=onDisconnect;this.deviceId=deviceId;this.log=log;this.socket=dgram.createSocket('udp4');this.port=0;this.device=null;this.last=null;this.state=null;this.closed=false;
    this.socket.on('error',e=>log('Monome: '+e.message));
    this.socket.on('message',(b,r)=>{if(this.closed||r.address!=='127.0.0.1')return;try{this.receive(decodeOsc(b),r.port)}catch{}});
    this.socket.bind(0,'127.0.0.1',()=>{if(this.closed){this.socket.close();return}this.port=this.socket.address().port;this.discover();this.timer=setInterval(()=>{this.discover()},250);this.paintTimer=setInterval(()=>this.paint(),40)});
  }
  send(port,address,...args){if(!this.closed&&this.port)this.socket.send(osc(address,...args),port,'127.0.0.1',()=>{})}
  discover(){
    if(!this.device||Date.now()-this.device.seen>3000){
      if(this.device){this.device=null;this.last=null;this.onDisconnect?.()}
      this.send(12002,'/serialosc/list','127.0.0.1',this.port);
    }else this.send(this.device.port,'/sys/info','127.0.0.1',this.port);
  }
  receive({address,args},port){
    if(address==='/serialosc/device'&&port===12002){
      const [id,type,p]=args;
      if(this.device||typeof id!=='string'||(this.deviceId&&id!==this.deviceId)||typeof type!=='string'||!/(grid|128|monome)/i.test(type)||!Number.isInteger(p)||p<1||p>65535)return;
      this.device={id,port:p,seen:Date.now(),ready:false};
      this.send(p,'/sys/host','127.0.0.1');this.send(p,'/sys/port',this.port);this.send(p,'/sys/prefix','/mcl');
      this.send(p,'/sys/info','127.0.0.1',this.port);return;
    }
    if(!this.device||port!==this.device.port)return;
    if(address==='/sys/size'){
      this.device.seen=Date.now();
      if(args[0]!==16||args[1]!==8){this.log('Monome MVP requires 16x8');this.device.ready=false;return}
      if(!this.device.ready){this.device.ready=true;this.last=null;this.log('Monome connected: '+this.device.id);this.paint()}
    }
    if(address==='/mcl/grid/key'&&this.device.ready){
      const [x,y,s]=args;
      if(Number.isInteger(x)&&x>=0&&x<16&&Number.isInteger(y)&&y>=0&&y<8&&(s===0||s===1))this.onKey?.(x,y,s);
    }
  }
  update(state){this.state=state;this.paint()}
  paint(){
    if(!this.device?.ready||!this.state)return;
    const leds=this.state.view==='seq'?renderSequence(this.state):renderGrid(this.state,Math.floor(Date.now()/125)%2===0,Math.round(9+5*Math.sin(Date.now()*Math.PI/500)));
    if(this.last&&leds.every((v,i)=>v===this.last[i]))return;
    for(const x of [0,8]){
      const block=[];for(let y=0;y<8;y++)block.push(...leds.slice(y*16+x,y*16+x+8));
      this.send(this.device.port,'/mcl/grid/led/level/map',x,0,...block);
    }
    this.last=leds;
  }
  close(){
    if(this.closed)return this.closePromise??Promise.resolve();
    this.closed=true;clearInterval(this.timer);clearInterval(this.paintTimer);
    this.closePromise=new Promise(resolve=>{
      if(!this.port){resolve();return}
      const finish=()=>{try{this.socket.close(()=>resolve())}catch{resolve()}};
      if(this.device?.ready){
        // Wait for UDP send completion before destroying the socket.
        this.socket.send(osc('/mcl/grid/led/all',0),this.device.port,'127.0.0.1',err=>{if(err)this.log('Monome clear: '+err.message);finish()});
      }else finish();
    });
    return this.closePromise;
  }
}
