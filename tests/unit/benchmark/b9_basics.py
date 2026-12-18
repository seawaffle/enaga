"""B9: the newer app calls (tests/apps/basics): a file renamed, the input's noise at six extra gains on three sources,
and what 20, 30 and 60 draws a second cost. About 45 seconds, nothing in the input jacks. Writes one small file in
/ENAGA/DATA/TRY/<its name>, renames it and removes it. Afterwards the app plays the input to the headphones, for part of the session
with a person. Results go to benchmark.json."""
import json
import re


def run(u):
    since = u.mark()
    u.run_app("BASICS")
    u.expect_log(r"^RN 0$", since=since)
    u.expect_log(r"^BASICS DONE$", timeout=75, since=since)
    lines = u.log_seen[since:]
    noise, frames, rate = {}, {}, None
    for text in lines:
        if m := re.match(r"GN (\w+) (\d+) (\d+) (\d+)$", text):
            noise.setdefault(m[1], []).append([int(m[2]), int(m[3]) / -10, int(m[4]) / -10])
        elif m := re.match(r"FR (\d+) (\d) D (\d+)$", text):
            rate = f"{m[1]} {'picture' if m[2] == '1' else 'empty'}"
            frames[rate] = {"draws_a_second": int(m[3]) / 2}
        elif (m := re.match(r"FS (\d+) L (\d+)$", text)) and rate:
            frames[rate].update(spare=int(m[1]), load=int(m[2]))
    u.check([len(v) for v in noise.values()] == [6, 6, 6], f"input levels: {({k: len(v) for k, v in noise.items()})}")
    u.check(len(frames) == 6 and all("spare" in f for f in frames.values()), f"frame rates: {len(frames)}")
    for name, f in frames.items():
        want = int(name.split()[0])
        u.check(want * 0.9 - 1 <= f.get("draws_a_second", 0) <= want * 1.07 + 1, f"{name}: {f}")
    if u.on_unit:                                     # the emulator's input is silent, whatever the gain
        for source, rows in noise.items():
            channel = 2 if source == "DYN" else 1
            rise = rows[-1][channel] - rows[0][channel] if len(rows) == 6 else 0
            u.check(rise > 20, f"{source}: the noise rises {rise:.0f} dB from 0 to 59.5 dB of gain")
    path = u.out / "benchmark.json"
    data = json.loads(path.read_text()) if path.exists() else {}
    data["b9"] = {"noise_db": noise, "frames": frames}
    path.write_text(json.dumps(data, indent=1) + "\n")
