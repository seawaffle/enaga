"""Benchmark B4 (docs/benchmark-plan.md): card streams on the unit (tests/apps/cardcap, sent from RAM, so its folder
is /ENAGA/DATA/TRY/ and its name). It writes 16 files of 6 MB there (98 MB; kept for a second run), then plays and records in
23 configurations of 20 s each (four with the audio callback at 80 % of the block, three through wav::StreamPlayer), logging "B4 ..." lines, and "B4 done" at the end: about 10 minutes on a unit after
the files are written. On the emulator only its start is checked (its card has no real timing). Results go to
benchmark.json."""
import json


def save(u, key, value):
    path = u.out / "benchmark.json"
    data = json.loads(path.read_text()) if path.exists() else {}
    data[key] = value
    path.write_text(json.dumps(data, indent=1) + "\n")


def run(u):
    u.step("CARDCAP from RAM")
    since = u.mark()
    u.run_app("CARDCAP")
    u.expect_log(r"^B4 ready$", since=since)
    if not u.on_unit:
        return
    lines, done, end = [], False, u.client.clock() + 20 * 60
    while not done and u.client.clock() < end:
        for text in u.logs(1.0):
            if text.startswith("B4 "):
                lines.append(text)
                done = done or text == "B4 done"
    u.check(done, f"B4 done ({len(lines)} lines)")
    u.check(not any("FAILED" in t or "SHORT" in t or "NOT READY" in t for t in lines), "no failure line")
    save(u, "b4", lines)
