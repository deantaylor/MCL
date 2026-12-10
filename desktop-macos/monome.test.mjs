import test from 'node:test';
import assert from 'node:assert/strict';
import {osc,decodeOsc,renderGrid,renderSequence} from './monome.mjs';
test('OSC integer and string round trip',()=>assert.deepEqual(decodeOsc(osc('/serialosc/list','127.0.0.1',1234)),{address:'/serialosc/list',args:['127.0.0.1',1234]}));
test('OSC rejects truncated packet',()=>assert.throws(()=>decodeOsc(osc('/mcl/grid/key',1,2,1).subarray(0,-1))));
test('grid LED state and reserved bottom row',()=>{
 const state={offset:12,rows:[7,0,0,0,0,0],tracks:Array(16).fill(0xffffffff),queued:[0,0,0,0,0,0],clock:6};
 state.tracks[0]=0xffff0c;state.tracks[1]=0xff0cff;
 const frame=renderGrid(state);assert.deepEqual(frame.slice(0,4),[12,11,4,0]);assert.equal(renderGrid(state,false)[1],2);assert.equal(frame[102],15);assert.deepEqual(frame.slice(112),Array(16).fill(0));
});

test('adaptive sequence renderer',()=>{
 const steps=Array(64).fill(0);steps[2]=1|(4<<8);
 let state={focus:0,tonal:true,length:16,playhead:255,page:0,notes:[0,2,4,5,7,9,11,12],steps};
 assert.equal(renderSequence(state)[5*16+2],15);
 assert.equal(renderSequence(state)[2],0);
 assert.equal(renderSequence(state)[0],0);
 assert.equal(renderSequence(state)[4],0);
 state={...state,tonal:false,length:64};assert.equal(renderSequence(state)[2],15);
 assert.deepEqual(renderSequence(state).slice(64),Array(64).fill(0));
});

test('launcher clock shows 16 steps plus dim bar marker',()=>{
 const state={offset:0,rows:Array(6).fill(0),tracks:Array(16).fill(0xffffffff),queued:Array(6).fill(0),clock:0};
 for(let step=0;step<64;step++){state.clock=step;const expected=Array(16).fill(0);expected[Math.floor(step/16)]=3;expected[step%16]=15;assert.deepEqual(renderGrid(state).slice(96,112),expected)}
 state.clock=255;assert.deepEqual(renderGrid(state).slice(96,112),Array(16).fill(0));
});

test('empty sequencer cells stay dark except at playhead',()=>{
 const state={focus:0,tonal:false,length:64,playhead:17,page:0,steps:Array(64).fill(0)};
 const expected=Array(128).fill(0);expected[17]=7;
 assert.deepEqual(renderSequence(state),expected);
});

test('cursor is solid on empty or playing cells and playback pulses independently',()=>{
 const s={offset:12,cursorRow:12,cursorCol:2,rows:[3,0,0,0,0,0],tracks:Array(16).fill(0xffffffff),queued:Array(6).fill(0),clock:6};s.tracks[0]=0xffff0c;
 assert.deepEqual(renderGrid(s,true,5).slice(0,3),[5,4,15]);assert.deepEqual(renderGrid(s,false,14).slice(0,3),[14,4,15]);s.cursorCol=0;assert.equal(renderGrid(s,true,5)[0],15);
});

test('sound-only slots remain dark even when marked loaded or queued',()=>{
 const s={offset:12,rows:Array(6).fill(0),tracks:Array(16).fill(0xffffffff),queued:[2,0,0,0,0,0],clock:6};s.tracks[0]=0xffff0c;
 assert.deepEqual(renderGrid(s).slice(0,2),[0,0]);s.cursorRow=12;s.cursorCol=0;assert.equal(renderGrid(s)[0],15);
});

test('tonal playhead spans all eight rows, even with unavailable pitches or another page playing',()=>{
 const s={focus:0,tonal:true,length:64,page:0,playhead:18,steps:Array(64).fill(0),notes:[0,2,4,5,7,9,255,255]};
 for(let y=0;y<8;y++)assert.equal(renderSequence(s)[y*16+2],2);
 s.page=1;for(let y=0;y<8;y++)assert.equal(renderSequence(s)[y*16+2],7);
});
test('changing scale retains a dim marker for an off-scale programmed trig',()=>{
 const s={focus:0,tonal:true,length:16,page:0,playhead:255,steps:Array(64).fill(0),notes:[0,2,4,5,7,9,11,12]};s.steps[3]=1|(3<<8);
 assert.equal(renderSequence(s).filter(v=>v===5).length,1);s.notes=[0,2,3,5,7,8,10,12];assert.equal(renderSequence(s)[5*16+3],15);
});

test('stable degree row stays visible even when target pitch exceeds machine range',()=>{
 const s={focus:0,tonal:true,length:16,page:0,playhead:255,steps:Array(64).fill(0),notes:[12,14,16,17,19,21,23,255]};
 s.steps[2]=1|(0<<8)|(8<<16);assert.equal(renderSequence(s)[2],5);
 s.steps[2]=1|(16<<8)|(3<<16);assert.equal(renderSequence(s)[5*16+2],15);
});

test('off-window degree indicators stay at corresponding pitch edge',()=>{
 const s={focus:0,tonal:true,length:16,page:0,playhead:255,steps:Array(64).fill(0),notes:[12,14,16,17,19,21,23,24]};
 s.steps[2]=1|(0<<8)|(9<<16);s.steps[3]=1|(36<<8)|(10<<16);
 assert.equal(renderSequence(s)[7*16+2],5);assert.equal(renderSequence(s)[3],5);
});
