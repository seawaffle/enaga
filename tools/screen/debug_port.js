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
  const CMD = { HELLO: 0, STATUS: 3, SCREEN: 4, KEY: 6, TURN: 7, PAD: 8, RELEASE: 10,
    APP_BEGIN: 11, APP_DATA: 12, APP_END: 13, FILE_INFO: 15, FILE_BEGIN: 16, FILE_DATA: 17, FILE_END: 18,
    APPS: 19, SCREEN_CHANGED: 20, INPUT: 21, ERROR: 0x7F };
  const APP_HEADER = 64, APP_CHUNK = 256;      /* enaga_package_header_t's bytes; APP_DATA's most */
  const SIZE = 128;                            /* the display: 128 x 128, greys 0-15 */
  const TIMEOUT_MS = { [CMD.HELLO]: 1000, [CMD.SCREEN]: 3000, [CMD.SCREEN_CHANGED]: 3000, [CMD.APP_BEGIN]: 10000, [CMD.APP_END]: 30000,
    [CMD.FILE_BEGIN]: 10000, [CMD.FILE_END]: 10000 };   /* others 2000 */

  /* enaga_key (include/enaga/abi.h), and POWER as the debug port numbers it (only with F1 held) */
  const KEYS = { PUSH_A: 0, PUSH_B: 1, PUSH_C: 2, PUSH_D: 3, PUSH_VALUE: 4, SELECT_LEFT: 8, SELECT_RIGHT: 9,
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

  function number(value, count) {             /* 7 bits a byte, lowest first */
    const out = [];
    for (let i = 0; i < count; i++) out.push(Math.floor(value / Math.pow(128, i)) & 0x7F);
    return out;
  }

  function unnumber(data) {
    return data.reduce((v, b, i) => v + b * Math.pow(128, i), 0);
  }

  /* 8-bit data as 7-bit bytes: each group of up to 7 as a byte of their top bits, then their low 7 bits */
  function pack8(bytes) {
    const out = [];
    for (let i = 0; i < bytes.length; i += 7) {
      const group = bytes.slice(i, i + 7);
      out.push(group.reduce((top, b, k) => top | ((b >> 7) & 1) << k, 0));
      for (const b of group) out.push(b & 0x7F);
    }
    return out;
  }

  function crc32(bytes) {                      /* IEEE, as zlib's */
    let crc = 0xFFFFFFFF;
    for (const b of bytes) {
      crc ^= b;
      for (let k = 0; k < 8; k++) crc = (crc >>> 1) ^ (0xEDB88320 & -(crc & 1));
    }
    return (crc ^ 0xFFFFFFFF) >>> 0;
  }

  function ascii(path) {                       /* a card path as 7-bit bytes (the manifest's paths are ASCII) */
    const out = Array.from(path, (c) => c.charCodeAt(0));
    if (out.some((c) => c > 0x7E || c < 0x20)) throw new Error("not a plain ASCII path: " + path);
    return out;
  }

  function text(data) {
    return String.fromCharCode.apply(null, data);
  }

  /* the debug protocol in HELLO's answer, "ENAGA <version> <protocol>"; 0 if none */
  function protocolOf(hello) {
    return parseInt(String(hello).split(" ")[2], 10) || 0;
  }

  class DebugClient {
    /* send(bytes): to the port. now(): milliseconds, for timeouts. log(level, text): what went wrong or was odd, for a
     * page's developer console (level "warn" or "debug"); optional. */
    constructor(send, now, log) {
      this.send = send;
      this.now = now;
      this.log = log || (() => {});
      this.queue = [];
      this.current = null;
      this.frame = new Uint8Array(SIZE * SIZE);   /* the last whole screen */
      this.frameNumber = 0;                    /* its number on the unit, for SCREEN_CHANGED; 0: ask for every row */
      this.wholeScreens = false;               /* the unit's Enaga is older than SCREEN_CHANGED (protocol 10): set from
                                                * HELLO's protocol, as some development builds used its number for
                                                * something else; else found from its UNKNOWN */
    }

    /* "ENAGA <version> <protocol>" */
    hello() { return this._ask(CMD.HELLO, [], false); }
    /* the screen: SIZE * SIZE greys, rows top first, a fresh array each time; only the rows that changed since the
     * last one cross the cable */
    screen() { return this._ask(this.wholeScreens ? CMD.SCREEN : CMD.SCREEN_CHANGED, [], false); }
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
    /* STATUS: NAME VALUE lines as an object */
    status() { return this._ask(CMD.STATUS, [], true); }
    /* An app package (APP.ENA's bytes) to the unit: installed as /ENAGA/APPS/<folder>/APP.ENA when a folder is
     * given, started when run (from the card if installed, else from RAM). The running app stops first. Resolves
     * once it is running (with run) or written; rejects with the unit's reason. progress(sent, total). */
    async sendApp(bytes, { folder = "", run = true, progress = null } = {}) {
      bytes = Array.from(bytes);
      if (bytes.length < APP_HEADER) throw new Error("not an app package");
      await this._ask(CMD.APP_BEGIN, number(bytes.length, 5).concat(pack8(bytes.slice(0, APP_HEADER))), true);
      let offset = APP_HEADER;
      while (offset < bytes.length) {
        const answer = await this._ask(CMD.APP_DATA,
          number(offset, 5).concat(pack8(bytes.slice(offset, offset + APP_CHUNK))), true);
        offset = unnumber(answer.slice(0, 5));
        if (progress) progress(offset, bytes.length);
      }
      const flags = (folder ? 1 : 0) | (run ? 2 : 0);
      await this._ask(CMD.APP_END, [flags].concat(Array.from(folder, (c) => c.charCodeAt(0) & 0x7F)), true);
      if (!run) return "installed";
      const name = String.fromCharCode(...bytes.slice(40, 64)).split("\0")[0];
      const end = this.now() + 15000;
      while (this.now() < end) {
        const st = await this.status();
        if (st.APP_STATUS === "APP RUNNING" && st.APP === name) return st.APP_STATUS;
        const said = st.APP_STATUS || "";
        let refused = /^(APP |BAD |NOT )/.test(said) && !/^APP (RUNNING|RECEIVED|INSTALLED)$/.test(said);
        if (folder)                            /* started from the card: refusals name its folder ("TONE NEEDS AN UPDATE") */
          refused = refused || said === "REINSTALL " + folder || said.startsWith(folder + " ");
        if (refused) throw new Error(said);
        await new Promise((r) => setTimeout(r, 200));
      }
      throw new Error(name + " not running after 15 s");
    }
    /* The apps installed: [{ folder, name, crc }], crc the package's payload CRC-32 as 8 hex digits (which build it
     * is), or null if the folder holds no package. Debug protocol 9. */
    apps() { return this._ask(CMD.APPS, [], true); }
    /* What is held on the unit itself, not from here: { keys: [enaga_key numbers; 48 is POWER], pads: [0-14],
     * knobs: [A, B, C, D, VALUE: each one's count of detents, 14 bits, wrapping] }. Debug protocol 11. */
    async input() {
      const d = await this._ask(CMD.INPUT, [], true);
      const bits = (from, groups, below) => {
        const out = [];
        for (let n = 0; n < 7 * groups && n < below; n++) if ((d[from + Math.floor(n / 7)] >> (n % 7)) & 1) out.push(n);
        return out;
      };
      return { keys: bits(0, 7, 49), pads: bits(7, 3, 15), knobs: [0, 1, 2, 3, 4].map((i) => d[10 + 2 * i] | d[11 + 2 * i] << 7) };
    }
    /* Whether a file is on the card under /ENAGA/DATA/<folder>/: { there, size }. */
    async fileInfo(path) {
      const data = await this._ask(CMD.FILE_INFO, ascii(path), true);
      return { there: data[0] === 1, size: unnumber(data.slice(1, 6)) };
    }
    /* A data file to /ENAGA/DATA/<folder>/...: written as <path>.NEW and renamed once its size and CRC are right.
     * The running app stops first. progress(sent, total). */
    async sendFile(bytes, path, { progress = null } = {}) {
      bytes = Array.from(bytes);
      await this._ask(CMD.FILE_BEGIN, number(bytes.length, 5).concat(number(crc32(bytes), 5), ascii(path)), true);
      let offset = 0;
      while (offset < bytes.length) {
        const answer = await this._ask(CMD.FILE_DATA,
          number(offset, 5).concat(pack8(bytes.slice(offset, offset + APP_CHUNK))), true);
        offset = unnumber(answer.slice(0, 5));
        if (progress) progress(offset, bytes.length);
      }
      await this._ask(CMD.FILE_END, [], true);
    }
    /* whether nothing is queued or under way: the time to ask for the next screen */
    idle() { return !this.current && !this.queue.length; }

    /* every whole SysEx message from the port */
    receive(sysex) {
      const m = decode(sysex);
      const r = this.current;
      if (!m || !r) return;
      const [command, data] = m;
      if (command === CMD.ERROR && data[0] === CMD.SCREEN_CHANGED && r.command === data[0] &&
          text(data.slice(1)) === "UNKNOWN") {
        this.log("warn", "the unit doesn't know SCREEN_CHANGED: asking for whole screens");
        this.wholeScreens = true;              /* the same request the old way */
        r.command = CMD.SCREEN;
        this._start(r);
      } else if (command === CMD.ERROR && data[0] === r.command) {
        this.log("warn", "the unit refused command " + r.command.toString(16) + ": " + text(data.slice(1)));
        this._finish(new Error("the unit refused command " + r.command + ": " + text(data.slice(1))));
      } else if (command !== r.command) {    /* a late answer to something that timed out, or the log */
        r.others++;
        r.other = command.toString(16) + " with " + data.length + " data bytes";
        this.log("debug", "while waiting for command " + r.command.toString(16) + ": command " + r.other);
        return;
      } else if (command === CMD.STATUS) {
        if (data.length) r.lines.push(text(data));
        else {
          const st = {};
          for (const line of r.lines) { const i = line.indexOf(" "); if (i > 0) st[line.slice(0, i)] = line.slice(i + 1); }
          this._finish(null, st);
        }
      } else if (command === CMD.APPS) {
        if (data.length) r.lines.push(text(data));
        else this._finish(null, r.lines.map((line) => {
          const space = line.indexOf(" "), rest = line.slice(space + 1), slash = rest.indexOf("/");
          const crc = line.slice(0, space);
          return { folder: rest.slice(0, slash), name: rest.slice(slash + 1), crc: crc === "-" ? null : crc };
        }));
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
      } else if (command === CMD.SCREEN_CHANGED) {
        if (data.length === 1 + SIZE && data[0] < SIZE) {
          r.frame.set(data.slice(1), data[0] * SIZE);
          r.rows++;
        } else if (data.length === 1 && (r.data[0] || r.rows >= SIZE)) {   /* the end; all rows, if all were asked for */
          this.frame = r.frame;
          this.frameNumber = data[0];
          this._finish(null, r.frame);
        } else {                               /* neither a row nor the end */
          r.others++;
          r.other = "14 with " + data.length + " data bytes, not a row or the end";
          this.log("debug", "while waiting for a screen: command " + r.other);
        }
      } else if (command === CMD.HELLO) {
        this.wholeScreens = protocolOf(text(data)) < 10;
        this._finish(null, text(data));
      } else {
        this._finish(null, data);
      }
    }

    /* timeouts, and the next request: call often (each frame on a page) */
    tick() {
      if (this.current && this.now() - this.current.sent > (TIMEOUT_MS[this.current.command] || 2000)) {
        const r = this.current;
        this.log("warn", "no answer to command " + r.command.toString(16) + " after " +
          Math.round(this.now() - r.sent) + " ms" + (r.rows ? " (" + r.rows + " screen rows)" : "") +
          (r.others ? "; meanwhile " + r.others + " other message(s), the last command " + r.other : "; nothing else came"));
        this._finish(new Error("no answer to command " + r.command));
      }
      if (!this.current && this.queue.length) {
        this.current = this.queue.shift();
        this._start(this.current);
      }
    }

    _start(r) {
      r.sent = this.now();
      if (r.command === CMD.SCREEN || r.command === CMD.SCREEN_CHANGED) {
        r.data = r.command === CMD.SCREEN ? [] : [this.frameNumber];
        r.frame = this.frame.slice();
        this.frameNumber = 0;                  /* until this answer is whole */
      }
      this.send(request(r.command, r.data));
    }

    /* drop everything waiting (the port went away) */
    reset(reason) {
      const all = (this.current ? [this.current] : []).concat(this.queue);
      this.current = null;
      this.queue = [];
      for (const r of all) r.reject(new Error(reason || "reset"));
    }

    _ask(command, data, input) {
      return new Promise((resolve, reject) => this._request(command, data, input, resolve, reject));
    }

    _request(command, data, input, resolve, reject) {
      const r = { command, data, resolve, reject, rows: 0, lines: [], frame: null, others: 0, other: "" };
      if (input) {                             /* before any screen still waiting */
        const at = this.queue.findIndex((q) => q.command === CMD.SCREEN || q.command === CMD.SCREEN_CHANGED);
        this.queue.splice(at < 0 ? this.queue.length : at, 0, r);
      } else this.queue.push(r);
      this.tick();
      return r;
    }

    _finish(error, value) {
      const r = this.current;
      this.current = null;
      if (error) r.reject(error); else r.resolve(value);
      this.tick();
    }
  }

  const api = { DebugClient, KEYS, ENCODERS, CMD, SIZE, request, decode, pack8, number, unnumber, crc32, protocolOf };
  if (typeof module !== "undefined" && module.exports) module.exports = api;
  else root.EnagaDebug = api;
})(typeof self !== "undefined" ? self : this);
