import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {Runtime} from './runtime.mjs';
import {ControlSurface} from './control-surface.mjs';

test('workspace paths reject traversal and symlink escape',()=>{
  const base=fs.mkdtempSync(path.join(os.tmpdir(),'mcl-test-'));
  try{
    const root=fs.realpathSync(fs.mkdirSync(path.join(base,'data'),{recursive:true}));
    fs.mkdirSync(path.join(base,'other'));
    fs.symlinkSync(path.join(base,'other'),path.join(root,'link'));
    const r=Object.create(Runtime.prototype);r.root=root;r.cwd=root;
    assert.equal(r.resolve('/project.bin'),path.join(root,'project.bin'));
    assert.throws(()=>r.resolve('../other/project.bin'),/Storage escape/);
    assert.throws(()=>r.resolve('link/project.bin'),/Symlink escape/);
  }finally{fs.rmSync(base,{recursive:true,force:true})}
});
test('all storage handles close, including after a close error',()=>{
  const base=fs.mkdtempSync(path.join(os.tmpdir(),'mcl-test-'));
  try{
    const fd=fs.openSync(path.join(base,'data'),'w');
    const r=Object.create(Runtime.prototype);r.files=new Map([[1,{fd:-1}],[2,{fd}]]);r.dirs=new Map([[1,{}]]);
    assert.throws(()=>r.close());assert.equal(r.files.size,0);assert.equal(r.dirs.size,0);
    assert.throws(()=>fs.fstatSync(fd),/EBADF/);r.close();
  }finally{fs.rmSync(base,{recursive:true,force:true})}
});
test('control sources cannot release each other and high button bits survive',()=>{
  const s=new ControlSurface();
  s.setButton(37,true,'panel');s.setButton(37,true,'controller');
  s.releaseSource('panel');assert.equal(s.buttonMask(),1n<<37n);
  s.releaseSource('controller');assert.equal(s.buttonMask(),0n);
});
test('framebuffer publication does not share mutable memory',()=>{
  const s=new ControlSurface(),f=new Uint8Array(1024);
  f[0]=255;s.subscribe(b=>b.fill(0));s.publishFrame(f);f.fill(0);
  assert.equal(s.framebuffer()[0],255);
});
