"""Loop regions in wav::StreamPlayer (tests/apps/looper), sent from memory: it saves its 432,044-byte file in its
folder (/ENAGA/DATA/TRY/LOOPER), plays into a loop and round it, moves the loop, then plays short loops down to
loop_min, every sample checked in audio(). Mismatches must be none; the long loops must not underrun. The short ones'
underruns are what the unit's card allows: the shortest loop that plays clean."""
import re


def run(u):
    u.step("the looper app")
    since = u.mark()
    u.run_app("LOOPER")
    u.expect_log(r"^LOOP SHORT DONE$", timeout=60, since=since)
    seen = u.log_seen[since:]
    main = [list(map(int, t.split()[1:])) for t in seen if re.fullmatch(r"LOOP \d+ \d+ \d+ \d+", t)]
    if u.check(len(main) == 1, f"one LOOP line: {main}"):
        mismatches, underruns, laps, frames = main[0]
        u.check((mismatches, underruns, laps) == (0, 0, 5), f"into the loop, round it, moved: {main[0]}")
        u.check(abs(frames - 96000) <= 128, f"frames {frames}")
    shorts = [list(map(int, t.split()[2:])) for t in seen if re.fullmatch(r"LOOP SHORT \d+ \d+ \d+", t)]
    if u.check([s[0] for s in shorts] == [4800, 2400, 1200, 512], f"four short loops: {shorts}"):
        u.check(all(s[1] == 0 for s in shorts), "every sample right in the short loops")
        u.check(shorts[0][2] == 0, f"100 ms round, no underruns: {shorts[0][2]}")
