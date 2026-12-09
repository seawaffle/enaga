/* SPDX-License-Identifier: MIT */
/* Whether an app's module runs (tools/web.py --published): node web_check.mjs app.wasm SECONDS [CARD_PATH LOCAL]...
 * starts it with those files on its card and runs that much sound, nothing pressed. Exits 1, with the reason as the
 * last line, when the app fails to start, stops itself or crashes. The module reaches only what engine.mjs gives it. */
import { readFileSync } from "node:fs";
import { AppStopped, BLOCK, Engine } from "../website/static/try/engine.mjs";

const [wasm, seconds, ...files] = process.argv.slice(2);
try {
  const engine = new Engine(new WebAssembly.Module(readFileSync(wasm)));
  for (let i = 0; i < files.length; i += 2) engine.putFile(new TextEncoder().encode(files[i]), readFileSync(files[i + 1]));
  engine.start();
  for (let i = 0; i < seconds * 48000 / BLOCK; i++) { engine.block(); engine.frame(); }
} catch (e) {
  console.log(e instanceof AppStopped ? e.message : "APP CRASHED: " + e.message);
  process.exit(1);
}
