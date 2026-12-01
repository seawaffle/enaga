/* SPDX-License-Identifier: MIT */
/* The Connect page: finds the unit's debug port over Web MIDI (as tools/screen/index.html and usb_debug.py do),
 * shows the screen as fast as the unit sends it, plays the panel's and the keyboard's input, and sends apps. */
(function () {
  "use strict";
  const { DebugClient, SIZE, decode, request } = window.EnagaDebug;
  const $ = (id) => document.getElementById(id);
  const panelEl = $("panel"), canvas = $("screen"), ctx = canvas.getContext("2d"), image = ctx.createImageData(SIZE, SIZE);
  let access = null, output = null, input = null, client = null, last = null, appBytes = null;
  const held = new Set();

  function say(text) { $("message").textContent = text || ""; }
  function fail(e) { if (client) say(plain(e)); }
  function plain(e) {
    const m = String(e && e.message || e);
    if (/no answer/.test(m)) return "The unit stopped answering. Check the cable, then disconnect and connect again.";
    return m;
  }

  /* ---- the screen ---- */
  function draw(frame) {
    last = frame;
    const d = image.data;
    for (let i = 0; i < frame.length; i++) {
      const g = frame[i] * 17;
      d[4 * i] = d[4 * i + 1] = d[4 * i + 2] = g;
      d[4 * i + 3] = 255;
    }
    ctx.putImageData(image, 0, 0);
  }

  /* ---- the port ---- */
  const debugFirst = (p) => /debug/i.test(p.name) ? 0 : /2/.test(p.name) ? 1 : 2;   /* as usb_debug.py */

  async function connect() {
    say("");
    if (!navigator.requestMIDIAccess) { say("This browser can't reach the unit. Open this page in Chrome or Edge."); return; }
    if (!window.isSecureContext) { say("The page must be opened over https to reach the unit."); return; }
    say("Asking the browser for MIDI access…");
    try { access = access || await navigator.requestMIDIAccess({ sysex: true }); }
    catch (e) { say("The browser blocked MIDI access. Allow MIDI devices for this site in the browser's site settings, then reload the page."); return; }
    access.onstatechange = (ev) => {
      if (input && ev.port.id === input.id && ev.port.state === "disconnected") lost("The unit was unplugged or switched off.");
    };
    const enaga = (p) => /enaga/i.test(p.name || "");
    const outs = [...access.outputs.values()].filter(enaga), ins = [...access.inputs.values()].filter(enaga);
    if (!outs.length || !ins.length) { say("No Enaga unit found. Check the USB cable, and that the unit is on and running Enaga."); return; }
    outs.sort((a, b) => debugFirst(a) - debugFirst(b));
    say("Looking for the unit…");
    for (const out of outs) {
      const found = await probe(out, ins);
      if (found) { attach(out, found.port, found.hello); return; }
    }
    say("The unit didn't answer. Close other programs that use its MIDI ports (a music program, usb_debug.py), then try again.");
  }

  /* HELLO on `out`; which of `ins` answers within a second */
  function probe(out, ins) {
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

  function attach(out, inp, hello) {
    output = out; input = inp;
    client = new DebugClient((bytes) => { try { output.send(bytes); } catch (e) { lost("Sending to the unit failed."); } },
                             () => performance.now());
    input.onmidimessage = (ev) => client && client.receive(ev.data);
    const version = hello.split(" ")[1] || "";
    $("unitVersion").textContent = "Enaga " + version;
    $("offline").hidden = true;
    $("online").hidden = false;
    panelEl.dataset.state = "on";
    $("savePng").disabled = false;
    say("");
    appButtons();
  }

  function lost(why) {
    if (client) client.reset(why);
    client = null;
    if (input) input.onmidimessage = null;
    held.clear();
    panel.releaseAll();
    $("offline").hidden = false;
    $("online").hidden = true;
    panelEl.dataset.state = "off";
    $("screenNote").textContent = "Not connected";
    $("savePng").disabled = true;
    say(why);
    appButtons();
  }

  async function disconnect() {
    if (client) { try { await client.release(); } catch (e) { /* going anyway */ } }
    const o = output, i = input;
    lost("");
    output = input = null;
    try { await i.close(); await o.close(); } catch (e) { /* already closed */ }
  }

  $("connect").onclick = connect;
  $("disconnect").onclick = disconnect;

  /* a screen whenever nothing else waits; ticks for timeouts */
  function loop() {
    if (client) {
      client.tick();
      if (client.idle() && !document.hidden) client.screen().then(draw).catch(fail);
    }
    requestAnimationFrame(loop);
  }
  requestAnimationFrame(loop);
  setInterval(() => client && client.tick(), 50);

  /* ---- input ---- */
  function send(promise) { promise.catch(fail); }
  function key(number, down) {
    if (!client) return;
    if (down === held.has(number)) return;
    if (down) held.add(number); else held.delete(number);
    panel.held(number, down);
    send(client.key(number, down));
  }
  function releaseAll() {
    held.clear();
    panel.releaseAll();
    if (client) send(client.release());
  }
  function menu() {
    if (!client) return;
    send(client.key("F1", true)); send(client.key("POWER", true)); send(client.key("POWER", false)); send(client.key("F1", false));
  }

  const panel = window.EnagaPanel.build(panelEl, {
    key,
    turn: (index, detents) => { if (client) send(client.turn(index, detents)); },
    pad: (index, down) => { if (client) send(client.pad(index, down ? +$("velocity").value : 0)); },
  });
  $("menu").onclick = menu;
  $("velocity").oninput = () => { $("velocityValue").textContent = $("velocity").value; };

  /* the keyboard, as tools/screen/index.html: the same keys for the same controls */
  const KEYMAP = { ArrowUp: 17, ArrowDown: 25, ArrowLeft: 24, ArrowRight: 18, Enter: 23, Backspace: 30, Delete: 30,
    "[": 8, "]": 9, ",": 16, ".": 31 };
  [19, 26, 20, 27, 22, 29, 21, 28].forEach((number, i) => { KEYMAP[String(i + 1)] = number; });   /* F1-F8 */
  "qwertyui".split("").forEach((c, i) => { KEYMAP[c] = 32 + i; });
  "asdfghjk".split("").forEach((c, i) => { KEYMAP[c] = 40 + i; });
  const typing = () => /^(INPUT|SELECT|TEXTAREA)$/.test(document.activeElement && document.activeElement.tagName);
  const onControl = (k) => (k === "Enter" || k === " ") && document.activeElement && document.activeElement.tagName === "BUTTON";
  const keyName = (e) => e.key.length === 1 ? e.key.toLowerCase() : e.key;
  window.addEventListener("keydown", (e) => {
    if (typing() || e.ctrlKey || e.metaKey || e.altKey || !client) return;
    const k = keyName(e);
    if (onControl(k)) return;
    if (k === "Escape") { releaseAll(); return; }
    if (k === "m") { if (!e.repeat) menu(); e.preventDefault(); return; }
    if (k === "-" || k === "=") { send(client.turn(4, k === "=" ? 1 : -1)); e.preventDefault(); return; }
    const number = KEYMAP[k];
    if (number === undefined) return;
    e.preventDefault();
    if (!e.repeat) key(number, true);
  });
  window.addEventListener("keyup", (e) => {
    const number = KEYMAP[keyName(e)];
    if (number !== undefined) key(number, false);
  });
  window.addEventListener("blur", () => { if (held.size) releaseAll(); });

  /* ---- apps ---- */
  const HEADER = 64, MAGIC = 0x41474E45;      /* enaga_package_header_t; "ENGA" */
  function appName(bytes) {
    const v = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    if (bytes.length < HEADER || v.getUint32(0, true) !== MAGIC) return null;
    return String.fromCharCode(...bytes.slice(40, 64)).split("\0")[0];
  }
  const folderFrom = (name) => (name || "").toUpperCase().replace(/[^A-Z0-9_-]/g, "").slice(0, 8);
  const folderOk = (f) => /^[A-Z0-9_-]{1,8}$/.test(f);

  function appButtons() {
    const install = document.querySelector('input[name="how"]:checked').value === "install";
    $("appSend").disabled = !client || !appBytes || (install && !folderOk($("appFolder").value.toUpperCase()));
  }

  $("appFile").onchange = async () => {
    const file = $("appFile").files[0];
    appBytes = null;
    $("appChoices").hidden = true;
    $("appName").textContent = "";
    if (!file) return;
    const bytes = new Uint8Array(await file.arrayBuffer());
    const name = appName(bytes);
    if (!name) { say(file.name + " isn't an Enaga app."); appButtons(); return; }
    appBytes = bytes;
    $("appName").textContent = name;
    $("appFolder").value = folderFrom(name);
    $("appChoices").hidden = false;
    say("");
    appButtons();
  };
  document.querySelectorAll('input[name="how"]').forEach((r) => { r.onchange = appButtons; });
  $("appFolder").oninput = appButtons;

  $("appSend").onclick = async () => {
    if (!client || !appBytes) return;
    const install = document.querySelector('input[name="how"]:checked').value === "install";
    const folder = install ? $("appFolder").value.toUpperCase() : "";
    const name = $("appName").textContent;
    const bar = $("appProgress"), fill = bar.firstElementChild;
    $("appSend").disabled = true;
    bar.hidden = false;
    fill.style.width = "0";
    say("Sending " + name + "…");
    try {
      await client.sendApp(appBytes, { folder, run: true, progress: (sent, total) => { fill.style.width = (100 * sent / total) + "%"; } });
      say(install ? name + " is installed as /ENAGA/APPS/" + folder + " and running." :
                    name + " is running. Switching off forgets it; install it to keep it.");
    } catch (e) {
      say(name + " didn't start: " + plain(e));
    }
    bar.hidden = true;
    appButtons();
  };

  /* ---- the screen as a file ---- */
  $("savePng").onclick = () => {
    if (!last) return;
    const big = document.createElement("canvas");
    big.width = big.height = SIZE * 4;
    const b = big.getContext("2d");
    b.imageSmoothingEnabled = false;
    b.drawImage(canvas, 0, 0, big.width, big.height);
    const a = document.createElement("a");
    a.download = "enaga-screen.png";
    a.href = big.toDataURL("image/png");
    a.click();
  };
})();
