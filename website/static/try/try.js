/* SPDX-License-Identifier: MIT */
/* The Try page: an app from the Apps page's list that tools/web.py has built a module for, on the Connect page's panel,
 * its sound from an AudioWorklet. Nothing of a unit is here, so nothing goes over USB. */
import { LEDS, SIZE } from "./engine.mjs";

const $ = (id) => document.getElementById(id);
const panelEl = $("panel"), canvas = $("screen"), ctx = canvas.getContext("2d"), image = ctx.createImageData(SIZE, SIZE);
const BUILDS = "../apps/builds/";            /* the list, the modules and the apps' data files */
const DATA = "/ENAGA/DATA/TEST/";            /* every app's data folder here (runtime/host/host.cpp) */
const LED_PAD = 0, LED_KEY = 64, LED_MAX = 10;
const held = new Set(), added = [];          /* added: the files the user gave, put on each app's card */
let context = null, node = null, running = null, starting = 0, all = [], apps = [];

const say = (text) => { $("message").textContent = text || ""; };
const send = (...call) => node && node.port.postMessage(call);
const utf8 = (text) => new TextEncoder().encode(text);

/* ---- the screen and the lights ---- */
let last = null, tint = window.EnagaScreen.tint();
function draw(frame) {
  last = frame;
  const d = image.data;
  for (let i = 0; i < frame.length; i++) {
    const g = frame[i] * 17;
    d[4 * i] = g * tint[0]; d[4 * i + 1] = g * tint[1]; d[4 * i + 2] = g * tint[2]; d[4 * i + 3] = 255;
  }
  ctx.putImageData(image, 0, 0);
}
$("yellow").checked = window.EnagaScreen.yellow();
$("yellow").onchange = () => {
  window.EnagaScreen.setYellow($("yellow").checked);
  tint = window.EnagaScreen.tint();
  if (last) draw(last);
};
const pads = () => panelEl.querySelectorAll(".pad");
function light(el, leds, led) {
  const [r, g, b] = leds.subarray(3 * led, 3 * led + 3), top = Math.max(r, g, b);
  const scale = (v) => Math.round(255 * Math.sqrt(v / LED_MAX));
  el.style.boxShadow = top ? `0 0 1.6cqw 0.5cqw rgb(${scale(r)} ${scale(g)} ${scale(b)})` : "";
}
function lights(leds) {
  pads().forEach((el, i) => light(el, leds, LED_PAD + i));
  for (const el of panelEl.querySelectorAll("[data-key]"))
    if (LED_KEY + +el.dataset.key < LEDS) light(el, leds, LED_KEY + +el.dataset.key);
}

/* ---- starting and stopping ---- */
function quit(why) {
  if (node) { node.port.onmessage = null; node.port.postMessage(["stop"]); node.disconnect(); }
  node = running = null;
  held.clear();
  panel.releaseAll();
  panelEl.dataset.state = "off";
  lights(new Uint8Array(3 * LEDS));
  ctx.clearRect(0, 0, SIZE, SIZE);
  $("start").textContent = "Start";
  say(why);
}
async function get(file) {
  const r = await fetch(BUILDS + file);
  if (!r.ok) throw new Error("the download failed (" + r.status + ")");
  return r.arrayBuffer();
}
const chosenApp = () => apps.find((a) => a.folder === $("app").value);
async function start() {
  const turn = ++starting;                   /* another start, while this one loads, takes over */
  quit("");
  document.activeElement.blur();             /* Enter and the letters are the app's now, not the button's or the list's */
  const app = running = chosenApp();
  say("Loading " + app.name + "…");
  try {
    if (!context) context = new AudioContext({ sampleRate: 48000, latencyHint: "interactive" });
    context.resume();                        /* not waited for: it stays pending until the browser allows sound */
    await (context.ready = context.ready || context.audioWorklet.addModule("worklet.mjs"));
    const wasm = await get(app.web.file);
    /* a path in the list is inside the app's data folder; tools/web.py --file gives whole ones */
    const own = await Promise.all((app.files || []).map(async (f) =>
      ({ path: f.path.startsWith("/") ? f.path : DATA + f.path, data: new Uint8Array(await get(f.file)) })));
    if (turn !== starting) return;
    const files = [...own, ...added].map((f) => ({ path: utf8(f.path), data: f.data }));
    node = new AudioWorkletNode(context, "enaga-app", { numberOfInputs: 0, outputChannelCount: [2], processorOptions: { wasm, files } });
  } catch (e) { if (turn === starting) quit(app.name + " didn't start: " + e.message); return; }
  say("");
  node.port.onmessage = ({ data }) => {
    if (data.canvas) { draw(data.canvas); lights(data.leds); }
    if (data.log) console.log(data.log);
    if (data.stopped) quit(app.name + " stopped: " + data.stopped);
  };
  node.onprocessorerror = () => quit(app.name + " stopped: the browser's audio failed.");
  node.connect(output());
  panelEl.dataset.state = "on";
  $("start").textContent = "Restart";
}

/* ---- input ---- */
function key(number, down) {
  if (!node || down === held.has(number)) return;
  if (down) held.add(number); else held.delete(number);
  panel.held(number, down);
  send("key", number, down);
}
const sounding = new Set();
function pad(index, down) {
  if (!node || down === sounding.has(index)) return;
  if (down) sounding.add(index); else sounding.delete(index);
  send("pad", index, down ? +$("velocity").value : 0);
}
/* The VOL knob: the page's own volume, kept for the next visit; the level squared, so the knob's middle is about
 * -12 dB rather than -6. The app hears nothing of it. */
