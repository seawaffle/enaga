"""The CHECK app's pages (docs/hardware.md "Checks on a unit"): a tone on AUDIO, 64 synth voices on LOAD, keys on
PANEL, the card through the file service on CARD, a MIDI message on MIDI, and a 5 s recording played back on REC.
Pages change by holding F4 for a second. The card's speeds are judged on a unit only."""
import re


def next_page(u):
    u.press("F4", hold=1.2)
    u.wait(0.2)


def counter(u, line, name):
    m = re.search(name + r" (\d+)", u.status().get(line, ""))
    return int(m.group(1)) if m else None


def logged(u, pattern, since, timeout):
    """The first log line from `since` matching pattern, waiting up to timeout; a check."""
    u.expect_log(pattern, timeout=timeout, since=since)
    return next((t for t in u.log_seen[since:] if re.search(pattern, t)), "")


def run(u):
    u.step("CHECK from RAM")
    since = u.mark()
    u.run_app("CHECK")
    u.expect_log(r"^check ready$", since=since)
    u.step("AUDIO: 750 Hz on both sides, then off (listen)")
    u.press("STEP3")
    u.wait(1.0)
    u.screen("audio")
    u.press("STEP4")

    u.step("LOAD: 64 synth voices, then none")
    next_page(u)
    overruns = counter(u, "AUDIO", "OVERRUNS")
    u.press("STEP1")
    u.press("STEP6")
    u.wait(2.0)
    u.screen("load")
    peak = int(u.status().get("AUDIO_LOAD_PEAK", "0"))
    u.check(peak >= 100, f"the audio load reached {peak / 10:.1f} % of the block")
    u.check(counter(u, "AUDIO", "OVERRUNS") == overruns, "no audio block overrun")
    u.turn("VALUE", -300)

    u.step("PANEL: STEP 1 pressed (the page shows the last key and its presses)")
    next_page(u)
    u.press("STEP1")
    u.wait(0.3)
    u.screen("panel")

    u.step("CARD: write, read and scattered reads through the file service")
    next_page(u)
    since = u.mark()
    u.press("STEP1")
    rates = logged(u, r"^CARD W \d+ R \d+$", since, timeout=90.0)
    scatter = logged(u, r"^CARD S \d+ \d+/S$", since, timeout=30.0)
    u.screen("card")
    if u.on_unit and rates:
        w, r = map(int, re.findall(r"\d+", rates))
        u.check(w >= 500 and r >= 2000, f"write {w} KiB/s (500 or more), read {r} KiB/s (2000 or more)")
    u.check(scatter != "", "scattered reads measured")

    u.step("MIDI: STEP 2 sends CC 7 = 100")
    next_page(u)
    sent = counter(u, "MIDI", "OUT")
    u.press("STEP2")
    u.wait(0.5)
    u.check(sent is not None and counter(u, "MIDI", "OUT") == sent + 1, "one MIDI message out")
    u.screen("midi")

    u.step("REC: 5 s of the test signal recorded, then played back and compared")
    next_page(u)
    since = u.mark()
    u.press("STEP1")
    written = logged(u, r"^REC W \d+ L \d+", since, timeout=30.0)
    m = re.match(r"REC W (\d+) L (\d+)", written)
    u.check(m and int(m.group(1)) >= 5 * 48000 and int(m.group(2)) == 0, f"recorded whole: {written}")
    since = u.mark()
    u.press("STEP2")
    played = logged(u, r"^REC P \d+ B \d+ U \d+$", since, timeout=30.0)
    m = re.match(r"REC P (\d+) B (\d+) U (\d+)", played)
    u.check(m and int(m.group(1)) >= 5 * 48000 and m.group(2) == "0" and m.group(3) == "0",
            f"played back exactly, no underrun: {played}")
    u.screen("rec")
    u.expect_status("APP_STATUS", r"^APP RUNNING$")
