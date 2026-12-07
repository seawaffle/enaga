"""Benchmark B6 (docs/benchmark-plan.md): what cache misses and memcpy cost on the unit (tests/apps/memcost). The
app measures in init() and logs "B6 name value" lines one every 20 ms, then "B6 done": cycles per access in tenths
for the chases and the stores, cycles per KiB for the copies; then 10 s of the cycle counter against the audio
blocks, with IDLE powering the megamodule down and without (sleep_*, awake_*). Results go to benchmark.json."""
import json


def run(u):
    u.step("MEMCOST from RAM: its figures")
    u.run_app("MEMCOST")
    figures, done, end = {}, False, u.client.clock() + 60
    while not done and u.client.clock() < end:
        for text in u.logs(0.5):
            rest = text[3:].split() if text.startswith("B6 ") else []
            if rest == ["done"]:
                done = True
            elif len(rest) == 2 and rest[1].isdigit():
                figures[rest[0]] = int(rest[1])
    u.check(done and len(figures) >= 22, f"MEMCOST: {len(figures)} figures, done {done}")
    path = u.out / "benchmark.json"
    data = json.loads(path.read_text()) if path.exists() else {}
    data["b6"] = figures
    path.write_text(json.dumps(data, indent=1) + "\n")
