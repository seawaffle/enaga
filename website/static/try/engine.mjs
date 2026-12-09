/* SPDX-License-Identifier: MIT */
/* An app built by tools/web.py (runtime/host/web.cpp), loaded and run a block at a time. No DOM and no TextDecoder:
 * worklet.mjs uses it inside an AudioWorklet, the tests in Node. */

export const BLOCK = 64, SIZE = 128, LEDS = 112;

export class AppStopped extends Error {}

export class Engine {
  /* module: a WebAssembly.Module; on: { log(text), midi(bytes) } */
  constructor(module, on = {}) {
    const imports = {
      page: {
        log: (at) => on.log && on.log(this.text(at)),
        fatal: (at) => { throw new AppStopped(this.text(at)); },
        midi: (at, n) => on.midi && on.midi(this.bytes(at, n)),
      },
    };
    /* What Emscripten's C library asks for and an app has no use for (files, the environment): answered "not here" */
    for (const { module: from, name } of WebAssembly.Module.imports(module)) {
      imports[from] = imports[from] || {};
      if (!(name in imports[from])) imports[from][name] = name === "proc_exit" ? () => { throw new AppStopped("EXIT"); } : () => 52;
    }
    this.x = new WebAssembly.Instance(module, imports).exports;
    this.x._initialize();
    this.drawn = 0;
  }

  /* views are made afresh each time: the memory moves when it grows */
  bytes(at, n) { return new Uint8Array(this.x.memory.buffer, at, n).slice(); }
  text(at) {
    const m = new Uint8Array(this.x.memory.buffer);
    let s = "";
    while (m[at]) s += String.fromCharCode(m[at++]);
    return s;
  }

  /* path: UTF-8 bytes */
  putFile(path, data) {
    const p = this.x.web_alloc(path.length + 1), d = this.x.web_alloc(data.length || 1);
    const m = new Uint8Array(this.x.memory.buffer);
    m.set(path, p);
    m[p + path.length] = 0;
    m.set(data, d);
    this.x.web_put_file(p, d, data.length);
    this.x.web_free(p);
    this.x.web_free(d);
  }

  start() { if (this.x.web_start() !== 0) throw new AppStopped("APP INIT FAILED"); }
  stop() { this.x.web_stop(); }

  /* The next 64 frames, interleaved stereo: valid until the next call. */
  block() {
    this.x.web_block();
    return new Float32Array(this.x.memory.buffer, this.x.web_out(), 2 * BLOCK);
  }

  /* { canvas, leds } when the app has drawn since the last call, else null */
  frame() {
    const drawn = this.x.web_drawn();
    if (drawn === this.drawn) return null;
    this.drawn = drawn;
    return { canvas: this.bytes(this.x.web_canvas(), SIZE * SIZE), leds: this.bytes(this.x.web_leds(), 3 * LEDS) };
  }

  key(number, down) { this.x.web_key(number, down ? 1 : 0); }
  turn(index, detents) { this.x.web_turn(index, detents); }
  pad(index, velocity) { this.x.web_pad(index, velocity); }
  midi(status, data1, data2) { this.x.web_midi(status, data1, data2); }
}
