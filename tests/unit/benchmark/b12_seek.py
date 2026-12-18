"""Benchmark B12: stream seeks, against closing and opening a stream at the place, alone and among eight playing
streams, and a 4 MiB files::save among them (tests/apps/seekbench). The first time it writes nine files of 6 MB to
/ENAGA/DATA/TRY/SEEKBENCH, which later runs keep (about 25 s). On the emulator only the start is checked. Results go
to benchmark.json."""
import json


def run(u):
    since = u.mark()
    u.run_app("SEEKBENCH")
    u.expect_log(r"^B12 start$", since=since)
    if not u.on_unit:
        return
    lines, done, end = [], False, u.client.clock() + 5 * 60
    while not done and u.client.clock() < end:
        for text in u.logs(1.0):
            if text.startswith("B12 "):
                lines.append(text)
                done = done or text == "B12 done"
    path = u.out / "benchmark.json"
    data = json.loads(path.read_text()) if path.exists() else {}
    data["b12"] = lines
    path.write_text(json.dumps(data, indent=1) + "\n")
    u.check(done, f"B12 done ({len(lines)} lines)")
    u.check(not any("FAILED" in t for t in lines), "no failure line")
    for name in ("SEEK", "OPEN", "REOPEN", "BUSY", "SAVE"):
        u.check(any(t.startswith(f"B12 {name} ") for t in lines), f"a {name} line")
