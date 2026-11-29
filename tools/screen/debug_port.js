/* The unit's debug port (firmware/usb/usb_debug.c; tools/usb_debug.py is the Python end) for a web page or Node: the
 * screen, keys, knobs and pads, over a transport that sends SysEx bytes and hands back each whole SysEx message
 * the unit sends. No timers of its own: whoever drives it calls tick() now and then, so tests can run it on
 * emulated time.
 *
 * The unit answers one request at a time, and a new request cuts short the answer under way (a screen's rows),
 * so requests wait here in a queue and go one after another, input before screens. Every message is
 * F0 7D 45 <command> <data> F7, data bytes 7-bit. */
(function (root) {
  "use strict";

  const HEADER = [0xF0, 0x7D, 0x45];
  const CMD = { HELLO: 0, STATUS: 3, SCREEN: 4, KEY: 6, TURN: 7, PAD: 8, RELEASE: 10, ERROR: 0x7F };
  const SIZE = 128;                            /* the display: 128 x 128, greys 0-15 */
  const TIMEOUT_MS = { [CMD.HELLO]: 1000, [CMD.SCREEN]: 3000 };   /* others 2000 */

  /* enaga_key (include/enaga/abi.h), and POWER as the debug port numbers it (only with F1 held) */
  const KEYS = { PUSH_B: 0, PUSH_A: 1, PUSH_C: 2, PUSH_D: 3, PUSH_VALUE: 4, SELECT_LEFT: 8, SELECT_RIGHT: 9,
    OCTAVE_LEFT: 16, UP: 17, RIGHT: 18, F1: 19, F3: 20, F7: 21, F5: 22, OK: 23, LEFT: 24, DOWN: 25, F2: 26,
    F4: 27, F8: 28, F6: 29, CLR: 30, OCTAVE_RIGHT: 31, POWER: 48 };
  for (let n = 1; n <= 16; n++) KEYS["STEP" + n] = 31 + n;
  const ENCODERS = { A: 0, B: 1, C: 2, D: 3, VALUE: 4 };

  function request(command, data) {
    return HEADER.concat([command], data || [], [0xF7]);
  }

  /* [command, data] of one of the unit's messages, or null */
  function decode(sysex) {
    if (sysex.length < 5 || sysex[0] !== 0xF0 || sysex[1] !== 0x7D || sysex[2] !== 0x45 ||
        sysex[sysex.length - 1] !== 0xF7) return null;
    return [sysex[3], Array.prototype.slice.call(sysex, 4, sysex.length - 1)];
  }

  function text(data) {
    return String.fromCharCode.apply(null, data);
  }

  class DebugClient {
    /* send(bytes): to the port. now(): milliseconds, for timeouts. */
    constructor(send, now) {
      this.send = send;
      this.now = now;
      this.queue = [];
      this.current = null;
      this.frame = new Uint8Array(SIZE * SIZE);   /* the last whole screen */
    }

    /* "ENAGA <version> <protocol>" */
    hello() { return this._ask(CMD.HELLO, [], false); }
    /* the screen: SIZE * SIZE greys, rows top first, a fresh array each time */
    screen() { return this._ask(CMD.SCREEN, [], false); }
    /* each input resolves once the unit has delivered it and drawn a frame after it */
    key(name, down) {
      const key = typeof name === "number" ? name : KEYS[name];
      if (key === undefined) return Promise.reject(new Error("not a key: " + name));
      return this._ask(CMD.KEY, [key, down ? 1 : 0], true);
    }
    turn(encoder, detents) {
      const e = typeof encoder === "number" ? encoder : ENCODERS[encoder];
      const d = Math.max(-8192, Math.min(8191, detents | 0)) & 0x3FFF;
      return this._ask(CMD.TURN, [e, d & 0x7F, d >> 7], true);
    }
    pad(pad, velocity) { return this._ask(CMD.PAD, [pad, velocity], true); }
    /* everything held from here let go; the unit's mark goes */
    release() { return this._ask(CMD.RELEASE, [], true); }
    /* whether nothing is queued or under way: the time to ask for the next screen */
    idle() { return !this.current && !this.queue.length; }

    /* every whole SysEx message from the port */
    receive(sysex) {
      const m = decode(sysex);
      const r = this.current;
      if (!m || !r) return;
      const [command, data] = m;
      if (command === CMD.ERROR && data[0] === r.command) {
        this._finish(new Error("the unit refused command " + r.command + ": " + text(data.slice(1))));
      } else if (command !== r.command) {
        return;                                /* a late answer to something that timed out, or the log */
      } else if (command === CMD.SCREEN) {
        const row = data[0];
        if (row >= SIZE || data.length < 1 + SIZE) return;
        if (row === 0) r.rows = 0;             /* an answer starts at row 0 */
        r.frame.set(data.slice(1, 1 + SIZE), row * SIZE);
        r.rows++;
        if (row === SIZE - 1 && r.rows === SIZE) {
          this.frame = r.frame;
          this._finish(null, r.frame);
        }
      } else {
        this._finish(null, command === CMD.HELLO ? text(data) : data);
      }
    }

    /* timeouts, and the next request: call often (each frame on a page) */
    tick() {
      if (this.current && this.now() - this.current.sent > (TIMEOUT_MS[this.current.command] || 2000))
        this._finish(new Error("no answer to command " + this.current.command));
      if (!this.current && this.queue.length) {
        this.current = this.queue.shift();
        this.current.sent = this.now();
        this.send(request(this.current.command, this.current.data));
      }
    }

    /* drop everything waiting (the port went away) */
    reset(reason) {
      const all = (this.current ? [this.current] : []).concat(this.queue);
      this.current = null;
      this.queue = [];
      for (const r of all) r.reject(new Error(reason || "reset"));
    }

    _ask(command, data, input) {
      return new Promise((resolve, reject) => {
        const r = { command, data, resolve, reject, rows: 0, frame: command === CMD.SCREEN ? new Uint8Array(SIZE * SIZE) : null };
        if (input) {                           /* before any screen still waiting */
          const at = this.queue.findIndex((q) => q.command === CMD.SCREEN);
          this.queue.splice(at < 0 ? this.queue.length : at, 0, r);
        } else this.queue.push(r);
        this.tick();
      });
    }

    _finish(error, value) {
      const r = this.current;
      this.current = null;
      if (error) r.reject(error); else r.resolve(value);
      this.tick();
    }
  }

  const api = { DebugClient, KEYS, ENCODERS, CMD, SIZE, request, decode };
  if (typeof module !== "undefined" && module.exports) module.exports = api;
  else root.EnagaDebug = api;
})(typeof self !== "undefined" ? self : this);
