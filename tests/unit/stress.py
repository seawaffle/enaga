"""The stress run (tests/apps/stress), about 6 minutes on a unit: two streams (a loop, and one sent somewhere new
every 2 s, 256 KiB rings each), a recording (a 1 MiB ring), a region load every 5 s and a 256 KiB save every 10 s, all at once for 5 minutes with
audio() at half the block, every sample checked; the recording read back after. Its output is a 750 Hz tone: run
tools/usb_audio_glitch.py on the computer meanwhile to have USB audio busy too and to find any glitch in it. The
first time it writes its 5.76 MB file (/ENAGA/DATA/TRY/STRESS/S24.WAV), kept after. On the emulator only the start
is checked (tests/test_stress.py runs it short). Results go to stress.json: the app's lines and the STATUS counters
before and after."""
import json
import re


def counters(u):
    s = u.status()
    return {name: s.get(name, "") for name in ("AUDIO", "USB_AUDIO_OUT", "USB_AUDIO_IN", "SD", "CARD_PAUSES",
                                               "CARD_MAP", "CARD_TIME")}


def numbers(lines, prefix):
    found = [t for t in lines if t.startswith(prefix)]
    return [int(v) for v in re.findall(r"\d+", found[0][len(prefix):])] if len(found) == 1 else None


def stress(u, package="STRESS", timing=True):
    """packages/<package>.ENA run to its end; its lines and the counters to <package>.json (stress.json for STRESS).
    timing: the release's checks, no underrun or loss and the full count of loads and saves; else (the mixes) only
    that everything that arrived was right, the underruns and losses being what is measured."""
    u.step(f"the stress app, {package}")
    before = counters(u) if u.on_unit else {}
    since = u.mark()
    u.run_app(package)
    u.expect_log(r"^ST ready$", since=since)
    if not u.on_unit:
        return
    lines, end = [], u.client.clock() + 15 * 60
    while "ST DONE" not in lines and u.client.clock() < end:
        lines += [t for t in u.logs(1.0) if t.startswith("ST ")]
    after = counters(u)
    name = "stress.json" if package == "STRESS" else f"{package.lower()}.json"
    (u.out / name).write_text(json.dumps({"lines": lines, "before": before, "after": after}, indent=1) + "\n")
    u.check("ST DONE" in lines, f"ST DONE ({len(lines)} lines)")
    u.check(not [t for t in lines if t.startswith("ST FAIL")], "no ST FAIL line")
    a, b = numbers(lines, "ST A "), numbers(lines, "ST B ")
    rec, check = numbers(lines, "ST REC "), numbers(lines, "ST CHECK ")
    load, save = numbers(lines, "ST LOAD "), numbers(lines, "ST SAVE ")
    gap, lag = numbers(lines, "ST GAP "), numbers(lines, "ST LAG ")
    u.check(a is not None and a[0] == 0, f"the loop: every sample right: {a}")
    u.check(b is not None and b[0] == 0, f"the seeking stream: every sample right: {b}")
    u.check(check is not None and rec is not None and check == [rec[0], 0], f"the recording reads back right: {check}")
    u.check(load is not None and load[1] == 0, f"region loads right: {load}")
    u.check(save is not None and save[1] == 0, f"saves right: {save}")
    u.check(gap is not None and gap[1] == 0, f"no audio overrun: {gap}")
    u.check(lag is not None and lag[2] > 0, f"the panel's readings came: {lag}")
    if timing:
        u.check(a is not None and a[1] == 0, f"the loop: no underrun: {a}")
        u.check(b is not None and b[1] == 0, f"the seeking stream: no underrun: {b}")
        u.check(rec is not None and rec[1] == 0, f"the recording lost nothing: {rec}")
        u.check(load is not None and load[0] >= 50, f"50 region loads or more: {load}")
        u.check(save is not None and save[0] >= 25, f"25 saves or more: {save}")
    for t in lines:
        if t.startswith(("ST MIX", "ST A ", "ST B ", "ST REC", "ST LOAD", "ST SAVE", "ST GAP", "ST LAG", "ST CALL")):
            u.step(t)
    for key in after:
        u.step(f"{key}: {before.get(key)} -> {after[key]}")


def run(u):
    stress(u)
