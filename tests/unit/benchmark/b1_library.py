"""Benchmark B1 (docs/benchmark-plan.md): the DSP library's block functions timed on the unit, by the bench app
(tests/apps/bench) with the library built by cl6x (BENCH) and by GCC (BENCHG). The app times everything in init()
and then logs "B1 name cycles" lines one every 20 ms; they go to benchmark.json beside the transcript."""
import json


def collect(u, prefix, timeout):
    figures, end = {}, u.client.clock() + timeout
    while u.client.clock() < end:
        for text in u.logs(0.5):
            if not text.startswith(prefix):
                continue
            rest = text[len(prefix):].split()
            if rest == ["done"]:
                return figures, True
            if len(rest) == 2 and rest[1].isdigit():
                figures[rest[0]] = int(rest[1])
    return figures, False


def save(u, key, value):
    path = u.out / "benchmark.json"
    data = json.loads(path.read_text()) if path.exists() else {}
    data[key] = value
    path.write_text(json.dumps(data, indent=1) + "\n")


def run(u):
    for name in ("BENCH", "BENCHG"):
        u.step(f"{name} from RAM: its figures")
        u.run_app(name)
        figures, done = collect(u, "B1 ", 60)
        u.check(done and len(figures) >= 60, f"{name}: {len(figures)} figures, done {done}")
        save(u, "b1_" + name.lower(), figures)
