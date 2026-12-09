/* An app's module in Node, for tests/test_web.py: node render.mjs app.wasm out.raw < script. The script, a call a
 * line: file PATH LOCAL, start, stop, blocks N, canvas, key N DOWN, turn N DETENTS, pad N VELOCITY, midi A B C. Samples and
 * canvases go to out.raw in order; the log and the time the blocks took, against the sound's, to stdout. */
import { readFileSync, writeFileSync } from "node:fs";
import { AppStopped, BLOCK, Engine } from "../../website/static/try/engine.mjs";

const [wasm, out] = process.argv.slice(2);
const engine = new Engine(new WebAssembly.Module(readFileSync(wasm)), { log: (text) => console.log("log: " + text) });
const parts = [];
let spent = 0, blocks = 0, worst = 0;
try {
  for (const line of readFileSync(0, "utf8").split("\n").filter(Boolean)) {
    const [call, ...args] = line.split(" "), n = args.map(Number);
    if (call === "file") engine.putFile(new TextEncoder().encode(args[0]), readFileSync(args[1]));
    else if (call === "blocks") {
      let group = 0;
      for (let i = 0; i < n[0]; i++) {
        const t = performance.now(), block = engine.block(), took = performance.now() - t;
        group += took;
        worst = Math.max(worst, took);
        parts.push(Buffer.from(block.slice().buffer));
      }
      blocks += n[0];
      spent += group;
      console.log(`time: ${n[0]} blocks, ${(group / (n[0] * BLOCK / 48) * 100).toFixed(2)}% of real time`);
    } else if (call === "canvas") parts.push(Buffer.from(engine.bytes(engine.x.web_canvas(), 128 * 128)));
    else engine[call](...n);
  }
} catch (e) {
  if (!(e instanceof AppStopped)) throw e;
  console.log("stopped: " + e.message);
}
if (blocks) console.log(`worst block: ${worst.toFixed(3)} ms of 1.333`);
writeFileSync(out, Buffer.concat(parts));
