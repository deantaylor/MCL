// Shared control state for virtual panel and future ENCDR adapter.
// Firmware ABI: 38 buttons, four encoders, pressed bits active high.
export class ControlSurface {
  #buttons = new Map();
  #encoderButtons = new Map();
  #deltas = [0,0,0,0];
  #frame = new Uint8Array(1024);
  #listeners = new Set();
  static check(id, count) {
    if (!Number.isInteger(id) || id < 0 || id >= count) throw new RangeError('Control index');
  }
  setButton(id, pressed, source = 'virtual') {
    ControlSurface.check(id,38);
    const mask = this.#buttons.get(source) ?? 0n;
    const bit = 1n << BigInt(id);
    this.#buttons.set(source, pressed ? mask | bit : mask & ~bit);
  }
  buttonMask() {
    let mask = 0n; for (const m of this.#buttons.values()) mask |= m; return mask;
  }
  setEncoderButton(id, pressed, source = 'virtual') {
    ControlSurface.check(id,4);
    const bit = 1 << id, mask = this.#encoderButtons.get(source) ?? 0;
    this.#encoderButtons.set(source, pressed ? mask | bit : mask & ~bit);
  }
  encoderButtonMask() {
    let mask = 0; for (const m of this.#encoderButtons.values()) mask |= m; return mask;
  }
  turnEncoder(id, delta) {
    ControlSurface.check(id,4);
    if (!Number.isSafeInteger(delta)) throw new RangeError('Encoder delta');
    this.#deltas[id] = Math.max(-32768, Math.min(32767, this.#deltas[id]+delta));
  }
  takeEncoderDelta(id) {
    ControlSurface.check(id,4);
    const delta = this.#deltas[id]; this.#deltas[id] = 0; return delta;
  }
  releaseSource(source = 'virtual') {
    this.#buttons.delete(source); this.#encoderButtons.delete(source);
  }
  publishFrame(bytes) {
    if (!(bytes instanceof Uint8Array) || bytes.length !== 1024) throw new RangeError('Expected 128x64 packed framebuffer');
    this.#frame = bytes.slice();
    for (const listener of this.#listeners) listener(this.#frame.slice());
  }
  framebuffer() { return this.#frame.slice(); }
  subscribe(listener) {
    this.#listeners.add(listener); return () => this.#listeners.delete(listener);
  }
}
