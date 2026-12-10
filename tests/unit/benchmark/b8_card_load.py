"""Benchmark B8: playback and recording while audio() takes 50, 65 and 80 % of the block (tests/apps/cardload), once for
each way playback streams can read the card (the debug port's STREAM_READS: 2, 1, 0). 18 runs of 20 s each way, about 7
minutes; the first also writes 16 files of 6 MB to /ENAGA/DATA/APP, which the next two keep. On the emulator only each
way's start is checked (its card has no real timing). Results go to benchmark.json."""
import json

MODES = {2: "up to 32 KiB", 1: "8 KiB to a sector", 0: "8 KiB, as before"}


def save(u, key, value):
    path = u.out / "benchmark.json"
    data = json.loads(path.read_text()) if path.exists() else {}
    data[key] = value
    path.write_text(json.dumps(data, indent=1) + "\n")


def measure(u):
    for mode, name in MODES.items():
        u.step(f"reads {mode}: {name}")
        u.client.stream_reads(mode)
        u.expect_status("STREAM_READS", f"^{mode}$")
        since = u.mark()
        u.run_app("CARDLOAD")
        u.expect_log(r"^B4 ready$", since=since)
        if not u.on_unit:
            continue
        lines, done, end = [], False, u.client.clock() + 15 * 60
        while not done and u.client.clock() < end:
            for text in u.logs(1.0):
                if text.startswith("B4 "):
                    lines.append(text)
                    done = done or text == "B4 done"
        save(u, f"b8_reads{mode}", lines)
        u.check(done, f"B4 done ({len(lines)} lines)")
        u.check(not any("FAILED" in t or "SHORT" in t or "NOT READY" in t for t in lines), "no failure line")
        u.check(sum(t.startswith("B4 RUN") for t in lines) == 18, "18 runs")


def run(u):
    try:
        measure(u)
    finally:
        u.client.stream_reads(2)                # as the unit starts