let volumeLevel = 1, volumeNode = null;
try { const kept = parseFloat(localStorage.getItem("enaga-try-volume")); if (kept >= 0 && kept <= 1) volumeLevel = kept; } catch (e) { /* none kept */ }
function output() {                          /* the app's sound goes through the volume */
  if (!volumeNode || volumeNode.context !== context) {
    volumeNode = context.createGain();
    volumeNode.gain.value = volumeLevel * volumeLevel;
    volumeNode.connect(context.destination);
  }
  return volumeNode;
}
function setVolume(level) {
  volumeLevel = level;
  try { localStorage.setItem("enaga-try-volume", String(level)); } catch (e) { /* not kept */ }
  if (volumeNode) volumeNode.gain.setTargetAtTime(level * level, volumeNode.context.currentTime, 0.02);
}
const panel = window.EnagaPanel.build(panelEl, {
  key, pad, turn: (index, detents) => send("turn", index, detents),
  volume: { level: volumeLevel, set: setVolume },
});
window.EnagaPanel.bigScreen(panelEl, $("bigScreen"));
window.EnagaPanel.screenOnly(panelEl, $("screenOnly"));
$("velocity").oninput = () => { $("velocityValue").textContent = $("velocity").value; };

/* the keyboard, as the Connect page's (connect.js): Z-, the lower row of pads and S-K the upper, between them as on
 * a piano; Q-I STEP 1-8 and with Shift 9-16 */
const KEYMAP = { ArrowUp: 17, ArrowDown: 25, ArrowLeft: 24, ArrowRight: 18, Enter: 23, Backspace: 30, Delete: 30, "[": 8, "]": 9 };
[19, 26, 20, 27, 22, 29, 21, 28].forEach((number, i) => { KEYMAP[String(i + 1)] = number; });
const STEPS = "qwertyui", LOWER = "zxcvbnm,", UPPER = "sdfghjk";
const typing = () => /^(INPUT|SELECT|TEXTAREA)$/.test(document.activeElement && document.activeElement.tagName);
const onControl = (k) => (k === "Enter" || k === " ") && document.activeElement && document.activeElement.tagName === "BUTTON";
const keyName = (e) => e.key.length === 1 ? e.key.toLowerCase() : e.key;
function control(e) {                        /* what a key plays: { number } for a key, { pad } for a pad */
  const k = keyName(e);
  if (STEPS.includes(k)) return { number: 32 + STEPS.indexOf(k) + (e.shiftKey ? 8 : 0) };
  if (LOWER.includes(k)) return { pad: 2 * LOWER.indexOf(k) };
  if (UPPER.includes(k)) return { pad: 2 * UPPER.indexOf(k) + 1 };
  return KEYMAP[k] === undefined ? null : { number: KEYMAP[k] };
}
const pressed = new Map();                   /* e.code: what it plays, so letting go ends that whatever Shift did */
function play(c, down) {
  if (c.pad === undefined) key(c.number, down);
  else { pads()[c.pad].classList.toggle("down", down); pad(c.pad, down); }
}
function releaseAll() {
  pressed.clear();
  for (const number of [...held]) key(number, false);
  for (const index of [...sounding]) play({ pad: index }, false);
}
window.addEventListener("keydown", (e) => {
  if (typing() || e.ctrlKey || e.metaKey || e.altKey || !node) return;
  const k = keyName(e);
  if (onControl(k)) return;
  if (k === "Escape") { releaseAll(); return; }
  if (k === "-" || k === "=") { send("turn", 4, k === "=" ? 1 : -1); e.preventDefault(); return; }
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
window.addEventListener("blur", releaseAll);

/* ---- the card ---- */
$("files").onchange = async () => {
  for (const file of $("files").files) {
    const f = { path: "/SAMPLES/" + file.name, data: new Uint8Array(await file.arrayBuffer()) };
    added.push(f);
    send("putFile", utf8(f.path), f.data);
    $("card").append(Object.assign(document.createElement("li"), { textContent: f.path }));
  }
  $("files").value = "";
};

/* ---- which app ---- */
function chosen() {
  const app = chosenApp();
  $("summary").textContent = app.summary;
  $("about").hidden = !app.source;           /* an app of one's own (tools/web.py my-app) has none */
  $("author").textContent = app.author || "";
  $("source").href = app.source || "";
  $("unreviewed").hidden = !!app.own;
}
$("app").onchange = () => {
  chosen();
  history.replaceState(null, "", "?app=" + encodeURIComponent($("app").value));
  if (running) start(); else say("");
};
$("start").onclick = start;

async function load() {
  $("start").disabled = true;
  try { all = JSON.parse(new TextDecoder().decode(await get("index.json"))).apps; } catch (e) { /* said below */ }
  apps = all.filter((a) => a.web);
  for (const app of apps) $("app").append(new Option(app.name, app.folder));
  if (!apps.length) { say("The list of apps isn't available just now. Try again later."); return; }
  $("start").disabled = false;
  const wanted = new URLSearchParams(location.search).get("app");
  const found = apps.some((a) => a.folder === wanted);
  if (found) $("app").value = wanted;
  chosen();
  if (wanted && !found) {
    const other = all.find((a) => a.folder === wanted);
    say((other ? other.name : "That app") + " can't be tried in the browser. Pick another.");
  } else if (found) {
    /* From the Apps page: start it now if the browser lets a page make sound before it is clicked, else on Start. */
    context = new AudioContext({ sampleRate: 48000, latencyHint: "interactive" });
    await Promise.race([context.resume(), new Promise((done) => setTimeout(done, 300))]);
    if (context.state === "running" && !starting) start();
  }
}
load();
