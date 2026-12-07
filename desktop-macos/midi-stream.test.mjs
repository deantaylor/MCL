import test from 'node:test';
import assert from 'node:assert/strict';
import { MidiStream } from './midi-stream.mjs';
function parse(bytes, max) {
  const out = []; const parser = new MidiStream(m => out.push(m), max);
  bytes.forEach(b => parser.push(b)); return out;
}
test('channel messages and running status', () => assert.deepEqual(parse([0x90,60,100,61,0,0xc0,5,6]), [[0x90,60,100],[0x90,61,0],[0xc0,5],[0xc0,6]]));
test('realtime inside SysEx', () => assert.deepEqual(parse([0xf0,0,0xf8,0x20,0xf7]), [[0xf8],[0xf0,0,0x20,0xf7]]));
test('system common clears running status', () => assert.deepEqual(parse([0x90,60,1,0xf2,0,1,60,2,0xf6]), [[0x90,60,1],[0xf2,0,1],[0xf6]]));
test('realtime between channel data bytes', () => assert.deepEqual(parse([0x90,60,0xfa,100]), [[0xfa],[0x90,60,100]]));
test('status interrupts incomplete message', () => assert.deepEqual(parse([0xf0,1,0x80,60,0]), [[0x80,60,0]]));
test('oversize SysEx discarded', () => assert.deepEqual(parse([0xf0,1,2,3,4,0xf7,0xf8],4), [[0xf8]]));
