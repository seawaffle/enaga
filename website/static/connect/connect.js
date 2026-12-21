/* SPDX-License-Identifier: MIT */
/* The Connect page: the unit (shared/unit.js) on the panel (panel.js): the screen as fast as the unit sends it, the
 * panel's and the keyboard's input, and apps sent to it. */
(function () {
  "use strict";
  const { SIZE } = window.EnagaDebug;
  const $ = (id) => document.getElementById(id);
  const panelEl = $("panel"), canvas = $("screen"), ctx = canvas.getContext("2d"), image = ctx.createImageData(SIZE, SIZE);
  const held = new Set();
  const pressed = new Map();                 /* keyboard keys down, by e.code: what each plays, so letting go ends that whatever Shift did */
  let last = null, appBytes = null;

  function say(text) { $("message").textContent = text || ""; }
  const unit = new window.EnagaUnit({ say, lost: offline });
  const client = () => unit.client;
  function fail(e) { if (client()) say(window.EnagaUnit.plain(e)); }

  /* ---- the screen ---- */
  let tint = window.EnagaScreen.tint();
  function draw(frame) {
    last = frame;
    const d = image.data;
    for (let i = 0; i < frame.length; i++) {
      const g = frame[i] * 17;
      d[4 * i] = g * tint[0]; d[4 * i + 1] = g * tint[1]; d[4 * i + 2] = g * tint[2];
      d[4 * i + 3] = 255;
    }
    ctx.putImageData(image, 0, 0);
  }
  $("yellow").checked = window.EnagaScreen.yellow();
  $("yellow").onchange = () => {
    window.EnagaScreen.setYellow($("yellow").checked);
    tint = window.EnagaScreen.tint();
    if (last) draw(last);
  };

  function online() {
    $("unitVersion").textContent = "Enaga " + unit.version;
    $("offline").hidden = true;
    $("online").hidden = false;
    panelEl.dataset.state = "on";
    $("savePng").disabled = false;
    appButtons();
  }
  function offline(why) {
    held.clear();
    panel.releaseAll();
    panel.unit(null);
    $("offline").hidden = false;
    $("online").hidden = true;
    panelEl.dataset.state = "off";
    $("savePng").disabled = true;
    say(why);
    appButtons();
  }

  $("connect").onclick = async () => { say(""); if (await unit.connect()) online(); };
  $("disconnect").onclick = () => unit.disconnect();

  /* a screen whenever nothing else waits */
  function loop() {
    const c = client();
    if (c) {
      c.tick();
      if (c.idle() && !document.hidden)       /* then what is held on the unit itself (protocol 11) */
        c.screen().then(draw).then(() => unit.protocol >= 11 && c.input().then(panel.unit)).catch(fail);
    }
    requestAnimationFrame(loop);
  }
  requestAnimationFrame(loop);

  /* ---- input ---- */
  function send(promise) { promise.catch(fail); }
  function key(number, down) {
    const c = client();
    if (!c || down === held.has(number)) return;
    if (down) held.add(number); else held.delete(number);
    panel.held(number, down);
    send(c.key(number, down));
  }
  function sendPad(index, down) { if (client()) send(client().pad(index, down ? +$("velocity").value : 0)); }
  function releaseAll() {
    held.clear();
    pressed.clear();
    panel.releaseAll();
    if (client()) send(client().release());
  }
  function menu() {
    const c = client();
    if (!c) return;
    send(c.key("F1", true)); send(c.key("POWER", true)); send(c.key("POWER", false)); send(c.key("F1", false));
  }

  const panel = window.EnagaPanel.build(panelEl, {
    key,
    turn: (index, detents) => { if (client()) send(client().turn(index, detents)); },
    pad: sendPad,
  });
  window.EnagaPanel.bigScreen(panelEl, $("bigScreen"));
  window.EnagaPanel.screenOnly(panelEl, $("screenOnly"));
  $("menu").onclick = menu;
  $("velocity").oninput = () => { $("velocityValue").textContent = $("velocity").value; };

  /* the keyboard, as tools/screen/index.html: the same keys for the same controls. Z-, the lower row of pads and S-K
   * the upper, between them as on a piano; Q-I STEP 1-8 and with Shift 9-16 */
  const KEYMAP = { ArrowUp: 17, ArrowDown: 25, ArrowLeft: 24, ArrowRight: 18, Enter: 23, Backspace: 30, Delete: 30,
    "[": 8, "]": 9, "<": 16, ">": 31 };
  [19, 26, 20, 27, 22, 29, 21, 28].forEach((number, i) => { KEYMAP[String(i + 1)] = number; });   /* F1-F8 */
  const STEPS = "qwertyui", LOWER = "zxcvbnm,", UPPER = "sdfghjk";
  const typing = () => /^(INPUT|SELECT|TEXTAREA)$/.test(document.activeElement && document.activeElement.tagName);
  const onControl = (k) => (k === "Enter" || k === " ") && document.activeElement && document.activeElement.tagName === "BUTTON";
  const keyName = (e) => e.key.length === 1 ? e.key.toLowerCase() : e.key;
  function control(e) {                      /* what a key plays: { number } for a key, { pad } for a pad */
    const k = keyName(e);
    if (STEPS.includes(k)) return { number: 32 + STEPS.indexOf(k) + (e.shiftKey ? 8 : 0) };
    if (LOWER.includes(k)) return { pad: 2 * LOWER.indexOf(k) };
    if (UPPER.includes(k)) return { pad: 2 * UPPER.indexOf(k) + 1 };
    return KEYMAP[k] === undefined ? null : { number: KEYMAP[k] };
  }
  function play(c, down) {
    if (c.pad === undefined) key(c.number, down);
    else { panelEl.querySelectorAll(".pad")[c.pad].classList.toggle("down", down); sendPad(c.pad, down); }
  }
  window.addEventListener("keydown", (e) => {
    if (typing() || e.ctrlKey || e.metaKey || e.altKey || !client()) return;
    const k = keyName(e);
    if (onControl(k)) return;
    if (k === "Escape") { releaseAll(); return; }
    if (k === "m") { if (!e.repeat) menu(); e.preventDefault(); return; }
    if (k === "-" || k === "=") { send(client().turn(4, k === "=" ? 1 : -1)); e.preventDefault(); return; }
    const c = control(e);
    if (!c) return;
    e.preventDefault();
    if (e.repeat || pressed.has(e.code)) return;
    pressed.set(e.code, c);
    play(c, true);
  });
  window.addEventListener("keyup", (e) => {
    const c = pressed.get(e.code);
    if (!c) return;
    pressed.delete(e.code);
    play(c, false);
  });
  window.addEventListener("blur", () => { if (held.size || pressed.size) releaseAll(); });

  /* ---- apps ---- */
  const HEADER = 64, MAGIC = 0x41474E45;      /* enaga_package_header_t; "ENGA" */
  function appName(bytes) {
    const v = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    if (bytes.length < HEADER || v.getUint32(0, true) !== MAGIC) return null;
    return String.fromCharCode(...bytes.slice(40, 64)).split("\0")[0];
  }
  const folderFrom = (name) => (name || "").toUpperCase().replace(/[^A-Z0-9_-]/g, "").slice(0, 8);
  const folderOk = (f) => /^[A-Z0-9_-]{1,31}$/.test(f);   // kernel.h APPS_FOLDER: 32 bytes with the NUL
  const install = () => document.querySelector('input[name="how"]:checked').value === "install";

  function appButtons() {
    $("appSend").disabled = !client() || !appBytes || unit.protocol < 7 || (install() && !folderOk($("appFolder").value.toUpperCase()));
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
    say(client() && unit.protocol < 7 ? "The Enaga on this unit (" + unit.version + ") can't receive apps over USB: install a newer release, or copy the app to the card." : "");
    appButtons();
  };
  document.querySelectorAll('input[name="how"]').forEach((r) => { r.onchange = appButtons; });
  $("appFolder").oninput = appButtons;

  $("appSend").onclick = async () => {
    const c = client();
    if (!c || !appBytes) return;
    const folder = install() ? $("appFolder").value.toUpperCase() : "";
    const name = $("appName").textContent;
    const bar = $("appProgress"), fill = bar.firstElementChild;
    $("appSend").disabled = true;
    bar.hidden = false;
    fill.style.width = "0";
    say("Sending " + name + "…");
    try {
      await c.sendApp(appBytes, { folder, run: true, progress: (sent, total) => { fill.style.width = (100 * sent / total) + "%"; } });
      say(folder ? name + " is installed as /ENAGA/APPS/" + folder + " and running." :
                   name + " is running. Switching off forgets it; install it to keep it.");
    } catch (e) {
      say(name + " didn't start: " + window.EnagaUnit.plain(e));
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
