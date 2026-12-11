/* SPDX-License-Identifier: MIT */
/* The unit over Web MIDI, for the site's Connect and Apps pages: finds Enaga's debug port (as tools/screen/index.html
 * and usb_debug.py do: each Enaga MIDI output in turn, HELLO, whichever input answers), and gives a DebugClient
 * (debug_port.js) for it. Messages are written for the person using the page. */
(function (root) {
  "use strict";
  const { DebugClient, decode, request, protocolOf } = root.EnagaDebug;
  const debugFirst = (p) => /debug/i.test(p.name) ? 0 : /2/.test(p.name) ? 1 : 2;
  /* for whoever helps debug a connection: the browser's developer console (debug lines show at its Verbose level) */
  const log = (level, text) => console[level]("[Enaga] " + text);

  class Unit {
    /* say(text): progress and problems. lost(why): the unit went away or stopped answering. */
    constructor({ say, lost }) {
      this.say = say;
      this.onLost = lost;
      this.access = null;
      this.output = null;
      this.input = null;
      this.client = null;
      this.version = "";                       /* "0.5.0" */
      this.protocol = 0;                       /* the debug protocol: 7 and later take apps */
      setInterval(() => this.client && this.client.tick(), 50);
    }

    /* true once connected */
    async connect() {
      if (!navigator.requestMIDIAccess) { this.say("This browser can't reach the unit. Open this page in Chrome, Edge or Firefox."); return false; }
      if (!window.isSecureContext) { this.say("The page must be opened over https to reach the unit."); return false; }
      this.say("Asking the browser for MIDI access…");
      try { this.access = this.access || await navigator.requestMIDIAccess({ sysex: true }); }
      catch (e) {
        log("warn", "MIDI access refused: " + e);
        this.say("The browser blocked MIDI access. Allow MIDI devices for this site in the browser's site settings, then reload the page.");
        return false;
      }
      this.access.onstatechange = (ev) => {
        if (this.input && ev.port.id === this.input.id && ev.port.state === "disconnected") this.lost("The unit was unplugged or switched off.");
      };
      const enaga = (p) => /enaga/i.test(p.name || "");
      const outs = [...this.access.outputs.values()].filter(enaga), ins = [...this.access.inputs.values()].filter(enaga);
      log("info", "MIDI outputs: " + ([...this.access.outputs.values()].map((p) => p.name).join(", ") || "none") +
        "; inputs: " + ([...this.access.inputs.values()].map((p) => p.name).join(", ") || "none"));
      if (!outs.length || !ins.length) {
        this.say("No Enaga unit found. Check the USB cable, and that the unit is on and running Enaga.");
        return false;
      }
      outs.sort((a, b) => debugFirst(a) - debugFirst(b));
      this.say("Looking for the unit…");
      for (const out of outs) {
        const found = await this.probe(out, ins);
        if (found) { this.attach(out, found.port, found.hello); this.say(""); return true; }
        log("info", "no answer to HELLO on " + out.name);
      }
      this.say("The unit didn't answer. Close other programs that use its MIDI ports (a music program, usb_debug.py), then try again.");
      return false;
    }

    /* HELLO on `out`; which of `ins` answers within a second */
    probe(out, ins) {
      return new Promise(async (resolve) => {
        const opened = [];
        let done = false;
        const finish = (value) => {
          if (done) return;
          done = true;
          for (const p of opened) if (!value || p !== value.port) { p.onmidimessage = null; p.close(); }
          if (!value) out.close();
          resolve(value);
        };
        for (const p of ins) {
          try { await p.open(); } catch (e) { continue; }
          opened.push(p);
          p.onmidimessage = (ev) => {
            const m = decode(ev.data);
            if (m && m[0] === 0) finish({ port: p, hello: String.fromCharCode(...m[1]) });
          };
        }
        try { await out.open(); out.send(request(0)); } catch (e) { finish(null); return; }
        setTimeout(() => finish(null), 1000);
      });
    }

    attach(out, inp, hello) {
      this.output = out;
      this.input = inp;
      const parts = hello.split(" ");          /* "ENAGA <version> <protocol>" */
      this.version = parts[1] || "";
      this.protocol = protocolOf(hello);
      this.client = new DebugClient((bytes) => {
        try { this.output.send(bytes); } catch (e) { log("warn", "sending failed: " + e); this.lost("Sending to the unit failed."); }
      }, () => performance.now(), log);
      this.client.wholeScreens = this.protocol < 10;   /* SCREEN_CHANGED came with protocol 10 */
      log("info", "connected: \"" + hello + "\" on " + out.name + " / " + inp.name +
        (this.client.wholeScreens ? "; whole screens" : "; changed rows only"));
      this.input.onmidimessage = (ev) => this.client && this.client.receive(ev.data);
    }

    lost(why) {
      if (why) log("warn", "lost: " + why);
      if (this.client) this.client.reset(why);
      this.client = null;
      if (this.input) this.input.onmidimessage = null;
      if (this.onLost) this.onLost(why);
    }

    async disconnect() {
      if (this.client) { try { await this.client.release(); } catch (e) { /* going anyway */ } }
      const o = this.output, i = this.input;
      this.lost("");
      this.output = this.input = null;
      try { await i.close(); await o.close(); } catch (e) { /* already closed */ }
    }

    /* an error from a request, in plain words */
    static plain(e) {
      const m = String((e && e.message) || e);
      if (/no answer/.test(m)) return "The unit stopped answering. Check the cable, then disconnect and connect again.";
      return m;
    }
  }

  root.EnagaUnit = Unit;
})(typeof self !== "undefined" ? self : this);
