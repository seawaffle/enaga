/* Drives tools/screen/debug_port.js's DebugClient for tests/test_screen_page.py, which relays its SysEx to the
 * emulator's debug port. JSON lines on stdin: {"recv": [bytes]} a message from the unit, {"now": ms} the emulated
 * time (and a tick). On stdout: {"send": [bytes]} for the unit, {"result": ...} at the end, or {"error": text}. */
"use strict";
const fs = require("fs");
const path = require("path");
const readline = require("readline");
const { DebugClient, SIZE, CMD } = require(path.join(__dirname, "..", "tools", "screen", "debug_port.js"));

let now = 0;
const out = (o) => process.stdout.write(JSON.stringify(o) + "\n");
let rows = 0;                                  /* of screens, received */
const client = new DebugClient((bytes) => {
  if (process.env.OLD_UNIT && bytes[3] === CMD.SCREEN_CHANGED)     /* as an Enaga before protocol 10 answers */
    setImmediate(() => client.receive([0xF0, 0x7D, 0x45, CMD.ERROR, CMD.SCREEN_CHANGED, ...Buffer.from("UNKNOWN"), 0xF7]));
  else if (process.env.TEST_BUILD && bytes[3] === CMD.SCREEN_CHANGED)   /* session 27's build: its 14 was STREAM_READS */
    setImmediate(() => client.receive([0xF0, 0x7D, 0x45, CMD.SCREEN_CHANGED, 0xF7]));
  else out({ send: bytes });
}, () => now);

readline.createInterface({ input: process.stdin }).on("line", (line) => {
  const m = JSON.parse(line);
  if (m.recv) {
    if (m.recv.length > SIZE && (m.recv[3] === CMD.SCREEN || m.recv[3] === CMD.SCREEN_CHANGED)) rows++;
    if (process.env.TEST_BUILD && m.recv[3] === CMD.HELLO)          /* "ENAGA <version> 9" */
      m.recv = [...m.recv.slice(0, 4), ...Buffer.from(Buffer.from(m.recv.slice(4, -1)).toString().replace(/ \d+$/, " 9")), 0xF7];
    client.receive(m.recv);
  }
  if (m.now !== undefined) { now = m.now; client.tick(); }
});

const summary = (f) => ({ length: f.length, max: Math.max(...f), sum: f.reduce((a, b) => a + b, 0) });

async function main() {
  const hello = await client.hello();
  if (process.env.SEND_FILE) {                                     /* a data file, as the Apps page sends one */
    const target = "/ENAGA/DATA/DRUMS/KITS/Kick 1.wav";
    const before = await client.fileInfo(target);
    await client.sendFile(fs.readFileSync(process.env.SEND_FILE), target);
    out({ result: { hello, before, after: await client.fileInfo(target) } });
    return;
  }
  if (process.env.UNIT_INPUT) {                                    /* what is held on the unit, as the Connect page asks */
    out({ result: { hello, input: await client.input() } });
    return;
  }
  if (process.env.LIST_APPS) {                                     /* the apps installed, as the Apps page asks */
    out({ result: { hello, apps: await client.apps() } });
    return;
  }
  if (process.env.SEND_APP) {                    /* an app, run from RAM, or installed in SEND_FOLDER and run */
    const folder = process.env.SEND_FOLDER || "";
    try { out({ result: { hello, sent: await client.sendApp(fs.readFileSync(process.env.SEND_APP), { folder }) } }); }
    catch (e) { out({ result: { hello, refused: String(e.message || e) } }); }
    return;
  }
  const first = await client.screen();
  const whole = rows;
  const again = await client.screen();
  const repeat = { whole, rows: rows - whole, same: again.every((g, i) => g === first[i]), old: client.wholeScreens };
  /* A screen under way, an input queued behind it and another screen after: the input goes before the second
   * screen, and neither screen is cut short. */
  const order = [];
  const a = client.screen().then((f) => { order.push("screen"); return f; });
  const b = client.screen().then((f) => { order.push("screen"); return f; });
  const k = client.key("STEP1", true).then(() => order.push("key"));
  await Promise.all([a, b, k]);
  await client.key("STEP1", false);
  let refused = null;
  try { await client.key("POWER", true); } catch (e) { refused = e.message; }   /* POWER alone: refused */
  await client.key("F1", true);                                                   /* F1 + POWER: the menu */
  await client.key("POWER", true);
  await client.key("POWER", false);
  await client.key("F1", false);
  const turned = (await client.turn("VALUE", -3)).length;
  await client.release();                                                         /* the unit's mark goes too */
  const menu = await client.screen();
  let changed = 0;
  for (let i = 0; i < SIZE * SIZE; i++) if (menu[i] !== first[i]) changed++;
  out({ result: { hello, first: summary(first), menu: Array.from(menu), changed, order, refused, turned, repeat } });
}

main().catch((e) => out({ error: String(e && e.stack || e) }));
