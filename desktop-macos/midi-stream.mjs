// Assemble UART bytes into complete MIDI 1.0 messages for a desktop transport.
// Realtime messages do not disturb running status or an open SysEx.
export class MidiStream {
  constructor(emit, maxSysex = 1024 * 1024) {
    this.emit = emit; this.maxSysex = maxSysex; this.reset();
  }
  reset() { this.running = 0; this.pending = []; this.remaining = 0; this.sysex = null; }
  push(byte) {
    if (!Number.isInteger(byte) || byte < 0 || byte > 255) throw new RangeError('MIDI byte');
    if (byte >= 0xf8) { this.emit([byte]); return; }
    if (this.sysex) {
      if (byte === 0xf7) { this.sysex.push(byte); this.emit(this.sysex); this.sysex = null; return; }
      if (byte < 0x80) {
        if (this.sysex.length < this.maxSysex - 1) this.sysex.push(byte);
        else this.sysex = null;
        return;
      }
      this.sysex = null;
    }
    if (byte >= 0x80) {
      this.pending = []; this.remaining = 0;
      this.running = byte < 0xf0 ? byte : 0;
      if (byte === 0xf0) { this.sysex = [byte]; return; }
      if (byte === 0xf4 || byte === 0xf5 || byte === 0xf7) return;
      this.pending = [byte];
      this.remaining = byte < 0xf0 ? ((byte & 0xe0) === 0xc0 ? 1 : 2) :
        byte === 0xf2 ? 2 : (byte === 0xf1 || byte === 0xf3) ? 1 : 0;
      if (!this.remaining) { this.emit(this.pending); this.pending = []; }
      return;
    }
    if (!this.remaining && this.running) {
      this.pending = [this.running];
      this.remaining = (this.running & 0xe0) === 0xc0 ? 1 : 2;
    }
    if (!this.remaining) return;
    this.pending.push(byte);
    if (!--this.remaining) { this.emit(this.pending); this.pending = []; }
  }
}
