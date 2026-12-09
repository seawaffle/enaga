/* SPDX-License-Identifier: MIT */
/* The app on the browser's audio thread: a call of process() is 128 frames, two of Enaga's blocks. Input arrives as
 * messages between calls; the screen, the lights and the log go back the same way. */
import { AppStopped, BLOCK, Engine } from "./engine.mjs";

class EnagaApp extends AudioWorkletProcessor {
  constructor({ processorOptions: { wasm, files } }) {
    super();
    this.engine = null;
    this.guard(() => {
      const engine = new Engine(new WebAssembly.Module(wasm), { log: (text) => this.port.postMessage({ log: text }) });
      for (const { path, data } of files) engine.putFile(path, data);
      engine.start();
      this.engine = engine;
    });
    this.port.onmessage = ({ data: [call, ...args] }) => this.guard(() => this.engine && this.engine[call](...args));
  }

  /* fatal(), or a trap (a bad pointer, a stack overflow): the app is over, the page says why */
  guard(f) {
    try { f(); } catch (e) {
      this.engine = null;
      this.port.postMessage({ stopped: e instanceof AppStopped ? e.message : "APP CRASHED: " + e.message });
    }
  }

  process(inputs, [out]) {
    this.guard(() => {
      for (let at = 0; this.engine && at < out[0].length; at += BLOCK) {
        const block = this.engine.block();
        for (let i = 0; i < BLOCK; i++) { out[0][at + i] = block[2 * i]; out[1][at + i] = block[2 * i + 1]; }
      }
      const frame = this.engine && this.engine.frame();
      if (frame) this.port.postMessage(frame, [frame.canvas.buffer, frame.leds.buffer]);
    });
    return this.engine !== null;
  }
}
registerProcessor("enaga-app", EnagaApp);
