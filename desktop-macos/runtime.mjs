import fs from 'node:fs';
import path from 'node:path';
import {performance} from 'node:perf_hooks';
// Standalone, single-entry firmware host. Callbacks run inside the current WASM entry.
export class Runtime {
  constructor(wasm, root, {headless=true, onFrame=()=>{}, onMidi=()=>{}, onPoll=()=>{}}={}) {
    fs.mkdirSync(root,{recursive:true}); this.root=fs.realpathSync(root); this.cwd=this.root;
    this.start=performance.now(); this.last=0; this.files=new Map(); this.dirs=new Map(); this.next=1;
    this.allocations=new Map(); this.free=[]; this.heap=0; this.input=[[],[],[]]; this.pointer=[];this.buttons=0n; this.encoders=[0,0,0,0]; this.encoderButtons=0;
    const us=()=>Math.floor((performance.now()-this.start)*1000);
    const guarded=(f)=> (...args)=>{try{return f(...args)}catch{return -1}};
    const p=(a)=>this.resolve(this.string(a)); const file=(id)=>{const f=this.files.get(id);if(!f)throw Error('Invalid handle');return f};
    const env={
      _ZdlPvm:(a)=>this.release(a), __cxa_pure_virtual:()=>{throw Error('Pure virtual call')}, atexit:()=>0,
      host_millis:()=>Math.floor(us()/1000), host_micros:us,
      host_yield:()=>{onPoll(this);}, host_headless_boot:()=>+headless,
      host_audio_pending_us:()=>{const t=us();const n=Math.min(20000,Math.max(0,t-this.last));this.last+=n;return n},
      host_display_dirty:()=>onFrame(this.frame()), host_log:a=>fs.writeSync(2,this.string(a)+'\n'),
      host_input_button_mask:()=>this.buttons, host_input_encoder_button_mask:()=>this.encoderButtons,
      host_input_encoder_delta:i=>{const n=this.encoders[i]??0;this.encoders[i]=0;return n}, host_input_pointer_pop:(a,n)=>{if(n!==12||!this.pointer.length)return 0;const m=this.pointer.shift();const b=this.bytes(a,12);const v=new DataView(b.buffer,b.byteOffset,b.byteLength);v.setUint8(0,m.kind);v.setUint8(1,m.buttons);v.setUint8(2,m.modifiers);v.setUint8(3,0);v.setInt16(4,m.x,true);v.setInt16(6,m.y,true);v.setInt16(8,m.dx,true);v.setInt16(10,m.dy,true);return 12},
      host_midi_in_pop:i=>{const b=this.input[i]?.shift();this.midiStamp=b?.stamp??-1;return b?.byte??-1}, host_midi_in_timestamp:()=>this.midiStamp??-1, host_midi_out_push:(i,b)=>onMidi(i,b),
      host_malloc:n=>this.allocate(n),host_free:a=>this.release(a),host_realloc:(a,n)=>this.reallocate(a,n),
      host_fs_open:guarded((a,m)=>{const C=fs.constants;let flags=(m&3)===3?C.O_RDWR:(m&2)?C.O_WRONLY:C.O_RDONLY;if(m&4)flags|=C.O_CREAT;if(m&8)flags|=C.O_EXCL;if(m&16)flags|=C.O_APPEND;if(m&32)flags|=C.O_TRUNC;const fd=fs.openSync(p(a),flags,0o600);const id=this.next++;this.files.set(id,{fd,pos:(m&16)?fs.fstatSync(fd).size:0,append:!!(m&16)});return id}),
      host_fs_close:guarded(id=>{fs.closeSync(file(id).fd);this.files.delete(id);return 0}),
      host_fs_read:guarded((id,a,n)=>{const f=file(id);const k=fs.readSync(f.fd,this.bytes(a,n),0,n,f.pos);f.pos+=k;return k}),
      host_fs_write:guarded((id,a,n)=>{const f=file(id);const k=fs.writeSync(f.fd,this.bytes(a,n),0,n,f.append?null:f.pos);f.pos=f.append?fs.fstatSync(f.fd).size:f.pos+k;return k}),
      host_fs_seek:guarded((id,n)=>{if(n<0)return -1;file(id).pos=n;return n}),host_fs_tell:guarded(id=>file(id).pos),host_fs_size:guarded(id=>fs.fstatSync(file(id).fd).size),
      host_fs_sync:guarded(id=>{fs.fsyncSync(file(id).fd);return 0}),host_fs_truncate:guarded((id,n)=>{fs.ftruncateSync(file(id).fd,n);return 0}),
      host_fs_exists:a=>{try{return +fs.existsSync(p(a))}catch{return 0}},host_fs_is_dir:a=>{try{return +fs.statSync(p(a)).isDirectory()}catch{return 0}},
      host_fs_mkdir:guarded((a,r)=>{fs.mkdirSync(p(a),{recursive:!!r});return 0}),host_fs_rmdir:guarded(a=>{fs.rmdirSync(p(a));return 0}),host_fs_remove:guarded(a=>{fs.unlinkSync(p(a));return 0}),host_fs_rename:guarded((a,b)=>{fs.renameSync(p(a),p(b));return 0}),
      host_fs_chdir:guarded(a=>{const q=p(a);if(!fs.statSync(q).isDirectory())return -1;this.cwd=q;return 0}),
      host_fs_dir_open:guarded(a=>{const id=this.next++;this.dirs.set(id,{names:fs.readdirSync(p(a)),i:0});return id}),
      host_fs_dir_next:guarded((id,a,n)=>{const d=this.dirs.get(id);if(d.i>=d.names.length)return 0;const b=Buffer.from(d.names[d.i++]);if(b.length>=n)return -1;const out=this.bytes(a,n);out.fill(0);out.set(b);return 1}),
      host_fs_dir_close:guarded(id=>this.dirs.delete(id)?0:-1),host_fs_dir_rewind:guarded(id=>{this.dirs.get(id).i=0;return 0})
    };
    for(const k of ['sin','cos','tan','sqrt','pow','exp','log'])env['host_math_'+k]=Math[k];
    this.instance=new WebAssembly.Instance(new WebAssembly.Module(wasm),{env});this.e=this.instance.exports;
    this.heap=this.e.memory.buffer.byteLength; this.e.__wasm_call_ctors?.();
    if((this.e.mcl_abi_version()>>>16)!==1)throw Error('Unsupported MCL ABI');
    try { this.e.mcl_setup(); } catch(e) { this.close(); throw e; }
  }
  bytes(a,n){return new Uint8Array(this.e.memory.buffer,a>>>0,n)}
  string(a){const b=new Uint8Array(this.e.memory.buffer);let end=b.indexOf(0,a>>>0);if(end<0)throw Error('Unterminated string');return Buffer.from(b.subarray(a>>>0,end)).toString()}
  resolve(name){const q=path.resolve(name.startsWith('/')?this.root:this.cwd,name.replace(/^\/+/,''));if(q!==this.root&&!q.startsWith(this.root+path.sep))throw Error('Storage escape');let parent=q;while(!fs.existsSync(parent))parent=path.dirname(parent);const real=fs.realpathSync(parent);if(real!==this.root&&!real.startsWith(this.root+path.sep))throw Error('Symlink escape');return q}
  allocate(n){n=Math.ceil((n>>>0||1)/16)*16;if(n>64*1024*1024)return 0;const i=this.free.findIndex(b=>b.n>=n);if(i>=0){const b=this.free.splice(i,1)[0];this.allocations.set(b.a,b.n);return b.a}const a=this.heap;const end=a+n;if(end>128*1024*1024)return 0;const need=end-this.e.memory.buffer.byteLength;if(need>0)this.e.memory.grow(Math.ceil(need/65536));this.heap=end;this.allocations.set(a,n);return a}
  release(a){const n=this.allocations.get(a);if(n){this.allocations.delete(a);this.free.push({a,n})}}
  reallocate(a,n){if(!a)return this.allocate(n);if(!n){this.release(a);return 0}const old=this.allocations.get(a);if(!old)return 0;const b=this.allocate(n);if(b){this.bytes(b,Math.min(n,old)).set(this.bytes(a,Math.min(n,old)));this.release(a)}return b}
  frame(){return this.bytes(this.e.mcl_framebuffer_offset(),this.e.mcl_framebuffer_stride()*this.e.mcl_framebuffer_height()).slice()}
  tick(){this.e.mcl_tick_gui();if(!this.firstTickDone){this.last=Math.floor((performance.now()-this.start)*1000);this.firstTickDone=true}}
  close(){let error;for(const f of this.files.values()){try{fs.closeSync(f.fd)}catch(e){error??=e}}this.files.clear();this.dirs.clear();if(error)throw error}
}
