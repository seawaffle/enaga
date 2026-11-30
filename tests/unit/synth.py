"""The synth example: it starts, plays the pads (single notes, then four held at once) with no audio block
overrun, and is still running afterwards. Listen as it plays: each pad a note, then a chord."""
import re


def overruns(u):
    m = re.search(r"OVERRUNS (\d+)", u.status().get("AUDIO", ""))
    return int(m.group(1)) if m else None


def run(u):
    u.step("SYNTH from RAM")
    since = u.mark()
    u.run_app("SYNTH")
    u.expect_log(r"^synth ready$", since=since)
    before = overruns(u)
    u.screen("start")
    u.step("pads 1-8 one at a time")
    for pad in range(8):
        u.pad(pad, 100, hold=0.25)
    u.step("pads 1, 4, 6 and 8 held together")
    for pad in (0, 3, 5, 7):
        u.client.pad(pad, 100)
    u.wait(1.0)
    u.screen("chord")
    for pad in (0, 3, 5, 7):
        u.client.pad(pad, 0)
    u.client.release()
    u.wait(0.5)
    u.check(before is not None and overruns(u) == before, f"no audio block overrun ({before} before)")
    u.expect_status("APP_STATUS", r"^APP RUNNING$")
