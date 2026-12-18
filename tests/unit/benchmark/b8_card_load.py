"""Benchmark B8: playback and recording while audio() takes 50, 65 and 80 % of the block (tests/apps/cardload). 18 runs of
20 s, about 7 minutes; the first time it also writes 16 files of 6 MB to /ENAGA/DATA/TRY/<its name>, which later runs keep. On the
emulator only the start is checked (its card has no real timing). Each run's LAG line says how long pad readings
waited for the main loop (event_ms() to on_pad). Results go to benchmark.json."""
import json


def run(u):
    since = u.mark()
    u.run_app("CARDLOAD")
    u.expect_log(r"^B4 ready$", since=since)
    if not u.on_unit:
        return
    lines, done, end = [], False, u.client.clock() + 15 * 60
    while not done and u.client.clock() < end:
        for text in u.logs(1.0):
            if text.startswith("B4 "):
                lines.append(text)
                done = done or text == "B4 done"
    path = u.out / "benchmark.json"
    data = json.loads(path.read_text()) if path.exists() else {}
    data["b8"] = lines
    path.write_text(json.dumps(data, indent=1) + "\n")
    u.check(done, f"B4 done ({len(lines)} lines)")
    u.check(not any("FAILED" in t or "SHORT" in t or "NOT READY" in t for t in lines), "no failure line")
    u.check(sum(t.startswith("B4 RUN") for t in lines) == 18, "18 runs")
    lags = [t for t in lines if t.startswith("B4 LAG ")]
    u.check(len(lags) == 18, f"18 LAG lines ({len(lags)})")
    u.check(all(int(t.split()[5]) > 0 for t in lags), "every run saw the panel's readings")
